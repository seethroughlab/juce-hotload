#include "plugin_index.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>
#include <utility>

#include "discovery.h"
#include "helper_process.h"
#include "installed.h"
#include "memory.h"

namespace hotload {

using nlohmann::json;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// The name's words, lower case, split on anything that is not a letter or digit.
std::vector<std::string> words(const std::string& name) {
    std::vector<std::string> out;
    std::string cur;
    for (unsigned char c : name) {
        if (std::isalnum(c)) {
            cur += char(std::tolower(c));
        } else if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// The effect category a tag names ("reverb", "Pitch Shift"), or "" when it says nothing about one.
std::string effect_tag(const std::string& tag) {
    static const std::pair<const char*, const char*> kTags[] = {
        {"reverb", "Reverb"}, {"delay", "Delay"},
        {"dynamics", "Dynamics"}, {"compressor", "Dynamics"}, {"limiter", "Dynamics"}, {"gate", "Dynamics"},
        {"expander", "Dynamics"}, {"transient-shaper", "Dynamics"}, {"de-esser", "Dynamics"},
        {"eq", "EQ & filter"}, {"equalizer", "EQ & filter"}, {"filter", "EQ & filter"},
        {"distortion", "Distortion"},
        {"modulation", "Modulation"}, {"chorus", "Modulation"}, {"flanger", "Modulation"}, {"phaser", "Modulation"},
        {"tremolo", "Modulation"}, {"vibrato", "Modulation"}, {"rotary speaker", "Modulation"},
        {"frequency-shifter", "Modulation"}, {"ring-modulator", "Modulation"},
        {"pitch shift", "Pitch"}, {"pitch-shifter", "Pitch"}, {"pitch-correction", "Pitch"},
    };
    const std::string t = lower(tag);
    for (const auto& [k, v] : kTags)
        if (t == k) return v;
    return "";
}

bool utility_tag(const std::string& tag) {
    static const char* kTags[] = {"spatial", "tools", "analyzer", "mastering", "utility", "mixing", "restoration",
                                  "up-downmix", "surround"};
    const std::string t = lower(tag);
    for (const char* k : kTags)
        if (t == k) return true;
    return false;
}

// From the name, first match wins (so "Trance Gate" is modulation before "gate" makes it dynamics).
std::string effect_from_name(const std::string& name) {
    static const std::pair<const char*, const char*> kParts[] = {
        {"trance gate", "Modulation"}, {"phase distortion", "Distortion"}, {"tape stop", "Other"},
        {"reverser", "Other"}, {"transient", "Dynamics"},
        {"reverb", "Reverb"}, {"verb", "Reverb"}, {"delay", "Delay"}, {"echo", "Delay"},
        {"chorus", "Modulation"}, {"flang", "Modulation"}, {"phaser", "Modulation"}, {"ensemble", "Modulation"},
        {"ring mod", "Modulation"}, {"frequency shift", "Modulation"}, {"tremolo", "Modulation"},
        {"pitch", "Pitch"}, {"formant", "Pitch"}, {"alterboy", "Pitch"},
        {"compressor", "Dynamics"}, {"compactor", "Dynamics"}, {"limiter", "Dynamics"}, {"gate", "Dynamics"},
        {"dynamic", "Dynamics"}, {"loudmax", "Dynamics"}, {"kotelnikov", "Dynamics"}, {"supercharger", "Dynamics"},
        {"filter", "EQ & filter"}, {"distort", "Distortion"}, {"drive", "Distortion"}, {"crush", "Distortion"},
        {"clip", "Distortion"}, {"satur", "Distortion"}, {"shaper", "Distortion"}, {"tape", "Distortion"},
        {"fuzz", "Distortion"}, {"lofi", "Distortion"}, {"lo-fi", "Distortion"}, {"vinyl", "Distortion"},
        {"stereo", "Stereo & utility"}, {"haas", "Stereo & utility"}, {"gain", "Stereo & utility"},
        {"mixer", "Stereo & utility"}, {"utility", "Stereo & utility"}, {"width", "Stereo & utility"},
    };
    const std::string n = lower(name);
    for (const auto& [k, v] : kParts)
        if (n.find(k) != std::string::npos) return v;
    static const std::pair<const char*, const char*> kWords[] = {
        {"eq", "EQ & filter"}, {"nova", "EQ & filter"}, {"ott", "Dynamics"}, {"comp", "Dynamics"}};
    for (const auto& w : words(name))
        for (const auto& [k, v] : kWords)
            if (w == k) return v;
    return "";
}

std::string instrument_category(const std::vector<std::string>& tags, const std::string& name) {
    for (const auto& tag : tags) {
        const std::string t = lower(tag);
        if (t == "drum" || t == "drum-machine") return "Drums";
    }
    for (const auto& tag : tags) {
        const std::string t = lower(tag);
        if (t == "sampler") return "Sampler";
        if (t == "piano") return "Keys";
    }
    const std::string n = lower(name);
    static const std::pair<const char*, const char*> kParts[] = {
        {"drum", "Drums"}, {"beat", "Drums"}, {"kit", "Drums"}, {"perc", "Drums"},
        {"kontakt", "Sampler"}, {"sampler", "Sampler"}, {"decent", "Sampler"},
        {"piano", "Keys"}, {"keys", "Keys"}, {"organ", "Keys"}, {"rhodes", "Keys"},
    };
    for (const auto& [k, v] : kParts)
        if (n.find(k) != std::string::npos) return v;
    for (const auto& tag : tags) {
        const std::string t = lower(tag);
        if (t == "synth" || t == "synthesizer") return "Synth";
    }
    return "Other";
}

std::string stamp_of(const fs::path& bundle) {
    std::error_code ec;
    const auto t = fs::last_write_time(bundle, ec);
    if (ec) return "";
    return std::to_string(static_cast<long long>(t.time_since_epoch().count()));
}

constexpr int kCacheVersion = 2;   // 2: an entry for each plugin of a bundle, with its ID

json entry_json(const IndexedPlugin& p, bool with_stamp) {
    json j = {{"path", p.path}, {"id", p.id}, {"format", p.format}, {"name", p.name},     {"vendor", p.vendor},
              {"kind", p.kind}, {"category", p.category}, {"version", p.version}};
    if (!p.error.empty()) j["error"] = p.error;
    if (with_stamp) j["stamp"] = p.stamp;
    return j;
}

}   // namespace

std::string plugin_category(const std::string& categories, const std::string& name, bool instrument) {
    const auto tags = split(categories, '|');
    if (instrument) return instrument_category(tags, name);
    std::set<std::string> named;
    bool utility = false;
    for (const auto& tag : tags) {
        if (std::string c = effect_tag(tag); !c.empty()) named.insert(c);
        if (utility_tag(tag)) utility = true;
        if (lower(tag) == "multi-effects") return "Multi-effect";
    }
    if (named.size() >= 3) return "Multi-effect";
    if (std::string c = effect_from_name(name); !c.empty()) return c;
    if (!named.empty()) return *named.begin();
    return utility ? "Stereo & utility" : "Other";
}

fs::path plugin_index_file() { return memory_dir() / "plugins.json"; }

PluginIndex::PluginIndex(fs::path cache, fs::path helper) : cache_(std::move(cache)), helper_(std::move(helper)) {}

PluginIndex::~PluginIndex() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void PluginIndex::start() {
    std::call_once(started_, [this] {
        {
            const std::lock_guard<std::mutex> g(mu_);
            scanning_ = true;
        }
        thread_ = std::thread([this] { run(); });
    });
}

json PluginIndex::to_json() {
    const std::lock_guard<std::mutex> g(mu_);
    json list = json::array();
    for (const auto& p : plugins_) list.push_back(entry_json(p, false));
    return {{"scanning", scanning_}, {"left", left_}, {"plugins", list}};
}

void PluginIndex::run() {
    // What was read before, by path (a bundle may have several entries). A cache from before IDs is read again.
    std::vector<IndexedPlugin> known;
    const json cached = read_memory(cache_);
    if (cached.value("version", 0) == kCacheVersion && cached.contains("plugins") && cached["plugins"].is_array())
        for (const auto& j : cached["plugins"]) {
            if (!j.is_object()) continue;
            IndexedPlugin p;
            p.path = j.value("path", "");
            p.id = j.value("id", "");
            p.format = j.value("format", "");
            p.name = j.value("name", "");
            p.vendor = j.value("vendor", "");
            p.version = j.value("version", "");
            p.kind = j.value("kind", "unknown");
            p.category = j.value("category", "Other");
            p.error = j.value("error", "");
            p.stamp = j.value("stamp", "");
            known.push_back(std::move(p));
        }

    // Every installed bundle: the known ones as they were, the others to read.
    std::vector<IndexedPlugin> all;   // as listed while reading: one placeholder for each bundle to read
    std::vector<IndexedPlugin> todo;
    for (const auto& bundle : list_installed()) {
        IndexedPlugin p;
        p.path = utf8(bundle);
        p.format = bundle.extension() == ".clap" ? "CLAP" : "VST3";
        p.stamp = stamp_of(bundle);
        bool have = false;
        for (const auto& q : known)
            if (q.path == p.path && q.stamp == p.stamp && !q.stamp.empty() && q.error.empty()) {   // failed: again
                all.push_back(q);
                have = true;
            }
        if (have) continue;
        p.name = utf8(bundle.stem());
        p.kind = "unknown";
        p.category = "Other";
        todo.push_back(p);
        all.push_back(std::move(p));
    }
    auto by_name = [](const IndexedPlugin& a, const IndexedPlugin& b) { return lower(a.name) < lower(b.name); };
    {
        const std::lock_guard<std::mutex> g(mu_);
        plugins_ = all;
        std::sort(plugins_.begin(), plugins_.end(), by_name);
        left_ = todo.size();
    }

    // Read the rest, four at a time; each bundle becomes an entry for each plugin in it.
    std::atomic<std::size_t> next{0};
    auto work = [&] {
        for (;;) {
            const std::size_t n = next++;
            if (n >= todo.size() || stop_) return;
            IndexedPlugin p = todo[n];
            std::vector<IndexedPlugin> got;
            HelperProcess helper;
            std::string error;
            if (!helper.start(helper_, &error)) {
                p.error = error.empty() ? "the helper did not start" : error;
            } else {
                const auto reply = helper.call({{"cmd", "describe"}, {"path", p.path}}, 15000);
                if (!reply) p.error = "it crashed or did not answer";
                else if (!reply->value("ok", false)) p.error = reply->value("error", std::string("it could not be read"));
                else if ((*reply)["plugins"].is_array()) {
                    const json& list = (*reply)["plugins"];
                    for (const json& c : list) {
                        IndexedPlugin q = p;
                        q.id = list.size() > 1 ? c.value("id", "") : "";
                        q.name = c.value("name", "");
                        if (q.name.empty()) q.name = p.name;
                        q.vendor = c.value("vendor", "");
                        q.version = c.value("version", "");
                        const bool instrument = c.value("instrument", false);
                        q.kind = instrument ? "instrument" : "effect";
                        q.category = plugin_category(c.value("categories", ""), q.name, instrument);
                        got.push_back(std::move(q));
                    }
                }
                helper.stop();
            }
            if (got.empty()) got.push_back(p);
            const std::lock_guard<std::mutex> g(mu_);
            plugins_.erase(std::remove_if(plugins_.begin(), plugins_.end(),
                                          [&](const IndexedPlugin& q) { return q.path == p.path; }),
                           plugins_.end());
            plugins_.insert(plugins_.end(), got.begin(), got.end());
            std::sort(plugins_.begin(), plugins_.end(), by_name);
            if (left_) --left_;
        }
    };
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) workers.emplace_back(work);
    for (auto& w : workers) w.join();

    json list = json::array();
    {
        const std::lock_guard<std::mutex> g(mu_);
        for (const auto& p : plugins_)
            if (p.kind != "unknown" || !p.error.empty()) list.push_back(entry_json(p, true));
    }
    if (!stop_) {
        std::error_code ec;
        fs::create_directories(cache_.parent_path(), ec);
        write_memory(cache_, {{"version", kCacheVersion}, {"plugins", list}});
    }
    const std::lock_guard<std::mutex> g(mu_);
    scanning_ = false;
}

}   // namespace hotload
