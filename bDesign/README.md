# bDesign

[日本語](README.ja.md)

A page layout app in C on [luna-ui](../luna-ui). Linux, Windows, macOS, iOS, Android and the web (WASM) are built from one source.

| File | Contents |
|---|---|
| `bd.h`, `bd_core.c` | The engine: document model, fonts, typesetting, drawing, tables, color management (ICC), and PDF, PDF/X, PNG and IDML input and output (independent of the UI) |
| `bdesign.c` | Editing commands, tools and canvas, the luna-ui interface, startup and command line |
| `index.html` | The page of the web version |
| `data/` | Bundled fonts and hyphenation dictionary (licenses in `data/LICENSE.txt`) |

## Build

    make            # for this computer (Linux needs GLFW 3)
    make windows    # MinGW-w64; WINCC=... for another compiler
    make macos      # make run builds and opens it
    make ios-sim    # for a device: make ios IOS_SIGN_IDENTITY=...
    make web        # Emscripten; runs from the single file build/web/bDesign.html
    make android ANDROID_SDK_ROOT=...   # needs the NDK, and JDK 17 or later for signing
    make test       # tests without a window

| | Tested |
|---|---|
| Linux | Under Xvfb: mouse and keyboard operation (including editing tables and ruby), placing images, saving, opening IDML, checking the display. No ASan / UBSan reports |
| Web | In Chrome: Japanese input, pasting, opening and saving files, PDF, PDF/X and IDML export, pasting tables, touch at phone width |
| Windows | Under Wine: startup, display, PDF export, Japanese file names. Tables and IDML checked without a window (PNG output matches Linux). Not tested on real Windows |
| Android | Built up to an unsigned APK (signing and startup untested, as no JDK was available) |
| macOS / iOS | Not built (no Mac available) |

## Features

- Pages: spreads, right-to-left binding, parent pages (page numbers and other shared elements), bleed, column guides; add, duplicate and reorder pages
- Text: linked text frames, paragraph-level line breaking (Knuth–Plass), English hyphenation, Japanese line-breaking rules, vertical text, ruby (per character or group), ligatures (OpenType `liga`), drop caps, lists, baseline grid, paragraph rules, text wrap
- Tables: insert and delete rows and columns, merge cells, borders, fills, header rows, alternating colors, dragging borders, Tab navigation, placing CSV / TSV, pasting from spreadsheets, converting to and from text
- Styles: paragraph and character styles (apply, redefine, rename)
- Shapes and images: rectangle, ellipse, polygon, line, pen, corner shapes, dashes, opacity, shadow, rotation, alignment, groups, layers, image frames (PNG / JPEG / BMP / GIF / TGA / PSD)
- Color: CMYK / RGB swatches, linear and radial gradients. Load a print ICC profile (CMYK) into the document to display and convert with its colors. RGB profiles embedded in images and CMYK JPEGs are supported too
- Export: PDF (embedded fonts, crop marks, bleed, searchable and copyable text), PDF/X-4, PDF/X-1a:2003, RGB to CMYK conversion, PNG
- Exchange with InDesign: IDML import and export (for InDesign CS6 or later)
- Find and replace, live checks for overset text, low-resolution images and missing fonts, undo and redo, Japanese / English interface (View menu)

Press F1 for the list of shortcuts. Two fingers zoom and scroll, and holding Space gives you the hand tool.

## Command line

Every menu operation is a named command that also runs without a window. `bdesign --commands` lists them.

    bdesign --pdf out.pdf book.bdesign
    bdesign -c 'doc.icc path="JapanColor2011Coated.icc"' -c 'export.pdf path="out.pdf" x=4 bleed=1 marks=1' book.bdesign   # x=1 is PDF/X-1a, cmyk=1 converts RGB
    bdesign -c 'export.idml path="book.idml"' book.bdesign
    bdesign -c 'file.new w=400 h=300' -c 'item.add shape=rect x=20 y=20 w=100 h=60' -c 'file.save path="a.bdesign"'

## Limitations

- INDD is a closed format and cannot be read or written. Export to IDML from InDesign first, then open that.
- IDML was tested by importing public samples (8 files written by InDesign CS5.5–2020) and by exporting and reading back. **Exported files have not been opened in InDesign itself.** Footnotes, blend modes, text on a path, nested objects, rotated images, and PDF / EPS / TIFF images are not reproduced (you are told on import). Font weights are reduced to regular and bold.
- A table lives in one frame and does not flow across pages. Cells cannot contain tables or images.
- PDF/X files are written with the required entries but have not been checked with external tools such as Acrobat Preflight. Without a loaded profile, a built-in generic CMYK is used. It does not represent any particular printing condition, so use the profile your printer specifies when submitting files. PDF/X-1a cannot export pages with transparency (use PDF/X-4). Spot colors become ordinary CMYK / RGB.
- Ligatures are limited to `liga` substitution. Alternate glyphs and discretionary ligatures (`dlig`) cannot be selected.
- The web version saves files as downloads.
