#pragma once
// The GUI base's 2D renderer (see gui/README.md). Its macOS backend, gui/mac/renderer_2d.mm, draws with CoreGraphics
// and CoreText; this header carries no platform types, so another backend can implement it.
//
// Use: begin(context, width, height) inside a view's draw (on macOS a CGContextRef in a flipped NSView's drawRect: y
// grows down), draw, end(). Coordinates are logical points; the backend handles the display's scale.
// Text: a mono face loaded from a file; draw_text's y is the top of the
// line (baseline = y + 0.8 * font size).
#include "gui/theme.h"

#include <cstdint>
#include <string>
#include <vector>

namespace stl::gui {

class Renderer2D {
public:
    Renderer2D() = default;
    ~Renderer2D();
    Renderer2D(const Renderer2D&) = delete;
    Renderer2D& operator=(const Renderer2D&) = delete;

    // Load the UI font (a .ttf path; falls back to the system monospaced font if it can't be read).
    bool init(const char* font_path, float font_size);
    // The face for running text (beside the mono face), at the same size; without it the
    // sans face draws in the UI font.
    bool init_sans(const char* font_path);
    // The theme's faces at `font_size` (ADR-0110 §5): its mono for draw_text, its sans for running text. A face is its
    // file (relative to the app's resources, or absolute), else its name if that font is installed or registered,
    // else the system font (for mono, the system's fixed-pitch font; for sans, none: sans text draws in the mono).
    bool init(const Theme& t, float font_size);
    // Which face draw_text and text_width use: Mono (labels, values, headings) or Sans (sentences). SansText switches
    // for a scope.
    enum class Face { Mono, Sans };
    void set_face(Face f) { face_ = f; }
    // The font a face draws in (its PostScript name; Sans without a sans face is the mono's). Empty before init.
    std::string font_name(Face f) const;
    Face face() const { return face_; }
    void shutdown();

    // Frame: `cg_context` is a CGContextRef for a flipped (y-down) view of size w x h.
    void begin(void* cg_context, float w, float h);
    void end();

    void draw_text(float x, float y, const char* text, float r, float g, float b, float a = 1.0f, float scale = 1.0f);
    void draw_rect(float x, float y, float w, float h, float r, float g, float b, float a = 1.0f);
    void draw_rect_outline(float x, float y, float w, float h, float stroke, float r, float g, float b, float a = 1.0f);
    void draw_shadow(float x, float y, float w, float h);
    void draw_rounded_rect(float x, float y, float w, float h, float radius, float r, float g, float b, float a = 1.0f);
    void draw_line(float x1, float y1, float x2, float y2, float thickness, float r, float g, float b, float a = 1.0f);
    void draw_tri(float x0, float y0, float x1, float y1, float x2, float y2, float r, float g, float b,
                  float a = 1.0f);
    void draw_arc(float cx, float cy, float radius, float start_angle, float end_angle, float thickness, int segments,
                  float r, float g, float b, float a = 1.0f);
    void draw_circle(float cx, float cy, float radius, float thickness, float r, float g, float b, float a = 1.0f);
    void draw_dashed_line(float x1, float y1, float x2, float y2, float thickness, float dash_len, float gap_len,
                          float r, float g, float b, float a = 1.0f);
    void draw_polyline(const float* xs, const float* ys, uint32_t count, float thickness, float r, float g, float b,
                       float a = 1.0f);

    float text_width(const char* text, float scale = 1.0f) const;
    float line_height() const { return line_height_; }
    std::vector<std::string> wrap_text(const char* text, float max_width, float scale = 1.0f) const;
    float draw_text_wrapped(float x, float y, const char* text, float max_width, float r, float g, float b,
                            float a = 1.0f, float scale = 1.0f);

    // Clip stack in logical coordinates (not affected by the transform).
    void push_clip_rect(float x, float y, float w, float h);
    void pop_clip_rect();

    // screen = world * scale + (ox, oy), applied to every subsequent shape.
    void set_transform(float ox, float oy, float scale) {
        tf_ox_ = ox;
        tf_oy_ = oy;
        tf_scale_ = scale;
    }

private:
    float X(float x) const { return x * tf_scale_ + tf_ox_; }
    float Y(float y) const { return y * tf_scale_ + tf_oy_; }

    void* ctx_ = nullptr;     // CGContextRef while a frame is open
    void* font_ = nullptr;    // CTFontRef at font_size_
    void* sans_ = nullptr;    // CTFontRef at font_size_ (running text), or null
    Face face_ = Face::Mono;
    void* current_font() const { return face_ == Face::Sans && sans_ ? sans_ : font_; }
    float font_size_ = 15.0f;
    float line_height_ = 18.0f;
    int clip_depth_ = 0;
    float tf_ox_ = 0.0f, tf_oy_ = 0.0f, tf_scale_ = 1.0f;
};

// Running text in the sans face for a scope: { SansText sans(r); r.draw_text(...); }
class SansText {
public:
    explicit SansText(Renderer2D& r) : r_(r), was_(r.face()) { r_.set_face(Renderer2D::Face::Sans); }
    ~SansText() { r_.set_face(was_); }
    SansText(const SansText&) = delete;
    SansText& operator=(const SansText&) = delete;

private:
    Renderer2D& r_;
    Renderer2D::Face was_;
};

}  // namespace stl::gui
