#include "gui/mac/view.h"

#include "gui/theme.h"

#include <cmath>

namespace stl::gui::mac {

Mods mods(NSEventModifierFlags m) {
    Mods o;
    o.shift = (m & NSEventModifierFlagShift) != 0;
    o.ctrl = (m & NSEventModifierFlagControl) != 0;
    o.alt = (m & NSEventModifierFlagOption) != 0;
    o.cmd = (m & NSEventModifierFlagCommand) != 0;
    return o;
}

KeyEvent key_event(NSEvent* e) {
    KeyEvent k;
    k.mods = mods(e.modifierFlags);
    k.repeat = e.isARepeat;
    switch (e.keyCode) {   // the Mac's virtual key codes for the keys that aren't text
        case 49: k.key = Key::Space; break;
        case 36:
        case 76: k.key = Key::Return; break;   // return, and enter on the number pad
        case 53: k.key = Key::Escape; break;
        case 48: k.key = Key::Tab; break;
        case 51: k.key = Key::Backspace; break;
        case 117: k.key = Key::Delete; break;
        case 123: k.key = Key::Left; break;
        case 124: k.key = Key::Right; break;
        case 125: k.key = Key::Down; break;
        case 126: k.key = Key::Up; break;
        case 115: k.key = Key::Home; break;
        case 119: k.key = Key::End; break;
        case 116: k.key = Key::PageUp; break;
        case 121: k.key = Key::PageDown; break;
        default: k.key = Key::Other; break;
    }
    if (k.key == Key::Space) k.text = " ";
    if (k.key == Key::Other) {
        NSString* c = e.characters;
        // Text, not a control character or a function key's private-use code.
        if (c.length > 0 && [c characterAtIndex:0] >= 0x20 &&
            !([c characterAtIndex:0] >= 0xF700 && [c characterAtIndex:0] <= 0xF8FF)) {
            k.key = Key::Char;
            k.text = c.UTF8String ?: "";
        }
    }
    return k;
}

}  // namespace stl::gui::mac

@implementation STLGuiView {
    stl::gui::Renderer2D renderer_;
    float font_size_;
    NSTimer* timer_;
    NSPoint last_;
}

- (instancetype)initWithFrame:(NSRect)frame delegate:(stl::gui::ViewDelegate*)delegate fontSize:(float)font_size {
    if ((self = [super initWithFrame:frame])) {
        _delegate = delegate;
        font_size_ = font_size;
        renderer_.init(stl::gui::theme(), font_size);
    }
    return self;
}

- (void)dealloc {
    [timer_ invalidate];
}

- (stl::gui::Renderer2D&)renderer {
    return renderer_;
}

- (BOOL)isFlipped {
    return YES;   // y grows down, as Renderer2D expects
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)e {   // a click while another app is in front acts at once
    (void)e;
    return YES;
}

- (void)redraw {
    [self setNeedsDisplay:YES];
}

// Draws again at the display's rate while the delegate is animating; stops when it isn't.
- (void)keepAnimating {
    const bool on = self.delegate && self.delegate->animating() && self.window;
    if (on && !timer_) {
        __weak STLGuiView* weak = self;
        timer_ = [NSTimer timerWithTimeInterval:1.0 / 60.0
                                        repeats:YES
                                          block:^(NSTimer*) { [weak setNeedsDisplay:YES]; }];
        [[NSRunLoop mainRunLoop] addTimer:timer_ forMode:NSRunLoopCommonModes];
    } else if (!on && timer_) {
        [timer_ invalidate];
        timer_ = nil;
    }
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [self keepAnimating];
}

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (!self.delegate) return;
    CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
    const float w = static_cast<float>(self.bounds.size.width), h = static_cast<float>(self.bounds.size.height);
    renderer_.begin((void*)ctx, w, h);
    self.delegate->draw(renderer_, w, h);
    renderer_.end();
    [self keepAnimating];
}

- (NSBitmapImageRep*)imageAtScale:(CGFloat)scale {
    const NSSize size = self.bounds.size;
    NSBitmapImageRep* rep =
        [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                pixelsWide:static_cast<NSInteger>(std::lround(size.width * scale))
                                                pixelsHigh:static_cast<NSInteger>(std::lround(size.height * scale))
                                             bitsPerSample:8
                                           samplesPerPixel:4
                                                  hasAlpha:YES
                                                  isPlanar:NO
                                            colorSpaceName:NSDeviceRGBColorSpace
                                               bytesPerRow:0
                                              bitsPerPixel:0];
    rep.size = size;
    [self cacheDisplayInRect:self.bounds toBitmapImageRep:rep];
    return rep;
}

// --- input ---

- (stl::gui::PointerEvent)pointer:(NSEvent*)e button:(stl::gui::Button)b {
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    last_ = p;
    stl::gui::PointerEvent ev;
    ev.x = static_cast<float>(p.x);
    ev.y = static_cast<float>(p.y);
    ev.button = b;
    ev.clicks = e.type == NSEventTypeMouseMoved ? 0 : static_cast<int>(e.clickCount);
    ev.mods = stl::gui::mac::mods(e.modifierFlags);
    return ev;
}

- (void)after:(bool)changed {
    if (changed) [self setNeedsDisplay:YES];
    [self updateCursor];
    [self keepAnimating];
}

- (void)updateCursor {
    if (!self.delegate) return;
    switch (self.delegate->cursor()) {
        case stl::gui::Cursor::Hand: [[NSCursor pointingHandCursor] set]; break;
        case stl::gui::Cursor::ResizeLeftRight: [[NSCursor resizeLeftRightCursor] set]; break;
        case stl::gui::Cursor::ResizeUpDown: [[NSCursor resizeUpDownCursor] set]; break;
        case stl::gui::Cursor::Text: [[NSCursor IBeamCursor] set]; break;
        default: [[NSCursor arrowCursor] set]; break;
    }
}

- (void)updateTrackingAreas {   // hover, and leaving the view
    [super updateTrackingAreas];
    for (NSTrackingArea* t in self.trackingAreas) [self removeTrackingArea:t];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds
                                                       options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                               NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                         owner:self
                                                      userInfo:nil]];
}

- (void)mouseDown:(NSEvent*)e {
    if (!self.delegate) return;
    // Control-click is a right-click on the Mac.
    const bool right = (e.modifierFlags & NSEventModifierFlagControl) != 0;
    [self after:self.delegate->pointer_down([self pointer:e
                                                   button:right ? stl::gui::Button::Right : stl::gui::Button::Left])];
}
- (void)rightMouseDown:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_down([self pointer:e button:stl::gui::Button::Right])];
}
- (void)otherMouseDown:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_down([self pointer:e button:stl::gui::Button::Middle])];
}
- (void)mouseDragged:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_drag([self pointer:e button:stl::gui::Button::Left])];
}
- (void)rightMouseDragged:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_drag([self pointer:e button:stl::gui::Button::Right])];
}
- (void)mouseUp:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_up([self pointer:e button:stl::gui::Button::Left])];
}
- (void)rightMouseUp:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_up([self pointer:e button:stl::gui::Button::Right])];
}
- (void)mouseMoved:(NSEvent*)e {
    if (self.delegate) [self after:self.delegate->pointer_move([self pointer:e button:stl::gui::Button::Left])];
}
- (void)mouseExited:(NSEvent*)e {
    (void)e;
    if (!self.delegate) return;
    const bool changed = self.delegate->pointer_exit();
    if (changed) [self setNeedsDisplay:YES];
    [[NSCursor arrowCursor] set];
}
- (void)scrollWheel:(NSEvent*)e {
    if (!self.delegate) return;
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    stl::gui::ScrollEvent s;
    s.x = static_cast<float>(p.x);
    s.y = static_cast<float>(p.y);
    s.precise = e.hasPreciseScrollingDeltas;
    // A wheel's deltas are in lines: about 10 points each.
    const CGFloat k = s.precise ? 1.0 : 10.0;
    s.dx = static_cast<float>(e.scrollingDeltaX * k);
    s.dy = static_cast<float>(e.scrollingDeltaY * k);
    s.mods = stl::gui::mac::mods(e.modifierFlags);
    [self after:self.delegate->scroll(s)];
}
- (void)keyDown:(NSEvent*)e {
    if (self.delegate && self.delegate->key_down(stl::gui::mac::key_event(e))) {
        [self setNeedsDisplay:YES];
        [self keepAnimating];
        return;
    }
    [super keyDown:e];
}
@end
