#include "panel.h"

#include <httplib.h>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <mutex>
#include <string>
#include <thread>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include "discovery.h"
#include "helper_process.h"

namespace hotload {

extern const char* const kPanelPage;

struct Panel::Impl {
    httplib::Server server;
    std::thread thread;
    std::mutex lock;
    std::string state = "{}";
    int port = 0;
    int window = 0;   // the process showing the controls
    std::string token;   // the session's: asked of every request but the page's own
};

Panel::Panel() : impl_(std::make_unique<Impl>()) {}

Panel::~Panel() {
    impl_->server.stop();
    if (impl_->thread.joinable()) impl_->thread.join();
}

bool Panel::start(int port, std::function<void(std::string)> command,
                  std::function<void(int key, float velocity)> note, std::function<std::string()> plugins,
                  std::function<std::string(std::string name, std::string group, std::string bytes)> midi_file) {
    Impl& m = *impl_;
    {
        std::random_device rd;
        static const char* hex = "0123456789abcdef";
        for (int i = 0; i < 32; ++i) m.token += hex[rd() % 16];
    }
    // Nobody else may drive this: a command can load a plugin, which is running code. Only our own address as the
    // host (no DNS rebinding from a web page), and the session's token in a header on every request but the page
    // itself, so neither a page from elsewhere nor another user of this computer can.
    m.server.set_pre_routing_handler([&m](const httplib::Request& q, httplib::Response& r) {
        const std::string host = q.get_header_value("Host"), p = ":" + std::to_string(m.port);
        const bool page = q.method == "GET" && q.path == "/";
        if ((host == "127.0.0.1" + p || host == "localhost" + p) &&
            (page || q.get_header_value("X-Hotload") == m.token))
            return httplib::Server::HandlerResponse::Unhandled;
        r.status = 403;
        return httplib::Server::HandlerResponse::Handled;
    });
    m.server.set_payload_max_length(4u << 20);
    m.server.Get("/", [](const httplib::Request&, httplib::Response& r) { r.set_content(kPanelPage, "text/html; charset=utf-8"); });
    m.server.Get("/state", [&m](const httplib::Request&, httplib::Response& r) {
        const std::lock_guard<std::mutex> g(m.lock);
        r.set_content(m.state, "application/json");
    });
    m.server.Get("/plugins", [plugins](const httplib::Request&, httplib::Response& r) {
        r.set_content(plugins(), "application/json");
    });
    m.server.Post("/command", [command](const httplib::Request& q, httplib::Response&) {
        if (q.body.size() <= 4096) command(q.body.substr(0, q.body.find_first_of("\r\n")));
    });
    m.server.Post("/note", [note](const httplib::Request& q, httplib::Response&) {
        const int key = std::atoi(q.body.c_str());
        if (key >= 0 && key < 128) note(key, 0.9f);
    });
    m.server.Post("/midi", [midi_file](const httplib::Request& q, httplib::Response& r) {
        const std::string error = midi_file(q.has_param("name") ? q.get_param_value("name") : "MIDI",
                                              q.has_param("group") ? q.get_param_value("group") : "", q.body);
        if (!error.empty()) r.status = 422;
        r.set_content(error, "text/plain; charset=utf-8");
    });
    if (port > 0) m.port = m.server.bind_to_port("127.0.0.1", port) ? port : 0;
    else m.port = m.server.bind_to_any_port("127.0.0.1");
    if (m.port <= 0) return false;
    m.thread = std::thread([&m] { m.server.listen_after_bind(); });
    return true;
}

void Panel::publish(std::string state) {
    const std::lock_guard<std::mutex> g(impl_->lock);
    impl_->state = std::move(state);
}

std::string Panel::url() const { return "http://127.0.0.1:" + std::to_string(impl_->port) + "/#" + impl_->token; }
const std::string& Panel::token() const { return impl_->token; }

bool Panel::open(bool window) {
#ifdef __APPLE__
    // The window program beside this one (a build folder), or, inside juce-hotload.app (Contents/Helpers), the app's
    // own program, which is the same window when given a URL.
    std::error_code ec;
    std::filesystem::path exe = program_folder() / "juce-hotload-window";
    if (!std::filesystem::exists(exe, ec)) exe = program_folder() / ".." / "MacOS" / "juce-hotload";
    if (window && std::filesystem::exists(exe, ec)) {
        pid_t& pid = impl_->window;
        if (pid > 0 && waitpid(pid, nullptr, WNOHANG) == 0) {
            kill(pid, SIGUSR1);
            return true;
        }
        // The address without its token, which goes in the environment: a command line is anyone's to read.
        const std::string path = exe.string(), address = "http://127.0.0.1:" + std::to_string(impl_->port) + "/";
        char* const args[] = {const_cast<char*>(path.c_str()), const_cast<char*>(address.c_str()), nullptr};
        std::vector<std::string> env = {"JUCE_HOTLOAD_TOKEN=" + impl_->token};
        for (char** e = environ; *e; ++e)
            if (std::string_view(*e).rfind("JUCE_HOTLOAD_TOKEN=", 0) != 0) env.emplace_back(*e);
        std::vector<char*> envp;
        for (auto& e : env) envp.push_back(e.data());
        envp.push_back(nullptr);
        if (posix_spawn(&pid, path.c_str(), nullptr, nullptr, args, envp.data()) == 0) return true;
        pid = 0;
    }
#else
    (void)window;
#endif
    open_outside(url());
    return false;
}

void open_outside(const std::string& what) {
#ifdef _WIN32
    const std::wstring wide = from_utf8(what).wstring();
    ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
#ifdef __APPLE__
    const char* opener = "/usr/bin/open";
#else
    const char* opener = "xdg-open";
#endif
    // Not through a shell: a folder's name is only ever a name.
    char* const args[] = {const_cast<char*>(opener), const_cast<char*>(what.c_str()), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, opener, nullptr, nullptr, args, environ) == 0) std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
#endif
}

}   // namespace hotload
