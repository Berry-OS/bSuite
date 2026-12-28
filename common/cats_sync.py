#!/usr/bin/env python3
"""Every cats_*.h model codec works alone, so what they share is in each of them.  This keeps those parts equal:
edit a part in its first file below, then run this.  --check only looks (make test does)."""
import pathlib
import re
import sys

FIRST = {"mesh": "cats_stl.h", "inflate": "cats_3mf.h", "xml": "cats_3mf.h"}
here = pathlib.Path(__file__).parent
bad = 0


def part(name):
    return re.compile(rf"/\* ==== part: {name}\b.*?/\* ==== end: {name} ==== \*/", re.S)


text = {f: f.read_text("utf-8") for f in sorted(here.glob("cats_*.h"))}
for name, first in FIRST.items():
    body = part(name).search(text[here / first]).group()
    for f in text:
        new = part(name).sub(lambda _: body, text[f])
        if new != text[f]:
            print(f"{f.name}: {name}")
            text[f], bad = new, 1
            if "--check" not in sys.argv:
                f.write_text(new, "utf-8")
sys.exit(bad if "--check" in sys.argv else 0)
