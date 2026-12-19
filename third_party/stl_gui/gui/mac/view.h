#pragma once
// The GUI base's host view on macOS (see gui/README.md, gui/view.h): an NSView that owns a Renderer2D in the current
// theme's faces, draws through a ViewDelegate, and passes it the mouse, trackpad and keys as gui/view.h's events. Put
// it in any NSWindow (as its content view, or beside other views). ObjC++ only.
#import <Cocoa/Cocoa.h>

#include "gui/renderer_2d.h"
#include "gui/view.h"

@interface STLGuiView : NSView
// `delegate` is not owned and must outlive the view (or be cleared first). `font_size`: the renderer's base size.
- (instancetype)initWithFrame:(NSRect)frame delegate:(stl::gui::ViewDelegate*)delegate fontSize:(float)font_size;
@property(nonatomic, assign) stl::gui::ViewDelegate* delegate;
// Draw again soon (after the app's state changed).
- (void)redraw;
// The renderer, for measuring text outside a draw (it has the theme's faces once the view exists).
- (stl::gui::Renderer2D&)renderer;
// Draw the view into an image of its size at `scale` (2 for Retina), off the screen: for tests and screenshots.
- (NSBitmapImageRep*)imageAtScale:(CGFloat)scale;
@end

namespace stl::gui::mac {
// The event as the base's (exposed for tests): the key, and the modifiers.
KeyEvent key_event(NSEvent* e);
Mods mods(NSEventModifierFlags flags);
}  // namespace stl::gui::mac
