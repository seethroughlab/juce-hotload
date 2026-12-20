#pragma once
// The helper's main thread: a real message loop (the NSApplication run loop on macOS, a GetMessage loop on
// Windows, a poll() loop over X11 and the plugins' file descriptors on Linux), and one native top-level window to
// hold a plugin's editor.
//
// Plugins expect their GUI, and much else (JUCE's Timers, its MessageManager), on a thread that runs the platform's
// message loop. So the helper's main thread runs that loop and nothing else; commands read from stdin on another
// thread are posted to it, and every plugin call except audio processing happens there.
#include <functional>
#include <memory>
#include <string>

namespace hotload::ui {

// Sets up the platform's application object and the main thread's queue. Call first, on the main thread.
void init();
// Runs the message loop until quit() is called (on the main thread).
void run();
void quit();
// Runs `f` on the main thread, from the loop. Safe from any thread.
void post(std::function<void()> f);

#if defined(__linux__)
// Linux has no system-wide event loop, so plugins hand the host the file descriptors and timers their GUI runs on
// (VST3's IRunLoop, CLAP's posix-fd and timer support). The loop calls `on_ready` when `fd` can be read, and
// `on_timer` every `ms` milliseconds. Each returns an id for stop(). Main thread only; stop() may be called from
// inside the callback.
int watch_fd(int fd, std::function<void()> on_ready);
int start_timer(int ms, std::function<void()> on_timer);
void stop(int id);
#endif

// A window's content area: x and y are its top-left corner in screen coordinates, y going down from the top of the
// main screen; w and h are the content's size (points on macOS, pixels on Windows).
struct Frame {
    int x = 0, y = 0, w = 0, h = 0;
};

class WindowDelegate {
public:
    virtual ~WindowDelegate() = default;
    // The user asked to close the window. The delegate destroys it (later, from the loop).
    virtual void window_close_requested() = 0;
    // The user is resizing to w x h (content size): adjust to what the content can be.
    virtual void window_constrain(int* w, int* h) = 0;
    // The content area now is w x h, by the user's hand.
    virtual void window_resized(int w, int h) = 0;
    // Windows: the window moved to a monitor of another DPI (scale 1 = 96 DPI).
    virtual void window_scale_changed(double scale) = 0;
    // Space was pressed in the window and the plugin's editor didn't use it (nor a repeat, nor with a modifier).
    virtual void window_space_pressed() = 0;
};

class Window {
public:
    // A new, hidden window with a content area of w x h at `at` (when given and on a screen). Else where new
    // windows go: centred on macOS, moved down and right by `cascade` steps so several do not hide each other;
    // where Windows puts it (which cascades).
    static std::unique_ptr<Window> create(const std::string& title, int w, int h, bool resizable, const Frame* at,
                                          int cascade, WindowDelegate* delegate, std::string* error);
    virtual ~Window() = default;
    // The view the plugin's editor goes in: an NSView* on macOS, an HWND on Windows, an X11 Window id on Linux.
    virtual void* native_parent() = 0;
    // The display scale where the window is: always 1 on macOS (sizes are in points), DPI / 96 on Windows, 1 on
    // Linux (pixels).
    virtual double scale() = 0;
    // Resizes the content area, keeping its top-left corner where it is. Does not call window_resized.
    virtual void set_content_size(int w, int h) = 0;
    virtual void set_resizable(bool resizable) = 0;
    virtual void show(bool activate) = 0;
    virtual void hide() = 0;
    virtual Frame frame() = 0;
    // Whether it is the window the user is typing into.
    virtual bool focused() = 0;
};

}   // namespace hotload::ui
