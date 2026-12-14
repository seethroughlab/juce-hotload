#include "copies.h"

#include <algorithm>
#include <string>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <sys/xattr.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include "discovery.h"

namespace hotload {

namespace {

long process_id() {
#ifdef _WIN32
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(getpid());
#endif
}

#if defined(__APPLE__)
void clear_quarantine(const fs::path& p) {
    std::error_code ec;
    removexattr(p.c_str(), "com.apple.quarantine", XATTR_NOFOLLOW);
    if (!fs::is_directory(p, ec)) return;
    for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        removexattr(it->path().c_str(), "com.apple.quarantine", XATTR_NOFOLLOW);
    }
}
#endif

}   // namespace

BuildCopies::BuildCopies(fs::path root) : root_(std::move(root)) {
    std::error_code ec;
    if (root_.empty()) root_ = fs::temp_directory_path(ec) / "juce-hotload" / std::to_string(process_id());
    fs::remove_all(root_, ec);   // a run before this one with the same process id
    fs::create_directories(root_, ec);
}

BuildCopies::~BuildCopies() {
    std::error_code ec;
    fs::remove_all(root_, ec);
}

fs::path BuildCopies::copy(const fs::path& bundle, std::string* error) {
    std::error_code ec;
    if (!fs::exists(bundle, ec)) {
        if (error) *error = "no build at " + utf8(bundle);
        return {};
    }
    const fs::path dir = root_ / std::to_string(next_++);
    fs::create_directories(dir, ec);
    const fs::path dest = dir / bundle.filename();
    fs::copy(bundle, dest, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) {
        if (error) *error = "cannot copy " + utf8(bundle) + ": " + ec.message();
        fs::remove_all(dir, ec);
        return {};
    }
#if defined(__APPLE__)
    clear_quarantine(dest);
#endif
    return dest;
}

void BuildCopies::prune(const std::vector<fs::path>& keep) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(root_, ec)) {
        const bool kept = std::any_of(keep.begin(), keep.end(), [&](const fs::path& k) {
            return k.parent_path() == e.path();
        });
        if (!kept) fs::remove_all(e.path(), ec);   // a copy still loaded on Windows fails here and is tried again later
    }
}

}   // namespace hotload
