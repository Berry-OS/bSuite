# bSheet

A spreadsheet in C on [luna-ui](../luna-ui), for macOS, Windows, Linux, iOS, Android and the web.

| File | |
|---|---|
| `sheet.h`, `sheet.c` | the engine: cells, undo, number formats, formulas (~250 functions), XLSX / CSV / TSV / Markdown. libc only |
| `main.c` | the app: grid, formula bar and charts in OpenGL; ribbon, menus and dialogs in luna-ui HTML/CSS; command line |
| `test.c` | engine tests (`make test`) |

## Build

The apps in bSuite share `../luna-ui`. Use `make UI=PATH` to select another location.

    make            # this computer: macOS .app, Linux (needs GLFW 3) or Windows
    make run        # macOS: build and open
    make windows    # MinGW-w64, or WINDOWS_CC="zig cc -target x86_64-windows-gnu"
    make web        # Emscripten; make web-run serves it at http://localhost:8000/
    make ios-sim    # Xcode; `make ios IOS_SIGN_IDENTITY=...` for a device
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...

Tried so far: macOS and web (run; web in Chrome), Windows (compiled and linked, not run). Linux, iOS and Android have
not been built yet.

The web version is four static files (7 MB) in `build/web` for any HTTP server. Browsers lend no fonts, so the build
downloads BIZ UDPGothic (SIL Open Font License) once and packs it; `make web WEB_CJK_FONT=` leaves Japanese out. Files are
opened from the computer and saved as downloads. Text copied in other programs arrives with Ctrl/Cmd+V only, because a
page may not read the clipboard for the Paste button.

## Features

- Formulas with autocomplete, argument help, coloured references, pointing with mouse and arrow keys, F4, names,
  other sheets, dynamic arrays (`FILTER`, `SORT`, `SEQUENCE`...), `LET` and `LAMBDA`
- Fonts, colours, borders, merged cells, wrapping, number formats, table styles, format painter
- Conditional formats: rules, top/bottom, duplicates, formulas, data bars, colour scales, icons
- Sort, filter, remove duplicates, fill handle, find and replace, paste special, frozen panes, hidden rows and columns
- Charts: column, stacked, bar, line, area, pie, doughnut, scatter
- Tables with banding, a total row, automatic growth and references such as `Table1[Total]`
- Pivot tables: rows, columns, values, filters, subtotals, refresh
- Comments, links, pictures (PNG, JPEG), data validation with lists, limits, formulas and messages
- Several selections at once (Ctrl/Cmd+click) for formatting, clearing and the figures in the status bar
- Page setup, print area, repeated rows, PDF export with real text, printing
- Sheet protection with a password as in Excel; cells can be left unlocked and single actions allowed
- Markdown: opens `.md` files, exports the workbook, copies cells as a Markdown table and pastes such tables as cells
- [Marp](https://marp.app) slides: File > Export as Marp slides writes one self-contained `.marp.md` with tables split over
  slides and charts as pictures; opening a deck (`marp: true`) gives one sheet per slide
- Opens workbooks of Excel 97–2003 (`.xls`): values, formulas, formats, names, conditional formats, validation, comments,
  links, pictures and page setup. They are saved as `.xlsx`
- Prints on whole dots of a 600 dpi printer, like other spreadsheet programs: column and row sizes, borders, manual page
  breaks, text that runs over the last column, shrink to fit. Letters keep the widths of the font a cell asks for, also when it is not installed
- Text in several looks inside a cell, turned and vertical text, evenly spread text, all border styles and diagonals, headers and footers
- Rows without a height of their own grow with their text when a workbook is opened
- Undo for everything, light and dark, touch, English and Japanese (`lang.csv`; `LUNA_LANG=ja` or `--lang ja` chooses one)

Limits:

- `.xls` files are not written. Their macros, charts and shapes are left out; files with a password and those of Excel 95
  or older do not open.
- Macros are not run. The VBA project of an `.xlsm` file is kept when the file is saved as `.xlsm`.
- Pivot tables are saved as plain cells for other programs; only bSheet can refresh them after opening the file again.
- Printing makes a PDF and opens it in the PDF viewer of the system, or in the print dialog of the browser.
- Markdown and Marp files are imported, not edited in place: saving asks for a new file. Pictures that are links, themes
  and layout directives of a deck are not taken over. On slides a table ends after 120 rows and says how many are left.
- `--convert` has no window to draw in, so charts become small tables in Markdown files.
- Workbooks whose first font is Japanese are printed with the column and row sizes that font has on paper (a little smaller than on the screen; how much depends on the font). The font is kept when the file is saved.
- Of `.xls` files, pattern fills become plain, and diagonal lines, turned text and headers are not read.
- Not there: slicers, shapes, other chart kinds, links to other workbooks. When a file contains parts
  that would be lost, the app says so before saving over it.

## Command line

    bSheet [FILE] [--sample sales|budget] [--dark] [--lang en|ja]
    bSheet --eval '=SUM(SEQUENCE(10))' [FILE]
    bSheet --cat FILE [SHEET]
    bSheet --convert IN OUT        # xlsx, xls (IN only), csv, tsv, pdf (all sheets as they print), md, marp.md
    bSheet --shot OUT.png          # draw, save a picture, quit
