# bEpub

[日本語](README.ja.md)

An EPUB reader written in C with [luna-ui](../luna-ui). macOS, Windows, Linux, the web (WASM), iOS and Android are built from the same source.

Books are not converted to PDF or anything else. Opening one reads its package and contents only, and a chapter is set when it is shown. A book of 1,583 files with 1,581 entries in its contents opens in a few milliseconds.

## Features

- **Vertical and horizontal text**: as the book says, or your choice for any book. Ruby, tate-chu-yoko, emphasis dots, line breaking rules, compressed brackets and hanging punctuation
- **Contents**: click an entry to go there. The list opens at the chapter you are in, and Back returns to where you were
- **Search** through the whole book, with a list of the places. Case, width and the kind of kana make no difference
- **Selecting and copying**: drag over the text (touch: press and hold). Tables are copied with tabs, so they can be pasted into a spreadsheet
- **Markers and notes**: four colours and a note for any passage, with a list to go to them
- **Tables, formulas and drawings**: ruled tables (merged cells, vertical text too), MathML and SVG
- **Fonts of the book**: embedded TTF, OTF and WOFF fonts, also with the standard obfuscation; rare characters show as well
- **Sound and film**: a click opens them in the player of the system (the web version plays them in the page)
- **Bookmarks** and **Continue reading**: the place, bookmarks, notes and settings are remembered. Another letter size does not move the place
- **Layout**: letter size, line spacing, margins, Mincho, Gothic or the book's own, one page or two, readings on or off, white / sepia / gray / black
- **Fixed-layout books** such as comics show the cover alone and then spreads

## Controls

| Control | |
|---|---|
| Click the left or right half, swipe, wheel | Turn the page |
| ← → | Towards that side (← is the next page in a vertical book) |
| Space, PageDown, ↓ / Shift+Space, PageUp, ↑ | Next / previous |
| Home / End, drag the line at the bottom | Beginning / end, anywhere in the book |
| Drag, press and hold, right click | Select text; the buttons copy, mark, add a note or search |
| Ctrl+C / Ctrl+A | Copy the selection / select the chapter |
| Click a marked passage | Read or edit its note, change its colour, delete it |
| T / F or Ctrl+F / B | Contents / search / add or remove a bookmark |
| Enter / Shift+Enter in the search box | Next / previous place |
| V / D / S | Vertical or horizontal / dark / layout settings |
| + / − | Letter size |
| Backspace | Back to where you were before a jump |
| Ctrl+O / F11 / Esc | Open / full screen / close |

## Without a window

```sh
bepub --toc BOOK.epub             # the contents
bepub --text BOOK.epub OUT.txt    # the text
bepub --shot OUT.png BOOK.epub    # a picture of the window; EP_UI is described at script in main.c
```

## Limits

- Books protected by DRM cannot be opened
- Scripts (JavaScript) in a book are not run
- WOFF2 fonts are not read; Mincho or Gothic takes their place. A table within a table becomes lines of text
- Sound and film cannot be played on iOS and Android. Those that are not in the book but on the internet are not opened
- Text of fixed-layout books such as comics cannot be selected

## Files

| File | |
|---|---|
| `main.c` | The window and its controls |
| `book.c` `book.h` | Reading EPUB, CSS, typesetting, drawing pages |
| `lang.csv` | Translations of the interface |
| `test.c` | Tests of `book.c`: `make test` (with ASan and UBSan) |

`make` builds for this computer; `make windows`, `make web`, `make macos`, `make ios` and `make android` for the others.

## What was checked

| Target | Builds | Runs |
|---|---|---|
| Linux (x64) | ✓ | ✓ Three real books on a virtual display: contents, search, bookmarks, settings, clicks, resuming. Tables, formulas, fonts, selecting, notes and starting a sound with a book made for the test |
| Windows (x64) | ✓ MinGW-w64 | not tested |
| Web | ✓ | Only opening a book, in Chrome |
| macOS, iOS, Android | not tested | not tested |
