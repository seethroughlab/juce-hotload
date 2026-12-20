// Hosting one VST3 plugin: the module, its factory, the component and its controller, state, and processing.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstattributes.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

#include "module.h"
#include "plugin.h"
#if defined(__linux__)
#include "ui.h"
#endif

namespace hotload {

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

bool same(const TUID a, const TUID b) { return std::memcmp(a, b, sizeof(TUID)) == 0; }

std::string hex_of(const TUID id) {
    static const char* d = "0123456789ABCDEF";
    std::string s;
    for (int i = 0; i < 16; ++i) {
        const auto b = static_cast<unsigned char>(id[i]);
        s += d[b >> 4];
        s += d[b & 15];
    }
    return s;
}

// FUnknown with reference counting, for the host's own objects.
template <class... Interfaces>
class HostObject : public Interfaces... {
public:
    virtual ~HostObject() = default;
    uint32 PLUGIN_API addRef() override { return ++refs_; }
    uint32 PLUGIN_API release() override {
        const uint32 r = --refs_;
        if (r == 0) delete this;
        return r;
    }

protected:
    template <class I>
    bool offer(const TUID want, void** obj) {
        if (same(want, I::iid) || same(want, FUnknown::iid)) {
            addRef();
            *obj = static_cast<I*>(this);
            return true;
        }
        return false;
    }

private:
    std::atomic<uint32> refs_{1};
};

void copy_tchars(String128 dst, const char* src) {
    int i = 0;
    for (; src[i] && i < 127; ++i) dst[i] = static_cast<TChar>(src[i]);
    dst[i] = 0;
}

// --- streams, messages, attributes -----------------------------------------------------------------------------

class MemoryStream : public HostObject<IBStream> {
public:
    MemoryStream() = default;
    explicit MemoryStream(std::vector<uint8_t> data) : data_(std::move(data)) {}
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IBStream>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API read(void* buffer, int32 n, int32* got) override {
        const int64 avail = static_cast<int64>(data_.size()) - pos_;
        const int32 k = static_cast<int32>(std::max<int64>(0, std::min<int64>(n, avail)));
        if (k > 0) std::memcpy(buffer, data_.data() + pos_, static_cast<size_t>(k));
        pos_ += k;
        if (got) *got = k;
        return kResultOk;
    }
    tresult PLUGIN_API write(void* buffer, int32 n, int32* wrote) override {
        if (n < 0) return kInvalidArgument;
        if (pos_ + n > static_cast<int64>(data_.size())) data_.resize(static_cast<size_t>(pos_ + n));
        if (n > 0) std::memcpy(data_.data() + pos_, buffer, static_cast<size_t>(n));
        pos_ += n;
        if (wrote) *wrote = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result) override {
        int64 p = pos;
        if (mode == kIBSeekCur) p += pos_;
        else if (mode == kIBSeekEnd) p += static_cast<int64>(data_.size());
        if (p < 0) return kInvalidArgument;
        pos_ = p;
        if (result) *result = pos_;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64* pos) override {
        if (pos) *pos = pos_;
        return kResultOk;
    }
    const std::vector<uint8_t>& data() const { return data_; }

private:
    std::vector<uint8_t> data_;
    int64 pos_ = 0;
};

class AttributeList : public HostObject<IAttributeList> {
public:
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IAttributeList>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API setInt(AttrID id, int64 v) override { ints_[id] = v; return kResultOk; }
    tresult PLUGIN_API getInt(AttrID id, int64& v) override { return get(ints_, id, v); }
    tresult PLUGIN_API setFloat(AttrID id, double v) override { floats_[id] = v; return kResultOk; }
    tresult PLUGIN_API getFloat(AttrID id, double& v) override { return get(floats_, id, v); }
    tresult PLUGIN_API setString(AttrID id, const TChar* s) override {
        std::u16string v;
        for (; s && *s; ++s) v += static_cast<char16_t>(*s);
        strings_[id] = v;
        return kResultOk;
    }
    tresult PLUGIN_API getString(AttrID id, TChar* s, uint32 bytes) override {
        auto it = strings_.find(id);
        if (it == strings_.end() || bytes < sizeof(TChar)) return kResultFalse;
        const size_t n = std::min<size_t>(it->second.size(), bytes / sizeof(TChar) - 1);
        for (size_t i = 0; i < n; ++i) s[i] = static_cast<TChar>(it->second[i]);
        s[n] = 0;
        return kResultOk;
    }
    tresult PLUGIN_API setBinary(AttrID id, const void* data, uint32 size) override {
        const auto* b = static_cast<const uint8_t*>(data);
        binaries_[id].assign(b, b + size);
        return kResultOk;
    }
    tresult PLUGIN_API getBinary(AttrID id, const void*& data, uint32& size) override {
        auto it = binaries_.find(id);
        if (it == binaries_.end()) return kResultFalse;
        data = it->second.data();
        size = static_cast<uint32>(it->second.size());
        return kResultOk;
    }

private:
    template <class M, class V>
    static tresult get(const M& m, AttrID id, V& v) {
        auto it = m.find(id);
        if (it == m.end()) return kResultFalse;
        v = it->second;
        return kResultOk;
    }
    std::map<std::string, int64> ints_;
    std::map<std::string, double> floats_;
    std::map<std::string, std::u16string> strings_;
    std::map<std::string, std::vector<uint8_t>> binaries_;
};

class Message : public HostObject<IMessage> {
public:
    Message() : attrs_(new AttributeList) {}
    ~Message() override { attrs_->release(); }
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IMessage>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    FIDString PLUGIN_API getMessageID() override { return id_.c_str(); }
    void PLUGIN_API setMessageID(FIDString id) override { id_ = id ? id : ""; }
    IAttributeList* PLUGIN_API getAttributes() override { return attrs_; }

private:
    std::string id_;
    AttributeList* attrs_;
};

class HostApp : public HostObject<IHostApplication> {
public:
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IHostApplication>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API getName(String128 name) override {
        copy_tchars(name, "juce-hotload");
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID cid, TUID want, void** obj) override {
        if (same(cid, IMessage::iid) && same(want, IMessage::iid)) {
            *obj = static_cast<IMessage*>(new Message);
            return kResultOk;
        }
        if (same(cid, IAttributeList::iid) && same(want, IAttributeList::iid)) {
            *obj = static_cast<IAttributeList*>(new AttributeList);
            return kResultOk;
        }
        *obj = nullptr;
        return kResultFalse;
    }
};

// --- events and parameter changes --------------------------------------------------------------------------------

class EventList : public HostObject<IEventList> {
public:
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IEventList>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    int32 PLUGIN_API getEventCount() override { return static_cast<int32>(events_.size()); }
    tresult PLUGIN_API getEvent(int32 i, Event& e) override {
        if (i < 0 || i >= getEventCount()) return kInvalidArgument;
        e = events_[static_cast<size_t>(i)];
        return kResultOk;
    }
    tresult PLUGIN_API addEvent(Event& e) override {
        events_.push_back(e);
        return kResultOk;
    }
    void clear() { events_.clear(); }
    void reserve(size_t n) { events_.reserve(n); }

private:
    std::vector<Event> events_;
};

class ParamQueue : public HostObject<IParamValueQueue> {
public:
    explicit ParamQueue(ParamID id) : id_(id) {}
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IParamValueQueue>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    ParamID PLUGIN_API getParameterId() override { return id_; }
    int32 PLUGIN_API getPointCount() override { return static_cast<int32>(points_.size()); }
    tresult PLUGIN_API getPoint(int32 i, int32& offset, ParamValue& value) override {
        if (i < 0 || i >= getPointCount()) return kInvalidArgument;
        offset = points_[static_cast<size_t>(i)].first;
        value = points_[static_cast<size_t>(i)].second;
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 offset, ParamValue value, int32& index) override {
        index = static_cast<int32>(points_.size());
        points_.emplace_back(offset, value);
        return kResultOk;
    }
    void reset(ParamID id) { id_ = id; points_.clear(); }

private:
    ParamID id_;
    std::vector<std::pair<int32, ParamValue>> points_;
};

class ParamChanges : public HostObject<IParameterChanges> {
public:
    ~ParamChanges() override {
        for (auto* q : queues_) q->release();
    }
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IParameterChanges>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    int32 PLUGIN_API getParameterCount() override { return static_cast<int32>(used_); }
    IParamValueQueue* PLUGIN_API getParameterData(int32 i) override {
        return (i >= 0 && i < static_cast<int32>(used_)) ? queues_[static_cast<size_t>(i)] : nullptr;
    }
    IParamValueQueue* PLUGIN_API addParameterData(const ParamID& id, int32& index) override {
        for (size_t i = 0; i < used_; ++i)
            if (queues_[i]->getParameterId() == id) {
                index = static_cast<int32>(i);
                return queues_[i];
            }
        if (used_ == queues_.size()) queues_.push_back(new ParamQueue(id));
        else queues_[used_]->reset(id);
        index = static_cast<int32>(used_);
        return queues_[used_++];
    }
    void clear() { used_ = 0; }

private:
    std::vector<ParamQueue*> queues_;   // kept between blocks so processing allocates nothing once warmed up
    size_t used_ = 0;
};

// Edits made in the plugin's window, waiting to reach the processor at the next block.
class ComponentHandler : public HostObject<IComponentHandler> {
public:
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<IComponentHandler>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_.emplace_back(id, v);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
    // Moves waiting edits into `changes` (never blocks the audio thread: skips when the lock is held).
    void drain(ParamChanges& changes) {
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) return;
        for (const auto& [id, v] : pending_) {
            int32 index = 0, point = 0;
            if (auto* q = changes.addParameterData(id, index)) q->addPoint(0, v, point);
        }
        pending_.clear();
    }

private:
    std::mutex mutex_;
    std::vector<std::pair<ParamID, ParamValue>> pending_;
};

// The kind of view an editor goes in, here.
#if defined(__APPLE__)
const FIDString kPlatform = kPlatformTypeNSView;
#elif defined(_WIN32)
const FIDString kPlatform = kPlatformTypeHWND;
#else
const FIDString kPlatform = kPlatformTypeX11EmbedWindowID;
#endif

#if defined(__linux__)
// Linux has no system-wide event loop: an editor registers the file descriptors and timers its GUI runs on here,
// and the helper's main loop (ui_linux.cpp) calls them back. JUCE's editors need it.
class RunLoop : public HostObject<Linux::IRunLoop> {
public:
    ~RunLoop() override {
        for (auto& [h, ids] : fds_) { for (int id : ids) ui::stop(id); h->release(); }
        for (auto& [h, ids] : timers_) { for (int id : ids) ui::stop(id); h->release(); }
    }
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
        return offer<Linux::IRunLoop>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override {
        if (!h) return kInvalidArgument;
        if (!fds_.count(h)) h->addRef();
        fds_[h].push_back(ui::watch_fd(fd, [h, fd] { h->onFDIsSet(fd); }));
        return kResultTrue;
    }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
        auto it = fds_.find(h);
        if (it == fds_.end()) return kResultFalse;
        for (int id : it->second) ui::stop(id);
        fds_.erase(it);
        h->release();
        return kResultTrue;
    }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override {
        if (!h) return kInvalidArgument;
        if (!timers_.count(h)) h->addRef();
        timers_[h].push_back(ui::start_timer(int(std::min<Linux::TimerInterval>(ms, 1u << 30)), [h] { h->onTimer(); }));
        return kResultTrue;
    }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
        auto it = timers_.find(h);
        if (it == timers_.end()) return kResultFalse;
        for (int id : it->second) ui::stop(id);
        timers_.erase(it);
        h->release();
        return kResultTrue;
    }

private:
    std::map<Linux::IEventHandler*, std::vector<int>> fds_;
    std::map<Linux::ITimerHandler*, std::vector<int>> timers_;
};
#endif

// The window an editor is in, as the editor sees it: it asks here to be resized (and on Linux, for the run loop).
class PlugFrame : public HostObject<IPlugFrame> {
public:
#if defined(__linux__)
    ~PlugFrame() override { run_loop_->release(); }
#endif
    tresult PLUGIN_API queryInterface(const TUID want, void** obj) override {
#if defined(__linux__)
        if (same(want, Linux::IRunLoop::iid)) {
            run_loop_->addRef();
            *obj = static_cast<Linux::IRunLoop*>(run_loop_);
            return kResultOk;
        }
#endif
        return offer<IPlugFrame>(want, obj) ? kResultOk : (*obj = nullptr, kNoInterface);
    }
    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override {
        if (!view || !r || !listener) return kInvalidArgument;
        if (!listener->editor_wants_size(r->getWidth(), r->getHeight())) return kResultFalse;
        view->onSize(r);   // the host confirms the new size to the view
        return kResultTrue;
    }
    EditorListener* listener = nullptr;
#if defined(__linux__)
private:
    RunLoop* run_loop_ = new RunLoop;
#endif
};

// --- the plugin ---------------------------------------------------------------------------------------------------

template <class T>
struct Ref {
    T* p = nullptr;
    Ref() = default;
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    ~Ref() { reset(); }
    void reset() {
        if (p) p->release();
        p = nullptr;
    }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

template <class T, class From>
bool query(From* from, Ref<T>* to) {
    void* obj = nullptr;
    if (!from || from->queryInterface(T::iid, &obj) != kResultOk || !obj) return false;
    to->reset();
    to->p = static_cast<T*>(obj);
    return true;
}

class Vst3Plugin final : public Plugin {
public:
    ~Vst3Plugin() override {
        editor_destroy();
        deactivate();
        if (component_ && controller_ && !single_) {
            Ref<IConnectionPoint> a, b;
            if (query(component_.p, &a) && query(controller_.p, &b)) {
                a->disconnect(b.p);
                b->disconnect(a.p);
            }
        }
        if (controller_) {
            controller_->setComponentHandler(nullptr);
            if (!single_) controller_->terminate();
        }
        processor_.reset();
        if (component_) component_->terminate();
        controller_.reset();
        component_.reset();
        factory_.reset();
        if (handler_) handler_->release();
        if (host_) host_->release();
        if (in_events_) in_events_->release();
        if (in_changes_) in_changes_->release();
        if (out_changes_) out_changes_->release();
        // The module stays loaded: the helper exits instead of unloading plugin code.
    }

    bool load(const std::string& bundle, const std::string& want_id, std::string* error) {
        auto fail = [&](const std::string& e) {
            if (error) *error = e;
            return false;
        };
        if (!open_module(bundle, &module_, error)) return false;
#if defined(__APPLE__)
        using BundleEntry = bool (*)(void*);
        auto entry = reinterpret_cast<BundleEntry>(find_symbol(module_, "bundleEntry"));
        if (entry && !entry(module_.bundle_ref)) return fail("bundleEntry failed");
#elif defined(_WIN32)
        using InitDll = bool (*)();
        if (auto init = reinterpret_cast<InitDll>(find_symbol(module_, "InitDll")); init && !init())
            return fail("InitDll failed");
#else
        using ModuleEntry = bool (*)(void*);
        if (auto init = reinterpret_cast<ModuleEntry>(find_symbol(module_, "ModuleEntry")); init && !init(module_.handle))
            return fail("ModuleEntry failed");
#endif
        using GetFactory = IPluginFactory* (*)();
        auto get_factory = reinterpret_cast<GetFactory>(find_symbol(module_, "GetPluginFactory"));
        if (!get_factory) return fail("not a VST3: no GetPluginFactory in " + module_.binary);
        factory_.p = get_factory();
        if (!factory_) return fail("GetPluginFactory returned nothing");

        host_ = new HostApp;
        if (Ref<IPluginFactory3> f3; query(factory_.p, &f3)) f3->setHostContext(host_);

        // The first audio class, or the one asked for.
        PClassInfo chosen{};
        bool found = false;
        Ref<IPluginFactory2> f2;
        query(factory_.p, &f2);
        for (int32 i = 0, n = factory_->countClasses(); i < n; ++i) {
            PClassInfo ci{};
            if (factory_->getClassInfo(i, &ci) != kResultOk) continue;
            if (std::strcmp(ci.category, kVstAudioEffectClass) != 0) continue;
            if (!want_id.empty() && hex_of(ci.cid) != want_id) continue;
            chosen = ci;
            found = true;
            info_.name = ci.name;
            if (f2) {
                PClassInfo2 c2{};
                if (f2->getClassInfo2(i, &c2) == kResultOk) {
                    info_.vendor = c2.vendor;
                    info_.version = c2.version;
                    info_.instrument = std::strstr(c2.subCategories, "Instrument") != nullptr;
                    info_.drums = std::strstr(c2.subCategories, "Drum") != nullptr;
                }
            }
            break;
        }
        if (!found) return fail(want_id.empty() ? "the bundle has no audio plugin" : "no plugin with ID " + want_id);
        info_.format = "VST3";
        info_.id = hex_of(chosen.cid);
        if (info_.vendor.empty()) {
            PFactoryInfo fi{};
            if (factory_->getFactoryInfo(&fi) == kResultOk) info_.vendor = fi.vendor;
        }

        void* obj = nullptr;
        if (factory_->createInstance(chosen.cid, IComponent::iid, &obj) != kResultOk || !obj)
            return fail("cannot create the plugin");
        component_.p = static_cast<IComponent*>(obj);
        if (component_->initialize(host_) != kResultOk) return fail("the plugin failed to initialize");
        if (!query(component_.p, &processor_)) return fail("the plugin has no audio processor");

        // The controller: the component itself, or a separate class.
        if (query(component_.p, &controller_)) {
            single_ = true;
        } else {
            TUID ctl{};
            if (component_->getControllerClassId(ctl) == kResultOk &&
                factory_->createInstance(ctl, IEditController::iid, &obj) == kResultOk && obj) {
                controller_.p = static_cast<IEditController*>(obj);
                if (controller_->initialize(host_) != kResultOk) controller_.reset();
            }
        }
        handler_ = new ComponentHandler;
        if (controller_) {
            controller_->setComponentHandler(handler_);
            if (!single_) {
                Ref<IConnectionPoint> a, b;
                if (query(component_.p, &a) && query(controller_.p, &b)) {
                    a->connect(b.p);
                    b->connect(a.p);
                }
            }
            // The controller learns the processor's starting state.
            MemoryStream* s = new MemoryStream;
            if (component_->getState(s) == kResultOk) {
                s->seek(0, IBStream::kIBSeekSet, nullptr);
                controller_->setComponentState(s);
            }
            s->release();
            info_.params = controller_->getParameterCount();
        }

        setup_buses();
        in_events_ = new EventList;
        in_events_->reserve(512);
        in_changes_ = new ParamChanges;
        out_changes_ = new ParamChanges;
        return true;
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sample_rate, int max_block, bool offline, std::string* error) override {
        deactivate();
        ProcessSetup setup{};
        setup.processMode = offline ? kOffline : kRealtime;
        setup.symbolicSampleSize = kSample32;
        setup.maxSamplesPerBlock = max_block;
        setup.sampleRate = sample_rate;
        if (processor_->setupProcessing(setup) != kResultOk) {
            if (error) *error = "the plugin refused the processing setup";
            return false;
        }
        if (component_->setActive(true) != kResultOk) {
            if (error) *error = "the plugin would not activate";
            return false;
        }
        processor_->setProcessing(true);
        sample_rate_ = sample_rate;
        scratch_.assign(static_cast<size_t>(std::max(1, max_block)) * 2, 0.0f);
        // Every bus gets its buffers in each process call, as a DAW gives them: a plugin with more buses than the
        // main ones (separate outputs for each drum, a side-chain input) may read or write them all. Ours are
        // the main buses; the others get spare buffers, silence going in and nothing heard coming out.
        const size_t frames = static_cast<size_t>(std::max(1, max_block));
        auto spare = [&](const std::vector<int32>& channels, std::vector<std::vector<float>>* store,
                         std::vector<std::vector<float*>>* ptrs, std::vector<AudioBusBuffers>* buses) {
            store->clear();
            ptrs->assign(channels.size(), {});
            buses->assign(channels.size(), AudioBusBuffers{});
            for (size_t b = 0; b < channels.size(); ++b) {
                (*buses)[b].numChannels = channels[b];
                if (b == 0) continue;   // the main bus: the caller's buffers, set in process()
                for (int32 c = 0; c < channels[b]; ++c) {
                    store->emplace_back(frames, 0.0f);
                    (*ptrs)[b].push_back(store->back().data());
                }
                (*buses)[b].channelBuffers32 = (*ptrs)[b].empty() ? nullptr : (*ptrs)[b].data();
            }
        };
        spare(in_channels_, &spare_in_, &spare_in_ptrs_, &in_buses_);
        spare(out_channels_, &spare_out_, &spare_out_ptrs_, &out_buses_);
        active_ = true;
        return true;
    }

    void deactivate() override {
        if (!active_) return;
        processor_->setProcessing(false);
        component_->setActive(false);
        active_ = false;
    }

    void process(const float* const* in, float* const* out, int frames, const std::vector<NoteEvent>& notes,
                 const Transport& t) override {
        if (!active_) return;
        in_events_->clear();
        for (const auto& n : notes) {
            Event e{};
            e.busIndex = 0;
            e.sampleOffset = static_cast<int32>(n.frame);
            if (n.on) {
                e.type = Event::kNoteOnEvent;
                e.noteOn.channel = static_cast<int16>(n.channel);
                e.noteOn.pitch = static_cast<int16>(n.key);
                e.noteOn.velocity = n.velocity;
                e.noteOn.noteId = -1;
            } else {
                e.type = Event::kNoteOffEvent;
                e.noteOff.channel = static_cast<int16>(n.channel);
                e.noteOff.pitch = static_cast<int16>(n.key);
                e.noteOff.velocity = n.velocity;
                e.noteOff.noteId = -1;
            }
            in_events_->addEvent(e);
        }
        in_changes_->clear();
        out_changes_->clear();
        handler_->drain(*in_changes_);

        ProcessContext ctx{};
        ctx.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid |
                    ProcessContext::kProjectTimeMusicValid | (t.playing ? ProcessContext::kPlaying : 0);
        ctx.sampleRate = sample_rate_;
        ctx.projectTimeSamples = t.sample_pos;
        ctx.projectTimeMusic = t.beats;
        ctx.tempo = t.tempo;
        ctx.timeSigNumerator = t.numerator;
        ctx.timeSigDenominator = t.denominator;

        if (!in_buses_.empty()) {
            in_buses_[0].numChannels = info_.inputs;
            in_buses_[0].channelBuffers32 = const_cast<float**>(in);
            for (auto& buf : spare_in_) std::fill(buf.begin(), buf.end(), 0.0f);   // silence, whatever was left
        }
        if (!out_buses_.empty()) {
            out_buses_[0].numChannels = info_.outputs;
            out_buses_[0].channelBuffers32 = const_cast<float**>(out);
        }

        ProcessData data{};
        data.processMode = kRealtime;
        data.symbolicSampleSize = kSample32;
        data.numSamples = frames;
        data.numInputs = static_cast<int32>(in_buses_.size());
        data.numOutputs = static_cast<int32>(out_buses_.size());
        data.inputs = in_buses_.empty() ? nullptr : in_buses_.data();
        data.outputs = out_buses_.empty() ? nullptr : out_buses_.data();
        data.inputEvents = has_event_bus_ ? in_events_ : nullptr;
        data.inputParameterChanges = in_changes_;
        data.outputParameterChanges = out_changes_;
        data.processContext = &ctx;
        processor_->process(data);
    }

    bool save_state(std::vector<uint8_t>* out) override {
        MemoryStream* comp = new MemoryStream;
        MemoryStream* ctl = new MemoryStream;
        const bool ok = component_->getState(comp) == kResultOk;
        if (controller_ && !single_) controller_->getState(ctl);
        out->clear();
        const char magic[4] = { 'J', 'H', 'V', '3' };
        out->insert(out->end(), magic, magic + 4);
        auto put = [&](const std::vector<uint8_t>& b) {
            const uint32_t n = static_cast<uint32_t>(b.size());
            for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(n >> (8 * i)));
            out->insert(out->end(), b.begin(), b.end());
        };
        put(comp->data());
        put(ctl->data());
        comp->release();
        ctl->release();
        return ok;
    }

    bool load_state(const std::vector<uint8_t>& in) override {
        if (in.size() < 12 || std::memcmp(in.data(), "JHV3", 4) != 0) return false;
        size_t at = 4;
        auto take = [&](std::vector<uint8_t>* b) {
            if (at + 4 > in.size()) return false;
            uint32_t n = 0;
            for (int i = 0; i < 4; ++i) n |= static_cast<uint32_t>(in[at + i]) << (8 * i);
            at += 4;
            if (at + n > in.size()) return false;
            b->assign(in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + n));
            at += n;
            return true;
        };
        std::vector<uint8_t> comp, ctl;
        if (!take(&comp) || !take(&ctl)) return false;
        MemoryStream* s = new MemoryStream(comp);
        const bool ok = component_->setState(s) == kResultOk;
        if (controller_) {
            s->seek(0, IBStream::kIBSeekSet, nullptr);
            controller_->setComponentState(s);
            if (!ctl.empty() && !single_) {
                MemoryStream* c = new MemoryStream(ctl);
                controller_->setState(c);
                c->release();
            }
        }
        s->release();
        return ok;
    }

    // --- the editor ---

    bool has_editor() override { return static_cast<bool>(controller_); }

    bool editor_create(EditorListener* listener, double scale, int* w, int* h, bool* resizable,
                       std::string* error) override {
        auto fail = [&](const std::string& e) {
            editor_destroy();
            if (error) *error = e;
            return false;
        };
        editor_destroy();
        if (!controller_) return fail("the plugin has no edit controller, so no editor");
        view_.p = controller_->createView(ViewType::kEditor);
        if (!view_) return fail("the plugin has no editor");
        if (view_->isPlatformTypeSupported(kPlatform) != kResultTrue)
            return fail(std::string("the plugin's editor does not support ") + kPlatform);
        frame_ = new PlugFrame;
        frame_->listener = listener;
        view_->setFrame(frame_);
#if defined(_WIN32)
        if (Ref<IPlugViewContentScaleSupport> s; query(view_.p, &s))
            s->setContentScaleFactor(static_cast<IPlugViewContentScaleSupport::ScaleFactor>(scale));
#else
        (void)scale;
#endif
        ViewRect r{};
        if (view_->getSize(&r) == kResultTrue && r.getWidth() > 0 && r.getHeight() > 0) {
            *w = r.getWidth();
            *h = r.getHeight();
        } else {
            *w = 400;
            *h = 300;
        }
        *resizable = view_->canResize() == kResultTrue;
        return true;
    }

    bool editor_attach(void* parent, std::string* error) override {
        if (!view_) return false;
        if (view_->attached(parent, kPlatform) != kResultTrue) {
            if (error) *error = "the plugin's editor would not open in the window";
            return false;
        }
        view_attached_ = true;
        return true;
    }

    void editor_constrain(int* w, int* h) override {
        if (!view_) return;
        ViewRect r{0, 0, *w, *h};
        if (view_->checkSizeConstraint(&r) == kResultTrue) {
            *w = r.getWidth();
            *h = r.getHeight();
        }
    }

    void editor_set_size(int w, int h) override {
        if (!view_) return;
        ViewRect r{0, 0, w, h};
        view_->onSize(&r);
    }

    bool editor_set_scale(double scale, int* w, int* h) override {
        if (!view_) return false;
        Ref<IPlugViewContentScaleSupport> s;
        if (!query(view_.p, &s)) return false;
        s->setContentScaleFactor(static_cast<IPlugViewContentScaleSupport::ScaleFactor>(scale));
        ViewRect r{};
        if (view_->getSize(&r) != kResultTrue) return false;
        *w = r.getWidth();
        *h = r.getHeight();
        return true;
    }

    void editor_destroy() override {
        if (view_) {
            if (view_attached_) view_->removed();
            view_->setFrame(nullptr);
        }
        view_attached_ = false;
        view_.reset();
        if (frame_) frame_->release();
        frame_ = nullptr;
    }

private:
    void setup_buses() {
        const int32 nin = component_->getBusCount(kAudio, kInput);
        const int32 nout = component_->getBusCount(kAudio, kOutput);
        // Stereo on the main buses; any others stay as they are and inactive.
        std::vector<SpeakerArrangement> ins(static_cast<size_t>(nin), SpeakerArr::kStereo);
        std::vector<SpeakerArrangement> outs(static_cast<size_t>(nout), SpeakerArr::kStereo);
        processor_->setBusArrangements(ins.empty() ? nullptr : ins.data(), nin, outs.empty() ? nullptr : outs.data(), nout);
        for (int32 i = 0; i < nin; ++i) component_->activateBus(kAudio, kInput, i, i == 0);
        for (int32 i = 0; i < nout; ++i) component_->activateBus(kAudio, kOutput, i, i == 0);
        const int32 nev = component_->getBusCount(kEvent, kInput);
        for (int32 i = 0; i < nev; ++i) component_->activateBus(kEvent, kInput, i, i == 0);
        has_event_bus_ = nev > 0;
        SpeakerArrangement arr = 0;
        auto channels = [&](BusDirection dir, int32 n) {
            std::vector<int32> c(static_cast<size_t>(n), 0);
            for (int32 i = 0; i < n; ++i)
                if (processor_->getBusArrangement(dir, i, arr) == kResultOk) c[static_cast<size_t>(i)] = SpeakerArr::getChannelCount(arr);
            return c;
        };
        in_channels_ = channels(kInput, nin);
        out_channels_ = channels(kOutput, nout);
        info_.inputs = (nin > 0 && processor_->getBusArrangement(kInput, 0, arr) == kResultOk)
                           ? SpeakerArr::getChannelCount(arr) : 0;
        info_.outputs = (nout > 0 && processor_->getBusArrangement(kOutput, 0, arr) == kResultOk)
                            ? SpeakerArr::getChannelCount(arr) : 0;
        if (!info_.instrument) info_.instrument = has_event_bus_ && nin == 0;
    }

    Module module_;
    Ref<IPluginFactory> factory_;
    Ref<IComponent> component_;
    Ref<IAudioProcessor> processor_;
    Ref<IEditController> controller_;
    bool single_ = false;
    bool has_event_bus_ = false;
    bool active_ = false;
    double sample_rate_ = 48000;
    HostApp* host_ = nullptr;
    ComponentHandler* handler_ = nullptr;
    EventList* in_events_ = nullptr;
    ParamChanges* in_changes_ = nullptr;
    ParamChanges* out_changes_ = nullptr;
    std::vector<float> scratch_;
    std::vector<int32> in_channels_, out_channels_;   // each audio bus's channels, the main one first
    std::vector<std::vector<float>> spare_in_, spare_out_;
    std::vector<std::vector<float*>> spare_in_ptrs_, spare_out_ptrs_;
    std::vector<AudioBusBuffers> in_buses_, out_buses_;
    PluginInfo info_;
    Ref<IPlugView> view_;
    PlugFrame* frame_ = nullptr;
    bool view_attached_ = false;
};

}   // namespace

bool describe_vst3(const std::string& bundle, std::vector<PluginClass>* out, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return false;
    };
    Module module;
    if (!open_module(bundle, &module, error)) return false;
#if defined(__APPLE__)
    using BundleEntry = bool (*)(void*);
    auto entry = reinterpret_cast<BundleEntry>(find_symbol(module, "bundleEntry"));
    if (entry && !entry(module.bundle_ref)) return fail("bundleEntry failed");
#elif defined(_WIN32)
    using InitDll = bool (*)();
    if (auto init = reinterpret_cast<InitDll>(find_symbol(module, "InitDll")); init && !init())
        return fail("InitDll failed");
#else
    using ModuleEntry = bool (*)(void*);
    if (auto init = reinterpret_cast<ModuleEntry>(find_symbol(module, "ModuleEntry")); init && !init(module.handle))
        return fail("ModuleEntry failed");
#endif
    using GetFactory = IPluginFactory* (*)();
    auto get_factory = reinterpret_cast<GetFactory>(find_symbol(module, "GetPluginFactory"));
    if (!get_factory) return fail("not a VST3: no GetPluginFactory in " + module.binary);
    IPluginFactory* factory = get_factory();
    if (!factory) return fail("GetPluginFactory returned nothing");
    std::string factory_vendor;
    if (PFactoryInfo fi{}; factory->getFactoryInfo(&fi) == kResultOk) factory_vendor = fi.vendor;
    Ref<IPluginFactory2> f2;
    query(factory, &f2);
    for (int32 i = 0, n = factory->countClasses(); i < n; ++i) {
        PClassInfo ci{};
        if (factory->getClassInfo(i, &ci) != kResultOk) continue;
        if (std::strcmp(ci.category, kVstAudioEffectClass) != 0) continue;
        PluginClass c;
        c.name = ci.name;
        c.id = hex_of(ci.cid);
        if (f2) {
            PClassInfo2 c2{};
            if (f2->getClassInfo2(i, &c2) == kResultOk) {
                c.vendor = c2.vendor;
                c.version = c2.version;
                c.categories = c2.subCategories;
            }
        }
        if (c.vendor.empty()) c.vendor = factory_vendor;
        c.instrument = c.categories.find("Instrument") != std::string::npos;
        c.drums = c.categories.find("Drum") != std::string::npos;
        out->push_back(std::move(c));
    }
    if (out->empty()) return fail("the bundle has no audio plugin");
    return true;
}

std::unique_ptr<Plugin> load_vst3(const std::string& bundle, const std::string& id, std::string* error) {
    auto p = std::make_unique<Vst3Plugin>();
    if (!p->load(bundle, id, error)) return nullptr;
    return p;
}

}   // namespace hotload
