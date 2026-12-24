"""Bundle pack_web.py pages, storing shared fonts only once."""
import base64
import gzip
import json
import re
import sys
from pathlib import Path

output = Path(sys.argv[1])
pages = {}
payloads = {}


def store(data):
    return payloads.setdefault(data, len(payloads))


def decode(data):
    return gzip.decompress(base64.b64decode(data))


def package(data, code):
    # Emscripten concatenates preload files. Only split a complete, contiguous
    # table, so a change to its JS format simply disables file-level sharing.
    ends = re.findall(rb'filename:"[^"]+",start:(\d+),end:(\d+)', decode(code))
    raw = decode(data)
    blocks = []
    offset = 0
    for start, end in ends:
        if int(start) != offset or int(end) <= offset:
            return [store(data)]
        blocks.append(raw[offset:int(end)])
        offset = int(end)
    if offset != len(raw) or len(blocks) < 2:
        return [store(data)]
    return [store(base64.b64encode(gzip.compress(b, mtime=0)).decode()) for b in blocks]


for name in sys.argv[2:]:
    source = Path(name) / "build/web" / (name + ".html")
    parts = re.split(r"unpack\('([A-Za-z0-9+/=]+)'\)", source.read_text())
    if len(parts) != 7:
        raise ValueError(f"{source}: expected three pack_web.py payloads")
    parts[3] = package(parts[3], parts[5])
    for i in (1, 5):
        parts[i] = [store(parts[i])]
    pages[name] = parts

template = Path("platform/web/launcher.html").read_text()
output.parent.mkdir(parents=True, exist_ok=True)
tmp = output.with_suffix(".html.tmp")
with tmp.open("w") as out:
    out.write(template.replace("/*PAGES*/", json.dumps(pages).replace("<", r"\u003c")))
    for data, index in payloads.items():
        out.write(f'<script type="application/octet-stream" id="p{index}">{data}</script>\n')
    out.write("</body></html>\n")
tmp.replace(output)
print(f"{output}: {len(pages)} apps, {output.stat().st_size:,} bytes")
