# bWord

[日本語](README.ja.md)

A word processor in C on [luna-ui](../luna-ui). macOS, Windows, Linux, iOS, Android and the web (WASM) are built from one source.

| File | Contents |
|---|---|
| `word.h`, `word.c` | The engine: document model and editing, layout (Japanese line-breaking rules, justification, pagination), reading and writing DOCX / RTF / HTML / Markdown / TXT, Pages import, PDF export |
| `main.c` | Interface, autosave and recovery. The page is drawn with OpenGL; the ribbon, menus and dialogs are luna-ui HTML/CSS |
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
| macOS | Startup, editing, saving, checking the display |
| Web | In Chrome: Japanese input, pasting, opening and saving files, touch at phone width |
| Windows | Compiled and linked only (startup untested) |
| iOS | Built for the simulator only (startup untested) |
| Linux | Compiled only (linking and startup untested) |
| Android | Not built (no NDK available) |

The web version runs from the static files in `build/web` alone (about 13 MB). Browsers do not give access to their fonts, so the build
downloads and bundles BIZ UDPGothic and BIZ UDPMincho (SIL Open Font License). Paste from other apps with Ctrl/Cmd+V
(a page may not read the clipboard from a button). Files are saved as downloads.

## Features

The interface is in English or Japanese, whichever your system uses; `LUNA_LANG=en` or `LUNA_LANG=ja` chooses one (texts: `lang.csv`). Labels in parentheses are those of the Japanese interface.

- Text: font, size, bold, italic, underline, strikethrough, superscript and subscript, color, highlighter
- Paragraphs: alignment, line spacing, spacing, indents (adjusted on the ruler), bullets, numbering, page breaks
- Styles: title, headings and more; update a style to match the selection
- Tables: add and delete rows and columns, merge and split, shading, borders, repeated header rows
- Borders around text, paragraphs and cells in many styles; fixed row heights; headers and footers with tables and pictures
- Images, links, footnotes, table of contents, symbols, dates, headers and footers (page numbers)
- Columns (for the whole document, with a line between them), comments (insert, edit, delete, next; saved in DOCX, left out of PDF)
- Tracked changes (Ctrl/Cmd+Shift+E to record; accept, reject, previous, next). Insertion and deletion of text and paragraphs are tracked; changes to formatting and table structure are not.
  Deleting text that someone else inserted keeps both marks. Reject (元に戻す) then returns it to the inserted state, and Reject All (すべて元に戻す) to the state before the insertion.
  DOCX and PDF are saved with the marks, RTF / HTML / Markdown / TXT as if the changes were accepted
- Markdown (.md): headings, emphasis, strikethrough, code, links, images, tables, checklists, numbered and bulleted lists, quotes, footnotes.
  HTML tags, front matter, code language names and images that cannot be loaded stay as written. Line breaks and similar source formatting are normalized.
  Newly added images are embedded in the file (data URI)
- Word 97–2003 import (.doc, .dot): body text, styles, list marks, tables, images, text boxes and shapes, footnotes, headers, character grid.
  Files are saved as .docx. WMF / EMF pictures, comments and encrypted files are not read
- Layout: Japanese punctuation, line grid, line heights and page breaks are set the way Word documents expect. When a font of the document
  is missing, its letter widths are still used, so lines and pages break in nearly the same places
- Apple Pages import (.pages, the format used since 2013): body text, styles, lists, tables, images, links, footnotes, headers, page setup.
  Files are saved in Word format (which Pages can open). Text boxes and freely placed graphics are collected after the body text.
  The format is not public, so some elements may not be read. The `.pages` file itself is never changed
- Automatic formatting while typing: `# ` `## ` `### ` `> ` `- ` `1. ` at the start of a line, `**bold**` and `` `code` ``. Ctrl/Cmd+Z returns to the text as typed
- Author name (on the Review tab, 校閲). It is used for new comments and tracked changes; existing ones keep their names.
  Stored in: macOS / iOS `~/Library/Application Support/bWord/`, Windows `%APPDATA%\bWord\`, Linux `~/.config/bword/`, web `localStorage`
- Autosave and recovery: unsaved changes are backed up every 10 seconds and when you switch to another app or tab, and can be recovered at the next start after a crash.
  The original file is not changed. Backups go to the `recovery` folder next to the author name (IndexedDB of the browser on the web) and are deleted when you save or
  choose Don't Save (保存しない). On a shared computer, note that the web version leaves the contents of closed tabs in the browser
- Paper size, orientation, margins, find and replace, word count, zoom, touch, Japanese input

Not there: mail merge, equations, fields, indexes, columns per section. When an opened file contains elements that cannot be saved,
the app tells you before overwriting it.

## Command line

    bWord [FILE]
    bWord --convert IN OUT        # docx, rtf, html, md, txt; also doc and pages as input and pdf as output
    bWord --shot OUT.png [FILE]   # save a picture of the window and quit
