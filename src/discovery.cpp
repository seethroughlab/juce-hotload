#include "discovery.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

namespace hotload {

using json = nlohmann::json;

namespace {

constexpr const char* kClient = "client-juce-hotload";

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return std::equal(suffix.rbegin(), suffix.rend(), s.rbegin(),
                      [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) ==
                                                  std::tolower(static_cast<unsigned char>(b)); });
}

std::optional<std::string> read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Removes commas that stand right before a closing } or ] (outside strings), so JSON5-style files parse.
std::string drop_trailing_commas(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_string = false, escaped = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (in_string) {
            out += c;
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') { in_string = true; out += c; continue; }
        if (c == ',') {
            size_t j = i + 1;
            while (j < s.size() && std::isspace(static_cast<unsigned char>(s[j]))) ++j;
            if (j < s.size() && (s[j] == '}' || s[j] == ']')) continue;
        }
        out += c;
    }
    return out;
}

std::optional<json> read_json(const fs::path& p, bool lenient = false) {
    auto text = read_file(p);
    if (!text) return std::nullopt;
    json j = json::parse(*text, nullptr, false, true);
    if (j.is_discarded() && lenient) j = json::parse(drop_trailing_commas(*text), nullptr, false, true);
    if (j.is_discarded()) return std::nullopt;
    return j;
}

std::string str(const json& j, const char* key) {
    auto it = j.find(key);
    return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

int format_rank(Format f) { return static_cast<int>(f); }

}   // namespace

std::string utf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

const char* format_name(Format f) {
    switch (f) {
        case Format::VST3: return "VST3";
        case Format::CLAP: return "CLAP";
        case Format::AU: return "AU";
        case Format::Standalone: return "Standalone";
        case Format::Other: break;
    }
    return "other";
}

std::optional<std::string> cache_value(const fs::path& build, const std::string& key) {
    std::ifstream in(build / "CMakeCache.txt");
    if (!in) return std::nullopt;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind(key + ":", 0) != 0) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = line.substr(eq + 1);
        if (!v.empty() && v.back() == '\r') v.pop_back();
        return v;
    }
    return std::nullopt;
}

std::vector<BuildDir> find_build_dirs(const fs::path& dir_in) {
    std::error_code ec;
    const fs::path dir = fs::weakly_canonical(dir_in, ec);
    std::vector<BuildDir> out;
    auto consider = [&](const fs::path& b, bool must_match_source) {
        if (!fs::exists(b / "CMakeCache.txt", ec)) return;
        auto src = cache_value(b, "CMAKE_HOME_DIRECTORY");
        if (!src) return;
        const fs::path source = fs::weakly_canonical(from_utf8(*src), ec);
        // equivalent() follows links and ignores separators and case where the file system does (Windows).
        if (must_match_source && !fs::equivalent(source, dir, ec) && source != dir) return;
        BuildDir d;
        d.build = fs::weakly_canonical(b, ec);
        d.source = source;
        d.generator = cache_value(b, "CMAKE_GENERATOR").value_or("");
        d.cmake = from_utf8(cache_value(b, "CMAKE_COMMAND").value_or("cmake"));
        out.push_back(std::move(d));
    };
    if (fs::exists(dir / "CMakeCache.txt", ec)) {
        consider(dir, false);
        return out;
    }
    // Up to two levels down: build/, cmake-build-debug/, out/build/x64-Debug/ ...
    for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it.depth() >= 2) it.disable_recursion_pending();
        if (!it->is_directory(ec)) continue;
        const auto name = utf8(it->path().filename());
        if (!name.empty() && name[0] == '.') { it.disable_recursion_pending(); continue; }
        if (fs::exists(it->path() / "CMakeCache.txt", ec)) {
            consider(it->path(), true);
            it.disable_recursion_pending();   // never look inside a build folder for more
        }
    }
    std::sort(out.begin(), out.end(), [](const BuildDir& a, const BuildDir& b) { return a.build < b.build; });
    return out;
}

bool write_query(const fs::path& build) {
    const fs::path q = build / ".cmake" / "api" / "v1" / "query" / kClient / "query.json";
    std::error_code ec;
    if (fs::exists(q, ec)) return false;
    fs::create_directories(q.parent_path(), ec);
    std::ofstream out(q, std::ios::binary);
    out << R"({ "requests": [ { "kind": "codemodel", "version": 2 } ] })" << "\n";
    return true;
}

fs::path reply_index(const fs::path& build) {
    const fs::path reply = build / ".cmake" / "api" / "v1" / "reply";
    std::error_code ec;
    fs::path newest;
    for (auto& e : fs::directory_iterator(reply, ec)) {
        const auto name = utf8(e.path().filename());
        if (name.rfind("index-", 0) == 0 && ends_with_ci(name, ".json") && (newest.empty() || e.path() > newest))
            newest = e.path();
    }
    if (newest.empty()) return {};
    auto idx = read_json(newest);
    if (!idx) return {};
    const auto& r = (*idx)["reply"];
    if (r.contains(kClient) && r[kClient].contains("query.json")) return newest;
    return {};
}

fs::path bundle_of(const fs::path& binary, Format* format) {
    // Folders first, from the binary's own folder up: a Windows VST3 is X.vst3/Contents/x86_64-win/X.vst3, and the
    // bundle is the outer folder, not the file. A bundle's binary sits at most 3 levels down (Contents/MacOS/X).
    Format f = Format::Other;
    fs::path bundle = binary;
    fs::path p = binary.parent_path();
    for (int level = 0; level < 3 && !p.empty() && p.has_relative_path(); ++level, p = p.parent_path()) {
        const auto name = utf8(p.filename());
        if (ends_with_ci(name, ".vst3")) { f = Format::VST3; bundle = p; break; }
        if (ends_with_ci(name, ".clap")) { f = Format::CLAP; bundle = p; break; }
        if (ends_with_ci(name, ".component")) { f = Format::AU; bundle = p; break; }
        if (ends_with_ci(name, ".app")) { f = Format::Standalone; bundle = p; break; }
        if (p == p.parent_path()) break;
    }
    if (format) *format = f;
    return bundle;
}

std::string plugin_of_target(const std::string& target) {
    static const char* suffixes[] = { "_VST3", "_CLAP", "_AU", "_AUv3", "_Standalone", "_VST", "_AAX", "_LV2",
                                      "_Unity" };
    for (const char* s : suffixes) {
        const std::string suf = s;
        if (target.size() > suf.size() && target.compare(target.size() - suf.size(), suf.size(), suf) == 0)
            return target.substr(0, target.size() - suf.size());
    }
    return target;
}

std::vector<Artifact> read_artifacts(const fs::path& build, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return std::vector<Artifact>{};
    };
    const fs::path index = reply_index(build);
    if (index.empty()) return fail("CMake has not answered yet: configure the build folder once");
    const fs::path reply = index.parent_path();
    auto idx = read_json(index);
    if (!idx) return fail("cannot read " + utf8(index));
    const auto& responses = (*idx)["reply"][kClient]["query.json"]["responses"];
    std::string codemodel_file;
    for (const auto& r : responses)
        if (str(r, "kind") == "codemodel") codemodel_file = str(r, "jsonFile");
    if (codemodel_file.empty()) return fail("CMake's reply has no code model");
    auto cm = read_json(reply / from_utf8(codemodel_file));
    if (!cm) return fail("cannot read " + codemodel_file);
    const fs::path top = from_utf8(str((*cm)["paths"], "build"));

    std::vector<Artifact> out;
    for (const auto& conf : (*cm)["configurations"]) {
        const std::string config = str(conf, "name");
        for (const auto& t : conf["targets"]) {
            auto tj = read_json(reply / from_utf8(str(t, "jsonFile")));
            if (!tj) continue;
            const std::string type = str(*tj, "type");
            if (type != "MODULE_LIBRARY" && type != "SHARED_LIBRARY" && type != "EXECUTABLE") continue;
            for (const auto& a : (*tj)["artifacts"]) {
                fs::path p = from_utf8(str(a, "path"));
                if (p.empty()) continue;
                if (p.is_relative()) p = top / p;
                Artifact art;
                art.target = str(*tj, "name");
                art.plugin = plugin_of_target(art.target);
                art.config = config;
                art.binary = p.lexically_normal();
                art.bundle = bundle_of(art.binary, &art.format);
                // A Windows CLAP or VST3 can be a single file: its own extension says what it is.
                if (art.format == Format::Other) {
                    const auto ext = utf8(art.binary.extension());
                    if (ends_with_ci(ext, ".clap")) art.format = Format::CLAP;
                    else if (ends_with_ci(ext, ".vst3")) art.format = Format::VST3;
                    else if (type == "EXECUTABLE" && art.plugin != art.target) art.format = Format::Standalone;
                }
                // Windows puts a .pdb or .lib beside the binary in the artifacts too: keep only the binary.
                const auto ext = utf8(art.binary.extension());
                if (ends_with_ci(ext, ".pdb") || ends_with_ci(ext, ".lib") || ends_with_ci(ext, ".exp")) continue;
                out.push_back(std::move(art));
            }
        }
    }
    return out;
}

std::vector<Artifact> plugin_artifacts(const std::vector<Artifact>& all) {
    std::vector<Artifact> out;
    for (const auto& a : all)
        if (a.format != Format::Other) out.push_back(a);
    std::sort(out.begin(), out.end(), [](const Artifact& a, const Artifact& b) {
        return std::make_tuple(a.plugin, format_rank(a.format), a.config) <
               std::make_tuple(b.plugin, format_rank(b.format), b.config);
    });
    return out;
}

std::optional<ModuleInfo> read_module_info(const fs::path& vst3_bundle) {
    auto j = read_json(vst3_bundle / "Contents" / "Resources" / "moduleinfo.json", true);
    if (!j) return std::nullopt;
    ModuleInfo m;
    m.name = str(*j, "Name");
    m.version = str(*j, "Version");
    if (j->contains("Factory Info")) m.vendor = str((*j)["Factory Info"], "Vendor");
    for (const auto& c : (*j)["Classes"])
        if (str(c, "Category") == "Audio Module Class") { m.audio_class_id = str(c, "CID"); break; }
    return m;
}

}   // namespace hotload
