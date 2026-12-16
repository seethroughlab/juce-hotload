#include "memory.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <system_error>

#include "discovery.h"

namespace hotload {

using json = nlohmann::json;

namespace {

fs::path env_path(const char* name) {
#ifdef _WIN32
    if (const wchar_t* v = _wgetenv(std::wstring(name, name + std::char_traits<char>::length(name)).c_str()); v && *v)
        return fs::path(v);
#else
    if (const char* v = std::getenv(name); v && *v) return fs::path(v);
#endif
    return {};
}

std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

}   // namespace

fs::path memory_dir() {
    if (fs::path p = env_path("JUCE_HOTLOAD_STATE_DIR"); !p.empty()) return p;
#if defined(_WIN32)
    fs::path base = env_path("APPDATA");
    if (base.empty()) base = fs::temp_directory_path();
    return base / "juce-hotload" / "sessions";
#elif defined(__APPLE__)
    fs::path home = env_path("HOME");
    if (home.empty()) home = fs::temp_directory_path();
    return home / "Library" / "Application Support" / "juce-hotload" / "sessions";
#else
    fs::path base = env_path("XDG_STATE_HOME");
    if (base.empty()) {
        base = env_path("HOME");
        base = base.empty() ? fs::temp_directory_path() : base / ".local" / "state";
    }
    return base / "juce-hotload" / "sessions";
#endif
}

fs::path memory_file(const fs::path& played) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(fs::absolute(played, ec), ec);
    if (abs.empty()) abs = played;
    std::string key = utf8(abs.generic_u8string());
    while (key.size() > 1 && key.back() == '/') key.pop_back();
    std::string name = utf8(abs.filename());
    if (name.empty()) name = "played";
    // A readable name: letters, digits, dot, dash and underscore only.
    for (char& c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (!(std::isalnum(u) || c == '.' || c == '-' || c == '_')) c = '_';
    }
    if (name.size() > 40) name.resize(40);
    char hash[17];
    std::snprintf(hash, sizeof hash, "%016llx", static_cast<unsigned long long>(fnv1a(key)));
    return memory_dir() / from_utf8(name + "-" + std::string(hash, 8) + ".json");
}

json read_memory(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return json::object();
    json j = json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return json::object();
    return j;
}

bool write_memory(const fs::path& file, const json& memory) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << memory.dump(2) << "\n";
        if (!out) return false;
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}   // namespace hotload
