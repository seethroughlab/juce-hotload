// The helper's main thread on Linux: a poll() loop over the X11 connection, a pipe that wakes it for posted work,
// and the file descriptors and timers plugins register for their GUI (VST3's IRunLoop, CLAP's posix-fd and timer
// support), plus a top-level X11 window for a plugin's editor.
//
// Without an X display (a headless machine, the tests) the loop still runs posted work, fds and timers; only
// windows are refused.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "ui.h"

namespace hotload::ui {

class X11Window;

namespace {

using Clock = std::chrono::steady_clock;

Display* g_display = nullptr;
Atom g_wm_delete = 0, g_wm_protocols = 0, g_net_wm_name = 0, g_utf8 = 0;
int g_wake[2] = {-1, -1};
bool g_quit = false;

std::mutex g_posted_mutex;
std::deque<std::function<void()>> g_posted;

struct Watch {
    int fd = -1;
    std::function<void()> fn;
};
struct Timer {
    std::chrono::milliseconds period{0};
    Clock::time_point next;
    std::function<void()> fn;
};
int g_next_id = 1;
std::map<int, Watch> g_watches;   // main thread only
std::map<int, Timer> g_timers;

std::map<::Window, X11Window*> g_windows;

// A plugin's X errors (a window it already destroyed, say) must not end the process, which is Xlib's default.
int on_x_error(Display*, XErrorEvent* e) {
    std::fprintf(stderr, "juce-hotload-helper: X error %d (request %d)\n", int(e->error_code), int(e->request_code));
    return 0;
}

void run_posted() {
    std::deque<std::function<void()>> now;
    {
        std::lock_guard<std::mutex> lock(g_posted_mutex);
        now.swap(g_posted);
    }
    for (auto& f : now)
        if (f) f();
}

void drain_wake() {
    char buf[64];
    while (::read(g_wake[0], buf, sizeof buf) > 0) {}
}

}   // namespace

class X11Window final : public Window {
public:
    ::Window win = 0;
    WindowDelegate* delegate = nullptr;
    bool resizable = false;
    bool programmatic = false;
    bool space_down = false;
    int w = 0, h = 0;

    ~X11Window() override {
        if (win) {
            g_windows.erase(win);
            XDestroyWindow(g_display, win);
            XFlush(g_display);
        }
    }
    void* native_parent() override { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(win)); }
    double scale() override { return 1.0; }

    void hints(int cw, int ch) {
        XSizeHints* sh = XAllocSizeHints();
        if (!sh) return;
        sh->flags = PSize;
        sh->width = cw;
        sh->height = ch;
        if (!resizable) {
            sh->flags |= PMinSize | PMaxSize;
            sh->min_width = sh->max_width = cw;
            sh->min_height = sh->max_height = ch;
        }
        XSetWMNormalHints(g_display, win, sh);
        XFree(sh);
    }
    void set_content_size(int cw, int ch) override {
        cw = std::max(cw, 1);
        ch = std::max(ch, 1);
        programmatic = true;
        hints(cw, ch);
        XResizeWindow(g_display, win, unsigned(cw), unsigned(ch));
        XFlush(g_display);
        w = cw;
        h = ch;
        programmatic = false;
    }
    void set_resizable(bool on) override {
        resizable = on;
        hints(w, h);
        XFlush(g_display);
    }
    void show(bool activate) override {
        XMapRaised(g_display, win);
        if (activate) XSetInputFocus(g_display, win, RevertToParent, CurrentTime);
        XFlush(g_display);
    }
    void hide() override {
        XUnmapWindow(g_display, win);
        XFlush(g_display);
    }
    Frame frame() override {
        int x = 0, y = 0;
        ::Window child = 0;
        XTranslateCoordinates(g_display, win, DefaultRootWindow(g_display), 0, 0, &x, &y, &child);
        XWindowAttributes a{};
        XGetWindowAttributes(g_display, win, &a);
        return Frame{x, y, a.width, a.height};
    }
    bool focused() override {
        ::Window f = 0;
        int revert = 0;
        XGetInputFocus(g_display, &f, &revert);
        // The focus may be in the plugin's editor, a window inside this one.
        for (int depth = 0; f && f != PointerRoot && depth < 32; ++depth) {
            if (f == win) return true;
            ::Window root = 0, parent = 0, *kids = nullptr;
            unsigned n = 0;
            if (!XQueryTree(g_display, f, &root, &parent, &kids, &n)) break;
            if (kids) XFree(kids);
            if (parent == root) break;
            f = parent;
        }
        return false;
    }

    void handle(XEvent& e) {
        switch (e.type) {
            case ClientMessage:
                if (Atom(e.xclient.message_type) == g_wm_protocols && Atom(e.xclient.data.l[0]) == g_wm_delete &&
                    delegate)
                    delegate->window_close_requested();   // the delegate destroys the window
                break;
            case ConfigureNotify: {
                const int cw = e.xconfigure.width, ch = e.xconfigure.height;
                if (cw == w && ch == h) break;
                w = cw;
                h = ch;
                if (programmatic || !delegate) break;
                int aw = cw, ah = ch;
                delegate->window_constrain(&aw, &ah);
                if (aw != cw || ah != ch) set_content_size(aw, ah);
                delegate->window_resized(aw, ah);
                break;
            }
            case KeyPress: {
                const KeySym k = XLookupKeysym(&e.xkey, 0);
                const unsigned mods = e.xkey.state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
                // Detectable autorepeat (set in init): a held key sends no releases between its repeats.
                if (k == XK_space && !mods && !space_down && delegate) delegate->window_space_pressed();
                if (k == XK_space) space_down = true;
                break;
            }
            case KeyRelease:
                if (XLookupKeysym(&e.xkey, 0) == XK_space) space_down = false;
                break;
            default:
                break;
        }
    }
};

namespace {

void pump_x() {
    if (!g_display) return;
    while (XPending(g_display) > 0) {
        XEvent e;
        XNextEvent(g_display, &e);
        auto it = g_windows.find(e.xany.window);
        if (it != g_windows.end()) it->second->handle(e);
    }
}

}   // namespace

std::unique_ptr<Window> Window::create(const std::string& title, int w, int h, bool resizable, const Frame* at,
                                       int cascade, WindowDelegate* delegate, std::string* error) {
    if (!g_display) {
        if (error) *error = "no X display (DISPLAY is not set, or the display can't be opened)";
        return nullptr;
    }
    w = std::max(w, 1);
    h = std::max(h, 1);
    auto win = std::make_unique<X11Window>();
    win->delegate = delegate;
    win->resizable = resizable;
    const int screen = DefaultScreen(g_display);
    int x = 80 + 30 * cascade, y = 80 + 30 * cascade;
    if (at) {
        const int sw = DisplayWidth(g_display, screen), sh = DisplayHeight(g_display, screen);
        if (at->x > -w + 40 && at->x < sw - 40 && at->y >= 0 && at->y < sh - 20) {
            x = at->x;
            y = at->y;
        }
    }
    XSetWindowAttributes attrs{};
    attrs.background_pixel = BlackPixel(g_display, screen);
    attrs.event_mask = StructureNotifyMask | KeyPressMask | KeyReleaseMask | FocusChangeMask;
    win->win = XCreateWindow(g_display, RootWindow(g_display, screen), x, y, unsigned(w), unsigned(h), 0,
                             CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &attrs);
    if (!win->win) {
        if (error) *error = "cannot make a window";
        return nullptr;
    }
    win->w = w;
    win->h = h;
    g_windows[win->win] = win.get();
    XStoreName(g_display, win->win, title.c_str());
    XChangeProperty(g_display, win->win, g_net_wm_name, g_utf8, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(title.data()), int(title.size()));
    XSetWMProtocols(g_display, win->win, &g_wm_delete, 1);
    XSizeHints* sh = XAllocSizeHints();
    if (sh) {
        sh->flags = PPosition | PSize | (at ? USPosition : 0);
        sh->x = x;
        sh->y = y;
        sh->width = w;
        sh->height = h;
        if (!resizable) {
            sh->flags |= PMinSize | PMaxSize;
            sh->min_width = sh->max_width = w;
            sh->min_height = sh->max_height = h;
        }
        XSetWMNormalHints(g_display, win->win, sh);
        XFree(sh);
    }
    XFlush(g_display);
    return win;
}

void init() {
    XInitThreads();
    XSetErrorHandler(&on_x_error);
    g_display = XOpenDisplay(nullptr);
    if (g_display) {
        g_wm_delete = XInternAtom(g_display, "WM_DELETE_WINDOW", False);
        g_wm_protocols = XInternAtom(g_display, "WM_PROTOCOLS", False);
        g_net_wm_name = XInternAtom(g_display, "_NET_WM_NAME", False);
        g_utf8 = XInternAtom(g_display, "UTF8_STRING", False);
        Bool supported = False;
        XkbSetDetectableAutoRepeat(g_display, True, &supported);
    }
    if (::pipe(g_wake) == 0) {
        for (int fd : g_wake) ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        for (int fd : g_wake) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
}

void run() {
    std::vector<pollfd> fds;
    std::vector<int> ids;
    while (!g_quit) {
        run_posted();
        pump_x();
        if (g_quit) break;
        // Timers due now, then how long until the next one.
        const auto now = Clock::now();
        std::vector<int> due;
        for (auto& [id, t] : g_timers)
            if (t.next <= now) due.push_back(id);
        for (int id : due) {
            auto it = g_timers.find(id);
            if (it == g_timers.end()) continue;   // stopped by an earlier one
            it->second.next = now + it->second.period;
            auto fn = it->second.fn;   // it may stop itself
            fn();
        }
        int timeout = -1;
        const auto after = Clock::now();
        for (auto& [id, t] : g_timers) {
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t.next - after).count();
            timeout = timeout < 0 ? int(std::max<long long>(0, ms)) : std::min(timeout, int(std::max<long long>(0, ms)));
        }
        fds.clear();
        ids.clear();
        if (g_wake[0] >= 0) { fds.push_back({g_wake[0], POLLIN, 0}); ids.push_back(0); }
        if (g_display) { fds.push_back({ConnectionNumber(g_display), POLLIN, 0}); ids.push_back(0); }
        for (auto& [id, w] : g_watches) { fds.push_back({w.fd, POLLIN, 0}); ids.push_back(id); }
        // Xlib may hold events already read off the connection: don't sleep on them.
        if (g_display && XPending(g_display) > 0) timeout = 0;
        {
            std::lock_guard<std::mutex> lock(g_posted_mutex);
            if (!g_posted.empty()) timeout = 0;
        }
        const int n = ::poll(fds.data(), nfds_t(fds.size()), timeout);
        if (n <= 0) continue;
        for (size_t i = 0; i < fds.size(); ++i) {
            if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            if (fds[i].fd == g_wake[0] && ids[i] == 0) { drain_wake(); continue; }
            if (ids[i] == 0) continue;   // X: pumped at the top
            auto it = g_watches.find(ids[i]);
            if (it == g_watches.end()) continue;
            auto fn = it->second.fn;
            fn();
        }
    }
}

void quit() {
    g_quit = true;
    if (g_wake[1] >= 0) {
        const char c = 1;
        (void)!::write(g_wake[1], &c, 1);
    }
}

void post(std::function<void()> f) {
    {
        std::lock_guard<std::mutex> lock(g_posted_mutex);
        g_posted.push_back(std::move(f));
    }
    if (g_wake[1] >= 0) {
        const char c = 1;
        (void)!::write(g_wake[1], &c, 1);   // a full pipe already wakes the loop
    }
}

int watch_fd(int fd, std::function<void()> on_ready) {
    const int id = g_next_id++;
    g_watches[id] = Watch{fd, std::move(on_ready)};
    return id;
}

int start_timer(int ms, std::function<void()> on_timer) {
    const int id = g_next_id++;
    const auto period = std::chrono::milliseconds(std::max(1, ms));
    g_timers[id] = Timer{period, Clock::now() + period, std::move(on_timer)};
    return id;
}

void stop(int id) {
    g_watches.erase(id);
    g_timers.erase(id);
}

}   // namespace hotload::ui
