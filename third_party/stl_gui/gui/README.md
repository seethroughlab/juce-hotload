# The GUI base

A general-purpose GUI for apps drawn in their own look: a 2D renderer, geometry and hit-testing, themes, basic
widgets and controls, and a host view. Antiphon Studio uses it. It is MIT-licensed (`LICENSE`), unlike the rest of
this repository, so another app (juce-hotload first) can copy the files it needs and own its copies (ADR-0110).

Rules (checked by `engine/tests/test_gui_base.cpp`):
- Nothing here includes from outside `gui/`: only the standard library, and in `gui/mac/` Apple's frameworks.
  Antiphon's code uses the base (through `ui/gui_base.h`); the base never uses Antiphon's.
- Platform code lives only in `gui/mac/` (the macOS backend). The headers outside it carry no platform types, so
  another backend (Windows) can implement them.
- Every colour comes from the theme: nothing outside `theme.h` draws with a literal colour.
- No code from elsewhere unless its licence is compatible with MIT.

| File | What |
|---|---|
| `renderer_2d.h` | `Renderer2D`: rectangles, lines, arcs, text in a mono and a sans face, clipping, a transform |
| `mac/renderer_2d.mm` | its macOS backend (CoreGraphics, CoreText); `init(theme, size)` loads the theme's faces |
| `view.h` | what an app gives a host view: a `ViewDelegate` (draw; pointer down / drag / up / move / exit; scroll; keys; cursor; animating) and the events, with no platform types |
| `mac/view.h` | `STLGuiView`, the host view on macOS: an `NSView` that owns a renderer in the theme's faces, draws through the delegate and passes it the mouse, trackpad and keys; `imageAtScale:` draws it off the screen |
| `mac/appkit.h` | standard AppKit windows in the theme's look: colours and faces as `NSColor`/`NSFont`, the system font swapped for the theme's, a dark window, a primary button, labels, hints, segmented choices, raised panels, stacks, a selected table row |
| `geometry.h` | `Rect`, `hit()`, and where a point lands in a segmented control, a stepper and a value box |
| `theme.h` | `Theme`: the colours (neutrals; accent, focus, ok, warn, error; six categorical; a note display's and a waveform's), spacing, type ramp, radii and faces. `theme()` is the current one; `set_theme()` installs another at start-up |
| `widgets.h` | panel, card, item box, recess, separator, dock, editor panel, knob, slider, toggle, dropdown field; text fitting |
| `controls.h` | icon button, segmented control, stepper, value box, menu button, hover status |

## Copying files out

Each file needs only the files listed beside it (and the standard library; `mac/` files also Apple's frameworks).
Copy a file with everything it needs, keep `LICENSE` with them, and add `engine/src` (the folder holding `gui/`) to
the include path.

| To use | Copy |
|---|---|
| `theme.h` | (nothing else) |
| `geometry.h` | (nothing else) |
| `renderer_2d.h` | `theme.h`, and a backend: `mac/renderer_2d.mm` |
| `widgets.h` | `geometry.h`, `renderer_2d.h` (and its needs) |
| `controls.h` | `widgets.h` (and its needs) |
| `view.h` | `renderer_2d.h` (and its needs) |
| `mac/view.h`, `mac/view.mm` | `view.h` (and its needs) |
| `mac/appkit.h`, `mac/appkit.mm` | `theme.h`, `widgets.h` (and its needs) |

`test_gui_base` keeps this true: a file here never includes anything outside `gui/`.
