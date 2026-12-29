# b3D

[日本語](README.ja.md)

A 3D app in C on [luna-ui](../luna-ui): model, animate and render, with controls close to Blender's. Scripts written for Blender's Python (`bpy`) run in it, and the MCP server made for Blender connects as it is.
Linux, Windows, macOS, iOS, Android and the web (WASM) are built from one source. It contains no Blender code and does not need Blender.

Copyright (c) 2026 Yuichiro Nakada / MPL-2.0.

![b3D showing a scene through its camera](../shots/b3D.png)
![The same scene rendered](../shots/b3D-render.png)

## Getting started

The interface is in English or Japanese, whichever your system uses; `LUNA_LANG=en` or `LUNA_LANG=ja` chooses one (texts: `lang.csv`). Labels in parentheses are those of the Japanese interface.

1. Choose Add → Human (追加 → 人間) and pick hair, clothes, pose, face, motion, colors and height. The space bar plays the motion.
2. `Tab` enters edit mode; `1` `2` `3` select vertices, edges or faces. `E` extrudes, `I` insets, `Ctrl+B` bevels, `Ctrl+R` cuts a loop.
3. Type a number during an operation to set its value, `X` `Y` `Z` to choose an axis. `F9` changes the values of the last operation.
4. `F12` renders.

The scene above comes from [samples/friends.py](../samples/friends.py).

| Control | |
|---|---|
| Middle drag / Shift+middle drag / wheel | Orbit / pan / zoom (one finger orbits, two pan and zoom) |
| `G` `R` `S` | Move, rotate, scale |
| `1` `3` `7` `0` (number pad) | Front, right, top, camera |
| `Shift+D` / `X` / `A` | Duplicate / delete / select all |
| `I` / space | Keyframe / play |

## Features

- Shapes: cube, spheres, cylinder, cone, torus, monkey and more, Bézier and NURBS curves, text, and a cute little human
- Editing: extrude, inset, bevel, loop cut, bridge, merge, spin, symmetrize, convex hull, UV unwrapping, proportional editing, sculpting
- 21 modifiers: subdivision, mirror, array, bevel, solidify, boolean, decimate, triangulate, smooth, displace, simple deform, screw, weld, remesh, wireframe, cast, wave, edge split, curve, shrinkwrap, cloth
- Materials: shader nodes including the Principled BSDF. Values are edited in a list; nodes are rewired from Python
- Animation: keyframes, parents, constraints (track, copy location, rotation and scale, follow path)
- Rendering: a CPU path tracer with point, sun, spot and area lights, sky, environment images, depth of field and numbered PNGs
- Import: Blender (`.blend` of versions 2.4 to 5), glTF / GLB, VRM, VRoid Studio (`.vroid`, with the `.vrm` it exported under the same name in the same folder), FBX, OBJ, STL, PLY, 3MF, COLLADA (DAE), 3DS, OFF, STEP, FreeCAD (FCStd), bCad
- Export: GLB, glTF, `.blend`, FBX, OBJ, STL, PLY, 3MF, COLLADA (DAE), OFF, PNG

The `.b3d` format is JSON compressed with gzip (`zcat scene.b3d` shows it), with the numbers of meshes packed. Coordinates of meshes with 4096 vertices or more are rounded to 24 bits, about as fine as in Blender; nothing else is changed. A picture that is used several times is stored once. When an animation has a mesh for every frame, the faces, UV maps and whatever else the frames have in common are stored once, and the vertices as the difference from the frame before (`"like"` is the id of the data it builds on; such a file begins with `"b3d2"` instead of `"b3d"`). A script that deletes or reorders data has to keep what `"like"` points to, ahead of it. Older, uncompressed `.b3d` files still open, but older versions of b3D cannot open the new ones.

## Using it from an AI (MCP)

[blender-mcp](https://github.com/ahujasid/blender-mcp) connects without changes.

1. Start the server in b3D under Edit → MCP server (編集 → MCP サーバー).
2. `claude mcp add blender -- uvx blender-mcp`

To work without a window, b3D is an MCP server itself:

    claude mcp add b3d -- b3d --mcp scene.b3d

Its tools are `execute_blender_code`, `get_scene_info`, `get_object_info`, `get_viewport_screenshot`, `render_image`, `bpy_api_lookup` and `describe_node_type`.

The server is off until you start it and listens on this computer only (127.0.0.1:9876). Whoever connects can run Python with your rights, including reading and writing your files. Stop it when you do not need it.

`preview` and `convert` of the [bSuite MCP server](../README.md#mcp) support b3D, too. They do not run scripts.

## Python

Use Edit → Python script (編集 → Python スクリプト) or the command line. Python 3 is required (`B3D_PYTHON` gives its location). Not available on the web, iOS and Android.

    import bpy
    bpy.ops.object.human_add(hair="twin", outfit="dress", pose="wave", face="smile", motion="wave", height=1.6)

`human_add` exists in b3D only. hair: `short bob long twin pony`; outfit: `tee dress hoodie`; pose: `stand wave banzai walk sit`; face: `smile open wink calm`; motion: `none walk wave bounce`.

`character="mai"` adds Mai (舞雪) instead, with drawn outlines and shiny hair. pose: `chest stand hands wave banzai walk sit`; face: `open happy shy surprise puru smile wink calm`; motion: `none walk wave bounce puru`. `hand_r` and `hand_l` shape the hands: `relaxed fist hold flat open`. outfit: `casual sailor`.

    bpy.ops.object.human_add(character="mai", pose="chest", face="happy")

Her hair, skirt, cardigan and sleeves carry a `CLOTH` modifier: they hang, lag behind and swing back when she moves, and the parts of her body push them out. It works on any mesh. The modelled shape is how it hangs at rest; `pin_top` and `pin_bottom` (0 to 1 of the height) say where it is held and where it is free.

    m = o.modifiers.new("Cloth", "CLOTH")
    m.stiffness, m.damping, m.wind = 8, .4, (.5, 0, 0)

For a skirt around walking legs set `use_fit`: every point stays on the side of the legs (or of a bag) where it was at `frame_start`, so start with her standing straight, a few frames before the film. Every frame from `frame_start` on is computed once and kept, so a single frame always looks the same. It differs from Blender's cloth: there are no vertex groups, no folding onto itself, and only parts of the same figure (same root object) are obstacles.

    bpy.context.scene.view_settings.view_transform = "Standard"    # closer to the colors of a drawing

`bpy.data`, `bpy.context`, `bpy.ops`, `bmesh` and `mathutils` cover the features above. Not every Blender script will run.

### Characters from VRoid Studio

A `.vrm` (0.x and 1.0) opens like any other file: flat, drawn-looking materials with their outlines, one object for each garment, standing with her arms down. b3D has no bones, so the pose and the face are chosen while it is read:

    bpy.ops.import_scene.vrm(filepath="mai.vrm", pose="chest", face={"happy": .3, "aa": .5}, height=1.64)
    bpy.ops.import_scene.vrm(filepath="mai.vrm", pose={"base": "stand", "head": (0, 20, 0), "rightFingers": (0, 0, 60)})

pose: `t a stand wave chest sit`, or turns in degrees for bones of the VRM standard, about her left, up and the front. `leftFingers`, `rightThumb` and the like turn a whole group. face: the expressions of the VRM standard or the names of single shapes (`Fcl_MTH_Joy`). `outline=False` leaves the lines out; `light` (0 to 1, normally .7) is how much shines by itself. Hair, skirts and sleeves sway by themselves while the animation plays: whatever hangs from the spring bones of the file gets a `CLOTH` modifier. `wind` (m/s, normally 2) is the light breeze that moves them, `sway=False` leaves them still.

The module `vroid` changes the `.vroid` files of VRoid Studio 2 without VRoid Studio: sliders, colors and pictures, and it moves parts from one model to another.

    import vroid
    m = vroid.VRoid("a.vroid")
    print(m.dump())                                        # every part with its settings
    m["Hair"]["OverlayColor"] = "#3e3536"                  # the main color of all hair
    m["Onepiece"]["SkirtLength"] = 80                      # clothes 0 to 100, body and face 0 to 1
    m["Shoes"].set_image("MainImage", "shoes.png")
    m.put(vroid.VRoid("b.vroid")["Iris"])                  # in the place of her own
    m["Shoes"].save("shoes.vroidcustomitem", name="Shoes") # for the import button of VRoid Studio, or for put()
    m.save("c.vroid")

`put(part, another=True)` adds a second accessory, and `place(bone, location, rotation, scale)` moves it. To get a `.vrm`, open the `.vroid` in VRoid Studio and export it there. The format is not documented by its makers: keep a copy of your file.

## Command line

    b3d --convert scene.b3d scene.glb scene.png --size 1280x720 --samples 128
    b3d --convert part.FCStd part.glb         # a file without lights gets one, for pictures only
    b3d --convert scene.b3d cut_####.png --frames 1-96     # many frames, faster than one by one: light found for one is used again for the next (--alone: not)
    b3d --convert scene.b3d scene.png --device cpu         # without the graphics card

With OpenGL 4.3 (Linux and Windows) the graphics cards, all of them, do the whole path tracing, node materials included; the processor only prepares the next picture and finishes the last one. The picture is the same. A new kind of material takes a few seconds the first time, while the driver builds the program for it. For films b3D uses one processor thread for each core, for a still all of them; `--threads 24` sets another number (without a graphics card more may be faster). On macOS, phones and the web the processor does it alone. In scripts: `scene.cycles.device = 'CPU'` or `'GPU'` (as it is from the start).
    b3d --info scene.b3d                      # the contents as JSON
    b3d --python script.py --save scene.b3d
    b3d --mcp [scene.b3d]                     # MCP server on standard input and output
    b3d --serve [port] [scene.b3d]            # server for blender-mcp, without a window

## Not there

- The rest of `.blend`, FBX and COLLADA files: meshes, parents, colors, pictures, mirror and subdivision are carried over; animation, lights, cameras, bones, curves, texts and shader nodes are not. Between b3D and Blender, `.glb` keeps animation, lights and cameras
- Armatures and skinning, shape keys, rigid bodies, fluids, cloth over arbitrary objects, particles, geometry nodes, grease pencil, compositor, drivers, vertex groups
- A node graph editor, video files, texture baking
- More than one UV map or color layer, custom normals, volumes, anisotropy. The displacement and RGB curves nodes have no effect; subsurface scattering is approximated by diffuse reflection

## Build

    make            # for this computer (Linux needs GLFW 3)
    make windows    # MinGW-w64
    make web        # Emscripten; a single file, build/web/b3D.html
    make ios-sim    # Xcode; for a device: make ios IOS_SIGN_IDENTITY=...
    make android ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=...
    make install PREFIX=$HOME/.local   # Linux: the b3d command, and .b3d, .vrm, .fbx, .obj, .stl and other 3D files open with it
    make test       # meshes, modifiers, files, human, light (ASan / UBSan)

| | Checked |
|---|---|
| Linux | Editing, sculpting, playback, rendering, saving and loading, Python, command line, a connection from blender-mcp 2.7.0 |
| Web | Starts, draws, adds a human and renders in Chrome |
| Windows | Starts, draws, adds a human and runs Python under Wine (not on real Windows) |
| macOS / iOS / Android | Not built (no Xcode or NDK here) |

The source is `scene.h` and `scene.c` (shapes, files, renderer), `b3d.c` (window, command line), `bpy.py` (Python and MCP) and `test.c`. STEP, FreeCAD and booleans use `cad.c` of [bCad](../bCad).
