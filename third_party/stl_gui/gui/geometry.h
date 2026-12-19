#pragma once
// The GUI base's geometry (see gui/README.md): a rectangle, hit-testing, and where a point lands in the basic
// controls. Pure and header-only.
namespace stl::gui {

struct Rect {
    float x, y, w, h;
};
inline bool hit(const Rect& r, double mx, double my) {
    return mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h;
}

// The controls' hit tests (pure, so they can be unit-tested apart from drawing).
// Which cell (0..n-1) a point lands in for an N-cell segmented control over `b`, or -1 if outside.
inline int segmented_hit(Rect b, int n, double mx, double my) {
    if (n <= 0 || !hit(b, mx, my)) return -1;
    const int i = static_cast<int>((mx - b.x) / (b.w / static_cast<double>(n)));
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}
// Stepper [ − | body | + ] with square ± buttons (width = b.h) at each end: -1 dec, +1 inc, 0 body/outside.
inline int stepper_hit(Rect b, double mx, double my) {
    if (!hit(b, mx, my)) return 0;
    const double bw = b.h;
    if (mx < b.x + bw) return -1;
    if (mx > b.x + b.w - bw) return +1;
    return 0;
}
// A value box [KICKER   value]: its − and + are the kValueBoxBtn at each end, shown
// on hover: -1 dec, +1 inc, 0 between or outside.
constexpr float kValueBoxBtn = 16.f;
inline int value_box_hit(Rect b, double mx, double my) {
    if (!hit(b, mx, my)) return 0;
    if (mx < b.x + kValueBoxBtn) return -1;
    if (mx > b.x + b.w - kValueBoxBtn) return +1;
    return 0;
}

}  // namespace stl::gui
