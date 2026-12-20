#include "installed.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <system_error>
#include <vector>

#include "discovery.h"

namespace hotload {

namespace {

#ifdef _WIN32
std::wstring env_wide(const wchar_t* name) {
    const wchar_t* v = _wgetenv(name);
    return v ? std::wstring(v) : std::wstring();
}
#endif

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

// ".vst3" or ".clap", lower case; empty for anything else.
std::string plugin_ext(const fs::path& p) {
    const std::string e = lower(utf8(p.extension()));
    return e == ".vst3" || e == ".clap" ? e : std::string();
}

void scan(const fs::path& dir, int depth, std::vector<fs::path>* out) {
    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        if (!plugin_ext(p).empty()) {
            out->push_back(p);   // a bundle folder, or a plain file (a Windows .clap)
            continue;
        }
        std::error_code e2;
        if (depth > 0 && it->is_directory(e2)) scan(p, depth - 1, out);
    }
}

}   // namespace

std::vector<fs::path> plugin_folders() {
    std::vector<fs::path> out;
#ifdef _WIN32
    if (const std::wstring list = env_wide(L"JUCE_HOTLOAD_PLUGIN_PATH"); !list.empty()) {
        std::size_t at = 0;
        while (at <= list.size()) {
            const std::size_t end = std::min(list.find(L';', at), list.size());
            if (end > at) out.emplace_back(list.substr(at, end - at));
            at = end + 1;
        }
        return out;
    }
    const std::wstring common = env_wide(L"CommonProgramFiles"), local = env_wide(L"LOCALAPPDATA");
    if (!common.empty()) {
        out.push_back(fs::path(common) / L"VST3");
        out.push_back(fs::path(common) / L"CLAP");
    }
    if (!local.empty()) {
        out.push_back(fs::path(local) / L"Programs" / L"Common" / L"VST3");
        out.push_back(fs::path(local) / L"Programs" / L"Common" / L"CLAP");
    }
#else
    if (const char* list = std::getenv("JUCE_HOTLOAD_PLUGIN_PATH"); list && *list) {
        const std::string s = list;
        std::size_t at = 0;
        while (at <= s.size()) {
            const std::size_t end = std::min(s.find(':', at), s.size());
            if (end > at) out.push_back(from_utf8(s.substr(at, end - at)));
            at = end + 1;
        }
        return out;
    }
    const char* h = std::getenv("HOME");
    const fs::path home = h && *h ? fs::path(h) : fs::path();
#if defined(__APPLE__)
    out.push_back("/Library/Audio/Plug-Ins/VST3");
    out.push_back("/Library/Audio/Plug-Ins/CLAP");
    if (!home.empty()) {
        out.push_back(home / "Library/Audio/Plug-Ins/VST3");
        out.push_back(home / "Library/Audio/Plug-Ins/CLAP");
    }
#else
    if (!home.empty()) {
        out.push_back(home / ".vst3");
        out.push_back(home / ".clap");
    }
    out.push_back("/usr/lib/vst3");
    out.push_back("/usr/local/lib/vst3");
    out.push_back("/usr/lib/clap");
    out.push_back("/usr/local/lib/clap");
#endif
#endif
    return out;
}

std::vector<fs::path> find_installed(const std::string& query) {
    const fs::path asked = from_utf8(query);
    if (asked.is_absolute()) {
        std::error_code ec;
        if (fs::exists(asked, ec)) return {asked};
        return {};
    }
    const std::string q = lower(query);
    if (q.empty()) return {};
    std::vector<fs::path> all;
    for (const auto& dir : plugin_folders()) scan(dir, 3, &all);
    std::vector<fs::path> found, exact;
    for (const auto& p : all) {
        const std::string name = lower(utf8(p.filename())), stem = lower(utf8(p.stem()));
        if (name.find(q) == std::string::npos) continue;
        found.push_back(p);
        if (name == q || stem == q) exact.push_back(p);
    }
    if (!exact.empty()) found = exact;
    // The same name in both formats (and nothing else): the VST3.
    if (found.size() == 2) {
        const fs::path& a = found[0];
        const fs::path& b = found[1];
        if (lower(utf8(a.stem())) == lower(utf8(b.stem())) && plugin_ext(a) != plugin_ext(b))
            return {plugin_ext(a) == ".vst3" ? a : b};
    }
    return found;
}

std::vector<fs::path> list_installed() {
    std::vector<fs::path> all;
    for (const auto& dir : plugin_folders()) scan(dir, 3, &all);
    std::sort(all.begin(), all.end(), [](const fs::path& a, const fs::path& b) {
        return lower(utf8(a.filename())) < lower(utf8(b.filename()));
    });
    return all;
}

}   // namespace hotload
