#include "ui/start.h"

#include "gui/renderer_2d.h"
#include "gui/theme.h"
#include "gui/widgets.h"

#include <algorithm>
#include <cmath>

namespace hotload::ui {

using stl::gui::Renderer2D;
using stl::gui::Rect;
using stl::gui::fit_text;

namespace {

constexpr float kColumn = 640.f, kPad = 28.f, kTop = 64.f;
constexpr float kTitle = 2.0f;           // 30 px
constexpr float kSmall = 14.f / 15.f;    // a row's second line
constexpr float kLine = 1.45f;

void ink(Renderer2D& r, float x, float y, const std::string& t, const float* c, float scale) {
    r.draw_text(x, y, t.c_str(), c[0], c[1], c[2], 1.f, scale);
}

// A button as the page drew it: a card, its outline lighter when hovered, a focus ring when it has the keyboard.
void card(Renderer2D& r, Rect b, bool accent, bool hot, bool focus) {
    const stl::gui::Theme& s = stl::gui::theme();
    const float* bg = accent ? s.accent : s.card;
    r.draw_rect(b.x, b.y, b.w, b.h, bg[0], bg[1], bg[2], 1.f);
    const float edge[3] = { 0x6a / 255.f, 0x6f / 255.f, 0x77 / 255.f };
    const float* line = accent ? s.accent : hot ? edge : s.line;
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 1.f, line[0], line[1], line[2], 1.f);
    if (focus) r.draw_rect_outline(b.x - 3, b.y - 3, b.w + 6, b.h + 6, 2.f, s.focus[0], s.focus[1], s.focus[2], 1.f);
}

}  // namespace

void StartPage::show(Page page) {
    page_ = std::move(page);
    scroll_ = say_scroll_ = 0.f;
    focus_ = hover_ = -1;
}

int StartPage::hit_at(float x, float y) const {
    if (y < 0.f || y > view_h_) return -1;   // scrolled out of the window
    for (size_t i = 0; i < hits_.size(); ++i)
        if (stl::gui::hit(hits_[i].r, x, y)) return static_cast<int>(i);
    return -1;
}

bool StartPage::pointer_down(const stl::gui::PointerEvent& e) {
    if (e.button != stl::gui::Button::Left) return false;
    const int i = hit_at(e.x, e.y);
    if (i < 0) return false;
    focus_ = -1;
    const auto act = hits_[i].act;
    if (act) act();
    return true;
}

bool StartPage::pointer_move(const stl::gui::PointerEvent& e) {
    mx_ = e.x;
    my_ = e.y;
    const int i = hit_at(e.x, e.y);
    if (i == hover_) return false;
    hover_ = i;
    return true;
}

bool StartPage::pointer_exit() {
    mx_ = my_ = -1.f;
    if (hover_ < 0) return false;
    hover_ = -1;
    return true;
}

bool StartPage::scroll(const stl::gui::ScrollEvent& e) {
    if (stl::gui::hit(say_r_, e.x, e.y) && say_content_ > say_r_.h) {
        const float s = std::clamp(say_scroll_ - e.dy, 0.f, say_content_ - say_r_.h);
        if (s != say_scroll_) {
            say_scroll_ = s;
            return true;
        }
    }
    const float s = std::clamp(scroll_ - e.dy, 0.f, std::max(0.f, content_h_ - view_h_));
    if (s == scroll_) return false;
    scroll_ = s;
    return true;
}

bool StartPage::key_down(const stl::gui::KeyEvent& e) {
    using stl::gui::Key;
    const int n = static_cast<int>(hits_.size());
    if (n == 0) return false;
    // The button with the keyboard, scrolled into view.
    auto reveal = [&] {
        const Rect b = hits_[focus_].r;
        if (b.y < 12.f) scroll_ = std::max(0.f, scroll_ - (12.f - b.y));
        else if (b.y + b.h > view_h_ - 12.f) scroll_ += b.y + b.h - (view_h_ - 12.f);
    };
    if (e.key == Key::Down || (e.key == Key::Tab && !e.mods.shift)) {
        focus_ = focus_ < 0 ? 0 : std::min(n - 1, focus_ + 1);
        reveal();
        return true;
    }
    if (e.key == Key::Up || (e.key == Key::Tab && e.mods.shift)) {
        focus_ = focus_ < 0 ? n - 1 : std::max(0, focus_ - 1);
        reveal();
        return true;
    }
    if (e.key == Key::Return || e.key == Key::Space) {
        // Nothing chosen: Return opens, as the yellow button.
        const int i = focus_ >= 0 && focus_ < n ? focus_ : -1;
        if (i >= 0) {
            const auto act = hits_[i].act;
            if (act) act();
        } else if (e.key == Key::Return && open && !page_.busy) {
            open();
        }
        return true;
    }
    return false;
}

stl::gui::Cursor StartPage::cursor() const {
    return hover_ >= 0 ? stl::gui::Cursor::Hand : stl::gui::Cursor::Arrow;
}

void StartPage::draw(Renderer2D& r, float w, float h) {
    const stl::gui::Theme& s = stl::gui::theme();
    r.set_face(Renderer2D::Face::Sans);
    r.draw_rect(0, 0, w, h, s.ground[0], s.ground[1], s.ground[2], 1.f);
    const int focus = focus_;
    hits_.clear();
    view_h_ = h;
    const float cw = std::min(kColumn, std::max(200.f, w - 2 * kPad));
    const float x = std::max(kPad, (w - cw) * 0.5f);
    const float line = 15.f * kLine;
    float y = kTop - scroll_;

    // The title and what to do.
    for (const auto& t : r.wrap_text(page_.title.c_str(), cw, kTitle)) {
        ink(r, x, y, t, s.text, kTitle);
        y += 15.f * kTitle * 1.1f;
    }
    y += 8.f;
    if (!page_.about.empty()) {
        for (const auto& t : r.wrap_text(page_.about.c_str(), cw, 1.f)) {
            ink(r, x, y, t, s.body, 1.f);
            y += line;
        }
        y += 20.f;
    }

    // Why the last one stopped: a build's errors keep their lines, in the mono, in a box that scrolls.
    say_r_ = {};
    if (!page_.message.empty()) {
        r.set_face(Renderer2D::Face::Mono);
        const float ms = 13.f / 15.f, mline = 15.f * ms * 1.4f;
        std::vector<std::string> lines;
        size_t from = 0;
        while (from <= page_.message.size()) {
            const size_t nl = page_.message.find('\n', from);
            const std::string para = page_.message.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
            const auto wrapped = r.wrap_text(para.c_str(), cw - 32, ms);
            if (wrapped.empty()) lines.push_back("");
            lines.insert(lines.end(), wrapped.begin(), wrapped.end());
            if (nl == std::string::npos) break;
            from = nl + 1;
        }
        say_content_ = lines.size() * mline + 24.f;
        const float bh = std::min(240.f, say_content_);
        say_r_ = { x, y, cw, bh };
        say_scroll_ = std::clamp(say_scroll_, 0.f, std::max(0.f, say_content_ - bh));
        r.draw_rect(x, y, cw, bh, s.recess[0], s.recess[1], s.recess[2], 1.f);
        r.draw_rect_outline(x, y, cw, bh, 1.f, s.line[0], s.line[1], s.line[2], 1.f);
        r.push_clip_rect(x + 1, y + 1, cw - 2, bh - 2);
        float ly = y + 12.f - say_scroll_;
        for (const auto& t : lines) {
            if (ly + mline > y && ly < y + bh) ink(r, x + 16, ly, t, s.text, ms);
            ly += mline;
        }
        r.pop_clip_rect();
        if (say_content_ > bh) {   // a thin bar, as the lists have
            const float th = std::max(16.f, bh * bh / say_content_);
            const float ty = y + (bh - th) * (say_scroll_ / (say_content_ - bh));
            r.draw_rect(x + cw - 4, ty, 2, th, s.line[0], s.line[1], s.line[2], 1.f);
        }
        r.set_face(Renderer2D::Face::Sans);
        y += bh + 20.f;
    }

    // A button: one or two lines.
    auto button = [&](const std::string& label, const std::string& under, bool accent, std::function<void()> act) {
        const float bh = 24.f + line + (under.empty() ? 0.f : 15.f * kSmall * kLine);
        const Rect b{ x, y, cw, bh };
        const int i = static_cast<int>(hits_.size());
        card(r, b, accent, hover_ == i, focus == i);
        const float* c = accent ? s.on_fill : s.text;
        ink(r, x + 16, y + 12 + (line - 15.f) * 0.5f, fit_text(r, label, cw - 32, 1.f), c, 1.f);
        if (!under.empty())
            ink(r, x + 16, y + 12 + line + (15.f * kSmall * kLine - 15.f * kSmall) * 0.5f,
                fit_text(r, under, cw - 32, kSmall), s.body, kSmall);
        hits_.push_back({ b, std::move(act) });
        y += bh + 6.f;
    };

    for (const auto& c : page_.choices)
        button(c, "", false, [this, c] { if (play) play(page_.path, c); });
    if (!page_.busy) button("Open\xE2\x80\xA6", "", true, [this] { if (open) open(); });

    if (!page_.busy && !page_.recent.empty()) {
        y += 30.f;
        ink(r, x, y, "Recent", s.text, 16.f / 15.f);
        y += 16.f * kLine + 10.f;
        for (const auto& p : page_.recent)
            button(p.name, p.where, false, [this, path = p.path] { if (play) play(path, ""); });
    }

    content_h_ = y + scroll_ + kTop;
    if (focus_ >= static_cast<int>(hits_.size())) focus_ = -1;
    if (mx_ >= 0.f) hover_ = hit_at(mx_, my_);
}

}  // namespace hotload::ui
