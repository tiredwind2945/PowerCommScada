"""Preview V2 at / and retain explicit V1/shared frontend module URLs."""

import argparse
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


PROTOTYPE_ROOT = Path(__file__).resolve().parent
WEB_ROOT = PROTOTYPE_ROOT.parent.parent.parent


class PreviewHandler(SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def translate_path(self, path):
        relative = Path(super().translate_path(path)).relative_to(WEB_ROOT)
        if relative.parts and relative.parts[0] == "contracts":
            return str(WEB_ROOT.parent / relative)
        if relative.parts and relative.parts[0] == "prototypes":
            return str(WEB_ROOT / "dev" / relative)
        if relative.parts and relative.parts[0] in {"features", "shared"}:
            return str(WEB_ROOT / relative)
        if relative.parts and relative.parts[0] == "aux-device-cards-review":
            return str(WEB_ROOT / "dev" / "prototypes" / relative)
        return str(PROTOTYPE_ROOT / relative)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8012)
    parser.add_argument("--bind", default="127.0.0.1")
    args = parser.parse_args()
    handler = partial(PreviewHandler, directory=str(WEB_ROOT))
    with ThreadingHTTPServer((args.bind, args.port), handler) as server:
        print(f"Auxiliary V2: http://{args.bind}:{args.port}/#overview", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
