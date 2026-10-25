"""Preview the auxiliary prototype and its shared cards at the original root URL."""

import argparse
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


PROTOTYPE_ROOT = Path(__file__).resolve().parent
WEB_ROOT = PROTOTYPE_ROOT.parent.parent
MOUNTED_DIRECTORIES = {"prototypes", "features", "shared"}


class PreviewHandler(SimpleHTTPRequestHandler):
    def translate_path(self, path):
        # Keep the original root bookmark while serving production-owned modules.
        resolved = Path(super().translate_path(path))
        relative = resolved.relative_to(WEB_ROOT)
        if relative.parts and relative.parts[0] == "contracts":
            return str(WEB_ROOT.parent / relative)
        if relative.parts and relative.parts[0] in MOUNTED_DIRECTORIES:
            return str(resolved)
        if relative.parts and relative.parts[0] in {PROTOTYPE_ROOT.name, "aux-device-cards-review"}:
            return str(WEB_ROOT / "prototypes" / relative)
        return str(PROTOTYPE_ROOT / relative)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--bind", default="127.0.0.1")
    args = parser.parse_args()
    handler = partial(PreviewHandler, directory=str(WEB_ROOT))
    with ThreadingHTTPServer((args.bind, args.port), handler) as server:
        print(f"Auxiliary prototype: http://{args.bind}:{args.port}/", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
