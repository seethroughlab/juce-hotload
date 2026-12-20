#include "watch.h"

#include <algorithm>
#include <system_error>

namespace hotload {

namespace fs = std::filesystem;

Snapshot snapshot(const fs::path& bundle) {
    Snapshot s;
    std::error_code ec;
    const auto st = fs::status(bundle, ec);
    if (ec || !fs::exists(st)) return s;
    s.exists = true;
    auto add = [&](const fs::path& p) {
        std::error_code e;
        const auto t = fs::last_write_time(p, e);
        // The first file sets it: the file clock's epoch is not 1970 everywhere (libstdc++ counts from 2174), so a
        // real file's time can be below zero.
        if (!e) s.newest = s.files == 0 ? t.time_since_epoch().count() : std::max<std::int64_t>(s.newest, t.time_since_epoch().count());
        const auto size = fs::file_size(p, e);
        if (!e) s.bytes += size;
        ++s.files;
    };
    if (fs::is_regular_file(st)) {
        add(bundle);
        return s;
    }
    for (auto it = fs::recursive_directory_iterator(bundle, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec)) add(it->path());
    }
    return s;
}

void BuildWatch::baseline(const Snapshot& s) {
    ready_ = s;
    last_ = s;
    building_ = false;
}

BuildWatch::Event BuildWatch::step(const Snapshot& s, Clock::time_point now) {
    if (!(s == last_)) {
        last_ = s;
        changed_at_ = now;
        if (!s.exists) {
            // Gone: a clean build, or the folder was removed. The next build starts from nothing.
            const bool was = ready_.exists;
            ready_ = s;
            building_ = false;
            return was ? Event::Removed : Event::None;
        }
        if (!building_) {
            building_ = true;
            return Event::Started;
        }
        return Event::None;
    }
    if (building_ && s.exists && now - changed_at_ >= settle_) {
        building_ = false;
        if (s == ready_) return Event::None;   // rewritten with the same bytes and times: nothing new
        ready_ = s;
        return Event::Ready;
    }
    return Event::None;
}

const char* event_name(BuildWatch::Event e) {
    switch (e) {
        case BuildWatch::Event::Started: return "building";
        case BuildWatch::Event::Ready: return "ready";
        case BuildWatch::Event::Removed: return "removed";
        case BuildWatch::Event::None: break;
    }
    return "none";
}

}   // namespace hotload
