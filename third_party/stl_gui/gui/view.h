#pragma once
// The GUI base's view contract (see gui/README.md): what an app gives a host view (gui/mac/view.h on macOS) to draw
// and to answer input. Plain C++, no platform types, so another platform's host view takes the same delegate.
// Coordinates are logical points, y down, from the view's top-left.
#include "gui/renderer_2d.h"

#include <string>

namespace stl::gui {

// Keys that aren't text. A key with text (a letter, a digit, punctuation) comes as Key::Char with its text.
enum class Key {
    Char,
    Space,
    Return,
    Escape,
    Tab,
    Backspace,
    Delete,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    Other,
};

struct Mods {
    bool shift = false, ctrl = false, alt = false, cmd = false;   // cmd: ⌘ on the Mac (Ctrl elsewhere's shortcuts)
};

struct KeyEvent {
    Key key = Key::Other;
    std::string text;   // what the key types, UTF-8 (empty for most of the named keys)
    Mods mods;
    bool repeat = false;   // held down, repeating
};

enum class Button { Left, Right, Middle };

struct PointerEvent {
    float x = 0.f, y = 0.f;
    Button button = Button::Left;
    int clicks = 1;   // 2 for a double-click
    Mods mods;
};

struct ScrollEvent {
    float x = 0.f, y = 0.f;     // where the pointer is
    float dx = 0.f, dy = 0.f;   // points to move the content by (positive dy: content moves down, as the Mac's)
    bool precise = false;       // a trackpad's (smooth) rather than a wheel's (in steps)
    Mods mods;
};

enum class Cursor { Arrow, Hand, ResizeLeftRight, ResizeUpDown, Text };

// What a view's content does. Each handler returns true when the view must be drawn again.
class ViewDelegate {
public:
    virtual ~ViewDelegate() = default;
    // Draw everything, w x h points.
    virtual void draw(Renderer2D& r, float w, float h) = 0;
    virtual bool pointer_down(const PointerEvent&) { return false; }
    virtual bool pointer_drag(const PointerEvent&) { return false; }   // moved with a button held
    virtual bool pointer_up(const PointerEvent&) { return false; }
    virtual bool pointer_move(const PointerEvent&) { return false; }   // moved with no button held (hover)
    virtual bool pointer_exit() { return false; }                      // left the view
    virtual bool scroll(const ScrollEvent&) { return false; }
    // A key pressed. Return true when it was used (also redraws); false lets the platform have it (a menu shortcut).
    virtual bool key_down(const KeyEvent&) { return false; }
    // The pointer's shape at the last pointer position.
    virtual Cursor cursor() const { return Cursor::Arrow; }
    // While true, the view draws again at the display's rate (a moving playhead, notes scrolling by).
    virtual bool animating() const { return false; }
};

}  // namespace stl::gui
