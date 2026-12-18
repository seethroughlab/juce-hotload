// The helper's main thread on macOS: NSApplication's run loop, and an NSWindow for a plugin's editor.
// Compiled with ARC.
#import <Cocoa/Cocoa.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "ui.h"

namespace hotload::ui {
class MacWindow;
}

@interface JHLWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) hotload::ui::MacWindow* owner;
@end

// A key the plugin's editor doesn't use climbs the responder chain to the window, which ends it here.
@interface JHLWindow : NSWindow
@property(nonatomic, assign) hotload::ui::MacWindow* owner;
@end

namespace hotload::ui {

namespace {

id g_activity = nil;   // keeps App Nap away while the helper plays

// The height of the main screen, the one Cocoa's coordinates start from.
CGFloat main_height() {
    NSArray<NSScreen*>* screens = [NSScreen screens];
    return screens.count > 0 ? screens[0].frame.size.height : 0;
}

// Whether enough of a window frame (Cocoa coordinates) is on some screen to grab it by its title bar.
bool reachable(NSRect frame) {
    const NSRect title = NSMakeRect(frame.origin.x, NSMaxY(frame) - 24, frame.size.width, 24);
    for (NSScreen* s in [NSScreen screens]) {
        const NSRect i = NSIntersectionRect(s.visibleFrame, title);
        if (i.size.width >= 60 && i.size.height >= 8) return true;
    }
    return false;
}

}   // namespace

class MacWindow final : public Window {
public:
    NSWindow* window = nil;
    NSView* content = nil;
    JHLWindowDelegate* del = nil;
    WindowDelegate* delegate = nullptr;
    bool programmatic = false;

    ~MacWindow() override {
        window.delegate = nil;
        del.owner = nullptr;
        [window orderOut:nil];
        [window close];
        content = nil;
        window = nil;
        del = nil;
    }

    void* native_parent() override { return (__bridge void*)content; }
    double scale() override { return 1.0; }

    void set_content_size(int w, int h) override {
        const NSRect old = [window contentRectForFrameRect:window.frame];
        // Keep the top-left corner: Cocoa's origin is the bottom-left.
        const NSRect want = NSMakeRect(old.origin.x, NSMaxY(old) - h, w, h);
        programmatic = true;
        [window setFrame:[window frameRectForContentRect:want] display:YES];
        programmatic = false;
    }

    void set_resizable(bool resizable) override {
        NSWindowStyleMask m = window.styleMask;
        if (resizable) m |= NSWindowStyleMaskResizable;
        else m &= ~NSWindowStyleMaskResizable;
        window.styleMask = m;
    }

    void show(bool activate) override {
        // macOS 14's activation is cooperative: the app the user is in (a terminal) keeps the keyboard unless it
        // yields, so the window is brought to the front regardless, and becomes key when the user clicks it.
        if (activate) {
            [NSApp activate];
            [window makeKeyAndOrderFront:nil];
        }
        [window orderFrontRegardless];
    }

    void hide() override { [window orderOut:nil]; }
    bool focused() override { return NSApp.isActive && window.isKeyWindow; }

    Frame frame() override {
        const NSRect c = [window contentRectForFrameRect:window.frame];
        Frame f;
        f.x = static_cast<int>(std::lround(c.origin.x));
        f.y = static_cast<int>(std::lround(main_height() - NSMaxY(c)));
        f.w = static_cast<int>(std::lround(c.size.width));
        f.h = static_cast<int>(std::lround(c.size.height));
        return f;
    }
};

std::unique_ptr<Window> Window::create(const std::string& title, int w, int h, bool resizable, const Frame* at,
                                       int cascade, WindowDelegate* delegate, std::string* error) {
    auto win = std::make_unique<MacWindow>();
    win->delegate = delegate;
    const NSRect rect = NSMakeRect(0, 0, std::max(w, 1), std::max(h, 1));
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    if (resizable) style |= NSWindowStyleMaskResizable;
    JHLWindow* jw = [[JHLWindow alloc] initWithContentRect:rect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    jw.owner = win.get();
    win->window = jw;
    if (!win->window) {
        if (error) *error = "cannot make a window";
        return nullptr;
    }
    win->window.releasedWhenClosed = NO;
    win->window.title = [NSString stringWithUTF8String:title.c_str()] ?: @"juce-hotload";
    win->window.tabbingMode = NSWindowTabbingModeDisallowed;
    win->content = [[NSView alloc] initWithFrame:rect];
    win->window.contentView = win->content;
    win->del = [[JHLWindowDelegate alloc] init];
    win->del.owner = win.get();
    win->window.delegate = win->del;
    bool placed = false;
    if (at) {
        const NSRect c = NSMakeRect(at->x, main_height() - at->y - rect.size.height, rect.size.width, rect.size.height);
        const NSRect f = [win->window frameRectForContentRect:c];
        if (reachable(f)) {
            [win->window setFrame:f display:NO];
            placed = true;
        }
    }
    if (!placed) {
        [win->window center];
        if (cascade > 0) {
            NSRect f = win->window.frame;
            f.origin.x += 30 * cascade;
            f.origin.y -= 30 * cascade;
            if (reachable(f)) [win->window setFrame:f display:NO];
        }
    }
    return win;
}

void init() {
    [NSApplication sharedApplication];
    // No Dock icon or menu bar of its own: the helper is part of the app the user started.
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    g_activity = [[NSProcessInfo processInfo]
        beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical
                          reason:@"playing a plugin live"];
}

void run() { [NSApp run]; }

void quit() {
    [NSApp stop:nil];
    // stop: takes effect after the next event; this is it.
    NSEvent* e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                   timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
    [NSApp postEvent:e atStart:YES];
}

void post(std::function<void()> f) {
    auto* p = new std::function<void()>(std::move(f));
    dispatch_async_f(dispatch_get_main_queue(), p, [](void* c) {
        std::unique_ptr<std::function<void()>> fn(static_cast<std::function<void()>*>(c));
        (*fn)();
    });
}

}   // namespace hotload::ui

@implementation JHLWindow
- (void)keyDown:(NSEvent*)event {
    const NSEventModifierFlags mods = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                                             NSEventModifierFlagOption | NSEventModifierFlagShift);
    if (event.keyCode == 49 && mods == 0) {   // space
        if (!event.isARepeat && self.owner && self.owner->delegate) self.owner->delegate->window_space_pressed();
        return;
    }
    [super keyDown:event];
}
@end

@implementation JHLWindowDelegate

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.owner && self.owner->delegate) self.owner->delegate->window_close_requested();
    return NO;   // the delegate destroys the window itself, once the plugin's editor is out of it
}

- (NSSize)windowWillResize:(NSWindow*)sender toSize:(NSSize)size {
    if (!self.owner || !self.owner->delegate || self.owner->programmatic) return size;
    const NSRect c = [sender contentRectForFrameRect:NSMakeRect(0, 0, size.width, size.height)];
    int w = static_cast<int>(std::lround(c.size.width)), h = static_cast<int>(std::lround(c.size.height));
    self.owner->delegate->window_constrain(&w, &h);
    return [sender frameRectForContentRect:NSMakeRect(0, 0, std::max(w, 1), std::max(h, 1))].size;
}

- (void)windowDidResize:(NSNotification*)note {
    if (!self.owner || !self.owner->delegate || self.owner->programmatic) return;
    NSWindow* w = note.object;
    const NSRect c = [w contentRectForFrameRect:w.frame];
    self.owner->delegate->window_resized(static_cast<int>(std::lround(c.size.width)),
                                         static_cast<int>(std::lround(c.size.height)));
}

@end
