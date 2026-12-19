#include "keep.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <sstream>

#include "discovery.h"
#include "memory.h"

namespace hotload {
namespace {

std::string local_time(const char* format) {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[64];
    return std::string(b, std::strftime(b, sizeof b, format, &tm));
}

bool moved() {
    const char* dir = std::getenv("JUCE_HOTLOAD_STATE_DIR");
    return dir && *dir;
}

}   // namespace

std::string time_stamp() { return local_time("%Y-%m-%d %H.%M.%S"); }

fs::path recordings_folder() {
    if (moved()) return memory_dir() / "recordings";
#ifdef _WIN32
    const wchar_t* home = _wgetenv(L"USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return (home && *home ? fs::path(home) : fs::temp_directory_path()) / "Music" / "juce-hotload";
}

fs::path logs_folder() { return moved() ? memory_dir() / "logs" : memory_dir().parent_path() / "logs"; }

bool write_wav24(const fs::path& file, const std::vector<float>& x, int sample_rate, std::string* error) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const auto size = static_cast<std::uint32_t>(x.size() * 3);
    std::string b;
    b.reserve(44 + size);
    const auto number = [&b](std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) b += static_cast<char>(v >> (8 * i) & 255);
    };
    const auto rate = static_cast<std::uint32_t>(sample_rate);
    b += "RIFF";
    number(36 + size, 4);
    b += "WAVEfmt ";
    number(16, 4), number(1, 2), number(2, 2), number(rate, 4), number(rate * 6, 4), number(6, 2), number(24, 2);
    b += "data";
    number(size, 4);
    for (const float v : x) {
        const float safe = std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
        number(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(safe * 8388607.0f))), 3);
    }
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(b.data(), static_cast<std::streamsize>(b.size()));
        f.close();
        if (!f) ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec) fs::rename(tmp, file, ec);
    if (!ec) return true;
    *error = "could not write " + utf8(file) + ": " + ec.message();
    fs::remove(tmp, ec);
    return false;
}

bool SessionLog::open(const std::string& name) {
    std::error_code ec;
    const fs::path dir = logs_folder();
    fs::create_directories(dir, ec);
    std::vector<fs::path> old;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".log") old.push_back(it->path());
    std::sort(old.begin(), old.end());   // the names start with the time
    for (std::size_t i = 0; i + 49 < old.size(); ++i) fs::remove(old[i], ec);
    file_ = dir / from_utf8(time_stamp() + " " + name + ".log");
    out_.open(file_, std::ios::app);
    return static_cast<bool>(out_);
}

void SessionLog::line(const std::string& text, double beat) {
    if (!out_.is_open() || text.empty()) return;
    char at[48];
    if (beat >= 0) std::snprintf(at, sizeof at, "%s  beat %7.1f  ", local_time("%H:%M:%S").c_str(), beat);
    else std::snprintf(at, sizeof at, "%s                ", local_time("%H:%M:%S").c_str());
    std::istringstream lines(text);
    for (std::string l; std::getline(lines, l);) out_ << at << l << "\n";
    out_.flush();
}

}   // namespace hotload
