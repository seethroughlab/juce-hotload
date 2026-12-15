#include "session.h"

#include <thread>

#include "discovery.h"

namespace hotload {

using json = nlohmann::json;

namespace {

std::string error_of(const std::optional<json>& r, const char* fallback) {
    if (!r) return "the helper stopped";
    return r->value("error", std::string(fallback));
}

}   // namespace

Session::Session(LiveOptions options, BuildCopies* copies) : options_(std::move(options)), copies_(copies) {}

Session::~Session() { stop(); }

std::unique_ptr<Running> Session::launch(const fs::path& bundle, std::string* error) {
    auto r = std::make_unique<Running>();
    r->source = bundle;
    r->copy = copies_->copy(bundle, error);
    if (r->copy.empty()) return nullptr;
    r->helper = std::make_unique<HelperProcess>();
    if (!r->helper->start(helper_path(), error)) return nullptr;
    auto loaded = r->helper->call({{"cmd", "load"}, {"path", utf8(r->copy)}}, 60000);
    if (!loaded || !loaded->value("ok", false)) {
        *error = "the plugin did not load: " + error_of(loaded, "unknown error");
        return nullptr;
    }
    r->info = (*loaded)["info"];
    return r;
}

bool Session::attach(Running& r, std::string* error) {
    r.audio = std::make_unique<SharedAudio>();
    if (!r.audio->create(error)) return false;
    auto attached = r.helper->call({{"cmd", "attach"}, {"shm", r.audio->name()}, {"sample_rate", options_.sample_rate},
                                    {"block", options_.block}}, 30000);
    if (!attached || !attached->value("ok", false)) {
        *error = "the plugin could not start: " + error_of(attached, "unknown error");
        return false;
    }
    r.audio->forget_name();
    return true;
}

LoadReport Session::start(const fs::path& bundle) {
    LoadReport rep;
    const auto t0 = std::chrono::steady_clock::now();
    auto r = launch(bundle, &rep.error);
    if (!r || !attach(*r, &rep.error)) return rep;
    const bool instrument = r->info.value("instrument", false);
    if (!options_.pattern_set) make_pattern(instrument ? "chord" : "none", &options_.pattern);
    if (!options_.source_set) options_.source = instrument ? Source::Silence : Source::Pulse;
    LiveTarget t{r->audio.get(), r->info.value("inputs", 0), r->info.value("outputs", 2)};
    if (!host_.start(options_, t, &rep.error)) return rep;
    started_ = true;
    rep.ok = true;
    rep.info = r->info;
    rep.state = "fresh";
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    current_ = std::move(r);
    save_state();
    return rep;
}

LoadReport Session::reload(const fs::path& bundle) {
    LoadReport rep;
    if (!started_) return start(bundle);
    // Let a swap still under way finish first.
    for (int i = 0; i < 200 && host_.swapping(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        tick();
    }
    if (host_.swapping()) {
        rep.error = "the last build is still being swapped in";
        return rep;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto r = launch(bundle, &rep.error);
    if (!r) return rep;
    rep.info = r->info;

    // The state: from the build playing now if it is alive, else the last one saved from it.
    if (current_ && !current_->crashed && current_->helper->running()) save_state();
    const std::string id = r->info.value("id", std::string());
    if (last_state_.empty()) {
        rep.state = "fresh";
    } else {
        auto loaded = r->helper->call({{"cmd", "load_state"}, {"state", last_state_}}, 30000);
        if (loaded && loaded->value("ok", false)) {
            rep.state = "carried";
            rep.state_bytes = last_state_.size() * 3 / 4;
        } else {
            rep.state = "not carried: " + error_of(loaded, "the plugin refused it");
        }
        if (!last_state_id_.empty() && id != last_state_id_)
            rep.state += " (the plugin's ID changed from " + last_state_id_ + " to " + id +
                         "; a DAW would treat this build as another plugin)";
    }
    if (!attach(*r, &rep.error)) return rep;
    LiveTarget t{r->audio.get(), r->info.value("inputs", 0), r->info.value("outputs", 2)};
    if (!host_.swap_to(t)) {
        rep.error = "the last build is still being swapped in";
        return rep;
    }
    rep.ok = true;
    rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (current_) retiring_.push_back(std::move(current_));
    current_ = std::move(r);
    return rep;
}

void Session::save_state() {
    if (!current_ || current_->crashed) return;
    auto r = current_->helper->call({{"cmd", "save_state"}}, 5000);
    if (r && r->value("ok", false)) {
        last_state_ = r->value("state", std::string());
        last_state_id_ = current_->info.value("id", std::string());
    }
    last_save_ = std::chrono::steady_clock::now();
}

std::string Session::tick() {
    std::string said;
    // A helper the audio thread has let go of: stop it.
    const LiveTarget gone = host_.take_retired();
    if (gone.audio) {
        for (auto it = retiring_.begin(); it != retiring_.end(); ++it) {
            if ((*it)->audio.get() != gone.audio) continue;
            Running& old = **it;
            old.audio->block()->quit.store(1);
            old.audio->ring_helper();
            if (old.helper->running()) old.helper->call({{"cmd", "detach"}}, 2000);
            old.helper->stop();
            retiring_.erase(it);
            break;
        }
        std::vector<fs::path> keep;
        if (current_) keep.push_back(current_->copy);
        for (const auto& r : retiring_) keep.push_back(r->copy);
        copies_->prune(keep);
    }
    if (current_ && !current_->crashed && !current_->helper->running()) {
        current_->crashed = true;
        said = "The plugin's process stopped (a crash?). Playing silence until the next build; its state from "
               "before the crash will be carried over.";
    }
    // Every few seconds, so a crash costs at most that much of the plugin's settings.
    if (current_ && !current_->crashed && !host_.swapping() &&
        std::chrono::steady_clock::now() - last_save_ > std::chrono::seconds(3))
        save_state();
    return said;
}

void Session::stop() {
    if (started_) host_.stop();
    started_ = false;
    auto finish = [](Running& r) {
        if (r.audio) {
            r.audio->block()->quit.store(1);
            r.audio->ring_helper();
        }
        if (r.helper) {
            if (!r.crashed && r.helper->running()) r.helper->call({{"cmd", "detach"}}, 2000);
            r.helper->stop();
        }
    };
    for (auto& r : retiring_) finish(*r);
    retiring_.clear();
    if (current_) finish(*current_);
    current_.reset();
}

}   // namespace hotload
