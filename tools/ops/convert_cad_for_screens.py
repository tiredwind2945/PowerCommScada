#!/usr/bin/env python3
"""Convert a local CAD copy to ASCII DXF for the 2.5D screen generator.

ODA File Converter is an optional separately installed authoring tool. This
helper never uploads the drawing, changes the source, or invokes a shell.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

MAX_BYTES = 80 * 1024 * 1024


def convert(source: Path, output: Path, *, converter: str = "ODAFileConverter",
            headless: bool = False, timeout: int = 120) -> Path:
    source = source.resolve(strict=True)
    output = output.absolute()
    if source.suffix.lower() not in {".dwg", ".dxf"} or not source.is_file():
        raise ValueError("输入必须是本机 DWG 或 DXF 文件。")
    if not 0 < source.stat().st_size <= MAX_BYTES:
        raise ValueError("输入文件须非空且不超过 80 MiB。")
    if output.suffix.lower() != ".dxf" or output.exists():
        raise ValueError("输出必须是尚不存在的 .dxf 文件，已有文件不会覆盖。")
    executable = shutil.which(converter)
    if not executable:
        raise ValueError("未找到 ODA File Converter；请单独安装并加入 PATH，或用 --converter 指定程序。")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="powercomm-cad-") as directory:
        temporary = Path(directory)
        input_dir, output_dir = temporary / "input", temporary / "output"
        input_dir.mkdir(); output_dir.mkdir()
        # Fixed basename avoids input-filter interpretation and only converts
        # this one copy, never other drawings in the source directory.
        shutil.copyfile(source, input_dir / ("drawing" + source.suffix.lower()))
        command = [executable, str(input_dir), str(output_dir), "ACAD2018", "DXF", "0", "0", "drawing.*"]
        if headless or sys.platform.startswith("linux") and not os.environ.get("DISPLAY"):
            xvfb = shutil.which("xvfb-run")
            if not xvfb:
                raise ValueError("无图形环境时需要 xvfb-run；也可在桌面环境运行转换器。")
            command = [xvfb, "-a", *command]
        result = subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                timeout=timeout, check=False)
        candidates = [p for p in output_dir.iterdir() if p.suffix.lower() == ".dxf" and p.is_file()]
        if result.returncode or len(candidates) != 1:
            raise ValueError("CAD 转换未成功生成唯一 DXF，请用 CAD 软件检查或重新导出。")
        converted = candidates[0]
        if not 0 < converted.stat().st_size <= MAX_BYTES:
            raise ValueError("转换结果为空或超过 80 MiB，请先在 CAD 软件中裁剪所需区域。")
        with converted.open("rb") as stream:
            header = stream.read(4096)
        if b"AutoCAD Binary DXF" in header or b"SECTION" not in header or b"\x00" in header:
            raise ValueError("转换结果不是可导入的 ASCII DXF，请重新导出。")
        # Exclusive creation also prevents overwriting a concurrent writer.
        try:
            with output.open("xb") as destination, converted.open("rb") as stream:
                shutil.copyfileobj(stream, destination)
        except FileExistsError as reason:
            raise ValueError("输出文件已存在，已有文件不会覆盖。") from reason
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--converter", default="ODAFileConverter")
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()
    try:
        output = convert(args.source, args.output, converter=args.converter, headless=args.headless)
    except (ValueError, OSError, subprocess.TimeoutExpired) as reason:
        print(f"转换失败：{reason}", file=sys.stderr)
        return 2
    print(f"已生成本机 DXF：{output}")
    print("在工程画面编辑器中打开“生成 2.5D 子页面”，选择 CAD 后导入此文件。")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
