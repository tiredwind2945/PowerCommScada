#!/usr/bin/env python3
"""Read-only name corpus from Framework fixtures; never imports an engineering project.

XLSX uses Python's standard ZIP/XML reader. Legacy XLS replay requires xlrd 2.0.1
in the test interpreter only; this does not add XLS support to production import.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET
import zipfile

NS = {"s": "http://schemas.openxmlformats.org/spreadsheetml/2006/main"}
NAME_HEADERS = {"名称", "描述", "点名", "信号描述", "信号名称", "遥信名称", "遥测名", "遥信量名称", "遥测量名称", "遥控量名称", "测点名称", "点名称"}
CONTEXT_HEADERS = {"间隔名称", "回路名称"}


def xlsx_sheets(path):
    with zipfile.ZipFile(path) as archive:
        if sum(part.file_size for part in archive.infolist()) > 32 * 1024 * 1024:
            raise ValueError("fixture expansion exceeds 32 MiB")
        strings = []
        if "xl/sharedStrings.xml" in archive.namelist():
            strings = ["".join(node.itertext()) for node in ET.fromstring(archive.read("xl/sharedStrings.xml"))]
        relationships = {node.attrib["Id"]: node.attrib["Target"] for node in ET.fromstring(archive.read("xl/_rels/workbook.xml.rels"))}
        for sheet in ET.fromstring(archive.read("xl/workbook.xml")).find("s:sheets", NS):
            target = relationships[sheet.attrib["{http://schemas.openxmlformats.org/officeDocument/2006/relationships}id"]]
            target = target.lstrip("/") if target.startswith("/") else "xl/" + target
            rows = []
            for row in ET.fromstring(archive.read(target)).findall(".//s:sheetData/s:row", NS):
                values = []
                for cell in row:
                    column = 0
                    for letter in re.match(r"[A-Z]+", cell.attrib["r"])[0]:
                        column = column * 26 + ord(letter) - ord("A") + 1
                    while len(values) < column:
                        values.append("")
                    value = cell.find("s:v", NS)
                    inline = cell.find("s:is", NS)
                    text = value.text if value is not None else "".join(inline.itertext()) if inline is not None else ""
                    values[column - 1] = strings[int(text)] if cell.attrib.get("t") == "s" else str(text or "")
                rows.append((int(row.attrib["r"]), values))
            yield sheet.attrib["name"], rows


def xls_sheets(path):
    import xlrd
    book = xlrd.open_workbook(path, on_demand=True)
    try:
        for sheet in book.sheets():
            yield sheet.name, [(index + 1, [str(value).strip() for value in sheet.row_values(index)]) for index in range(sheet.nrows)]
    finally:
        book.release_resources()


def read_corpus(root):
    records, files = [], []
    for path in sorted((root / "tests/data/stations").rglob("*")):
        if path.suffix.lower() not in {".xlsx", ".xls"}:
            continue
        relative = path.relative_to(root).as_posix()
        evidence = {"file": relative, "sha256": hashlib.sha256(path.read_bytes()).hexdigest(), "sheets": []}
        files.append(evidence)
        for sheet, rows in (xls_sheets(path) if path.suffix.lower() == ".xls" else xlsx_sheets(path)):
            detail = {"name": sheet, "records": 0}
            evidence["sheets"].append(detail)
            if not re.search("遥信|遥测|遥控|遥调", sheet):
                detail["ignored"] = "非点表工作表"
                continue
            header = None
            for index, (row_number, cells) in enumerate(rows[:12]):
                headers = [re.sub(r"\s+", "", cell) for cell in cells]
                columns = [i for i, value in enumerate(headers) if value in NAME_HEADERS or value.startswith("实际信号")]
                if len(columns) == 1:
                    header = index, row_number, columns[0], next((i for i, value in enumerate(headers) if value in CONTEXT_HEADERS), None)
                    break
            if header is None:
                detail["error"] = "点名列未唯一识别"
                continue
            index, row_number, column, context_column = header
            detail.update({"headerRow": row_number, "nameColumn": column})
            for source_row, cells in rows[index + 1:]:
                name = cells[column].strip() if column < len(cells) else ""
                if not name or not cells or not re.fullmatch(r"\d+(?:\.0)?", cells[0].strip()):
                    continue
                context = cells[context_column].strip() if context_column is not None and context_column < len(cells) else ""
                records.append({"name": name, "sheet": sheet.strip(), "contextName": context, "fileId": relative, "row": source_row, "station": path.parent.name})
                detail["records"] += 1
    return {"schemaVersion": 1, "files": files, "records": records}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--framework-source", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    result = read_corpus(args.framework_source.resolve())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    errors = [f"{item['file']} / {sheet['name']}: {sheet['error']}" for item in result["files"] for sheet in item["sheets"] if "error" in sheet]
    print(json.dumps({"workbooks": len(result["files"]), "records": len(result["records"]), "errors": errors}, ensure_ascii=False))
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
