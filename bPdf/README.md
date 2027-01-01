# bPdf

[日本語](README.ja.md)

A PDF toolbox, viewer and editor. Written in nothing but C and [luna-ui](../luna-ui), it runs on macOS / Windows / Linux / iOS / Android and in the browser (WebAssembly).
All processing happens on your device. There is no networking code, and the web version also blocks outgoing requests with a CSP.

- **68 tools**: merge, split, reorder, N-up, booklet, page numbers, watermark, stamp, redaction, form filling, conversion to and from images / text / Markdown / EPUB and more, compression, repair, AES-256 encryption and so on. `build/bpdf-cli list` shows them all
- **Editor**: viewing, search, copying text, highlights, shapes, pen, text, images / signatures; rotate, move, duplicate and delete pages; undo
- **Workflows**: chain tools and run them in one go. The steps can be saved as text (passwords are not saved)
- Japanese / English, light / dark, phone-width layout and touch

## Selecting and copying text

Drag over text with the hand tool, which is the one that is active at first; a drag beside the text scrolls. Double-click selects a word, triple-click a line, Shift+click extends the selection, and a drag beyond the edge goes on to the next pages. Ctrl+A selects the text of the whole document and Ctrl+C copies it (⌘ on a Mac). The right button opens a menu to copy the selection, all text or the page, and to highlight, underline or strike out what is selected. On a touch screen, press and hold. Scans contain no text to select.

## Filling in PDF forms

Open a PDF in the editor and click a pale purple field with the hand tool. Type in place, then press Enter or click outside the field to confirm. In multi-line fields, Enter starts a new line and Ctrl+Enter (⌘+Enter on a Mac) confirms. Esc discards the change. Tab and Shift+Tab move between the text and choice fields on the same page. Click to set checkboxes, radio buttons and choices. Save writes what you entered into the PDF. The pale purple markers are not saved.

This works with AcroForm text fields, checkboxes, radio buttons and single-choice fields. For PDFs without form fields, such as scanned forms, use “Add text”.

## EPUB

- **EPUB to PDF**: the parts of an EPUB 2 / 3 in reading order, the table of contents (nav / NCX) as bookmarks, and the title, author and language as document information. Covers, ruby (the readings are left out of the text) and file names with `%20` and the like work
- **PDF to EPUB**: reflowable text split into paragraphs and headings, or each page as a picture in a fixed layout (also right to left). The contents come from the bookmarks, or from large headings when there are none. A PDF without text becomes pictures by itself
- An EPUB opened in the editor is converted to a PDF and shown; saving writes a PDF. To just read a book, use [bEpub](../bEpub/README.md), which does not convert it

## Build

| | |
|---|---|
| `make` | `build/bPdf.app` on macOS, `build/bpdf` on Linux (needs GLFW 3 and OpenGL) |
| `make web` / `make serve` | `build/web` (needs Emscripten; downloads Noto Sans JP the first time) |
| `make win` | `build/win/bpdf.exe` (MinGW-w64, or `WIN_CC="zig cc -target x86_64-windows-gnu"`) |
| `make ios` | `build/ios/bPdf.app` (needs Xcode) |
| `make android` | `build/android/bPdf.apk` (needs the SDK, NDK and a JDK; Android 9 or later) |
| `make cli` / `make test` | Command line version / tests of every tool |

On Linux, file dialogs use zenity or kdialog. Without them you can still open files by dropping them on the window.

## Command line

Run the same executable as the GUI with the name of a tool.

```sh
bpdf merge -o all.pdf a.pdf b.pdf
bpdf help watermark
bpdf watermark text="Confidential" -o out.pdf in.pdf
bpdf workflow -o outdir steps.txt *.pdf     # one tool per line: compress / encrypt user=x again=x
```

## Files

| | |
|---|---|
| `bpdf_core.c` / `.h` | The engine and the tool table `bp_tools[]`. A line added there shows up in the GUI, the CLI and workflows |
| `bpdf.c` | Interface, file handling for each OS, command line |
| `web.html` | The page of the web version |
| `thirdparty/cats/` | PDF, SVG, image and font handling (cats-codec). To try a copy from elsewhere: `make CATS=/path/to/luna-apps` |
| `Makefile` | The build. Also generates Info.plist and other supporting files |
| `test.sh` | Tests |

## What it cannot do

OCR, PDF/A conversion, turning text into outlines, creating new forms, linearization, HEIC / WebP / DjVu / XPS / MOBI / RTF.
The style sheets and vertical writing of EPUBs are not reproduced. EPUBs protected by DRM cannot be read.
Conversion to and from Office formats focuses on text and tables and does not reproduce the layout. JPEG 2000 / JBIG2 / CCITT images cannot be displayed.

## License

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0. Noto Sans JP, Inter and Fira Code, which are included in the web version, are under the SIL Open Font License.
