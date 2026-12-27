"""Combine Emscripten's output into one offline HTML file per app."""
import base64
import gzip
import re
import sys
from pathlib import Path

output = Path(sys.argv[1])
folder = output.parent
stem = output.stem.lower()
script = folder / (stem + ".js")
icon = folder / "icon.svg"
template = folder / "index.html"
html = template.read_text()
js = script.read_text()
assets = [template]
if "getPreloadedPackage" not in js or "instantiateWasm" not in js:
    raise ValueError("Expected Emscripten's instantiateWasm and getPreloadedPackage hooks")


def encode(path):
    assets.append(path)
    return base64.b64encode(path.read_bytes()).decode("ascii")


if '="icon.svg"' in html:
    html = html.replace('="icon.svg"', '="data:image/svg+xml;base64,' + encode(icon) + '"')
# Compress before Base64 so fonts and code keep their original bytes.
def compressed(path):
    assets.append(path)
    return base64.b64encode(gzip.compress(path.read_bytes(), mtime=0)).decode("ascii")


bootstrap = """
var Module = window.Module || {};
(async () => {
  async function unpack(s) {
    // Decode complete Base64 groups on demand to bound temporary storage.
    let offset = 0;
    const stream = new ReadableStream({
      pull(controller) {
        const raw = atob(s.slice(offset, offset + 65536));
        offset += 65536;
        const bytes = new Uint8Array(raw.length);
        for (let i = 0; i < raw.length; ++i) bytes[i] = raw.charCodeAt(i);
        controller.enqueue(bytes);
        if (offset >= s.length) controller.close();
      }
    }).pipeThrough(new DecompressionStream('gzip'));
    return new Response(stream).arrayBuffer();
  }
  const [binary, data, code] = await Promise.all([
    unpack('%s'), unpack('%s'), unpack('%s')
  ]);
  Module.instantiateWasm = (imports, ready) => {
    WebAssembly.instantiate(binary, imports).then(({instance}) => ready(instance)).catch(fail);
    return {};
  };
  Module.getPreloadedPackage = () => data;
  const script = document.createElement('script');
  script.textContent = new TextDecoder().decode(code);
  document.body.appendChild(script);
  script.remove();
})().catch(fail);
function fail(error) {
  if (Module.onAbort) Module.onAbort(error);
  else document.body.textContent = String(error);
  console.error(error);
}
""" % (compressed(script.with_suffix(".wasm")), compressed(script.with_suffix(".data")), compressed(script))
tag = r'<script\b[^>]*\bsrc="' + re.escape(script.name) + r'"[^>]*></script>'
inline = "<script>" + bootstrap + "</script>"
html, count = re.subn(tag, lambda _: inline, html)
if count != 1:
    raise ValueError(f"Expected one script tag for {script.name}")
tmp = output.with_suffix(".html.tmp")
tmp.write_text(html)
tmp.replace(output)
for path in assets:
    path.unlink()
