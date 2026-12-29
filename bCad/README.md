# bCad

[日本語](README.ja.md)

A parametric 3D CAD app in C on [luna-ui](../luna-ui). Inspired by [SolidCraft](https://solidcraft.io/), it follows the same flow: build solids from sketches, then go back and change any step.
Linux, Windows, macOS, iOS, Android and the web (WASM) are built from one source. The CAD kernel is our own, with no external libraries.

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.

![bCad with the bearing block model open](../shots/bCad.png)
![A drawing of the same model with dimensions and a section view](../shots/bCad-drawing.png)

## Getting started

The interface is in English or Japanese, whichever your system uses; `LUNA_LANG=en` or `LUNA_LANG=ja` chooses one (texts: `lang.csv`). Labels in parentheses are those of the Japanese interface.

1. Press `K` and click a plane or a flat face of a solid to start a sketch.
2. Draw a circle with `C` or a rectangle with `R`. Type a number while drawing and press `Enter` to set that dimension.
3. Click Finish (終了), then press `E` to extrude. Drag the arrow or enter a value.
4. Double-click a step in the timeline at the bottom to change its dimensions at any time. The later steps are rebuilt.

Open [samples/bearing-block.bcad](../samples/bearing-block.bcad) and change the width (幅) under Edit → Parameters (編集 → パラメーター). The holes and ribs follow.
[samples/swing-arm.bcad](../samples/swing-arm.bcad) is an assembly of a sheet metal bracket, an arm, and a threaded bolt and nut. Assembly → Play motion (組立 → 動きを再生) swings the arm, and Drawing (図面) produces a drawing with dimensions and a parts list.

| Control | |
|---|---|
| Drag / middle drag / wheel | Rotate / pan / zoom (one finger rotates, two fingers pan and zoom) |
| Right-click, long press | Context menu |
| `K` `E` `H` `F` `M` | Sketch, extrude, hole, fillet, move |
| `L` `R` `C` `A` `T` `O` `P` `D` `X` | In a sketch: line, rectangle, circle, arc, trim, offset, project, dimension, construction line |
| `S` / `F6` | Search commands / fit everything in view |

## Features

- Sketches: lines, circles, arcs, splines, polygons, slots, text, trim, offset, corner rounding and projection. 13 kinds of constraints, 7 kinds of dimensions, and a display of the remaining degrees of freedom
- Solids: extrude, revolve, sweep, loft, box, cylinder, sphere, cone and torus
- Modeling: holes (counterbored, countersunk), fillet, chamfer, shell, union, cut, intersection, split, move, mirror, linear and circular patterns, work planes
- Threads: on cylinders and in holes, coarse pitch (M1–M64) or a pitch you specify, right- or left-handed. Either model the shape or only attach the designation
- Sheet metal: plates from outlines or polylines, flanges from edges (angle, bend radius, relief), and unfolding with a K-factor. Flat patterns include the bend lines
- Assemblies: insert bcad, STEP, FreeCAD and mesh files (STL, OBJ …) as parts and mate them by faces, circles and axes. Play rotating and sliding motion, check for interference, and list the parts. The parts are stored inside the assembly, so one file is all you need to hand over
- Drawings: front, top, right, isometric and section views with automatic dimensions. Click to add dimensions and notes, drag to move them. The values follow when the shape changes. Threads are drawn with simplified thin lines, and assemblies get a parts list and balloons
- Parameters: named values and expressions (`幅 / 2 + 5 mm`, `sin(30 deg) * 10`), in mm or inches
- Inspection: sections, mass, volume, center of gravity, transparency, wireframe and perspective
- Import: bcad, STEP (including part names, colors and assembly positions), FreeCAD (FCStd), BRep, DXF, and meshes: STL, 3MF, OBJ, glTF / GLB, FBX, COLLADA (DAE), 3DS, Blender (`.blend`), PLY and OFF
- Export: STEP, STL, 3MF, OBJ, glTF / GLB, FBX, COLLADA (DAE), `.blend`, PLY, OFF, PNG, DXF (sketches) and drawings (PDF, SVG, DXF, PNG). A mesh of more than 50,000 flat pieces goes into STEP as triangles (AP242), which keeps the file about as small as STL; programs that only read faces with edges need a coarser mesh

Planes, cylinders, cones, spheres and tori in STEP files remain those surfaces in other CAD programs. Lofts, sweeps and the sides of splines and text become collections of small planes. Adjoining round faces may also be split into planes.
Internally, curved surfaces are triangles within 5 µm of the arc.

Imported STEP and FreeCAD files contain only the shape; the original steps and sketches are not kept. For FCStd files, bCad opens the solids visible in FreeCAD with their names, colors and positions (hidden objects, meshes and link arrays are not opened). Modeled threads become small planes in STEP, so attach only the designation when the file is going to another CAD program.
Mates move the parts in order from the top. Motion that closes a loop, as in a linkage, is not supported. Tolerances on drawings are written as text after the number (`<> ±0.1`).

Not there yet: collaborative editing, and symbols for geometric tolerances and surface roughness.

## Command line

    bcad --convert part.bcad part.step part.3mf part.png
    bcad --set 幅=110 --convert part.bcad large.step   # change a dimension and export
    bcad --info part.bcad                              # volume, mass and size as JSON
    bcad --refs part.bcad                              # faces and edges, and how to refer to them
    bcad --clash assembly.bcad                         # also the parts list and interference
    bcad --drawing --convert part.step drawing.dxf     # a drawing with dimensions (pdf and svg are always drawings)
    bcad --play 0.5 --convert assembly.bcad midway.png # a position partway through the motion
    bcad --format                                      # how to write .bcad files

`.bcad` is a text format. This makes a plate with a hole (幅 is a parameter for the width, 板 means plate and 穴 means hole):

    bcad 1
    param 幅 40 mm
    box 1 "板"
      width 幅
      depth 30
      height 5
    end
    hole 2 "穴"
      diameter 10
      at face 1 0 0 5
    end

## Using it from an AI (MCP)

The [bSuite MCP server](../README.md#mcp) offers `cad_format`, `cad_create` and `cad_info`. `preview` and `convert` also support `.bcad` and STEP, and can show drawings and positions partway through a motion; interference can be checked too. Ask for something like “Make a 60×40×5 mm plate with an M4 through hole in each corner”, then open the resulting file in bCad and carry on editing.

## Build

    make            # for this computer (Linux needs GLFW 3)
    make windows    # MinGW-w64
    make web        # Emscripten; a single file, build/web/bCad.html
    make ios-sim    # Xcode; for a device: make ios IOS_SIGN_IDENTITY=...
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...
    make test       # checks shapes, constraints and saving (ASan / UBSan)

| | Tested |
|---|---|
| Linux | Startup, drawing and editing, assemblies, drawings, random operations (ASan / UBSan), export, command line |
| Web | In Chrome: drawing, numeric input, extrusion, export, touch at phone width, opening files, STEP import, PDF drawings |
| Windows | Under Wine: startup, showing drawings, command line conversion (not tested on real Windows) |
| macOS / iOS / Android | Not built (no Xcode or NDK available) |
| STEP export | 32 shapes read with OpenCASCADE, confirming valid solids and volumes |
| STEP import | 33 shapes and a nested assembly made with OpenCASCADE; volumes differ by less than 0.1 %. Files written by commercial CAD programs are untested |
| FreeCAD import | 16 real FCStd files (0.17–1.0) open. Of the 81 shapes in them compared with OpenCASCADE, 76 differ in volume by 0.1 % or less (of the rest, four 2 mm screws differ by 0.4 % and one is an intermediate shape that was already inside out) |
| Drawings | PDF read with MuPDF and DXF with ezdxf. Untested in other CAD programs |

The source is `cad.h` and `cad.c` (shapes, constraints, steps, files), `bcad.c` (interface, command line) and `test.c`.
