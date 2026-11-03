#!/usr/bin/env python3
"""Independently inspect the generated unit-test XLSX and browser print PDF.

Requires openpyxl and pypdf; accepts local isolated test artifacts only.
"""
import argparse
import xml.etree.ElementTree as ET
from zipfile import ZipFile
from openpyxl import load_workbook
from pypdf import PdfReader


def verify(xlsx, pdf):
    with ZipFile(xlsx) as archive:
        assert len(archive.namelist()) == 7
        for name in archive.namelist():
            ET.fromstring(archive.read(name))
    workbook = load_workbook(xlsx, data_only=False)
    assert workbook.sheetnames == ["说明", "结果", "质量与取值证据"]
    assert workbook["结果"]["B2"].value == "=1+1 中文"
    assert workbook["结果"]["B2"].data_type == "s"
    assert workbook["结果"]["G2"].value == "18446744073709551615"
    assert not any(cell.data_type == "f" for sheet in workbook for row in sheet for cell in row)
    pages = PdfReader(pdf).pages
    texts = [page.extract_text() for page in pages]
    assert sum(text.count("18446744073709551615") for text in texts) == 120
    assert all("点位" in text for text in texts)
    assert all(float(page.mediabox.width) > float(page.mediabox.height) for page in pages)
    print(f"PASS: XLSX text precision, Chinese, no formulas; all 120 print rows, {len(pages)} landscape pages with repeated headers")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xlsx", required=True)
    parser.add_argument("--pdf", required=True)
    options = parser.parse_args()
    verify(options.xlsx, options.pdf)
