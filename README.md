# bSuite

### Seven editors. One Linux executable. One offline HTML file for the whole suite.

[![License](https://img.shields.io/badge/license-MPL--2.0-5450c4.svg)](#license)
[![Linux](https://img.shields.io/badge/Linux-multicall-172448.svg)](#quick-start)
[![Web](https://img.shields.io/badge/Web-offline%20Wasm-007c85.svg)](#offline-web-apps)
[![Samples](https://img.shields.io/badge/samples-Radio%20Aoi-e54436.svg)](#gallery)

[Quick start](#quick-start) · [Gallery](#gallery) · [Meet the crew](#meet-the-crew) · [Command line](#command-line) · [Web](#offline-web-apps) · [RPM](#rpm) · [日本語のビルド手順](README.ja.md)

<a href="samples/blue-hour.png"><img src="shots/bPhoto.png" width="100%" alt="bPhoto with an anime illustration of Aoi wearing headphones above a sunlit harbor"></a>

<p align="center">
  <a href="samples/aoi.svg"><img src="shots/bIllust.png" width="49%" alt="Aoi’s editable vector portrait in bIllust"></a>
  <a href="samples/blue-hour.bdesign"><img src="shots/bDesign.png" width="49%" alt="A lighthouse poster on the bDesign layout canvas"></a>
</p>

<p align="center"><sub>Actual Linux screenshots. Click an image to open its sample file.</sub></p>

Write the script, draw the artwork, lay out the poster and send it to print. bSuite brings a word processor, spreadsheet, slide editor, vector and photo tools, page layout and PDF editing together in C with [Luna UI](https://github.com/Berry-OS/luna-ui).

On Linux, all seven editors share one copy of the UI engine. Like BusyBox, the program picks an app from its first argument or the name you launch it under. The same executable can open a window, evaluate a spreadsheet formula or export a deck from a shell script.

## Quick start

From the project root, initialize the Luna UI submodule and build the Linux executable.

```sh
git submodule update --init --recursive
make -j8 bsuite
./bsuite --list
./bsuite bIllust samples/aoi.svg
```

You’ll need GCC, GNU Make, binutils, pkg-config, and development files for GLFW 3 and OpenGL. Keep the bundled fonts and bDesign data with the source tree when running a local build.

> [!NOTE]
> **CATS headers** are included in the tarball produced by `make dist-src`. For a Git checkout, use the self-contained `cats/` directory from `luna-shell/luna-apps` containing `cats_pdf.h`, `cats_cairo.h` and `cats_glib.h`. Put it at the project root or pass `SUITE_CATS=/path/to/luna-apps/cats` to `make bsuite`. For individual bPdf builds, set `CATS=/path/to/luna-apps` to its parent directory.

## Gallery

**Radio Aoi** is a fictional island radio station. Its Saturday show, *Blue Hour*, starts with the ferry bell at six. The [sample folder](samples/) follows the show from the first on-air line to the finished poster. Each file opens independently.

| Editor | Open a sample | Try this |
| --- | --- | --- |
| [bPhoto](bPhoto/README.md) | [Blue Hour · PNG](samples/blue-hour.png) | Sample the red scarf with the eyedropper and paint on a new layer. |
| [bIllust](bIllust/README.md) | [Aoi · SVG](samples/aoi.svg) | Select the star on the headphones and change its fill. The portrait uses 113 paths, plus editable shapes. |
| [bDesign](bDesign/README.md) | [Lighthouse poster · BDESIGN](samples/blue-hour.bdesign) | Change the date, move the sunset or edit a color swatch, then export a PDF. |
| [bPdf](bPdf/README.md) | [Print proof · PDF](samples/blue-hour.pdf) | Mark up the proof or combine it with the script using the commands below. |
| [bWord](bWord/README.md) | [The last ferry home · DOCX](samples/ferry.docx) | Read the opening lines and write the first question for the postcard interview. |
| [bSheet](bSheet/README.md) | [Broadcast schedule · XLSX](samples/rundown.xlsx) | Change the interview in D6 from 8 to 11 minutes. Watch the remaining time in F14 drop to −3. |
| [bPre](bPre/README.md) | [On air · PPTX](samples/on-air.pptx) | Present the three slides or replace the listener question on the last one. |

<p align="center">
  <a href="samples/ferry.docx"><img src="shots/bWord.png" width="49%" alt="bWord showing the opening script with timed sound cues"></a>
  <a href="samples/rundown.xlsx"><img src="shots/bSheet.png" width="49%" alt="bSheet tracking elapsed and remaining minutes for ten segments"></a>
  <br>
  <a href="samples/on-air.pptx"><img src="shots/bPre.png" width="49%" alt="bPre with a three-slide presentation for Radio Aoi"></a>
  <a href="samples/blue-hour.pdf"><img src="shots/bPdf.png" width="49%" alt="bPdf displaying the complete red, blue and gold lighthouse poster"></a>
</p>

### Meet the crew

| Morning at the harbor | Night at the observatory |
| --- | --- |
| [![Mugi recording at the fish market with a kitten on her shoulder](samples/mugi.png)](samples/mugi.png) | [![Rin and a snowy owl beside a telescope above the bay](samples/rin.png)](samples/rin.png) |
| **Mugi** takes her recorder down to the docks at dawn. The first sound on today’s tape is a kitten trying to eat the microphone. | **Rin** hosts the late show from the observatory. She leaves the mic open between meteor sightings so listeners can hear the owls. |
| [<img src="samples/mikan.svg" width="180" alt="Mikan the harbor kitten">](samples/mikan.svg) | [<img src="samples/yuki.svg" width="180" alt="Yuki the observatory owl">](samples/yuki.svg) |
| [Mikan · editable SVG](samples/mikan.svg) | [Yuki · editable SVG](samples/yuki.svg) |

Open the portraits in bPhoto. In bIllust, try changing Mikan’s bandana or the star on Yuki’s scarf.

### Koharu at the summer festival

The first firework catches **Koharu** halfway through her report from the harbor. She raises her goldfish fan and lets the crowd take over the broadcast.

<p align="center">
  <a href="samples/koharu.svg"><img src="shots/koharu-vector.png" width="49%" alt="Koharu in a floral yukata with a goldfish fan in bIllust"></a>
  <a href="samples/koharu.png"><img src="shots/koharu-photo.png" width="49%" alt="Koharu under glowing lanterns and fireworks above the bay in bPhoto"></a>
</p>

- [**bIllust · Editable SVG**](samples/koharu.svg) — The portrait uses 569 paths. Change the flowers in Koharu’s hair or give the two goldfish different colors.
- [**bPhoto · Full-resolution PNG**](samples/koharu.png) — Sample the warm light of the lanterns and paint a reflection on the water in a new layer.

### Fuyuka on the last train home

Snow has started to settle on the platform. **Fuyuka** turns the dial until she hears Radio Aoi over the sound of the approaching train.

<p align="center">
  <a href="samples/fuyuka.svg"><img src="shots/fuyuka-vector.png" width="49%" alt="Fuyuka with a camellia in her silver hair and a pocket radio in bIllust"></a>
  <a href="samples/fuyuka.png"><img src="shots/fuyuka-photo.png" width="49%" alt="Fuyuka at a snowy seaside station at sunset in bPhoto"></a>
</p>

- [**bIllust · Editable SVG**](samples/fuyuka.svg) — Recolor the scarf, move the lighthouse or change the tuning dial on the radio.
- [**bPhoto · Full-resolution PNG**](samples/fuyuka.png) — Pick up the glow from the platform lamp and brush it onto the snow.

## Command line

**Make a two-page press kit.** Export the poster and script, then merge the two PDFs without opening a window. [See the finished PDF](samples/press-kit.pdf).

```sh
./bsuite bDesign --pdf poster.pdf samples/blue-hour.bdesign
./bsuite bWord --convert samples/ferry.docx script.pdf
./bsuite bPdf merge -o press-kit.pdf poster.pdf script.pdf
```

**Check the running time and render the artwork.**

```sh
./bsuite bSheet --eval 'SUM(D5:D14)' samples/rundown.xlsx   # 60
./bsuite bIllust --convert samples/aoi.svg portrait.png
./bsuite bPre --render samples/on-air.pptx slide           # slide-01.png … slide-03.png
./bsuite bPdf list
```

## Offline web apps

With Emscripten and Python 3 available, run `make -j4 html` to build **`build/web/bSuite.html`**. The first build downloads Japanese fonts. Copy just this HTML file to take all seven editors offline. Shared fonts are stored once, and the browser unpacks only the selected app.

Open the file to choose an editor. Use the browser’s Back button to return to the launcher after saving your work. For direct access, open `bSuite.html?app=bWord` or rename the file to `bWord.html`. All seven app names work, regardless of case.

For separate downloads, run `make -j4 wasm`. Each app packs its JavaScript, WebAssembly and assets into one compressed HTML file.

Open `bWord/build/web/bWord.html` directly in a modern browser, or copy just that file to another computer. The other six apps use the same naming pattern. No local web server is required.

## RPM

Install `rpm-build`, `desktop-file-utils` and `shared-mime-info` alongside the Linux build dependencies, then run `make rpm`. The resulting RPM appears in the project root. It installs one executable, launch links such as `bWord` and `bword`, seven desktop entries, fonts and layout resources.

### Linux file associations

After installation, right-click a document and choose **Open With**. The [desktop entries](platform/linux/) register the formats each editor can open. For example, SVG opens with bIllust, DOCX with bWord, XLSX with bSheet and PPTX with bPre. Both bPhoto and bIllust accept PNG files. The package also registers `.bdesign` layouts and `.bph` layered images. It leaves existing user defaults alone.

To set a personal default, use your file manager or run a command such as `xdg-mime default bphoto.desktop image/png`. Check it with `xdg-mime query default image/png`.

| Make target | Output |
| --- | --- |
| `make check-desktop` | Validate the launchers and build temporary MIME and application databases |
| `make -j4 native` | Separate native builds for the current host |
| `make check-bsuite` | Smoke tests for the Linux multicall binary |
| `make dist-src` | Source archive with Luna UI and CATS headers |
| `make srpm` | Source RPM |

## License

bSuite source code is licensed under the [Mozilla Public License 2.0](https://www.mozilla.org/MPL/2.0/). See the [bDesign asset notices](bDesign/data/LICENSE.txt) and the font notes in `luna-ui/fonts/README.md` for bundled resources.

The Radio Aoi examples were created for this gallery. The PNG portraits were generated with AI. The SVG illustrations are separate drawings built from paths and shapes.
