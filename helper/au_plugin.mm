// Audio Units (version 2, the kind JUCE builds), macOS only. A unit is loaded straight from its .component bundle
// without being installed: the bundle's factory function (named in its Info.plist) is registered in this process
// only, with AudioComponentRegister, and an instance made from what that returns. A new build gets a new helper,
// so each build is registered once, in a process of its own.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#import <AudioToolbox/AudioToolbox.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <Cocoa/Cocoa.h>
#import <CoreAudioKit/CoreAudioKit.h>

#include "plugin.h"

namespace hotload {

namespace {

OSType four_cc(NSString* s) {
    if (![s isKindOfClass:[NSString class]]) return 0;
    const char* c = s.UTF8String;
    if (!c || std::strlen(c) != 4) return 0;
    return (OSType(std::uint8_t(c[0])) << 24) | (OSType(std::uint8_t(c[1])) << 16) | (OSType(std::uint8_t(c[2])) << 8) |
           OSType(std::uint8_t(c[3]));
}

std::string four_cc_string(OSType t) {
    std::string s(4, ' ');
    for (int i = 0; i < 4; ++i) s[size_t(i)] = char((t >> (24 - 8 * i)) & 0xFF);
    return s;
}

std::string version_string(std::uint32_t v) {
    return std::to_string(v >> 16) + "." + std::to_string((v >> 8) & 0xFF) + "." + std::to_string(v & 0xFF);
}

// One unit a bundle's Info.plist offers.
struct AuComponent {
    AudioComponentDescription desc{};
    std::string name, vendor, version, factory, id;
    std::uint32_t version_number = 0;
    std::vector<std::string> tags;
};

// The id juce-hotload gives a unit: its type, subtype and manufacturer codes, as auval writes them.
std::string au_id(const AudioComponentDescription& d) {
    return four_cc_string(d.componentType) + " " + four_cc_string(d.componentSubType) + " " +
           four_cc_string(d.componentManufacturer);
}

bool read_components(NSBundle* bundle, std::vector<AuComponent>* out, std::string* error) {
    NSArray* comps = bundle.infoDictionary[@"AudioComponents"];
    if (![comps isKindOfClass:[NSArray class]] || comps.count == 0) {
        if (error) *error = "not an Audio Unit: its Info.plist lists no AudioComponents";
        return false;
    }
    for (NSDictionary* d in comps) {
        if (![d isKindOfClass:[NSDictionary class]]) continue;
        AuComponent c;
        c.desc.componentType = four_cc(d[@"type"]);
        c.desc.componentSubType = four_cc(d[@"subtype"]);
        c.desc.componentManufacturer = four_cc(d[@"manufacturer"]);
        if (!c.desc.componentType || !c.desc.componentSubType || !c.desc.componentManufacturer) continue;
        NSString* factory = d[@"factoryFunction"];
        if ([factory isKindOfClass:[NSString class]]) c.factory = factory.UTF8String;
        NSString* name = d[@"name"];
        std::string full = [name isKindOfClass:[NSString class]] ? name.UTF8String : "";
        // "Vendor: Name", as Audio Unit names are written.
        const auto colon = full.find(": ");
        if (colon != std::string::npos) {
            c.vendor = full.substr(0, colon);
            c.name = full.substr(colon + 2);
        } else c.name = full;
        NSNumber* version = d[@"version"];
        if ([version isKindOfClass:[NSNumber class]]) {
            c.version_number = version.unsignedIntValue;
            c.version = version_string(c.version_number);
        }
        NSArray* tags = d[@"tags"];
        if ([tags isKindOfClass:[NSArray class]])
            for (NSString* t in tags)
                if ([t isKindOfClass:[NSString class]]) c.tags.push_back(t.UTF8String);
        c.id = au_id(c.desc);
        out->push_back(std::move(c));
    }
    if (out->empty() && error) *error = "the Audio Unit's Info.plist has no usable AudioComponents";
    return !out->empty();
}

bool is_instrument(OSType type) { return type == kAudioUnitType_MusicDevice; }
bool takes_midi(OSType type) {
    return type == kAudioUnitType_MusicDevice || type == kAudioUnitType_MusicEffect || type == kAudioUnitType_MIDIProcessor;
}

std::string categories_of(const AuComponent& c) {
    std::string s = is_instrument(c.desc.componentType) ? "Instrument"
                    : c.desc.componentType == kAudioUnitType_MusicEffect ? "Fx|MIDI"
                    : c.desc.componentType == kAudioUnitType_Effect ? "Fx"
                                                                    : four_cc_string(c.desc.componentType);
    for (const auto& t : c.tags) s += "|" + t;
    return s;
}

bool has_drums_tag(const AuComponent& c) {
    return std::any_of(c.tags.begin(), c.tags.end(), [](const std::string& t) { return t == "Drums" || t == "Drum"; });
}

NSBundle* open_bundle(const std::string& path, std::string* error) {
    NSBundle* b = [NSBundle bundleWithPath:[NSString stringWithUTF8String:path.c_str()]];
    if (!b && error) *error = "not a bundle: " + path;
    return b;
}

}   // namespace

}   // namespace hotload

// Watches the editor's view for size changes it makes itself.

@interface HotloadAuViewWatcher : NSObject
@property(nonatomic, assign) hotload::EditorListener* listener;
@property(nonatomic, assign) BOOL ours;   // a size change juce-hotload is making
- (void)frameChanged:(NSNotification*)n;
@end

@implementation HotloadAuViewWatcher
- (void)frameChanged:(NSNotification*)n {
    if (self.ours || !self.listener) return;
    NSView* v = n.object;
    self.listener->editor_wants_size(int(v.frame.size.width), int(v.frame.size.height));
}
@end

namespace hotload {

class AuPlugin final : public Plugin {
public:
    ~AuPlugin() override {
        editor_destroy();
        if (unit_) {
            if (initialized_) AudioUnitUninitialize(unit_);
            AudioComponentInstanceDispose(unit_);
        }
    }

    bool load(const std::string& path, const std::string& id, std::string* error) {
        NSBundle* bundle = open_bundle(path, error);
        if (!bundle) return false;
        std::vector<AuComponent> comps;
        if (!read_components(bundle, &comps, error)) return false;
        const AuComponent* c = &comps[0];
        if (!id.empty()) {
            auto it = std::find_if(comps.begin(), comps.end(), [&](const AuComponent& x) { return x.id == id; });
            if (it == comps.end()) { if (error) *error = "no Audio Unit " + id + " in " + path; return false; }
            c = &*it;
        }
        if (c->factory.empty()) { if (error) *error = "the Audio Unit names no factory function"; return false; }
        NSError* err = nil;
        if (![bundle loadAndReturnError:&err]) {
            if (error) *error = std::string("cannot load: ") + (err ? err.localizedDescription.UTF8String : "?");
            return false;
        }
        CFBundleRef cf = CFBundleCreate(kCFAllocatorDefault, (__bridge CFURLRef)bundle.bundleURL);
        auto factory = cf ? reinterpret_cast<AudioComponentFactoryFunction>(CFBundleGetFunctionPointerForName(
                                cf, (__bridge CFStringRef)[NSString stringWithUTF8String:c->factory.c_str()]))
                          : nullptr;
        if (cf) CFRelease(cf);   // the NSBundle keeps it loaded
        if (!factory) { if (error) *error = "the Audio Unit's factory function " + c->factory + " is missing"; return false; }
        // Registered in this process only: the build is never installed.
        NSString* name = [NSString stringWithUTF8String:(c->vendor.empty() ? c->name : c->vendor + ": " + c->name).c_str()];
        AudioComponent comp = AudioComponentRegister(&c->desc, (__bridge CFStringRef)name, c->version_number, factory);
        if (!comp) { if (error) *error = "the Audio Unit could not be registered"; return false; }
        if (AudioComponentInstanceNew(comp, &unit_) != noErr || !unit_) {
            unit_ = nullptr;
            if (error) *error = "the Audio Unit could not be created";
            return false;
        }
        info_.format = "AU";
        info_.name = c->name;
        info_.vendor = c->vendor;
        info_.version = c->version;
        info_.id = c->id;
        info_.instrument = is_instrument(c->desc.componentType);
        info_.drums = has_drums_tag(*c);
        midi_ = takes_midi(c->desc.componentType);
        UInt32 inputs = 0, size = sizeof(inputs);
        AudioUnitGetProperty(unit_, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, &inputs, &size);
        info_.inputs = !info_.instrument && inputs > 0 ? 2 : 0;
        info_.outputs = 2;
        UInt32 bytes = 0;
        Boolean writable = false;
        if (AudioUnitGetPropertyInfo(unit_, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &bytes,
                                     &writable) == noErr)
            info_.params = int(bytes / sizeof(AudioUnitParameterID));
        return true;
    }

    const PluginInfo& info() const override { return info_; }

    bool activate(double sample_rate, int max_block, bool offline, std::string* error) override {
        if (initialized_) {
            AudioUnitUninitialize(unit_);
            initialized_ = false;
        }
        AudioStreamBasicDescription f{};
        f.mSampleRate = sample_rate;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = AudioFormatFlags(kAudioFormatFlagsNativeFloatPacked) | AudioFormatFlags(kAudioFormatFlagIsNonInterleaved);
        f.mBytesPerPacket = f.mBytesPerFrame = sizeof(float);
        f.mFramesPerPacket = 1;
        f.mChannelsPerFrame = 2;
        f.mBitsPerChannel = 32;
        auto fail = [&](const char* what, OSStatus s) {
            if (error) *error = std::string(what) + " (" + std::to_string(int(s)) + ")";
            return false;
        };
        if (OSStatus s = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &f, sizeof f))
            return fail("the Audio Unit refused stereo output at this sample rate", s);
        if (info_.inputs > 0) {
            if (OSStatus s = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f))
                return fail("the Audio Unit refused stereo input at this sample rate", s);
            AURenderCallbackStruct cb{ &AuPlugin::input_proc, this };
            AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
        }
        UInt32 frames = UInt32(max_block);
        AudioUnitSetProperty(unit_, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof frames);
        UInt32 off = offline ? 1 : 0;
        AudioUnitSetProperty(unit_, kAudioUnitProperty_OfflineRender, kAudioUnitScope_Global, 0, &off, sizeof off);
        HostCallbackInfo host{};
        host.hostUserData = this;
        host.beatAndTempoProc = &AuPlugin::beat_and_tempo;
        host.musicalTimeLocationProc = &AuPlugin::musical_time;
        host.transportStateProc2 = &AuPlugin::transport_state;
        AudioUnitSetProperty(unit_, kAudioUnitProperty_HostCallbacks, kAudioUnitScope_Global, 0, &host, sizeof host);
        if (OSStatus s = AudioUnitInitialize(unit_)) return fail("the Audio Unit failed to initialize", s);
        initialized_ = true;
        max_block_ = max_block;
        list_.assign(offsetof(AudioBufferList, mBuffers) + 2 * sizeof(AudioBuffer), 0);
        return true;
    }

    void deactivate() override {
        if (initialized_) AudioUnitUninitialize(unit_);
        initialized_ = false;
    }

    void process(const float* const* in, float* const* out, int frames, const std::vector<NoteEvent>& notes,
                 const Transport& transport) override {
        if (!initialized_ || frames > max_block_) {
            for (int c = 0; c < info_.outputs; ++c) std::fill(out[c], out[c] + frames, 0.0f);
            return;
        }
        transport_ = transport;
        in_ = in;
        if (midi_)
            for (const auto& n : notes) {
                const UInt32 status = UInt32((n.on ? 0x90 : 0x80) | (n.channel & 15));
                const UInt32 vel = n.on ? UInt32(std::clamp(int(n.velocity * 127.0f + 0.5f), 1, 127)) : 0;
                MusicDeviceMIDIEvent(unit_, status, UInt32(n.key & 127), vel, n.frame);
            }
        auto* list = reinterpret_cast<AudioBufferList*>(list_.data());
        list->mNumberBuffers = 2;
        for (UInt32 c = 0; c < 2; ++c) {
            list->mBuffers[c].mNumberChannels = 1;
            list->mBuffers[c].mDataByteSize = UInt32(frames) * sizeof(float);
            list->mBuffers[c].mData = out[c];
        }
        AudioTimeStamp ts{};
        ts.mSampleTime = double(transport.sample_pos);
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender(unit_, &flags, &ts, 0, UInt32(frames), list) != noErr) {
            for (int c = 0; c < 2; ++c) std::fill(out[c], out[c] + frames, 0.0f);
            return;
        }
        // A unit may hand back buffers of its own in place of ours.
        for (UInt32 c = 0; c < 2; ++c)
            if (list->mBuffers[c].mData && list->mBuffers[c].mData != out[c])
                std::memcpy(out[c], list->mBuffers[c].mData, size_t(frames) * sizeof(float));
    }

    bool save_state(std::vector<std::uint8_t>* out) override {
        CFPropertyListRef plist = nullptr;
        UInt32 size = sizeof(plist);
        if (AudioUnitGetProperty(unit_, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist, &size) != noErr ||
            !plist)
            return false;
        CFDataRef data = CFPropertyListCreateData(kCFAllocatorDefault, plist, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
        CFRelease(plist);
        if (!data) return false;
        const auto* p = CFDataGetBytePtr(data);
        out->assign(p, p + CFDataGetLength(data));
        CFRelease(data);
        return true;
    }

    bool load_state(const std::vector<std::uint8_t>& in) override {
        CFDataRef data = CFDataCreate(kCFAllocatorDefault, in.data(), CFIndex(in.size()));
        if (!data) return false;
        CFPropertyListRef plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data, kCFPropertyListImmutable, nullptr, nullptr);
        CFRelease(data);
        if (!plist) return false;
        const bool ok = AudioUnitSetProperty(unit_, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist,
                                             sizeof(plist)) == noErr;
        CFRelease(plist);
        if (ok) {
            // Tell anything showing the parameters (the editor) that they all changed.
            AudioUnitParameter any{ unit_, kAUParameterListener_AnyParameter, kAudioUnitScope_Global, 0 };
            AUParameterListenerNotify(nullptr, nullptr, &any);
        }
        return ok;
    }

    // ---- the editor: the unit's own Cocoa view, or a generic one --------------------------------------------------
    bool has_editor() override { return true; }

    bool editor_create(EditorListener* listener, double, int* w, int* h, bool* resizable, std::string* error) override {
        editor_destroy();
        NSView* view = cocoa_view();
        if (!view) view = [[AUGenericView alloc] initWithAudioUnit:unit_];
        if (!view) {
            if (error) *error = "the Audio Unit has no editor";
            return false;
        }
        view_ = view;
        watcher_ = [HotloadAuViewWatcher new];
        watcher_.listener = listener;
        view.postsFrameChangedNotifications = YES;
        [[NSNotificationCenter defaultCenter] addObserver:watcher_ selector:@selector(frameChanged:)
                                                     name:NSViewFrameDidChangeNotification object:view];
        *w = std::max(1, int(view.frame.size.width));
        *h = std::max(1, int(view.frame.size.height));
        *resizable = false;
        return true;
    }

    bool editor_attach(void* parent, std::string* error) override {
        if (!view_) { if (error) *error = "no editor"; return false; }
        NSView* p = (__bridge NSView*)parent;
        [view_ setFrameOrigin:NSZeroPoint];
        [p addSubview:view_];
        return true;
    }

    void editor_set_size(int w, int h) override {
        if (!view_) return;
        watcher_.ours = YES;
        [view_ setFrameSize:NSMakeSize(w, h)];
        watcher_.ours = NO;
    }

    void editor_destroy() override {
        if (watcher_) [[NSNotificationCenter defaultCenter] removeObserver:watcher_];
        watcher_ = nil;
        [view_ removeFromSuperview];
        view_ = nil;
    }

private:
    NSView* cocoa_view() {
        UInt32 size = 0;
        Boolean writable = false;
        if (AudioUnitGetPropertyInfo(unit_, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, &size, &writable) != noErr ||
            size < sizeof(AudioUnitCocoaViewInfo))
            return nil;
        std::vector<std::uint8_t> buf(size);
        auto* vi = reinterpret_cast<AudioUnitCocoaViewInfo*>(buf.data());
        if (AudioUnitGetProperty(unit_, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, vi, &size) != noErr)
            return nil;
        const UInt32 classes = (size - offsetof(AudioUnitCocoaViewInfo, mCocoaAUViewClass)) / sizeof(CFStringRef);
        NSView* view = nil;
        NSURL* where = (__bridge NSURL*)vi->mCocoaAUViewBundleLocation;
        NSString* cls_name = classes > 0 ? (__bridge NSString*)vi->mCocoaAUViewClass[0] : nil;
        NSBundle* bundle = where ? [NSBundle bundleWithURL:where] : nil;
        Class cls = bundle && cls_name ? [bundle classNamed:cls_name] : nil;
        if (cls && [cls conformsToProtocol:@protocol(AUCocoaUIBase)]) {
            id<AUCocoaUIBase> factory = [cls new];
            view = [factory uiViewForAudioUnit:unit_ withSize:NSZeroSize];
        }
        if (vi->mCocoaAUViewBundleLocation) CFRelease(vi->mCocoaAUViewBundleLocation);
        for (UInt32 i = 0; i < classes; ++i)
            if (vi->mCocoaAUViewClass[i]) CFRelease(vi->mCocoaAUViewClass[i]);
        return view;
    }

    // The effect's input: what process() was given.
    static OSStatus input_proc(void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames,
                               AudioBufferList* io) {
        auto* p = static_cast<AuPlugin*>(self);
        for (UInt32 c = 0; c < io->mNumberBuffers; ++c) {
            auto* dst = static_cast<float*>(io->mBuffers[c].mData);
            if (!dst) continue;
            const float* src = p->in_ && p->info_.inputs > 0 ? p->in_[std::min<int>(int(c), p->info_.inputs - 1)] : nullptr;
            if (src) std::memcpy(dst, src, size_t(frames) * sizeof(float));
            else std::memset(dst, 0, size_t(frames) * sizeof(float));
        }
        return noErr;
    }
    static OSStatus beat_and_tempo(void* self, Float64* beat, Float64* tempo) {
        const auto& t = static_cast<AuPlugin*>(self)->transport_;
        if (beat) *beat = t.beats;
        if (tempo) *tempo = t.tempo;
        return noErr;
    }
    static OSStatus musical_time(void* self, UInt32* next_beat_offset, Float32* numerator, UInt32* denominator,
                                 Float64* bar_start_beat) {
        const auto& t = static_cast<AuPlugin*>(self)->transport_;
        const double beats_per_bar = t.numerator * 4.0 / std::max(1, t.denominator);
        if (next_beat_offset) *next_beat_offset = 0;
        if (numerator) *numerator = Float32(t.numerator);
        if (denominator) *denominator = UInt32(t.denominator);
        if (bar_start_beat) *bar_start_beat = beats_per_bar > 0 ? std::floor(t.beats / beats_per_bar) * beats_per_bar : 0;
        return noErr;
    }
    static OSStatus transport_state(void* self, Boolean* playing, Boolean* recording, Boolean* changed, Float64* sample,
                                    Boolean* cycling, Float64* cycle_start, Float64* cycle_end) {
        const auto& t = static_cast<AuPlugin*>(self)->transport_;
        if (playing) *playing = t.playing;
        if (recording) *recording = false;
        if (changed) *changed = false;
        if (sample) *sample = double(t.sample_pos);
        if (cycling) *cycling = false;
        if (cycle_start) *cycle_start = 0;
        if (cycle_end) *cycle_end = 0;
        return noErr;
    }

    AudioUnit unit_ = nullptr;
    bool initialized_ = false;
    bool midi_ = false;
    int max_block_ = 0;
    PluginInfo info_;
    Transport transport_;
    const float* const* in_ = nullptr;
    std::vector<std::uint8_t> list_;
    NSView* view_ = nil;
    HotloadAuViewWatcher* watcher_ = nil;
};

bool describe_au(const std::string& bundle_path, std::vector<PluginClass>* out, std::string* error) {
    NSBundle* bundle = open_bundle(bundle_path, error);
    if (!bundle) return false;
    std::vector<AuComponent> comps;
    if (!read_components(bundle, &comps, error)) return false;
    for (const auto& c : comps) {
        PluginClass pc;
        pc.name = c.name;
        pc.vendor = c.vendor;
        pc.version = c.version;
        pc.id = c.id;
        pc.categories = categories_of(c);
        pc.instrument = is_instrument(c.desc.componentType);
        pc.drums = has_drums_tag(c);
        out->push_back(std::move(pc));
    }
    return true;
}

std::unique_ptr<Plugin> load_au(const std::string& bundle, const std::string& id, std::string* error) {
    auto p = std::make_unique<AuPlugin>();
    if (!p->load(bundle, id, error)) return nullptr;
    return p;
}

}   // namespace hotload
