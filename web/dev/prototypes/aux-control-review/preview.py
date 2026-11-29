"""Keep the existing preview command pointed at the maintained auxiliary prototype."""

from pathlib import Path
import runpy
import sys


if __name__ == "__main__":
    if not any(argument == "--port" or argument.startswith("--port=") for argument in sys.argv[1:]):
        sys.argv.extend(["--port", "8000"])
    runpy.run_path(str(Path(__file__).resolve().parents[1] / "aux-control-review-v2" / "preview.py"),
                   run_name="__main__")
