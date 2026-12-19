// The helper's main thread on Windows: a GetMessage loop, a message-only window that runs posted work (it keeps
// working inside the modal loops Windows runs while a window is moved or resized), and a top-level window for a
// plugin's editor. The process is per-monitor DPI aware: sizes are in pixels, and the plugin is told the scale.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00   // Windows 10: per-monitor DPI awareness v2
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif
#define NOMINMAX
#include <windows.h>
#include <ole2.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "ui.h"

namespace hotload::ui {

namespace {

constexpr UINT kRunPosted = WM_APP + 1;
const wchar_t* kQueueClass = L"JuceHotloadQueue";
const wchar_t* kWindowClass = L"JuceHotloadEditor";
HWND g_queue = nullptr;

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

LRESULT CALLBACK queue_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kRunPosted) {
        std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(lp));
        if (fn) (*fn)();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

DWORD style_for(bool resizable) {
    DWORD s = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    if (resizable) s |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    return s;
}

// The window rectangle around a client area of w x h whose top-left is at (x, y).
RECT outer_rect(int x, int y, int w, int h, DWORD style, UINT dpi) {
    RECT r{0, 0, w, h};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    return RECT{x + r.left, y + r.top, x + r.left + (r.right - r.left), y + r.top + (r.bottom - r.top)};
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

}   // namespace

class WinWindow final : public Window {
public:
    HWND hwnd = nullptr;
    WindowDelegate* delegate = nullptr;
    bool resizable = false;
    bool programmatic = false;

    ~WinWindow() override {
        if (hwnd) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
        }
    }

    void* native_parent() override { return hwnd; }
    double scale() override { return hwnd ? GetDpiForWindow(hwnd) / 96.0 : 1.0; }
    DWORD style() const { return static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)); }

    void set_content_size(int w, int h) override {
        POINT tl{0, 0};
        ClientToScreen(hwnd, &tl);
        const RECT r = outer_rect(tl.x, tl.y, std::max(w, 1), std::max(h, 1), style(), GetDpiForWindow(hwnd));
        programmatic = true;
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        programmatic = false;
    }

    void set_resizable(bool on) override {
        if (on == resizable) return;
        const Frame f = frame();
        resizable = on;
        const DWORD keep = style() & (WS_VISIBLE | WS_MINIMIZE);
        SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(style_for(on) | keep));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        set_content_size(f.w, f.h);
    }

    void show(bool activate) override {
        ShowWindow(hwnd, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        if (activate) SetForegroundWindow(hwnd);
    }

    void hide() override { ShowWindow(hwnd, SW_HIDE); }
    bool focused() override { return GetForegroundWindow() == hwnd; }

    Frame frame() override {
        RECT c{};
        GetClientRect(hwnd, &c);
        POINT tl{0, 0};
        ClientToScreen(hwnd, &tl);
        return Frame{static_cast<int>(tl.x), static_cast<int>(tl.y), static_cast<int>(c.right - c.left),
                     static_cast<int>(c.bottom - c.top)};
    }

    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_KEYDOWN:
                // The window itself has the keyboard (the editor's own child window would take the keys it uses).
                if (wp == VK_SPACE && !(lp & (1 << 30)) && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 &&
                    GetKeyState(VK_SHIFT) >= 0) {
                    if (delegate) delegate->window_space_pressed();
                    return 0;
                }
                break;
            case WM_CLOSE:
                if (delegate) delegate->window_close_requested();
                return 0;   // the delegate destroys the window, once the plugin's editor is out of it
            case WM_SIZING: {
                if (!delegate) break;
                auto* r = reinterpret_cast<RECT*>(lp);
                RECT nc{0, 0, 0, 0};
                AdjustWindowRectExForDpi(&nc, style(), FALSE, 0, GetDpiForWindow(hwnd));
                const int ncw = nc.right - nc.left, nch = nc.bottom - nc.top;
                int w = (r->right - r->left) - ncw, h = (r->bottom - r->top) - nch;
                delegate->window_constrain(&w, &h);
                w = std::max(w, 1);
                h = std::max(h, 1);
                // Move the edge being dragged; the opposite one stays put.
                if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - (w + ncw);
                else r->right = r->left + w + ncw;
                if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - (h + nch);
                else r->bottom = r->top + h + nch;
                return TRUE;
            }
            case WM_SIZE:
                if (delegate && !programmatic && wp != SIZE_MINIMIZED)
                    delegate->window_resized(LOWORD(lp), HIWORD(lp));
                return 0;
            case WM_DPICHANGED: {
                const auto* r = reinterpret_cast<const RECT*>(lp);
                programmatic = true;
                SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                programmatic = false;
                // The delegate tells the plugin, asks its size and sets it.
                if (delegate) delegate->window_scale_changed(HIWORD(wp) / 96.0);
                return 0;
            }
            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

namespace {

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* w = reinterpret_cast<WinWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (w && w->hwnd == hwnd) return w->handle(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}   // namespace

std::unique_ptr<Window> Window::create(const std::string& title, int w, int h, bool resizable, const Frame* at,
                                       int cascade, WindowDelegate* delegate, std::string* error) {
    (void)cascade;   // CW_USEDEFAULT cascades already
    w = std::max(w, 1);
    h = std::max(h, 1);
    auto win = std::make_unique<WinWindow>();
    win->delegate = delegate;
    win->resizable = resizable;
    const DWORD style = style_for(resizable);
    // Placed at the remembered spot when that is on a monitor; else where Windows puts new windows.
    bool placed = false;
    RECT r{CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT};
    if (at) {
        const RECT title_bar{at->x, at->y - 8, at->x + std::max(w, 60), at->y + 8};
        if (MonitorFromRect(&title_bar, MONITOR_DEFAULTTONULL)) {
            r = outer_rect(at->x, at->y, w, h, style, 96);
            placed = true;
        }
    }
    const std::wstring t = wide(title);
    HWND hwnd = CreateWindowExW(0, kWindowClass, t.c_str(), style, placed ? r.left : CW_USEDEFAULT,
                                placed ? r.top : CW_USEDEFAULT, placed ? r.right - r.left : w,
                                placed ? r.bottom - r.top : h, nullptr, nullptr, GetModuleHandleW(nullptr), win.get());
    if (!hwnd) {
        if (error) *error = "cannot make a window (error " + std::to_string(GetLastError()) + ")";
        return nullptr;
    }
    win->hwnd = hwnd;
    // Now that it is on its monitor, size it for that monitor's DPI, keeping the client area's top-left.
    if (placed) {
        const RECT exact = outer_rect(at->x, at->y, w, h, style, GetDpiForWindow(hwnd));
        win->programmatic = true;
        SetWindowPos(hwnd, nullptr, exact.left, exact.top, exact.right - exact.left, exact.bottom - exact.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        win->programmatic = false;
    } else {
        win->set_content_size(w, h);
    }
    return win;
}

void init() {
    // Per-monitor DPI awareness, so plugins draw sharp on every monitor (they are told the scale).
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Plugins expect a host's GUI thread to be an OLE apartment (drag and drop, the clipboard).
    OleInitialize(nullptr);
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW q{};
    q.cbSize = sizeof q;
    q.lpfnWndProc = queue_proc;
    q.hInstance = inst;
    q.lpszClassName = kQueueClass;
    RegisterClassExW(&q);
    g_queue = CreateWindowExW(0, kQueueClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);

    WNDCLASSEXW c{};
    c.cbSize = sizeof c;
    c.style = CS_HREDRAW | CS_VREDRAW;
    c.lpfnWndProc = window_proc;
    c.hInstance = inst;
    c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))   /* IDC_ARROW, wide whatever UNICODE is */;
    c.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_WINDOW + 1));
    c.lpszClassName = kWindowClass;
    RegisterClassExW(&c);
}

void run() {
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

void quit() { PostQuitMessage(0); }

void post(std::function<void()> f) {
    auto* p = new std::function<void()>(std::move(f));
    if (!g_queue || !PostMessageW(g_queue, kRunPosted, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

}   // namespace hotload::ui
