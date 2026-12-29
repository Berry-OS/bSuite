# bPhoto

[日本語](README.ja.md)

An image editor in C on [luna-ui](../luna-ui). macOS / Windows / Linux / web (WASM) / iOS / Android are built from the same source.

## Files

| File | Contents |
|---|---|
| `app.c` | Interface, tool interaction, dialogs, entry points for each OS |
| `photo.c` | All image processing: layers and compositing, history, selections, adjustments, filters, painting, transforms, text, files |
| `ph.h` | The contract between the two |
| `test.c` | Tests of `photo.c` |

## Features

The interface is in English or Japanese, whichever your system uses; `LUNA_LANG=en` or `LUNA_LANG=ja` chooses one (texts: `lang.csv`). Menu names in parentheses are those of the Japanese interface.

- **Layers**: 27 blend modes plus Pass Through for groups, opacity, groups, clipping, masks, locks, 5 effects (shadow, glow, inner shadow, color, stroke)
- **Adjustment layers**: levels, curves, hue/saturation, color balance, black and white, exposure and more. The values can be changed later
- **Selections**: rectangle, ellipse, lasso, polygon, magic wand, color range; feather, expand, contract, border, smooth
- **Painting and retouching**: brush, pencil, eraser, clone stamp, healing brush, spot healing, blur, sharpen, smudge, dodge, burn, sponge, fill, 5 kinds of gradients. Supports pen pressure
- **Paths and shapes**: draw curves with the pen, then turn them into a selection, fill them or stroke them with a brush. The fill and stroke of shapes (7 figures and the pen) can be changed later. Shapes can also be made from selections and text
- **Smart objects**: repeated transforms do not degrade the image. Edit the contents in a separate tab; saving updates the original image. Placed images come in this way too
- **Actions**: record a series of operations and play it back, on all open images at once if you like. Brush strokes, text input and pen editing are not recorded
- **Color profiles**: File (ファイル) → RGB Export Profile (RGB 書き出しプロファイル) offers sRGB, Display P3, Adobe RGB and ProPhoto RGB. The setting applies to PNG, JPEG and RGB TIFF in all tabs until you quit the app
- **Autosave**: unsaved changes are backed up about every 15 seconds and can be recovered at the next start after a crash. The original file is not touched
- **Text**: Japanese input, typefaces, bold, italic, line spacing, letter spacing, alignment. Text stays editable
- **Transforms**: scale, rotate, free distort (perspective), crop, image size, canvas size, rotate and flip the image
- **Filters**: blur, sharpen, noise, stylize, pixelate, distort, render and others, with a live preview as you change the settings
- **Also**: several images in tabs, history, histogram, two-finger pan and zoom

Files:

| Format | Read | Write | |
|---|---|---|---|
| `.bph` | ✓ | ✓ | bPhoto's own format. Keeps everything |
| `.psd` | ✓ | ✓ | Shapes stay paths. Text, effects, smart objects and shape strokes become pixels. You are told what will be lost before saving |
| `.psb` | ✓ | | |
| `.png` `.jpg` `.bmp` `.tga` | ✓ | ✓ | A single image |
| `.gif` | ✓ | | The first frame |
| `.tif` `.tiff` | ✓ | ✓ | Saved as a flattened image. CMYK is written on a white background |
| `.dng` `.cr2` `.nef` `.arw` `.pef` | ✓ | | RAW is developed automatically and opened as 16-bit RGB. Some cameras and compression methods cannot be read |

Image (イメージ) → Color Mode (カラーモード) switches between 8-bit RGB, 16-bit RGB and 8-bit CMYK. The conversion can be undone. To export 16-bit RGB with its full tonal range, use PNG or TIFF.

Old BPH1 files can be read. Saving turns them into BPH2, which the old version cannot open. Save under another name if you still need the file in the old version.

## Build

```
make            # for the current OS
make run        # build and start on macOS
make windows    # MinGW-w64; WINDOWS_CC="zig cc -target x86_64-windows-gnu" works too
make linux      # GLFW 3
make web        # Emscripten; make web-run serves it at http://localhost:8000/
make ios-sim    # or make ios IOS_SIGN_IDENTITY=…
make android    # ANDROID_SDK_ROOT and ANDROID_NDK_ROOT
make test       # tests with ASan and UBSan
```

The web build downloads the Japanese typefaces (BIZ UD, SIL OFL) the first time.

Converting without a window: `bphoto --convert INPUT OUTPUT`

Checking the interface: `PH_UI="tool-10;%200,200,900,500" bphoto --shot screen.png image` (the syntax of the steps is in `script` in `app.c`)

## Main keys

⌘ on macOS, Ctrl elsewhere.

| Key | |
|---|---|
| V M L W C I | Move, selection, lasso, magic wand, crop, eyedropper |
| B E S J | Brush (Shift+B for the pencil), eraser, stamp, healing |
| P A | Pen, path selection. Enter finishes drawing, Delete removes a point, Alt switches between corners and curves |
| K G R O T U | Fill, gradient, blur, dodge, text, shapes |
| Shift + a key above | Next tool of the same family |
| Space, H / Z | Hand / zoom |
| [ ] / Shift + [ ] | Brush size / hardness |
| 1 … 0 | Brush opacity |
| X / D | Swap foreground and background colors / default colors |
| Ctrl+T / Ctrl+J / Ctrl+G | Free transform / duplicate / group |
| Tab | Hide the panels |

## Tested

| Target | Build | Operation |
|---|---|---|
| macOS (arm64) | ✓ | ✓ Painting, text, transforms, adjustments, saving, reloading, pen, shapes, smart objects, actions and recovery after a forced quit, all checked on screen |
| Web | ✓ | ✓ In Chrome: painting, Japanese input, dropping files, touch, saving (download) and recovery after a forced quit |
| Windows (x64) | ✓ zig cc | Untested |
| iOS simulator | ✓ | Untested (nothing to run it on) |
| Linux (x64) | Compiled only | Untested, not linked either |
| Android | Untested (no NDK) | Untested |

- The tests run with ASan / UBSan and cover compositing, selections, tools, files, random sequences of operations (undo, saving and reloading must match) and damaged files.
- The PSD files it writes open in psd-tools and in `sips` on macOS. 26 blend modes (all but Dissolve) were compared with the compositing of psd-tools; 24 of them differ by at most 4 out of 255 levels. Darker Color differs by up to 21. Hard Mix differs only for pixels whose sum is exactly 255 (bPhoto follows the definition that turns 255 and above into 255).
- Color profile conversion is within 2 of `sips` on macOS for Display P3, Adobe RGB, ProPhoto and gray PNGs. CMYK PSDs differ by 1 on average and 15 at most.
