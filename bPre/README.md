# bPre

[日本語](README.ja.md)

A presentation app in C on [luna-ui](../luna-ui). macOS, Windows, Linux, iOS, Android and the web (WASM) are built from one source.

| File | Contents |
|---|---|
| `pre.h`, `pre.c` | The engine: slide model and editing, text layout and drawing, reading and writing PPTX, PDF export |
| `main.c` | Interface and slide show. Slides are drawn with OpenGL; the ribbon, menus and dialogs are luna-ui HTML/CSS |
| `test.c` | Engine tests (`make test`, with ASan / UBSan) |

`../luna-ui` is the library shared by all of bSuite. Use `make UI=PATH` to build with a copy from elsewhere.

## Build

    make            # for this computer (a macOS .app, Linux with GLFW 3, or Windows)
    make run        # macOS: build and open
    make windows    # MinGW-w64, or WINDOWS_CC="zig cc -target x86_64-windows-gnu"
    make web        # Emscripten; make web-run serves it at http://localhost:8000/
    make ios-sim    # Xcode; for a device: make ios IOS_SIGN_IDENTITY=...
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...
    make test

| | Tested |
|---|---|
| macOS | Startup, editing, slide show, saving and exporting, checking the display |
| Web | In Chrome: Japanese input, editing, opening and saving files, slide show, touch at phone width |
| Windows | Compiled and linked only (startup untested) |
| iOS | Built for devices and the simulator only (startup untested) |
| Linux | Compiled only (linking and startup untested) |
| Android | Not built (no NDK available) |

Saved PPTX files were checked by reading them back in bPre and with Quick Look on macOS. PowerPoint and Keynote are untested.

The web version runs from the static files in `build/web` alone (about 14 MB). Browsers do not give access to their fonts, so the build
downloads and bundles BIZ UDPGothic and BIZ UDPMincho (SIL Open Font License). Paste from other apps with Ctrl/Cmd+V. Files are saved as downloads.

## Features

- Slides: 9 layouts, 8 themes (colors and fonts), backgrounds (color, gradient, image), size, reordering, overview, hidden slides, notes, footers and numbers
- Shapes: basic shapes, arrows, stars, callouts, flowchart symbols and more (adjusted with the yellow handles), connectors attached to shapes, pen and highlighter.
  Fill, outline, shadow, rotation, flipping, alignment, even spacing, stacking order, grouping. Positions snap to other shapes and the center of the slide (hold Alt or Ctrl to turn this off)
- Text: font, size, color, highlighter, superscript and subscript, bullets and numbering, line spacing, vertical text, columns, shrink on overflow, links (URLs and slides)
- Tables (merging, rows and columns, styles), 7 kinds of charts (paste from a spreadsheet), images (crop, transparency, replace, alternative text)
- 11 transitions (Morph connects matching shapes), animations (entrance, emphasis, exit, by paragraph, with or after previous, duration and delay)
- Slide show: presenter view (next slide, notes, elapsed time), pen, laser pointer, black / white screen, number + Enter to jump, automatic advance
- Find and replace, undo, zoom, touch, Japanese input
- Export: PPTX, PDF (searchable text, optionally with notes), PNG, outline (TXT). Headings and lists in TXT / Markdown can be turned into slides

Not there: autosave and recovery, video and audio, comments, spell checking, SmartArt editing, emoji (shown as □), presenter view on a separate display (you switch to it on the same screen).
When an opened file contains elements that cannot be saved, the app tells you before overwriting it.

## Command line

    bPre [FILE]
    bPre --convert IN OUT         # input pptx, txt, md; output pptx, pdf, png, txt
    bPre --render IN NAME         # all slides as NAME-01.png …
    bPre --shot OUT.png [FILE]    # save a picture of the window and quit
