"""Run against the local build or a bsuite on PATH."""
import asyncio
import json
import math
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client


async def test(folder):
    here = Path(__file__).resolve().parent
    for name in ("harune.svg", "harune.png", "ferry.docx", "on-air.pptx",
                 "rundown.xlsx", "blue-hour.bdesign", "bearing-block.bcad"):
        shutil.copy(here.parent / "samples" / name, folder)
    params = StdioServerParameters(command=sys.executable,
                                   args=[str(here / "server.py"), "--root", str(folder)])
    async with stdio_client(params) as streams, ClientSession(*streams) as session:
        await session.initialize()
        tools = await session.list_tools()
        assert {t.name for t in tools.tools} == {"list_files", "preview", "convert",
                                                 "pdf_info", "evaluate", "cad_format",
                                                 "cad_info", "cad_create"}

        async def call(tool, error=False, **args):
            result = await session.call_tool(tool, args)
            assert result.isError == error, result.content
            return result.content[0]

        files = await session.call_tool("list_files", {})
        assert any("harune.svg" in item.text for item in files.content)
        assert (await call("evaluate", formula="SUM(D5:D14)", file="rundown.xlsx")).text == "60"
        assert (await call("preview", file="harune.svg")).mimeType == "image/png"
        for editor, file, output in [
            ("bWord", "ferry.docx", "script.pdf"), ("bPre", "on-air.pptx", "slides.pdf"),
            ("bSheet", "rundown.xlsx", "show.csv"), ("bDesign", "blue-hour.bdesign", "poster.pdf"),
            ("bIllust", "harune.svg", "春音.png"), ("bPhoto", "harune.png", "photo.jpg"),
            ("bCad", "bearing-block.bcad", "block.step"), ("b3D", "bearing-block.bcad", "block.glb")
        ]:
            await call("convert", editor=editor, file=file, output=output)
            assert (folder / output).stat().st_size > 0
        assert "Pages: 1" in (await call("pdf_info", file="poster.pdf")).text
        for output in ("春音.png", "../escape.png", "bad.exe"):
            await call("convert", True, editor="bIllust", file="harune.svg", output=output)
        await call("preview", True, file="../escape.svg")

        assert "constrain KIND" in (await call("cad_format")).text
        assert (await call("preview", file="bearing-block.bcad", view="top")).mimeType == "image/png"
        assert (await call("preview", file="block.glb")).mimeType == "image/png"
        await call("convert", editor="bCad", file="bearing-block.bcad", output="wide.bcad",
                   parameters={"幅": "100 mm"})
        wide = json.loads((await call("cad_info", file="wide.bcad")).text)["bodies"][0]
        assert wide["closed"] and wide["max"][0] == 50
        await call("convert", True, editor="bWord", file="ferry.docx", output="x.pdf", parameters={"a": "1"})
        plate = "bcad 1\nparam w 40 mm\nbox 1 \"Plate\"\n  width w\n  depth 30\n  height 5\nend\n"
        hole = "hole 2 \"Hole\"\n  diameter 10\n  at face 1 0 0 5\nend\n"
        body = json.loads((await call("cad_create", output="plate.bcad", model=plate + hole)).text)["bodies"][0]
        assert abs(body["volume_mm3"] - (6000 - math.pi * 125)) < .01
        body = json.loads((await call("cad_info", file="plate.bcad", references=True,
                                      parameters={"w": "50"})).text)["bodies"][0]
        assert body["max"][0] == 25 and body["edges"] == len(body["edge_refs"]) == 14
        await call("cad_create", True, output="plate.bcad", model=plate)
        await call("cad_create", True, output="bad.bcad", model=plate + hole.replace("diameter 10", "diameter 0"))
        assert not (folder / "bad.bcad").exists()

        two = "bcad 1\n" + "".join(f'part {i} "P{i}"\n  x {x}\n  file "plate.bcad"\nend\n' for i, x in ((1, 0), (2, 30)))
        await call("cad_create", output="pair.bcad", model=two)
        pair = json.loads((await call("cad_info", file="pair.bcad", interferences=True)).text)
        assert len(pair["bodies"]) == 2 and pair["parts"][0]["count"] == 2 and len(pair["interferences"]) == 1
        for name in ("../plate.bcad", "/etc/passwd", "none.bcad"):
            await call("cad_create", True, output="bad.bcad", model=two.replace("plate.bcad", name))
        assert not (folder / "bad.bcad").exists() and not list(folder.glob(".draft*"))
        await call("convert", editor="bCad", file="pair.bcad", output="pair.step")
        back = json.loads((await call("cad_info", file="pair.step")).text)["bodies"]
        assert [round(b["volume_mm3"]) for b in back] == [round(b["volume_mm3"]) for b in pair["bodies"]]
        await call("convert", editor="bCad", file="plate.bcad", output="plate.dxf", drawing=True)
        assert "DIMENSION" in (folder / "plate.dxf").read_text()
        assert (await call("preview", file="plate.bcad", drawing=True)).mimeType == "image/png"


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        asyncio.run(test(Path(tmp)))
    print("bSuite MCP stdio OK")
