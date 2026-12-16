#include "groove_control.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "grooves.h"

namespace hotload {
namespace {

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

std::string bpm(double t) {
    char b[32];
    std::snprintf(b, sizeof b, "%g BPM", t);
    return b;
}

}   // namespace

GrooveControl::GrooveControl(const std::string& playing, double fixed_tempo, bool vary)
    : current_(playing.empty() ? -1 : find_groove(playing)), fixed_tempo_(fixed_tempo), vary_(vary) {}

const char* GrooveControl::help() {
    return "] next groove, [ previous, groove NAME, grooves (list), tempo BPM, tempo auto, vary (on/off)";
}

std::string GrooveControl::list(int current) {
    std::string out;
    const auto& g = grooves();
    for (int i = 0; i < int(g.size()); ++i) {
        char line[200];
        std::snprintf(line, sizeof line, "%s%2d  %-18s %3.0f BPM  %s\n", i == current ? "> " : "  ", i + 1,
                      g[size_t(i)].name.c_str(), g[size_t(i)].tempo, g[size_t(i)].feel.c_str());
        out += line;
    }
    if (!out.empty()) out.pop_back();
    return out;
}

GrooveChange GrooveControl::select(int index) {
    GrooveChange c;
    c.handled = true;
    const auto& info = grooves()[size_t(index)];
    if (!make_groove(info.name, vary_, &c.pattern)) return c;
    current_ = index;
    c.has_pattern = true;
    c.tempo = fixed_tempo_ > 0 ? fixed_tempo_ : info.tempo;
    c.text = "Next bar: " + std::to_string(index + 1) + "/" + std::to_string(grooves().size()) + " " + info.name +
             ", " + bpm(c.tempo) + (vary_ ? ", varied" : "") + " (" + info.feel + ")";
    return c;
}

GrooveChange GrooveControl::other(const Pattern& p, double tempo) {
    GrooveChange c;
    c.handled = c.has_pattern = true;
    c.pattern = p;
    current_ = -1;
    own_tempo_ = tempo;
    c.tempo = fixed_tempo_ > 0 ? fixed_tempo_ : tempo;
    return c;
}

GrooveChange GrooveControl::handle(const std::string& raw) {
    const std::string line = trim(raw);
    const auto space = line.find_first_of(" \t");
    const std::string word = line.substr(0, space);
    const std::string rest = space == std::string::npos ? std::string() : trim(line.substr(space));
    const int n = int(grooves().size());

    GrooveChange c;
    c.handled = true;
    if (word == "]" || word == "n" || word == "next") return select((current_ + 1) % n);
    if (word == "[" || word == "p" || word == "prev") return select(current_ <= 0 ? n - 1 : current_ - 1);
    if (word == "grooves") {
        c.text = list(current_);
        return c;
    }
    if (word == "groove" || word == "g") {
        if (rest.empty()) {
            c.text = list(current_);
            return c;
        }
        char* end = nullptr;
        const long number = std::strtol(rest.c_str(), &end, 10);
        if (end && *end == 0) {
            if (number >= 1 && number <= n) return select(int(number) - 1);
        } else if (const int i = find_groove(rest); i >= 0) {
            return select(i);
        } else if (make_pattern(rest, &c.pattern)) {
            current_ = -1;
            own_tempo_ = 0;
            c.has_pattern = true;
            c.text = "Next bar: " + rest;
            return c;
        }
        c.text = "No groove called " + rest + " (type grooves for the list).";
        return c;
    }
    if (word == "tempo") {
        if (rest == "auto") {
            fixed_tempo_ = 0;
            c.tempo = current_ >= 0 ? grooves()[size_t(current_)].tempo : own_tempo_;
            c.text = "Each groove brings its own tempo" + (c.tempo > 0 ? ": " + bpm(c.tempo) : std::string()) + ".";
            return c;
        }
        char* end = nullptr;
        const double t = std::strtod(rest.c_str(), &end);
        if (rest.empty() || (end && *end != 0) || !(t >= 20 && t <= 400)) {
            c.text = "tempo takes a number from 20 to 400, or auto.";
            return c;
        }
        fixed_tempo_ = c.tempo = t;
        c.text = "Next bar: " + bpm(t) + ", kept for every groove (tempo auto to undo)";
        return c;
    }
    if (word == "vary") {
        vary_ = rest.empty() ? !vary_ : rest == "on";
        if (current_ >= 0) {
            c = select(current_);
        } else {
            c.text = std::string("Variation ") + (vary_ ? "on" : "off") + ", from the next groove";
        }
        return c;
    }
    c.handled = false;
    return c;
}

}   // namespace hotload
