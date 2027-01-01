# bSuite

### Nine editors and a reader. One Linux executable. One offline HTML page for the whole suite.

[![License](https://img.shields.io/badge/license-MPL--2.0-5450c4.svg)](#license)
[![Linux](https://img.shields.io/badge/Linux-multicall-172448.svg)](#quick-start)
[![Web](https://img.shields.io/badge/Web-offline%20Wasm-007c85.svg)](#offline-web-apps)
[![Samples](https://img.shields.io/badge/samples-Radio%20Aoi-e54436.svg)](#gallery)

[Quick start](#quick-start) · [Gallery](#gallery) · [3D](#from-a-dimension-to-an-animation) · [Meet the crew](#meet-the-crew) · [Command line](#command-line) · [Web](#offline-web-apps) · [RPM](#rpm) · [日本語のビルド手順](README.ja.md)

<a href="samples/blue-hour.png"><img src="shots/bPhoto.png" width="100%" alt="bPhoto with an anime illustration of Aoi wearing headphones above a sunlit harbor"></a>

<p align="center">
  <a href="samples/aoi.svg"><img src="shots/bIllust.png" width="49%" alt="Aoi’s editable vector portrait in bIllust"></a>
  <a href="samples/blue-hour.bdesign"><img src="shots/bDesign.png" width="49%" alt="A lighthouse poster on the bDesign layout canvas"></a>
</p>

<p align="center"><sub>Actual Linux screenshots. Click an image to open its sample file.</sub></p>

Write the script, draw the artwork, lay out the poster and send it to print. Then design a part, or model a scene and animate it. bSuite brings a word processor, spreadsheet, slide editor, vector and photo tools, page layout, PDF editing, 3D CAD and 3D animation together in C with [Luna UI](https://github.com/Berry-OS/luna-ui).

On Linux, all ten apps share one copy of the UI engine. Like BusyBox, the program picks an app from its first argument or the name you launch it under. The same executable can open a window, evaluate a spreadsheet formula or export a deck from a shell script.

## Install

Linux (x86_64, glibc 2.28 or later) and macOS 11 or later:

```sh
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash
```

This installs the latest [release](https://github.com/Berry-OS/bSuite/releases) for your account: commands such as `bword` in `~/.local/bin`, menu entries on Linux, and the apps in `~/Applications` on macOS. Run the same command to update. Add options after `bash -s --`:

```sh
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | sudo bash                    # for all users: /usr/local, /Applications
curl -fsSL https://raw.githubusercontent.com/Berry-OS/bSuite/master/install.sh | bash -s -- --uninstall
```

On Windows, download the zip from the releases page and extract it.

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
> **CATS headers** used by bPdf are bundled in [`bPdf/thirdparty/cats/`](bPdf/thirdparty/cats/), so no extra checkout is needed.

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
| [bCad](bCad/README.md) | [Bearing block · BCAD](samples/bearing-block.bcad) | Open the parameters and change 幅 (width) from 80 to 110 mm. The holes, ribs and rounded corners follow. |
| [b3D](b3D/README.md) | [Two friends · Python](samples/friends.py) | Run `b3d --python samples/friends.py --save friends.b3d`, open the result and press the space bar: one of them waves. |
| [bPre](bPre/README.md) | [On air · PPTX](samples/on-air.pptx) | Present the three slides or replace the listener question on the last one. |

<p align="center">
  <a href="samples/ferry.docx"><img src="shots/bWord.png" width="49%" alt="bWord showing the opening script with timed sound cues"></a>
  <a href="samples/rundown.xlsx"><img src="shots/bSheet.png" width="49%" alt="bSheet tracking elapsed and remaining minutes for ten segments"></a>
  <br>
  <a href="samples/on-air.pptx"><img src="shots/bPre.png" width="49%" alt="bPre with a three-slide presentation for Radio Aoi"></a>
  <a href="samples/blue-hour.pdf"><img src="shots/bPdf.png" width="49%" alt="bPdf displaying the complete red, blue and gold lighthouse poster"></a>
  <br>
  <a href="samples/bearing-block.bcad"><img src="shots/bCad.png" width="49%" alt="bCad with a bearing block, its model tree and the row of modelling steps"></a>
  <a href="samples/friends.py"><img src="shots/b3D.png" width="49%" alt="b3D with two little people on an island seen through the camera"></a>
</p>

### Paperwork for the festival

Even a summer festival needs a quote and a newsletter. Both files below come straight out of `--convert`, with no window opened.

<p align="center">
  <a href="samples/festival-quote.xlsx"><img src="shots/print-quote.png" width="49%" alt="A Japanese quote printed by bSheet, with evenly spread headings, vertical group labels and dotted, dash-dot and double borders"></a>
  <a href="samples/newsletter.docx"><img src="shots/print-newsletter.png" width="49%" alt="A Japanese newsletter printed by bWord, with a table in its header, a boxed phrase, a picture and a programme"></a>
</p>

- [**bSheet · Quote**](samples/festival-quote.xlsx) — Era dates, text in several looks inside one cell, vertical labels, merged cells, a header and a footer. Order 500 fans in D20 and the total in red follows.
- [**bWord · Newsletter**](samples/newsletter.docx) — A masthead made of a table, a shaded title, a boxed phrase and a programme with three kinds of rules.

```sh
./bsuite bSheet --convert samples/festival-quote.xlsx quote.pdf
./bsuite bWord --convert samples/newsletter.docx newsletter.pdf
```

Opening `.doc`, `.docx`, `.xls` and `.xlsx` files aims at the line breaks, page breaks, borders and row heights that other office programs print. Most ordinary documents come very close. Floating tables, WMF pictures and some chart styles still differ.

### English or Japanese

<p align="center">
  <img src="shots/bSheet-en.png" width="49%" alt="bSheet with its ribbon in English">
  <img src="shots/bSheet-ja.png" width="49%" alt="The same workbook with the ribbon in Japanese">
</p>

All ten apps follow the language of your system. Set `LUNA_LANG=en` or `LUNA_LANG=ja` to choose one. Their texts live in one `lang.csv` per app: add a column to translate an app into another language, then rebuild.

### From a dimension to an animation

<p align="center">
  <a href="bCad/README.md"><img src="shots/bCad-drawing.png" width="49%" alt="A bCad drawing of the bearing block with dimensions and a section view"></a>
  <a href="b3D/README.md"><img src="shots/b3D-render.png" width="49%" alt="The two friends on their island, rendered by b3D"></a>
</p>

[**bCad**](bCad/README.md) is parametric 3D CAD. Sketch, extrude, then go back and change any step: the later ones are rebuilt. It covers threads, sheet metal with flat patterns, assemblies with motion and interference checks, and drawings with dimensions. It reads STEP, FreeCAD, STL, OBJ, FBX, `.blend` and DXF and writes STEP, STL, 3MF, GLB, PDF, DXF and more.

[**b3D**](b3D/README.md) models, animates and renders, with controls close to Blender’s. Scripts written for Blender’s Python (`bpy`) run in it, and [blender-mcp](https://github.com/ahujasid/blender-mcp) connects without changes. Hair and clothes follow gravity and wind, little people come ready to pose, and on Linux and Windows the graphics cards speed up the path tracer. It opens `.blend`, FBX, OBJ, STL and bCad models, too.

```sh
./bsuite bCad --convert samples/bearing-block.bcad block.glb
./bsuite b3D --python samples/friends.py --save friends.b3d
./bsuite b3D --convert friends.b3d friends.png --samples 32
./bsuite b3D --convert friends.b3d wave_####.png --frames 1-24     # numbered pictures for a video
```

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

### Harune live from the spring ferry

**Harune** catches the ferry whistle on her microphone as the cherry blossoms drift across the harbor. Open the vector portrait in bIllust to recolor the petals on her headphones, or paint the sea breeze into the full illustration in bPhoto.

<p align="center">
  <a href="samples/harune.svg"><img src="samples/harune.svg" width="49%" alt="Harune with a cherry blossom hairpin and a studio microphone, editable SVG"></a>
  <a href="samples/harune.png"><img src="samples/harune.png" width="49%" alt="Harune broadcasting under cherry trees beside the Seto Inland Sea, PNG"></a>
</p>

## MCP

The optional [stdio server](mcp/server.py) exposes file listing, conversion, SVG and CAD previews, spreadsheet evaluation, PDF inspection and bCad models, and it previews and converts b3D scenes: a client can write a part or an assembly from scratch, measure it, change its parameters, look for interferences and make a drawing with dimensions. With Python 3.10+ and a local or installed Linux build, run the following from the repository root.

```sh
python3 -m venv "$HOME/.local/share/bsuite-mcp"
"$HOME/.local/share/bsuite-mcp"/bin/python -m pip install -r mcp/requirements.txt
"$HOME/.local/share/bsuite-mcp"/bin/python mcp/test_stdio.py
```

Use the [client configuration](README.ja.md#mcp) with absolute paths. Choose a dedicated folder of trusted documents for `--root`. Conversions create new files there. The editors run with your account's permissions.

To model, animate and render from a client, connect it to b3D itself: `claude mcp add b3d -- /path/to/bsuite b3D --mcp scene.b3d`. It runs the Python it is sent with your account's permissions; see the [b3D notes](b3D/README.md#using-it-from-an-ai-mcp).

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
./bsuite bCad --set 幅=110 --convert samples/bearing-block.bcad block.step block.pdf block.png
./bsuite bPdf list
```

## Serving bSuite to phones

Run `make -j4 web-server` and deploy the ten HTML files from `build/server/` together. The old `bSuite.bin` is no longer needed.

The lightweight `bSuite.html` launcher links to each editor’s standalone HTML file. Only the selected editor loads. Each file includes its own fonts and code. Both `bWord.html` and the previous `bSuite.html?app=bWord` link open bWord.

## Offline web apps

With Emscripten and Python 3 available, run `make -j4 html` to build **`build/web/bSuite.html`**. The first build downloads Japanese fonts. Copy it together with the **`build/web/fonts/`** folder to take all ten apps offline. The HTML file holds the apps (about 7 MB); the browser loads only the fonts the selected app needs. Both opening the file from disk and serving the folder over HTTP work.

Open the file to choose an editor. Use the browser’s Back button to return to the launcher after saving your work. For direct access, open `bSuite.html?app=bWord` or rename the file to `bWord.html`. All ten app names work, regardless of case.

For separate downloads, run `make -j4 wasm`. Each app packs its JavaScript, WebAssembly and assets into one compressed HTML file.

Open `bWord/build/web/bWord.html` directly in a modern browser, or copy just that file to another computer. The other eight apps use the same naming pattern. No local web server is required.

## Windows and macOS packages

`make dist` builds every package on Linux and puts them in `dist/`; `make dist-windows`, `dist-macos`, `dist-linux` or `dist-html` builds one of them. It runs `./_make-release.sh`, which also takes several, as in `--windows --macos`.

- **Windows** needs `mingw64-gcc` (`gcc-mingw-w64-x86-64` on Ubuntu) and `zip`. The archive holds ten programs that share the `fonts` and `data` folders next to them.
- **macOS** needs clang, lld, llvm and curl. The first run downloads the macOS SDK and `rcodesign` to `~/.cache/bsuite/macos`; set `SDKROOT` to use your own SDK. The ten apps run on Apple Silicon and Intel with macOS 11 or later. They are not notarized: after downloading them, run `xattr -dr com.apple.quarantine *.app` in the extracted folder before opening them.

## RPM

Install `rpm-build`, `desktop-file-utils` and `shared-mime-info` alongside the Linux build dependencies, then run `make rpm`. The resulting RPM appears in the project root. It installs one executable, launch links such as `bWord` and `bword`, ten desktop entries, fonts and layout resources.

### Linux file associations

After installation, right-click a document and choose **Open With**. The [desktop entries](platform/linux/) register the formats each editor can open. For example, SVG opens with bIllust, DOCX with bWord, XLSX with bSheet and PPTX with bPre. Both bPhoto and bIllust accept PNG files. The package also registers `.bcad` models, `.b3d` scenes, `.bdesign` layouts and `.bph` layered images. EPUB books open with [bEpub](bEpub/README.md), and GLB / glTF, FBX, OBJ, STL and other meshes are offered to bCad as well as b3D. b3D is also offered for VRM, VRoid, COLLADA, 3DS, OFF, Blender, STEP, BREP and FreeCAD files. It leaves existing user defaults alone.

Right-click an empty spot in a folder and choose **Create New** for an empty Word document, Excel workbook or PowerPoint presentation. PCManFM and Dolphin offer them for every account after the RPM is installed. Nautilus, Nemo, Caja and Thunar only show the files of your own *Templates* folder: `install.sh` puts them there, and after installing the RPM you can copy them from `/usr/share/templates/`.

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
