// An editor for the test plugins, enough for a host to open a window for it: it reports a size and takes the
// one it is given, but draws nothing (the host's window shows empty). Offered only when JHL_TEST_GUI is set:
// "fixed" (a fixed size, 320 x 200) or "resizable" (any size from 200 x 100 up).
#pragma once
#include <clap/clap.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace test_gui {

inline const char* mode() {
    const char* v = std::getenv("JHL_TEST_GUI");
    return v && *v ? v : nullptr;
}
inline bool resizable() { return mode() && std::strcmp(mode(), "resizable") == 0; }

// One editor per plugin instance would be right; the tests make one instance per process.
inline uint32_t g_w = 320, g_h = 200;

inline bool is_api_supported(const clap_plugin*, const char* api, bool floating) {
    return !floating && (std::strcmp(api, CLAP_WINDOW_API_COCOA) == 0 || std::strcmp(api, CLAP_WINDOW_API_WIN32) == 0 ||
                         std::strcmp(api, CLAP_WINDOW_API_X11) == 0);
}
inline bool get_preferred_api(const clap_plugin*, const char** api, bool* floating) {
#if defined(_WIN32)
    *api = CLAP_WINDOW_API_WIN32;
#elif defined(__APPLE__)
    *api = CLAP_WINDOW_API_COCOA;
#else
    *api = CLAP_WINDOW_API_X11;
#endif
    *floating = false;
    return true;
}
inline bool create(const clap_plugin*, const char*, bool floating) { return !floating; }
inline void destroy(const clap_plugin*) {}
inline bool set_scale(const clap_plugin*, double) { return true; }
inline bool get_size(const clap_plugin*, uint32_t* w, uint32_t* h) {
    *w = g_w;
    *h = g_h;
    return true;
}
inline bool can_resize(const clap_plugin*) { return resizable(); }
inline bool get_resize_hints(const clap_plugin*, clap_gui_resize_hints*) { return false; }
inline bool adjust_size(const clap_plugin*, uint32_t* w, uint32_t* h) {
    if (!resizable()) {
        *w = g_w;
        *h = g_h;
        return true;
    }
    *w = std::max<uint32_t>(*w, 200);
    *h = std::max<uint32_t>(*h, 100);
    return true;
}
inline bool set_size(const clap_plugin*, uint32_t w, uint32_t h) {
    if (!resizable()) return w == g_w && h == g_h;
    g_w = w;
    g_h = h;
    return true;
}
inline bool set_parent(const clap_plugin*, const clap_window*) { return true; }
inline bool set_transient(const clap_plugin*, const clap_window*) { return false; }
inline void suggest_title(const clap_plugin*, const char*) {}
inline bool show(const clap_plugin*) { return true; }
inline bool hide(const clap_plugin*) { return true; }

inline const clap_plugin_gui gui = {is_api_supported, get_preferred_api, create, destroy, set_scale, get_size,
                                    can_resize, get_resize_hints, adjust_size, set_size, set_parent, set_transient,
                                    suggest_title, show, hide};

// What get_extension returns for CLAP_EXT_GUI.
inline const void* extension() { return mode() ? &gui : nullptr; }

}   // namespace test_gui
