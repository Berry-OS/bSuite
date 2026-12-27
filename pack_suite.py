"""Bundle pack_web.py pages into one HTML file, with the shared fonts in fonts/ next to it.

A page opened from disk may not fetch() its neighbours but may run their
scripts, so every font is a small script that hands over its compressed bytes.
"""
import base64
import gzip
import hashlib
import json
import shutil
import re
import sys
from pathlib import Path

server = sys.argv[1] == "--server"
if server:
    sys.argv.pop(1)
output = Path(sys.argv[1])
pages = {}
payloads = {}
fonts = {}  # file name -> (content hash, script)
# The apps look for these fonts under a name of their own.
FONT_NAMES = {"CJK-Regular.ttf": "BIZUDPGothic-Regular.ttf", "NotoSansCJK-Regular.ttc": "NotoSansJP-Regular.otf"}


def store(data):
    return payloads.setdefault(data, len(payloads))


def store_font(name, raw):
    name = FONT_NAMES.get(name, name) + ".js"
    key = hashlib.sha256(raw).hexdigest()[:16]
    if name not in fonts:
        packed = base64.b64encode(gzip.compress(raw, mtime=0)).decode()
        fonts[name] = key, f'bSuiteFont("{key}","{packed}");\n'
    elif fonts[name][0] != key:
        raise ValueError(f"two different fonts are called {name}")
    return f"{name}?{key}"


def decode(data):
    return gzip.decompress(base64.b64decode(data))


def package(data, code):
    # Emscripten concatenates the preload files. The table must cover the data
    # exactly, or a font would silently stay inside the HTML.
    table = re.findall(rb'filename:"([^"]+)",start:(\d+),end:(\d+)', decode(code))
    raw = decode(data)
    blocks = []
    offset = 0
    for name, start, end in table:
        if int(start) != offset or int(end) < offset:
            raise ValueError("Emscripten's table of preload files is not contiguous")
        name, block = Path(name.decode()).name, raw[offset:int(end)]
        if name.endswith((".ttf", ".otf", ".ttc")):
            blocks.append(store_font(name, block))
        else:
            blocks.append(store(base64.b64encode(gzip.compress(block, mtime=0)).decode()))
        offset = int(end)
    if not blocks or offset != len(raw):
        raise ValueError("Emscripten's table of preload files is incomplete")
    return blocks


output.parent.mkdir(parents=True, exist_ok=True)
for name in sys.argv[2:]:
    source = Path(name) / "build/web" / (name + ".html")
    if server:
        tmp = output.parent / (source.name + ".tmp")
        shutil.copyfile(source, tmp)
        tmp.replace(output.parent / source.name)
        pages[name] = source.name
        continue
    parts = re.split(r"unpack\('([A-Za-z0-9+/=]+)'\)", source.read_text())
    if len(parts) != 7:
        raise ValueError(f"{source}: expected three pack_web.py payloads")
    parts[3] = package(parts[3], parts[5])
    for i in (1, 5):
        parts[i] = [store(parts[i])]
    pages[name] = parts

template = Path("platform/web/launcher.html").read_text()
tmp = output.with_suffix(".html.tmp")
with tmp.open("w") as out:
    out.write(template.replace("/*PAGES*/", json.dumps(pages).replace("<", r"\u003c")))
    for data, index in payloads.items():
        out.write(f'<script type="application/octet-stream" id="p{index}">{data}</script>\n')
    out.write("</body></html>\n")
tmp.replace(output)
print(f"{output}: {len(pages)} apps, {output.stat().st_size:,} bytes")
if not server:
    folder = output.parent / "fonts"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir()
    for name, (_, script) in fonts.items():
        (folder / name).write_text(script)
    notices = (Path("platform/FONTS.txt"), Path("bDesign/data/LICENSE.txt"))
    (folder / "LICENSE.txt").write_text("".join(p.read_text() for p in notices))
    print(f"{folder}: {len(fonts)} fonts, {sum(len(s) for _, s in fonts.values()):,} bytes")
