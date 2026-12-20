#include "jucer.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace hotload {

namespace {

// ---- a small XML reader: elements and their attributes, nothing else -------------------------------------------
// A .jucer file is plain XML written by the Projucer. This reads start tags, end tags and attributes, and skips
// text, comments, processing instructions, CDATA and DOCTYPE. It never throws and never reads past the end.

struct Element {
    std::string tag;
    std::vector<std::pair<std::string, std::string>> attrs;
    std::vector<Element> children;

    const std::string* attr(const std::string& key) const {
        for (const auto& [k, v] : attrs)
            if (k == key) return &v;
        return nullptr;
    }
    std::string get(const std::string& key, const std::string& fallback = {}) const {
        const auto* v = attr(key);
        return v ? *v : fallback;
    }
    const Element* child(const std::string& t) const {
        for (const auto& c : children)
            if (c.tag == t) return &c;
        return nullptr;
    }
};

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
    }
}

std::string decode_entities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 12) { out += s[i]; continue; }
        const std::string ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out += '&';
        else if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (ent.size() > 1 && ent[0] == '#') {
            std::uint32_t cp = 0;
            bool ok = true;
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            for (size_t k = hex ? 2 : 1; k < ent.size() && ok; ++k) {
                const char c = ent[k];
                int d = -1;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
                if (d < 0) ok = false;
                else cp = cp * (hex ? 16 : 10) + std::uint32_t(d);
                if (cp > 0x10FFFF) ok = false;
            }
            if (!ok || ent.size() == (hex ? 2u : 1u)) { out += s[i]; continue; }
            append_utf8(out, cp);
        } else { out += s[i]; continue; }
        i = semi;
    }
    return out;
}

bool name_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == ':' ||
           static_cast<unsigned char>(c) >= 0x80;
}

class Reader {
public:
    explicit Reader(const std::string& s) : s_(s) {}

    // The document's root element, or nothing when the XML is broken.
    std::optional<Element> root() {
        std::vector<Element> stack;
        std::optional<Element> done;
        while (i_ < s_.size()) {
            if (s_[i_] != '<') { ++i_; continue; }
            if (starts("<!--")) { if (!skip_past("-->")) return std::nullopt; continue; }
            if (starts("<![CDATA[")) { if (!skip_past("]]>")) return std::nullopt; continue; }
            if (starts("<?")) { if (!skip_past("?>")) return std::nullopt; continue; }
            if (starts("<!")) { if (!skip_past(">")) return std::nullopt; continue; }
            if (starts("</")) {
                i_ += 2;
                const std::string tag = name();
                skip_space();
                if (i_ >= s_.size() || s_[i_] != '>' || stack.empty() || stack.back().tag != tag) return std::nullopt;
                ++i_;
                Element e = std::move(stack.back());
                stack.pop_back();
                if (stack.empty()) { if (done) return std::nullopt; done = std::move(e); }
                else stack.back().children.push_back(std::move(e));
                continue;
            }
            ++i_;
            Element e;
            e.tag = name();
            if (e.tag.empty()) return std::nullopt;
            bool self_closed = false;
            for (;;) {
                skip_space();
                if (i_ >= s_.size()) return std::nullopt;
                if (s_[i_] == '>') { ++i_; break; }
                if (starts("/>")) { i_ += 2; self_closed = true; break; }
                std::string key = name();
                if (key.empty()) return std::nullopt;
                skip_space();
                if (i_ >= s_.size() || s_[i_] != '=') return std::nullopt;
                ++i_;
                skip_space();
                if (i_ >= s_.size() || (s_[i_] != '"' && s_[i_] != '\'')) return std::nullopt;
                const char q = s_[i_++];
                const size_t end = s_.find(q, i_);
                if (end == std::string::npos) return std::nullopt;
                e.attrs.emplace_back(std::move(key), decode_entities(s_.substr(i_, end - i_)));
                i_ = end + 1;
            }
            if (stack.size() > 64) return std::nullopt;   // far deeper than any .jucer
            if (self_closed) {
                if (stack.empty()) { if (done) return std::nullopt; done = std::move(e); }
                else stack.back().children.push_back(std::move(e));
            } else {
                stack.push_back(std::move(e));
            }
        }
        if (!stack.empty()) return std::nullopt;
        return done;
    }

private:
    bool starts(const char* p) const { return s_.compare(i_, std::char_traits<char>::length(p), p) == 0; }
    bool skip_past(const char* p) {
        const size_t at = s_.find(p, i_);
        if (at == std::string::npos) return false;
        i_ = at + std::char_traits<char>::length(p);
        return true;
    }
    void skip_space() { while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_; }
    std::string name() {
        const size_t b = i_;
        while (i_ < s_.size() && name_char(s_[i_])) ++i_;
        return s_.substr(b, i_ - b);
    }

    const std::string& s_;
    size_t i_ = 0;
};

std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const auto b = cur.find_first_not_of(" \t");
        const auto e = cur.find_last_not_of(" \t");
        if (b != std::string::npos) out.push_back(cur.substr(b, e - b + 1));
        cur.clear();
    };
    for (char c : s) {
        if (c == ',') flush();
        else cur += c;
    }
    flush();
    return out;
}

bool has_format(const JucerProject& p, const std::string& f) {
    return std::find(p.formats.begin(), p.formats.end(), f) != p.formats.end();
}

bool is_visual_studio(const std::string& kind) {
    return kind.size() == 6 && kind.compare(0, 2, "VS") == 0 &&
           std::all_of(kind.begin() + 2, kind.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

// A path as written in the .jucer, which may use either separator, against the project folder.
fs::path project_path(const fs::path& project_folder, const std::string& written) {
    std::string w = written;
#ifndef _WIN32
    std::replace(w.begin(), w.end(), '\\', '/');
#endif
    const fs::path p = from_utf8(w);
    return (p.is_absolute() ? p : project_folder / p).lexically_normal();
}

}   // namespace

std::string legal_file_name(const std::string& original) {
    std::string s;
    for (char c : original)
        if (std::string_view("\"#@,;:<>*^|?\\/").find(c) == std::string_view::npos) s += c;
    // JUCE counts characters, not bytes; a name over 128 characters is rare enough to cut by bytes, on a
    // character boundary.
    if (s.size() > 128) {
        size_t cut = 128;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s.resize(cut);
    }
    return s;
}

std::vector<fs::path> find_jucer_files(const fs::path& dir) {
    std::error_code ec;
    std::vector<fs::path> out;
    auto is_jucer = [](const fs::path& p) {
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return ext == ".jucer";
    };
    if (fs::is_regular_file(dir, ec) && is_jucer(dir)) return { fs::weakly_canonical(dir, ec) };
    if (!fs::is_directory(dir, ec)) return out;
    for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec))
        // Hidden files are skipped: "._X.jucer" is macOS's metadata for X.jucer on a shared or copied drive.
        if (it->is_regular_file(ec) && is_jucer(it->path()) && utf8(it->path().filename()).rfind('.', 0) != 0)
            out.push_back(fs::weakly_canonical(it->path(), ec));
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<JucerProject> parse_jucer(const std::string& xml, const fs::path& file, std::string* error) {
    Reader reader(xml);
    auto root = reader.root();
    if (!root) { if (error) *error = "it isn't well-formed XML"; return std::nullopt; }
    if (root->tag != "JUCERPROJECT") { if (error) *error = "it isn't a Projucer project"; return std::nullopt; }
    JucerProject p;
    p.file = file;
    p.name = root->get("name");
    p.type = root->get("projectType");
    // A project saved without the attribute has the Projucer's defaults.
    if (const auto* f = root->attr("pluginFormats")) p.formats = split_commas(*f);
    else p.formats = { "buildVST3", "buildAU", "buildStandalone" };
    const fs::path folder = file.parent_path();
    const std::string default_target = legal_file_name(p.name);
    if (const Element* exports = root->child("EXPORTFORMATS"))
        for (const Element& ex : exports->children) {
            JucerExporter e;
            e.kind = ex.tag;
            std::string target = ex.get("targetFolder");
            if (target.empty()) {
                if (ex.tag == "XCODE_MAC") target = "Builds/MacOSX";
                else if (ex.tag == "LINUX_MAKE") target = "Builds/LinuxMakefile";
                else if (is_visual_studio(ex.tag)) target = "Builds/VisualStudio" + ex.tag.substr(2);
                else target = "Builds/" + ex.tag;
            }
            e.folder = project_path(folder, target);
            if (const Element* configs = ex.child("CONFIGURATIONS"))
                for (const Element& c : configs->children) {
                    if (c.tag != "CONFIGURATION") continue;
                    JucerConfig jc;
                    jc.name = c.get("name");
                    if (jc.name.empty()) continue;
                    jc.target_name = c.get("targetName");
                    if (jc.target_name.empty()) jc.target_name = default_target;
                    jc.binary_path = c.get("binaryPath");
                    jc.architectures = c.get("winArchitecture");
                    e.configs.push_back(std::move(jc));
                }
            p.exporters.push_back(std::move(e));
        }
    return p;
}

std::optional<JucerProject> read_jucer(const fs::path& file, std::string* error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) { if (error) *error = "it can't be read"; return std::nullopt; }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string xml = ss.str();
    if (xml.size() > 64u * 1024 * 1024) { if (error) *error = "it is too big for a Projucer project"; return std::nullopt; }
    return parse_jucer(xml, file, error);
}

bool exporter_builds_here(const std::string& kind) {
#if defined(__APPLE__)
    return kind == "XCODE_MAC";
#elif defined(_WIN32)
    return is_visual_studio(kind);
#else
    return kind == "LINUX_MAKE";
#endif
}

std::vector<Artifact> jucer_artifacts(const JucerProject& p, const JucerExporter& e) {
    std::vector<Artifact> out;
    if (p.type != "audioplug") return out;
    const fs::path project_folder = p.file.parent_path();
    struct Kind { const char* flag; Format format; const char* ext; const char* vs_folder; };
    static const Kind kinds[] = {
        { "buildVST3", Format::VST3, ".vst3", "VST3" },
        { "buildAU", Format::AU, ".component", nullptr },
        { "buildStandalone", Format::Standalone, ".app", "Standalone Plugin" },
    };
    const bool vs = is_visual_studio(e.kind);
    const bool xcode = e.kind == "XCODE_MAC";
    if (!vs && !xcode) return out;
    for (const Kind& k : kinds) {
        if (!has_format(p, k.flag)) continue;
        if (vs && !k.vs_folder) continue;   // no AU on Windows
        for (const JucerConfig& c : e.configs) {
            Artifact a;
            a.plugin = c.target_name;
            a.config = c.name;
            a.format = k.format;
            a.target = p.name + " (" + e.kind + ")";
            if (xcode) {
                const fs::path dir = c.binary_path.empty() ? e.folder / "build" / c.name
                                                           : project_path(project_folder, c.binary_path);
                a.bundle = dir / (c.target_name + k.ext);
                a.binary = a.bundle / "Contents" / "MacOS" / c.target_name;
            } else {
                std::string arch = "x64";
                const auto archs = split_commas(c.architectures);
                if (!archs.empty() && std::find(archs.begin(), archs.end(), "x64") == archs.end()) arch = archs[0];
                const fs::path base = c.binary_path.empty() ? e.folder / arch / c.name
                                                            : project_path(project_folder, c.binary_path);
                if (k.format == Format::VST3) {
                    a.bundle = base / k.vs_folder / (c.target_name + k.ext);
                    a.binary = a.bundle / "Contents" / (arch == "x64" ? "x86_64-win" : arch == "Win32" ? "x86-win"
                                                                                                        : "arm64-win") /
                               (c.target_name + k.ext);
                } else {
                    a.bundle = base / k.vs_folder / (c.target_name + ".exe");
                    a.binary = a.bundle;
                }
            }
            out.push_back(std::move(a));
        }
    }
    return out;
}

}   // namespace hotload
