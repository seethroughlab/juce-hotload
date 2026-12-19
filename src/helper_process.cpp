#include "helper_process.h"

#include <chrono>
#include <cstdlib>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace hotload {

using json = nlohmann::json;

std::filesystem::path program_folder() {
#ifdef _WIN32
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    return std::filesystem::path(std::wstring(buf.data(), n)).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1);
    _NSGetExecutablePath(buf.data(), &size);
    return std::filesystem::weakly_canonical(std::filesystem::path(buf.data())).parent_path();
#else
    return std::filesystem::read_symlink("/proc/self/exe").parent_path();
#endif
}

std::filesystem::path helper_path() {
    if (const char* env = std::getenv("JUCE_HOTLOAD_HELPER"); env && *env) return std::filesystem::path(env);
#ifdef _WIN32
    return program_folder() / L"juce-hotload-helper.exe";
#else
    return program_folder() / "juce-hotload-helper";
#endif
}

HelperProcess::~HelperProcess() { stop(); }

bool HelperProcess::start(const std::filesystem::path& exe, std::string* error) {
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE child_in = nullptr, child_out = nullptr, in_w = nullptr, out_r = nullptr;
    if (!CreatePipe(&child_in, &in_w, &sa, 0) || !CreatePipe(&out_r, &child_out, &sa, 0)) {
        *error = "cannot make pipes";
        return false;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_in;
    si.hStdOutput = child_out;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
    CloseHandle(child_in);
    CloseHandle(child_out);
    if (!ok) {
        CloseHandle(in_w);
        CloseHandle(out_r);
        *error = "cannot start " + exe.string();
        return false;
    }
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    in_ = in_w;
    out_ = out_r;
#else
    int to_child[2], from_child[2];
    if (pipe(to_child) != 0 || pipe(from_child) != 0) {
        *error = "cannot make pipes";
        return false;
    }
    // Our ends must not leak into later helpers.
    fcntl(to_child[1], F_SETFD, FD_CLOEXEC);
    fcntl(from_child[0], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, to_child[0], 0);
    posix_spawn_file_actions_adddup2(&fa, from_child[1], 1);
    posix_spawn_file_actions_addclose(&fa, to_child[1]);
    posix_spawn_file_actions_addclose(&fa, from_child[0]);
    const std::string path = exe.string();
    char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, path.c_str(), &fa, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    ::close(to_child[0]);
    ::close(from_child[1]);
    if (rc != 0) {
        ::close(to_child[1]);
        ::close(from_child[0]);
        *error = "cannot start " + path;
        return false;
    }
    std::signal(SIGPIPE, SIG_IGN);
    pid_ = pid;
    in_ = to_child[1];
    out_ = from_child[0];
#endif
    reader_ = std::thread([this] { read_loop(); });
    std::unique_lock<std::mutex> lock(mu_);
    if (!cv_.wait_for(lock, std::chrono::seconds(10), [&] { return eof_ || !replies_.empty(); }) || eof_) {
        lock.unlock();
        *error = "the helper did not start";
        stop();
        return false;
    }
    replies_.pop_front();   // {"ready":true}
    return true;
}

void HelperProcess::read_loop() {
    std::string buf;
    char chunk[4096];
    for (;;) {
#ifdef _WIN32
        DWORD n = 0;
        if (!ReadFile(static_cast<HANDLE>(out_), chunk, sizeof chunk, &n, nullptr) || n == 0) break;
#else
        const ssize_t n = ::read(out_, chunk, sizeof chunk);
        if (n <= 0) break;
#endif
        buf.append(chunk, static_cast<size_t>(n));
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            json j = json::parse(line, nullptr, false);
            if (j.is_discarded()) continue;
            std::lock_guard<std::mutex> lock(mu_);
            if (j.is_object() && j.contains("event") && !j.contains("id")) {
                events_.push_back(std::move(j));
                continue;
            }
            replies_.push_back(std::move(j));
            cv_.notify_all();
        }
    }
    std::lock_guard<std::mutex> lock(mu_);
    eof_ = true;
    cv_.notify_all();
}

bool HelperProcess::send(const std::string& line) {
    const std::string s = line + "\n";
#ifdef _WIN32
    DWORD n = 0;
    return in_ && WriteFile(static_cast<HANDLE>(in_), s.data(), static_cast<DWORD>(s.size()), &n, nullptr) &&
           n == s.size();
#else
    return in_ >= 0 && ::write(in_, s.data(), s.size()) == static_cast<ssize_t>(s.size());
#endif
}

std::optional<json> HelperProcess::call(json request, int timeout_ms) {
    const int id = next_id_++;
    request["id"] = id;
    if (!send(request.dump())) return std::nullopt;
    std::unique_lock<std::mutex> lock(mu_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        for (auto it = replies_.begin(); it != replies_.end(); ++it)
            if (it->value("id", -1) == id) {
                json r = std::move(*it);
                replies_.erase(it);
                return r;
            }
        if (eof_) return std::nullopt;
        if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) return std::nullopt;
    }
}

std::vector<json> HelperProcess::take_events() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<json> out;
    out.swap(events_);
    return out;
}

bool HelperProcess::running() {
#ifdef _WIN32
    return process_ && WaitForSingleObject(static_cast<HANDLE>(process_), 0) == WAIT_TIMEOUT;
#else
    if (pid_ < 0) return false;
    int status = 0;
    if (waitpid(pid_, &status, WNOHANG) == pid_) {
        pid_ = -1;
        return false;
    }
    return true;
#endif
}

void HelperProcess::stop() {
    if (running()) {
        send(R"({"cmd":"quit"})");
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (running() && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
#ifdef _WIN32
        if (running()) TerminateProcess(static_cast<HANDLE>(process_), 1);
#else
        if (running()) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
            pid_ = -1;
        }
#endif
    }
#ifdef _WIN32
    if (in_) CloseHandle(static_cast<HANDLE>(in_));
    in_ = nullptr;
    if (reader_.joinable()) reader_.join();
    if (out_) CloseHandle(static_cast<HANDLE>(out_));
    if (process_) CloseHandle(static_cast<HANDLE>(process_));
    out_ = process_ = nullptr;
#else
    if (in_ >= 0) ::close(in_);
    in_ = -1;
    if (reader_.joinable()) reader_.join();
    if (out_ >= 0) ::close(out_);
    out_ = -1;
#endif
}

}   // namespace hotload
