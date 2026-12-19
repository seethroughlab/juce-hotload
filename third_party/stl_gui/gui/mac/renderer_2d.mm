#include "gui/renderer_2d.h"

#include <algorithm>
#include <cmath>
#include <string>

#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

namespace stl::gui {

namespace {
CGContextRef C(void* p) { return static_cast<CGContextRef>(p); }

CTFontRef load_font(const char* path, float size) {
    if (path && *path) {
        NSString* p = [NSString stringWithUTF8String:path];
        NSData* data = [NSData dataWithContentsOfFile:p];
        if (data) {
            CTFontDescriptorRef d = CTFontManagerCreateFontDescriptorFromData((__bridge CFDataRef)data);
            if (d) {
                CTFontRef f = CTFontCreateWithFontDescriptor(d, size, nullptr);
                CFRelease(d);
                if (f) return f;
            }
        }
    }
    return CTFontCreateUIFontForLanguage(kCTFontUIFontUserFixedPitch, size, nullptr);
}

// A CTLine for `text` in `font` scaled by `scale`, coloured (caller releases).
// A face's file as a path: absolute as given, else under the app's resources; empty when there is none.
std::string face_file(const Face& f) {
    if (f.file.empty()) return {};
    if (f.file[0] == '/') return f.file;
    NSString* res = [NSBundle mainBundle].resourcePath;
    if (!res) return {};
    NSString* p = [res stringByAppendingPathComponent:[NSString stringWithUTF8String:f.file.c_str()]];
    return [[NSFileManager defaultManager] fileExistsAtPath:p] ? std::string(p.UTF8String) : std::string();
}

// A font by its PostScript or full name, or null when the system has no such font.
CTFontRef font_named(const std::string& name, float size) {
    CFStringRef n = CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8);
    if (!n) return nullptr;
    CTFontRef f = CTFontCreateWithName(n, size, nullptr);
    CFStringRef ps = f ? CTFontCopyPostScriptName(f) : nullptr;
    CFStringRef full = f ? CTFontCopyFullName(f) : nullptr;
    const bool match = (ps && CFStringCompare(ps, n, 0) == kCFCompareEqualTo) ||
                       (full && CFStringCompare(full, n, 0) == kCFCompareEqualTo);
    if (ps) CFRelease(ps);
    if (full) CFRelease(full);
    CFRelease(n);
    if (!match && f) {
        CFRelease(f);
        f = nullptr;
    }
    return f;
}

CTLineRef make_line(CTFontRef font, const char* text, float scale, float r, float g, float b, float a) {
    CTFontRef f = scale == 1.0f ? (CTFontRef)CFRetain(font)
                                : CTFontCreateCopyWithAttributes(font, CTFontGetSize(font) * scale, nullptr, nullptr);
    CGColorRef col = CGColorCreateSRGB(r, g, b, a);
    NSString* s = [NSString stringWithUTF8String:text ? text : ""];
    if (!s) s = @"";
    NSDictionary* attrs =
        @{ (id)kCTFontAttributeName : (__bridge id)f, (id)kCTForegroundColorAttributeName : (__bridge id)col };
    NSAttributedString* as = [[NSAttributedString alloc] initWithString:s attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as);
    CGColorRelease(col);
    CFRelease(f);
    return line;
}
}  // namespace

Renderer2D::~Renderer2D() { shutdown(); }

bool Renderer2D::init(const char* font_path, float font_size) {
    shutdown();
    font_size_ = font_size;
    CTFontRef f = load_font(font_path, font_size);
    font_ = (void*)f;
    if (!f) return false;
    line_height_ = std::ceil(static_cast<float>(CTFontGetAscent(f) + CTFontGetDescent(f) + CTFontGetLeading(f)));
    return true;
}

bool Renderer2D::init_sans(const char* font_path) {
    if (sans_) {
        CFRelease(static_cast<CTFontRef>(sans_));
        sans_ = nullptr;
    }
    if (!font_path || !*font_path) return false;
    NSData* data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:font_path]];
    if (!data) return false;
    CTFontDescriptorRef d = CTFontManagerCreateFontDescriptorFromData((__bridge CFDataRef)data);
    if (!d) return false;
    sans_ = (void*)CTFontCreateWithFontDescriptor(d, font_size_, nullptr);
    CFRelease(d);
    return sans_ != nullptr;
}

bool Renderer2D::init(const Theme& t, float font_size) {
    const std::string mono = face_file(t.mono);
    if (mono.empty() && !t.mono.name.empty()) {
        // Not a file: the face by name, if the system has it (CTFontCreateWithName gives a stand-in otherwise).
        shutdown();
        font_size_ = font_size;
        if (CTFontRef f = font_named(t.mono.name, font_size)) {
            font_ = (void*)f;
            line_height_ =
                std::ceil(static_cast<float>(CTFontGetAscent(f) + CTFontGetDescent(f) + CTFontGetLeading(f)));
        } else if (!init("", font_size)) {
            return false;
        }
    } else if (!init(mono.c_str(), font_size)) {
        return false;
    }
    const std::string sans = face_file(t.sans);
    if (!sans.empty()) {
        init_sans(sans.c_str());   // a file that can't be read: sans text draws in the mono, as before
        return true;
    }
    if (sans_) {
        CFRelease(static_cast<CTFontRef>(sans_));
        sans_ = nullptr;
    }
    if (!t.sans.name.empty()) sans_ = (void*)font_named(t.sans.name, font_size_);
    return true;
}

std::string Renderer2D::font_name(Face f) const {
    const void* font = f == Face::Sans && sans_ ? sans_ : font_;
    if (!font) return {};
    CFStringRef n = CTFontCopyPostScriptName(static_cast<CTFontRef>(font));
    if (!n) return {};
    const std::string out = [(__bridge NSString*)n UTF8String] ?: "";
    CFRelease(n);
    return out;
}

void Renderer2D::shutdown() {
    if (font_) {
        CFRelease(static_cast<CTFontRef>(font_));
        font_ = nullptr;
    }
    if (sans_) {
        CFRelease(static_cast<CTFontRef>(sans_));
        sans_ = nullptr;
    }
}

void Renderer2D::begin(void* cg_context, float, float) {
    ctx_ = cg_context;
    clip_depth_ = 0;
    tf_ox_ = tf_oy_ = 0.0f;
    tf_scale_ = 1.0f;
    CGContextSetShouldAntialias(C(ctx_), true);
}

void Renderer2D::end() {
    while (clip_depth_ > 0) pop_clip_rect();
    ctx_ = nullptr;
}

void Renderer2D::draw_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (!ctx_ || w <= 0 || h <= 0) return;
    CGContextSetRGBFillColor(C(ctx_), r, g, b, a);
    CGContextFillRect(C(ctx_), CGRectMake(X(x), Y(y), w * tf_scale_, h * tf_scale_));
}

void Renderer2D::draw_rect_outline(float x, float y, float w, float h, float stroke, float r, float g, float b,
                                   float a) {
    if (w <= 0.f || h <= 0.f || stroke <= 0.f) return;
    const float s = std::min(stroke, std::min(w, h) * 0.5f);   // drawn inward, four edges
    draw_rect(x, y, w, s, r, g, b, a);
    draw_rect(x, y + h - s, w, s, r, g, b, a);
    draw_rect(x, y + s, s, h - 2 * s, r, g, b, a);
    draw_rect(x + w - s, y + s, s, h - 2 * s, r, g, b, a);
}

void Renderer2D::draw_shadow(float x, float y, float w, float h) {
    draw_rect(x + 6.f, y + 6.f, w, h, 0.f, 0.f, 0.f, 0.10f);
    draw_rect(x + 3.f, y + 3.f, w, h, 0.f, 0.f, 0.f, 0.20f);
}

void Renderer2D::draw_rounded_rect(float x, float y, float w, float h, float radius, float r, float g, float b,
                                   float a) {
    if (!ctx_ || w <= 0 || h <= 0) return;
    if (radius <= 0.0f) {
        draw_rect(x, y, w, h, r, g, b, a);
        return;
    }
    radius = std::min(radius, std::min(w, h) * 0.5f) * tf_scale_;
    CGPathRef p =
        CGPathCreateWithRoundedRect(CGRectMake(X(x), Y(y), w * tf_scale_, h * tf_scale_), radius, radius, nullptr);
    CGContextSetRGBFillColor(C(ctx_), r, g, b, a);
    CGContextAddPath(C(ctx_), p);
    CGContextFillPath(C(ctx_));
    CGPathRelease(p);
}

void Renderer2D::draw_line(float x1, float y1, float x2, float y2, float thickness, float r, float g, float b,
                           float a) {
    if (!ctx_) return;
    CGContextSetRGBStrokeColor(C(ctx_), r, g, b, a);
    CGContextSetLineWidth(C(ctx_), thickness * tf_scale_);
    CGContextSetLineCap(C(ctx_), kCGLineCapButt);
    CGContextMoveToPoint(C(ctx_), X(x1), Y(y1));
    CGContextAddLineToPoint(C(ctx_), X(x2), Y(y2));
    CGContextStrokePath(C(ctx_));
}

void Renderer2D::draw_tri(float x0, float y0, float x1, float y1, float x2, float y2, float r, float g, float b,
                          float a) {
    if (!ctx_) return;
    CGContextSetRGBFillColor(C(ctx_), r, g, b, a);
    CGContextMoveToPoint(C(ctx_), X(x0), Y(y0));
    CGContextAddLineToPoint(C(ctx_), X(x1), Y(y1));
    CGContextAddLineToPoint(C(ctx_), X(x2), Y(y2));
    CGContextClosePath(C(ctx_));
    CGContextFillPath(C(ctx_));
}

void Renderer2D::draw_arc(float cx, float cy, float radius, float start_angle, float end_angle, float thickness,
                          int segments, float r, float g, float b, float a) {
    if (!ctx_) return;
    if (segments <= 0) {   // auto-tessellate from on-screen length
        segments = static_cast<int>(std::fabs(end_angle - start_angle) * radius * 2.0f / 2.0f);
        segments = std::clamp(segments, 8, 256);
    }
    CGContextSetRGBStrokeColor(C(ctx_), r, g, b, a);
    CGContextSetLineWidth(C(ctx_), thickness * tf_scale_);
    const float step = (end_angle - start_angle) / segments;
    for (int i = 0; i <= segments; ++i) {
        const float ang = start_angle + step * i;
        const float px = X(cx + std::cos(ang) * radius), py = Y(cy + std::sin(ang) * radius);
        if (i == 0) CGContextMoveToPoint(C(ctx_), px, py);
        else CGContextAddLineToPoint(C(ctx_), px, py);
    }
    CGContextStrokePath(C(ctx_));
}

void Renderer2D::draw_circle(float cx, float cy, float radius, float thickness, float r, float g, float b, float a) {
    draw_arc(cx, cy, radius, 0.0f, 6.28318530717958647692f, thickness, 32, r, g, b, a);
}

void Renderer2D::draw_dashed_line(float x1, float y1, float x2, float y2, float thickness, float dash_len,
                                  float gap_len, float r, float g, float b, float a) {
    const float dx = x2 - x1, dy = y2 - y1, len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-4f) return;
    const float nx = dx / len, ny = dy / len, stride = dash_len + gap_len;
    for (float t = 0.0f; t < len; t += stride) {
        const float t2 = std::min(t + dash_len, len);
        draw_line(x1 + nx * t, y1 + ny * t, x1 + nx * t2, y1 + ny * t2, thickness, r, g, b, a);
    }
}

void Renderer2D::draw_polyline(const float* xs, const float* ys, uint32_t count, float thickness, float r, float g,
                               float b, float a) {
    if (!ctx_ || count < 2) return;
    CGContextSetRGBStrokeColor(C(ctx_), r, g, b, a);
    CGContextSetLineWidth(C(ctx_), thickness * tf_scale_);
    CGContextSetLineJoin(C(ctx_), kCGLineJoinRound);
    CGContextMoveToPoint(C(ctx_), X(xs[0]), Y(ys[0]));
    for (uint32_t i = 1; i < count; ++i) CGContextAddLineToPoint(C(ctx_), X(xs[i]), Y(ys[i]));
    CGContextStrokePath(C(ctx_));
}

void Renderer2D::draw_text(float x, float y, const char* text, float r, float g, float b, float a, float scale) {
    if (!ctx_ || !font_ || !text || !*text) return;
    CTLineRef line = make_line(static_cast<CTFontRef>(current_font()), text, scale * tf_scale_, r, g, b, a);
    const float baseline = Y(y) + font_size_ * 0.8f * scale * tf_scale_;   // y is the line's top
    CGContextSaveGState(C(ctx_));
    CGContextSetTextMatrix(C(ctx_), CGAffineTransformMakeScale(1.0, -1.0));   // the view is flipped
    CGContextSetTextPosition(C(ctx_), X(x), baseline);
    CTLineDraw(line, C(ctx_));
    CGContextRestoreGState(C(ctx_));
    CFRelease(line);
}

float Renderer2D::text_width(const char* text, float scale) const {
    if (!font_ || !text || !*text) return 0.0f;
    CTLineRef line = make_line(static_cast<CTFontRef>(current_font()), text, scale, 1, 1, 1, 1);
    const double w = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
    CFRelease(line);
    return static_cast<float>(w);
}

std::vector<std::string> Renderer2D::wrap_text(const char* text, float max_width, float scale) const {
    // Fill each line, break at the rightmost space (consumed), else after a JSON-style
    // delimiter (kept), else mid-word.
    std::vector<std::string> lines;
    std::string rest = text ? text : "";
    while (!rest.empty()) {
        size_t len = 0;
        while (len < rest.size()) {
            size_t next = len + 1;
            while (next < rest.size() && (static_cast<unsigned char>(rest[next]) & 0xC0) == 0x80) ++next;   // utf-8
            if (text_width(rest.substr(0, next).c_str(), scale) > max_width && len > 0) break;
            len = next;
        }
        if (len >= rest.size()) {
            lines.push_back(rest);
            break;
        }
        size_t cut = std::string::npos, skip = 0;
        for (size_t j = len; j-- > 0;)
            if (rest[j] == ' ' || rest[j] == '\t') {
                cut = j;
                skip = 1;
                break;
            }
        if (cut == std::string::npos)
            for (size_t j = len; j-- > 0 && cut == std::string::npos;)
                if (std::string(",:{}[]").find(rest[j]) != std::string::npos) cut = j + 1;
        if (cut != std::string::npos && cut > 0) {
            lines.push_back(rest.substr(0, cut));
            rest = rest.substr(cut + skip);
        } else {
            lines.push_back(rest.substr(0, len));
            rest = rest.substr(len);
        }
    }
    if (lines.empty()) lines.emplace_back("");
    return lines;
}

float Renderer2D::draw_text_wrapped(float x, float y, const char* text, float max_width, float r, float g, float b,
                                    float a, float scale) {
    const auto lines = wrap_text(text, max_width, scale);
    for (const auto& l : lines) {
        draw_text(x, y, l.c_str(), r, g, b, a, scale);
        y += line_height_;
    }
    return lines.size() * line_height_;
}

void Renderer2D::push_clip_rect(float x, float y, float w, float h) {
    if (!ctx_) return;
    CGContextSaveGState(C(ctx_));
    CGContextClipToRect(C(ctx_), CGRectMake(x, y, std::max(0.0f, w), std::max(0.0f, h)));
    ++clip_depth_;
}

void Renderer2D::pop_clip_rect() {
    if (!ctx_ || clip_depth_ <= 0) return;
    CGContextRestoreGState(C(ctx_));
    --clip_depth_;
}

}  // namespace stl::gui
