# bIllust

[日本語](README.ja.md)

A vector drawing app in C on [luna-ui](../luna-ui).
macOS, Windows, Linux, iOS, Android and the web (WASM) are built from one source.

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.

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
| macOS | Startup, drawing, editing, saving over a file, checking the display, random operations (file dialogs untested) |
| Web | In Chrome: drawing, Japanese input, saving and exporting, touch at phone width (opening files untested) |
| Windows | Compiled and linked only (startup untested) |
| iOS | Built for devices and the simulator only (startup untested) |
| Linux | Compiled only (linking and startup untested) |
| Android | Not built (no NDK available) |

The web version runs from the static files in `build/web` alone (about 14 MB). It bundles BIZ UDPGothic and BIZ UDPMincho (SIL Open Font License).

## Features

- Drawing: pen, pencil, blob brush, eraser, scissors, line, rectangle, ellipse, polygon, star; add, delete and convert anchor points
- Fill and stroke: solid colors, linear and radial gradients, dashes, caps, joins, stroke position, arrowheads, opacity, blend modes
- Text: point text, text frames, text on a path, vertical text, conversion to outlines
- Combining: pathfinder, shape builder, clipping masks, compound paths, blends, repeats, offset, simplify, image trace
- Effects: drop shadow, glow, blur
- Organizing: layers, groups, alignment, smart guides, grid, multiple artboards, history

Files are saved as SVG. Information specific to bIllust goes into `data-b-*` attributes. If an SVG contains elements the app cannot handle, it tells you before overwriting the file.
Export (書き出し) writes SVG / PDF / PNG / JPEG with text turned into outlines. Use Save (保存) for files you want to keep editing.

    billust --convert INPUT OUTPUT [SCALE]     # svg svgz png jpg gif bmp → svg pdf png jpg

## Not there yet

3D, meshes, perspective grids, opening `.ai` and PDF files, rulers and guides, autosave and recovery.
Large numbers of fine dashes in a heavily zoomed-out view can take several seconds to draw.

## Files

`app.c` interface and interaction, `doc.c` geometry and document, `draw.c` text and drawing, `file.c` input and output, `il.h` shared declarations, `test.c` tests
