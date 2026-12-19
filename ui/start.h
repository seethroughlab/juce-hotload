#pragma once
// The app's start page, drawn natively: what to play (a project or a built plugin), the plugins of a project that
// makes several, why the last one stopped, and the projects played lately. Plain C++, like the panel: the window
// (window/main.mm) gives it what to show and does the opening and playing through the callbacks.
#include "gui/geometry.h"
#include "gui/view.h"

#include <functional>
#include <string>
#include <vector>

namespace hotload::ui {

class StartPage : public stl::gui::ViewDelegate {
public:
    using Rect = stl::gui::Rect;

    struct Recent {
        std::string name, where, path;   // where: the folder it is in, for showing
    };
    struct Page {
        std::string title, about;
        std::string message;                // why the last one stopped (a build's errors), or empty
        std::vector<std::string> choices;   // the plugins of a project that makes several
        std::string path;                   // the project those are of
        bool busy = false;                  // opening something: no buttons
        std::vector<Recent> recent;
    };

    // ---- what the window does for it ----
    std::function<void()> open;                                                    // the file picker
    std::function<void(const std::string& path, const std::string& plugin)> play;   // plugin: empty for any

    // What to show; the scroll goes back to the top.
    void show(Page page);
    const Page& page() const { return page_; }

    // ---- stl::gui::ViewDelegate ----
    void draw(stl::gui::Renderer2D& r, float w, float h) override;
    bool pointer_down(const stl::gui::PointerEvent& e) override;
    bool pointer_move(const stl::gui::PointerEvent& e) override;
    bool pointer_exit() override;
    bool scroll(const stl::gui::ScrollEvent& e) override;
    bool key_down(const stl::gui::KeyEvent& e) override;
    stl::gui::Cursor cursor() const override;

private:
    struct Hit {
        Rect r;
        std::function<void()> act;
    };
    int hit_at(float x, float y) const;

    Page page_;
    std::vector<Hit> hits_;   // the buttons, in order (Tab and the arrows go through them)
    int hover_ = -1, focus_ = -1;
    float scroll_ = 0.f, content_h_ = 0.f, view_h_ = 0.f;
    float say_scroll_ = 0.f, say_content_ = 0.f;
    Rect say_r_{};
    float mx_ = -1.f, my_ = -1.f;
};

}  // namespace hotload::ui
