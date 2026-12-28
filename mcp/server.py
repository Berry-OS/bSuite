"""Local stdio bridge for the bSuite command-line editors."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import NamedTemporaryFile, TemporaryDirectory
from typing import Literal

from mcp.server.fastmcp import FastMCP, Image

server = FastMCP("bSuite")
local = Path(__file__).resolve().parents[1] / "bsuite"
formats = {
    "b3D": ("b3d blend glb gltf vrm fbx obj stl ply 3mf dae 3ds off step stp fcstd brep brp bcad", "b3d glb gltf blend fbx obj stl ply 3mf dae off png"),
    "bCad": ("bcad step stp fcstd brep brp stl 3mf obj glb gltf fbx dae 3ds blend ply off dxf", "bcad step stl 3mf obj glb gltf fbx dae blend ply off svg pdf png dxf"),
    "bDesign": ("bdesign", "pdf"),
    "bIllust": ("svg svgz png jpg gif bmp", "svg pdf png jpg"),
    "bPhoto": ("bph psd psb png jpg tif bmp tga gif dng cr2 nef arw pef", "bph psd png jpg tif bmp tga"),
    "bPre": ("pptx txt md", "pptx pdf txt"),
    "bSheet": ("xlsx xls csv tsv md", "xlsx csv tsv md"),
    "bWord": ("docx doc dot rtf html md txt pages", "docx rtf html md txt pdf"),
}


def source(name: str, extensions: str) -> Path:
    path = root / name
    if Path(name).is_absolute() or not path.resolve().is_relative_to(root):
        raise ValueError("Use a path relative to the workspace and inside it")
    if not path.is_file() or path.suffix.lower()[1:] not in extensions.split():
        raise ValueError(f"Expected an existing file of type {extensions}")
    return path


def settings(parameters, drawing=False, motion=None):
    args = [arg for name, value in (parameters or {}).items() for arg in ("--set", f"{name}={value}")]
    return args + ["--drawing"] * drawing + (["--play", str(motion)] if motion is not None else [])


def run(directory, *args):
    result = subprocess.run([binary, *args], cwd=directory, stdin=subprocess.DEVNULL,
                            capture_output=True, timeout=60, text=True, errors="replace")
    if result.returncode:
        raise ValueError((result.stderr or result.stdout or "bSuite failed")[:1500])
    return result.stdout.strip()


@server.tool()
def list_files() -> list[str]:
    """List documents in the workspace's top directory."""
    types = {"pdf"}
    for inputs, outputs in formats.values():
        types.update((inputs + " " + outputs).split())
    return sorted(p.name for p in root.iterdir() if not p.is_symlink()
                  and p.is_file() and p.suffix.lower()[1:] in types)


@server.tool()
def convert(editor: Literal["b3D", "bCad", "bDesign", "bIllust", "bPhoto", "bPre", "bSheet", "bWord"],
            file: str, output: str, parameters: dict[str, str] | None = None, drawing: bool = False) -> str:
    """Convert a relative file to a NEW filename at workspace root. Use PDF for bDesign,
    bWord or bPre, PNG for bIllust or bPhoto, CSV or XLSX for bSheet, STEP, STL or 3MF for bCad
    (PDF or SVG give a drawing with dimensions; so do PNG and DXF with drawing). bCad also reads STEP and FreeCAD (FCStd).
    b3D takes blend, glTF, FBX, OBJ, STL, PLY, 3MF, DAE, 3DS, OFF and its own scenes, and renders them as PNG.
    parameters is for bCad: new expressions for named parameters, e.g. {"width": "90 mm"};
    with a .bcad output the changed model is saved."""
    if (parameters or drawing) and editor != "bCad":
        raise ValueError("Only bCad models have parameters and drawings")
    inputs, outputs = formats[editor]
    src = source(file, inputs)
    if Path(output).name != output or Path(output).suffix.lower()[1:] not in outputs.split():
        raise ValueError(f"Use a new filename with extension: {outputs}")
    target = root / output
    if target.exists():
        raise FileExistsError(output)
    with TemporaryDirectory(dir=root) as tmp:
        dest = Path(tmp) / output
        if editor == "bDesign":
            run(tmp, editor, "--pdf", dest, src)
        elif editor == "bCad":
            run(tmp, editor, *settings(parameters, drawing), "--convert", src, dest)
        else:
            run(tmp, editor, "--convert", src, dest)
        with dest.open("rb") as data, target.open("xb") as out:
            shutil.copyfileobj(data, out)
    return output


@server.tool()
def preview(file: str, view: Literal["iso", "top", "bottom", "front", "back", "left", "right"] = "iso",
            drawing: bool = False, motion: float | None = None) -> Image:
    """Render an SVG or SVGZ illustration, a bCad model, a STEP file or a 3D scene (b3d, blend, glb, fbx, obj, ply, stl and others) as an inline PNG. For CAD models:
    view is where to look from, drawing shows the sheet with views and dimensions instead,
    motion (0 to 1) moves joints that turn or slide to that part of their way."""
    src = source(file, "svg svgz bcad step stp fcstd brep brp b3d blend glb gltf vrm fbx obj ply stl 3mf dae 3ds off")
    with TemporaryDirectory() as tmp:
        png = Path(tmp) / "preview.png"
        if src.suffix.lower() in (".bcad", ".step", ".stp", ".fcstd", ".brep", ".brp"):
            run(tmp, "bCad", *settings(None, drawing, motion), "--view", view, "--convert", src, png)
        elif src.suffix.lower() in (".b3d", ".blend", ".glb", ".gltf", ".vrm", ".fbx", ".obj", ".ply", ".stl", ".3mf", ".dae", ".3ds", ".off"):
            run(tmp, "b3D", "--convert", src, png, "--size", "960x540", "--samples", "32")
        else:
            run(tmp, "bIllust", "--convert", src, png)
        return Image(data=png.read_bytes(), format="png")


@server.tool()
def evaluate(formula: str, file: str | None = None) -> str:
    """Evaluate a bSheet formula, optionally against an XLSX, XLS, CSV or TSV file."""
    args = [source(file, "xlsx xls csv tsv")] if file is not None else []
    with TemporaryDirectory() as tmp:
        return run(tmp, "bSheet", "--eval", formula, *args)


@server.tool()
def pdf_info(file: str) -> str:
    """Inspect PDF properties and page sizes without saving a report in the workspace."""
    src = source(file, "pdf")
    with TemporaryDirectory() as tmp:
        report = Path(tmp) / "report.txt"
        run(tmp, "bPdf", "info", "-o", report, src)
        return report.read_text(errors="replace")


@server.tool()
def cad_format() -> str:
    """How a bCad model (.bcad, plain text) is written: parameters, sketches with constraints,
    and every modelling step with its values. Read this before cad_create."""
    with TemporaryDirectory() as tmp:
        return run(tmp, "bCad", "--format")


@server.tool()
def cad_info(file: str, references: bool = False, parameters: dict[str, str] | None = None,
             interferences: bool = False, motion: float | None = None) -> str:
    """Measure a bCad model or a STEP file as JSON: parameters, steps, volume, mass, size and centre of mass
    of every body. references adds all faces and edges with the text that refers to them in a
    model. parameters tries other values without changing the file. interferences adds the parts
    list and the bodies that run into each other, motion (0 to 1) moves the joints first."""
    src = source(file, "bcad step stp fcstd brep brp")
    with TemporaryDirectory() as tmp:
        return run(tmp, "bCad", *settings(parameters, motion=motion), *["--clash"] * interferences,
                   "--refs" if references else "--info", src)


@server.tool()
def cad_create(output: str, model: str) -> str:
    """Save bCad model text (see cad_format) as a NEW .bcad file at workspace root and return
    its measurements. Nothing is saved when a line cannot be read or a step fails.
    Parts named with `file` have to be in the workspace, as relative paths."""
    if Path(output).name != output or Path(output).suffix.lower() != ".bcad":
        raise ValueError("Use a new filename with extension: bcad")
    target = root / output
    if target.exists():
        raise FileExistsError(output)
    for name in re.findall(r'^[ \t]*file[ \t]+"?([^"\r\n]*)', model, re.M):
        source(name.strip(), "bcad step stp fcstd brep brp stl 3mf obj glb gltf fbx dae 3ds blend ply off")
    with NamedTemporaryFile(dir=root, prefix=".draft-", suffix=".bcad") as draft:      # beside the parts it names
        draft.write(model.encode())
        draft.flush()
        report = run(root, "bCad", "--info", draft.name)
        with target.open("xb") as out:
            out.write(model.encode())
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", required=True, type=Path)
    parser.add_argument("--binary", default=str(local) if local.is_file() else "bsuite")
    options = parser.parse_args()
    root = options.root.resolve()
    executable = shutil.which(options.binary)
    if not root.is_dir() or not executable:
        parser.error("Provide an existing workspace and an executable bsuite")
    binary = os.path.abspath(executable)
    server.run(transport="stdio")
