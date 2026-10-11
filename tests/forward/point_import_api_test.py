#!/usr/bin/env python3
"""Point-table import jobs against an owned real Forwarder process; no deployed service is used."""
from __future__ import annotations

import argparse
import base64
from collections import Counter
import copy
import hashlib
import io
import json
import re
from pathlib import Path
import shutil
import sqlite3
import sys
import tempfile
import time
import unittest
from urllib.parse import urlsplit
from xml.sax.saxutils import escape, quoteattr
import zipfile

import management_api_test as management

ROOT = Path(__file__).resolve().parents[2]
EXECUTABLE = ROOT / ".build/linux-forward/server/forward/powercomm-forwarderd"
WEB_ROOT = ROOT / "web/forward/dist/client"
IMPORTS = "/api/v1/config/point-imports"
MAPPING = {"id": 0, "name": 1, "type": 2, "inputIoa": 3, "outputIoa": 4, "unit": 5, "description": 6}
VALIDATE_OPENAPI = False
CONTRACT_COUNTS = Counter()


def file_body(content, name="points.csv", format="csv"):
    return {"fileName": name, "format": format, "contentBase64": base64.b64encode(content).decode("ascii")}


def xlsx_cell(reference, value, type="inlineStr", formula=None):
    attributes = f'r={quoteattr(reference)}' + (f' t={quoteattr(type)}' if type else '')
    if formula is not None:
        content = f'<f>{escape(formula)}</f><v>{escape(str(value))}</v>'
    elif type == "inlineStr":
        content = f'<is><t xml:space="preserve">{escape(str(value))}</t></is>'
    else:
        content = f'<v>{escape(str(value))}</v>'
    return f'<c {attributes}>{content}</c>'


def xlsx_fixture(formula=False, dimension="A1:G9", compression=zipfile.ZIP_DEFLATED):
    """A real OOXML ZIP with shared/rich text, sparse physical rows and two worksheets."""
    headers = ''.join(xlsx_cell(f'{chr(65 + index)}3', name) for index, name in enumerate(
        ["Identifier", "Label", "TI", "Input", "Output", "Unit", "Description"]))
    first = ''.join([xlsx_cell("A5", "p-xlsx-1"), xlsx_cell("B5", 0, "s"), xlsx_cell("C5", 1, "n"),
                     xlsx_cell("D5", 10, "n", "5+5" if formula else None), xlsx_cell("E5", 20, "n"),
                     xlsx_cell("G5", "状态说明")])
    second = ''.join([xlsx_cell("A9", "p-xlsx-2"), xlsx_cell("B9", 1, "s"), xlsx_cell("C9", 13, "n"),
                      xlsx_cell("D9", 11, "n"), xlsx_cell("E9", 21, "n"), xlsx_cell("F9", "V"),
                      xlsx_cell("G9", "测量说明")])
    parts = {
        "[Content_Types].xml": '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Default Extension="xml" ContentType="application/xml"/>'
            '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
            '<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
            '<Override PartName="/xl/worksheets/sheet2.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
            '<Override PartName="/xl/sharedStrings.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml"/></Types>',
        "_rels/.rels": '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="root" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>',
        "xl/workbook.xml": '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
            'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets>'
            '<sheet name="点表 α" sheetId="1" r:id="rId1"/>'
            '<sheet name="隐藏点表" sheetId="2" state="hidden" r:id="rId2"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/>'
            '<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet2.xml"/>'
            '<Relationship Id="strings" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings" Target="sharedStrings.xml"/></Relationships>',
        "xl/sharedStrings.xml": '<sst xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" count="2" uniqueCount="2">'
            '<si><r><t>机组</t></r><r><t>一</t></r></si><si><t>远传测量</t></si></sst>',
        "xl/worksheets/sheet1.xml": '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
            f'<dimension ref={quoteattr(dimension)}/><sheetData><row r="1">{xlsx_cell("A1", "导出说明")}</row>'
            f'<row r="3">{headers}</row><row r="5">{first}</row><row r="9">{second}</row></sheetData></worksheet>',
        "xl/worksheets/sheet2.xml": '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData/></worksheet>',
    }
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", compression=compression) as archive:
        for name, content in parts.items():
            archive.writestr(name, content.encode("utf-8"))
    return buffer.getvalue()


class PointImportApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not EXECUTABLE.is_file() or not (WEB_ROOT / "index.html").is_file():
            raise FileNotFoundError("Build the real Forwarder service and Web assets before import API tests")
        management.EXECUTABLE = EXECUTABLE
        if VALIDATE_OPENAPI:
            from jsonschema import Draft202012Validator, FormatChecker
            cls.contract = json.loads((ROOT / "contracts/forward/management/v1/openapi.json").read_text())
            cls.validator_type = Draft202012Validator
            cls.format_checker = FormatChecker()
            cls.validators = {}

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="forwarder-point-import-test-")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.web = self.directory / "web"
        shutil.copytree(WEB_ROOT, self.web)
        self.service = management.OwnedService(self.directory, self.web)
        self.addCleanup(self.service.stop)
        self.service.start()
        self.base = self.api("/api/v1/config")["project"]
        self.base["channels"] = [
            {"id": "input", "name": "Import input", "enabled": True, "protocol": 0, "role": 0,
             "config": {"type": "iec104-client", "remoteAddress": "127.0.0.1", "port": management.available_port(),
                        "commonAddress": 1, "reconnectIntervalMs": 5000, "autoReconnect": True}},
            {"id": "output", "name": "Import output", "enabled": True, "protocol": 0, "role": 1,
             "config": {"type": "iec104-server", "listenAddress": "127.0.0.1", "port": management.available_port(),
                        "commonAddress": 1, "maximumConnections": 4}},
        ]
        self.base["points"] = [{"id": "existing", "name": "Existing point", "description": "retained", "unit": "",
                                "kind": 0, "valueType": 0, "vendor": {"preserve": True}}]
        self.base["vendor"] = {"preserve": True}
        self.config = self.save(self.base)

    def api(self, path, method="GET", body=None, status=200, **kwargs):
        actual, headers, raw = self.service.request(path, method, body, **kwargs)
        self.assertEqual(actual, status, f"{method} {path}: {raw.decode(errors='replace')}\n{self.service.log()}")
        self.assertIn("application/json", headers["Content-Type"])
        payload = json.loads(raw)
        if VALIDATE_OPENAPI:
            self.validate_contract(path, method, status, payload)
        if status >= 400:
            for field in ("code", "message", "traceId"):
                self.assertTrue(payload["error"][field])
            self.assertIsInstance(payload["error"]["resource"], str)
            return payload["error"]
        return payload["data"]

    def validate_contract(self, path, method, status, payload):
        bare = urlsplit(path).path.removeprefix("/api/v1")
        if "point-imports" not in bare and bare != "/config/import-history":
            return
        matched = []
        for template, operations in self.contract["paths"].items():
            if re.fullmatch(re.sub(r"\{[^}]+\}", "[^/]+", template), bare) and method.lower() in operations:
                matched.append((template, operations[method.lower()]))
        self.assertEqual(len(matched), 1, f"No unique OpenAPI operation for {method} {bare}")
        template, operation = matched[0]
        response = operation["responses"].get(str(status), operation["responses"].get("default"))
        self.assertIsNotNone(response, f"No OpenAPI response for {method} {template} {status}")
        while "$ref" in response:
            resolved = self.contract
            for part in response["$ref"][2:].split("/"):
                resolved = resolved[part]
            response = resolved
        key = (method, template, status)
        if key not in self.validators:
            schema = {"components": self.contract["components"], **response["content"]["application/json"]["schema"]}
            self.validator_type.check_schema(schema)
            self.validators[key] = self.validator_type(schema, format_checker=self.format_checker)
        errors = list(self.validators[key].iter_errors(payload))
        self.assertFalse(errors, f"OpenAPI {method} {template} {status}: " + "; ".join(
            f"{list(error.absolute_path)}: {error.message}" for error in errors[:5]))
        CONTRACT_COUNTS[key] += 1

    def save(self, project):
        current = self.api("/api/v1/config/status")
        return self.api("/api/v1/config/draft", "PUT", {"expectedRevision": current["draftRevision"], "project": project})

    def create(self, content, mapping=None, **fields):
        body = {**file_body(content), "expectedRevision": self.config["draftRevision"], "mapping": mapping or MAPPING,
                "inputChannelId": "input", "outputChannelId": "output", **fields}
        job = self.api(IMPORTS, "POST", body, status=202)
        self.assertIn(job["state"], ("queued", "parsing"))
        return job

    def wait(self, job, terminal=("ready", "failed", "cancelled")):
        deadline = time.monotonic() + 12
        previous_bytes = previous_rows = 0
        while time.monotonic() < deadline:
            current = self.api(f"{IMPORTS}/{job['id']}")
            self.assertGreaterEqual(current["progress"]["bytesRead"], previous_bytes)
            self.assertGreaterEqual(current["progress"]["rowsRead"], previous_rows)
            self.assertLessEqual(current["progress"]["bytesRead"], current["source"]["bytes"])
            self.assertIn(current["progress"]["phase"], ("archive", "workbook", "strings", "worksheet", "rows", "complete"))
            previous_bytes = current["progress"]["bytesRead"]
            previous_rows = current["progress"]["rowsRead"]
            if current["state"] in terminal:
                return current
            self.api("/api/v1/health/live")
            time.sleep(0.025)
        self.fail(f"Import job did not complete: {current!r}\n{self.service.log()}")

    def commit(self, job, expected=None, status=200):
        return self.api(f"{IMPORTS}/{job['id']}/commit", "POST",
                        {"expectedRevision": expected or job["baseRevision"]}, status=status)

    def test_inspection_source_identity_and_strict_file_validation(self):
        content = b'\xef\xbb\xbfIdentifier,Name,TI,Input,Output,Unit,Description\r\np1,"Room, one",1,10,20,,"first\r\nsecond"\r\n'
        inspected = self.api(IMPORTS + "/inspect", "POST", file_body(content, "原始.csv"))
        self.assertEqual(inspected["headers"][0], {"index": 0, "name": "Identifier"})
        self.assertEqual(inspected["sampleRows"][0], {"row": 2, "cells": ["p1", "Room, one", "1", "10", "20", "", "first\r\nsecond"]})
        self.assertEqual(inspected["source"], {"fileName": "原始.csv", "format": "csv", "bytes": len(content),
                                                "sha256": hashlib.sha256(content).hexdigest()})
        for encoded in ("Zg", "Zg==\n", "Zh==", "Zg=Z", "猫==="):
            with self.subTest(encoded=encoded):
                self.assertEqual(self.api(IMPORTS + "/inspect", "POST", {**file_body(content), "contentBase64": encoded}, status=400)["code"], "INVALID_BASE64")
        for invalid in (b'Name\n\xff', b'Name\n\xc3'):
            self.assertEqual(self.api(IMPORTS + "/inspect", "POST", file_body(invalid), status=422)["code"], "INVALID_UTF8")
        self.api(IMPORTS + "/inspect", "POST", file_body(content, format="xls"), status=400)
        self.api(IMPORTS + "/inspect", "POST", file_body(content, name="x" * 256), status=400)
        self.assertEqual(self.api(IMPORTS + "/inspect", "POST", file_body(b'x' * (2 * 1024 * 1024 + 1)), status=413)["code"], "PAYLOAD_TOO_LARGE")
        more = b'id,name,ti,in,out\n' + b''.join(f'p{i},Point,1,{i},{i + 100}\n'.encode() for i in range(8))
        self.assertEqual(len(self.api(IMPORTS + "/inspect", "POST", file_body(more))["sampleRows"]), 5)

    def test_csv_append_commit_provenance_and_restart_preserve_atomic_draft(self):
        content = '编号,名称,类型,输入,输出,单位,描述\r\np1,"Room, one",1,10,20,,"first\r\nsecond"\r\np2,电压,13,11,21,V,measurement\r\n'.encode()
        job = self.wait(self.create(content, fileName="真实导入.csv"))
        self.assertEqual(job["state"], "ready")
        self.assertEqual(job["statistics"], {"rowCount": 2, "validRows": 2, "invalidRows": 0, "errorCount": 0, "errorsTruncated": False})
        self.assertEqual(job["preflight"], {"state": "passed"})
        self.assertEqual(job["progress"]["bytesRead"], len(content))
        rows = self.api(f"{IMPORTS}/{job['id']}/rows?offset=1&limit=1")
        self.assertEqual(rows["total"], 2)
        self.assertEqual(rows["items"][0]["id"], "p2")
        self.assertEqual(rows["items"][0]["row"], 3)
        self.assertEqual(self.api("/api/v1/config/status")["draftRevision"], job["baseRevision"])
        self.assertEqual(self.api("/api/v1/config/import-history")["total"], 0)
        committed = self.commit(job)
        config = committed["configuration"]
        self.assertEqual(committed["job"]["state"], "committed")
        self.assertEqual(committed["job"]["committedRevision"], config["draftRevision"])
        self.assertIsNone(config["activeRevision"])
        self.assertIsNone(config["validatedRevision"])
        self.assertEqual(len(config["project"]["points"]), 3)
        self.assertEqual(len(config["project"]["bindings"]), 4)
        self.assertEqual(config["project"]["points"][0], self.base["points"][0])
        self.assertEqual(config["project"]["vendor"], self.base["vendor"])
        self.assertEqual(config["project"]["channels"], self.base["channels"])
        history = self.api("/api/v1/config/import-history?offset=0&limit=1")
        self.assertEqual(history["total"], 1)
        item = history["items"][0]
        self.assertEqual(item["revision"], config["draftRevision"])
        self.assertEqual(item["operator"], "single-admin-token")
        self.assertEqual(item["source"]["sha256"], hashlib.sha256(content).hexdigest())
        self.assertEqual(item["source"]["bytes"], len(content))
        self.assertEqual(item["source"]["fileName"], "真实导入.csv")
        self.assertEqual(item["mapping"], MAPPING)
        self.assertEqual(item["rowCount"], 2)
        self.assertEqual(item["preflight"], {"state": "passed"})
        audits = self.api("/api/v1/audit-events?limit=100")["items"]
        self.assertEqual(len([item for item in audits if item["action"] == "config.point-import" and item["resource"] == config["draftRevision"]]), 1)
        self.api(f"{IMPORTS}/{job['id']}/cancel", "POST", {}, status=409)
        self.assertEqual(self.service.stop(), 0)
        self.service.start()
        self.api(f"{IMPORTS}/{job['id']}", status=404)
        self.assertEqual(self.api("/api/v1/config")["project"], config["project"])
        self.assertEqual(self.api("/api/v1/config/import-history")["items"][0], history["items"][0])

    def test_tsv_mapping_and_no_optional_columns(self):
        content = 'Name\tOutput\tID\tInput\tTI\r\n测点\t42\tp-tsv\t41\t013\r\n'.encode()
        mapping = {"id": 2, "name": 0, "type": 4, "inputIoa": 3, "outputIoa": 1, "unit": None}
        job = self.wait(self.create(content, mapping, format="tsv", fileName="points.tsv"))
        self.assertEqual(job["state"], "ready")
        row = self.api(f"{IMPORTS}/{job['id']}/rows")["items"][0]
        self.assertEqual(row["id"], "p-tsv")
        self.assertEqual(row["type"], 13)
        self.assertEqual(row["unit"], "")
        self.assertEqual(self.commit(job)["configuration"]["project"]["points"][-1]["valueType"], 2)

    def test_xlsx_discovery_selection_header_rows_and_source_identity(self):
        content = xlsx_fixture()
        body = file_body(content, "原始点表.xlsx", "xlsx")
        discovery = self.api(IMPORTS + "/inspect", "POST", body)
        self.assertEqual(discovery["sheets"], [{"name": "点表 α", "state": "visible"}, {"name": "隐藏点表", "state": "hidden"}])
        self.assertIsNone(discovery["selectedSheet"])
        self.assertEqual(discovery["headerRow"], 1)
        self.assertEqual(discovery["headers"], [])
        self.assertEqual(discovery["sampleRows"], [])
        self.assertEqual(discovery["source"], {"fileName": "原始点表.xlsx", "format": "xlsx", "bytes": len(content),
                                               "sha256": hashlib.sha256(content).hexdigest()})
        selected = self.api(IMPORTS + "/inspect", "POST", {**body, "sheetName": "点表 α", "headerRow": 3})
        self.assertEqual(selected["selectedSheet"], "点表 α")
        self.assertEqual(selected["headerRow"], 3)
        self.assertEqual(selected["headers"][3], {"index": 3, "name": "Input"})
        self.assertEqual([row["row"] for row in selected["sampleRows"]], [5, 9])
        self.assertEqual(selected["sampleRows"][0]["cells"], ["p-xlsx-1", "机组一", "1", "10", "20", "", "状态说明"])
        self.assertEqual(selected["source"], {**discovery["source"], "sheetName": "点表 α", "headerRow": 3})
        empty = self.api(IMPORTS + "/inspect", "POST", {**body, "sheetName": "点表 α", "headerRow": 2})
        self.assertEqual(empty["headers"], [])
        self.assertEqual(empty["sampleRows"], [])
        self.api(IMPORTS + "/inspect", "POST", {**body, "sheetName": "不存在"}, status=422)
        for patch in ({"sheetName": ""}, {"sheetName": "x" * 129}, {"sheetName": 1},
                      {"headerRow": 0}, {"headerRow": 1001}, {"headerRow": 1.5}, {"headerRow": "3"}, {"headerRow": True}):
            self.api(IMPORTS + "/inspect", "POST", {**body, **patch}, status=400)
        for format in ("csv", "tsv"):
            for patch in ({"sheetName": "点表 α"}, {"headerRow": 3}):
                self.api(IMPORTS + "/inspect", "POST", {**file_body(b'id,name\np1,Point\n', format=format), **patch}, status=400)

    def test_xlsx_job_commit_physical_rows_and_selection_provenance_survive_restart(self):
        content = xlsx_fixture(dimension="A1:XFD1048576", compression=zipfile.ZIP_STORED)
        job = self.wait(self.create(content, format="xlsx", fileName="选择点表.xlsx", sheetName="点表 α", headerRow=3))
        self.assertEqual(job["state"], "ready")
        self.assertEqual(job["progress"]["phase"], "complete")
        self.assertEqual(job["progress"]["bytesRead"], len(content))
        self.assertEqual(job["progress"]["rowsRead"], 2)
        self.assertEqual(job["statistics"]["rowCount"], 2)
        self.assertEqual(job["source"], {"fileName": "选择点表.xlsx", "format": "xlsx", "bytes": len(content),
                                        "sha256": hashlib.sha256(content).hexdigest(), "sheetName": "点表 α", "headerRow": 3})
        rows = self.api(f"{IMPORTS}/{job['id']}/rows")["items"]
        self.assertEqual([row["row"] for row in rows], [5, 9])
        self.assertEqual(rows[0]["name"], "机组一")
        self.assertEqual(rows[0]["unit"], "")
        committed = self.commit(job)
        config = committed["configuration"]
        self.assertIsNone(config["activeRevision"])
        self.assertIsNone(config["validatedRevision"])
        self.assertEqual(config["project"]["points"][0], self.base["points"][0])
        self.assertEqual(config["project"]["points"][-1]["name"], "远传测量")
        history = self.api("/api/v1/config/import-history")["items"][0]
        self.assertEqual(history["source"], job["source"])
        self.assertEqual(history["mapping"], MAPPING)
        self.assertEqual(self.service.stop(), 0)
        self.service.start()
        self.api(f"{IMPORTS}/{job['id']}", status=404)
        self.assertEqual(self.api("/api/v1/config/import-history")["items"][0], history)

    def test_xlsx_formulas_are_rejected_without_using_cached_values_or_partial_commit(self):
        content = xlsx_fixture(formula=True)
        inspection_error = self.api(IMPORTS + "/inspect", "POST",
                                    {**file_body(content, "formula.xlsx", "xlsx"), "sheetName": "点表 α", "headerRow": 3}, status=422)
        self.assertEqual(inspection_error["code"], "XLSX_FORMULA_UNSUPPORTED")
        self.assertRegex(inspection_error["message"], r"(?:第\s*5\s*行|行\s*5|D5)")
        self.assertRegex(inspection_error["message"], r"(?:第\s*4\s*列|列\s*4|D5)")
        job = self.wait(self.create(content, format="xlsx", sheetName="点表 α", headerRow=3))
        self.assertEqual(job["state"], "failed")
        self.assertGreater(job["statistics"]["errorCount"], 0)
        errors = self.api(f"{IMPORTS}/{job['id']}/errors")["items"]
        self.assertTrue(any(row["row"] == 5 and row["column"] == 3 for row in errors), errors)
        self.commit(job, status=409)
        self.assertEqual(self.api("/api/v1/config")["project"], self.base)
        self.assertEqual(self.api("/api/v1/config/import-history")["total"], 0)

    def test_xlsx_format_selection_and_revision_guards(self):
        content = xlsx_fixture()
        body = {**file_body(content, "points.xlsx", "xlsx"), "expectedRevision": self.config["draftRevision"], "mapping": MAPPING,
                "inputChannelId": "input", "outputChannelId": "output", "sheetName": "点表 α", "headerRow": 3}
        for missing in ("sheetName", "headerRow"):
            self.api(IMPORTS, "POST", {key: value for key, value in body.items() if key != missing}, status=400)
        self.api(IMPORTS, "POST", {**body, "headerRow": 0}, status=400)
        self.api(IMPORTS, "POST", {**body, "sheetName": ""}, status=400)
        self.api(IMPORTS, "POST", {**body, "expectedRevision": "0"}, status=409)
        for format in ("csv", "tsv"):
            self.api(IMPORTS, "POST", {**body, "format": format}, status=400)
        missing = self.wait(self.create(content, format="xlsx", sheetName="不存在", headerRow=3))
        self.assertEqual(missing["state"], "failed")
        cancelled = self.create(content, format="xlsx", sheetName="点表 α", headerRow=3)
        self.api(f"{IMPORTS}/{cancelled['id']}/cancel", "POST", {})
        cancelled = self.wait(cancelled, ("cancelled",))
        self.assertEqual(self.api(f"{IMPORTS}/{cancelled['id']}/rows")["total"], 0)
        self.commit(cancelled, status=409)
        job = self.wait(self.create(content, format="xlsx", sheetName="点表 α", headerRow=3))
        self.assertEqual(job["state"], "ready")
        updated = copy.deepcopy(self.base)
        updated["name"] = "Concurrent edit after XLSX inspection"
        self.save(updated)
        self.assertEqual(self.commit(job, status=409)["code"], "REVISION_CONFLICT")
        self.assertEqual(self.api("/api/v1/config")["project"], updated)

    def test_bad_xlsx_archives_and_expansion_limits_fail_as_jobs_not_utf8(self):
        damaged = b'\xffPK\x03\x04invalid archive'
        inspected = self.api(IMPORTS + "/inspect", "POST", file_body(damaged, "bad.xlsx", "xlsx"), status=422)
        self.assertNotEqual(inspected["code"], "INVALID_UTF8")
        job = self.wait(self.create(damaged, format="xlsx", sheetName="点表 α", headerRow=3))
        self.assertEqual(job["state"], "failed")
        self.assertNotEqual(job["error"]["code"], "INVALID_UTF8")
        self.commit(job, status=409)
        buffer = io.BytesIO()
        with zipfile.ZipFile(io.BytesIO(xlsx_fixture())) as source, zipfile.ZipFile(buffer, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name in source.namelist():
                archive.writestr(name, source.read(name))
            archive.writestr("oversized.xml", b'x' * (16 * 1024 * 1024 + 1))
        bomb = buffer.getvalue()
        self.assertLess(len(bomb), 2 * 1024 * 1024)
        self.api(IMPORTS + "/inspect", "POST", file_body(bomb, "bounded.xlsx", "xlsx"), status=422)
        job = self.wait(self.create(bomb, format="xlsx", sheetName="点表 α", headerRow=3))
        self.assertEqual(job["state"], "failed")
        self.commit(job, status=409)
        self.assertEqual(self.api("/api/v1/config")["project"], self.base)

    def test_request_shapes_and_mapping_are_rejected_before_creating_jobs(self):
        content = b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\n'
        body = {**file_body(content), "expectedRevision": self.config["draftRevision"], "mapping": MAPPING,
                "inputChannelId": "input", "outputChannelId": "output"}
        mappings = [{key: value for key, value in MAPPING.items() if key != "id"},
                    {**MAPPING, "id": -1}, {**MAPPING, "id": 64}, {**MAPPING, "id": 0.5},
                    {**MAPPING, "id": "0"}, {**MAPPING, "id": True}, {**MAPPING, "id": None},
                    {**MAPPING, "unknown": 0}, {**MAPPING, "unit": -1}]
        for mapping in mappings:
            with self.subTest(mapping=mapping):
                self.assertEqual(self.api(IMPORTS, "POST", {**body, "mapping": mapping}, status=400)["code"], "INVALID_REQUEST")
        self.api(IMPORTS, "POST", {**body, "unknown": True}, status=400)
        self.api(IMPORTS + "/inspect", "POST", {**file_body(content), "unknown": True}, status=400)
        job = self.wait(self.create(content))
        self.api(f"{IMPORTS}/{job['id']}/cancel", "POST", {"unknown": True}, status=400)
        self.api(f"{IMPORTS}/{job['id']}/commit", "POST", {"expectedRevision": job["baseRevision"], "unknown": True}, status=400)
        self.api(f"{IMPORTS}/{job['id']}/commit", "POST", {"expectedRevision": 2}, status=400)
        self.assertEqual(self.api("/api/v1/config/status")["draftRevision"], job["baseRevision"])

    def test_row_errors_are_paginated_and_never_partially_commit(self):
        content = b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\np2,Bad type,2,11,21,,\np3,Bad IOA,13,-1,22,,\n'
        job = self.wait(self.create(content))
        self.assertEqual(job["state"], "failed")
        self.assertGreaterEqual(job["statistics"]["errorCount"], 2)
        self.assertEqual(job["statistics"]["validRows"], 1)
        errors = self.api(f"{IMPORTS}/{job['id']}/errors?offset=1&limit=1")
        self.assertGreaterEqual(errors["total"], 2)
        self.assertEqual(len(errors["items"]), 1)
        self.assertIn(errors["items"][0]["row"], (3, 4))
        self.assertIsInstance(errors["items"][0]["column"], int)
        self.assertEqual(self.commit(job, status=409)["code"], "IMPORT_NOT_READY")
        self.assertEqual(self.api("/api/v1/config")["project"], self.base)
        self.assertEqual(self.api("/api/v1/config/import-history")["total"], 0)

    def test_complete_project_preflight_is_required_and_can_fail_on_existing_content(self):
        invalid = copy.deepcopy(self.base)
        invalid["points"][0]["valueType"] = 2
        self.config = self.save(invalid)
        job = self.wait(self.create(b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\n'))
        self.assertEqual(job["state"], "failed")
        self.assertEqual(job["preflight"]["state"], "failed")
        self.assertEqual(job["error"]["code"], "INVALID_CONFIG")
        self.assertIsNone(self.api(f"{IMPORTS}/{job['id']}/errors")["items"][0]["row"])
        self.commit(job, status=409)
        self.assertEqual(self.api("/api/v1/config")["project"], invalid)

    def test_revision_conflict_does_not_change_or_commit_ready_job(self):
        content = b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\n'
        wrong = {**file_body(content), "expectedRevision": "0", "mapping": MAPPING, "inputChannelId": "input", "outputChannelId": "output"}
        self.assertEqual(self.api(IMPORTS, "POST", wrong, status=409)["code"], "REVISION_CONFLICT")
        job = self.wait(self.create(content))
        newer = copy.deepcopy(self.base)
        newer["name"] = "A concurrent edit"
        config = self.save(newer)
        for expected in (job["baseRevision"], config["draftRevision"]):
            self.assertEqual(self.commit(job, expected, status=409)["code"], "REVISION_CONFLICT")
        self.assertEqual(self.api(f"{IMPORTS}/{job['id']}")["state"], "ready")
        self.assertEqual(self.api("/api/v1/config")["project"], newer)
        self.assertEqual(self.api("/api/v1/config/import-history")["total"], 0)

    def test_global_mapping_errors_and_too_many_columns_keep_accurate_error_locations(self):
        short = b'id,name,type\np1,Good,1\n'
        job = self.wait(self.create(short))
        self.assertEqual(job["state"], "failed")
        self.assertIsNone(self.api(f"{IMPORTS}/{job['id']}/errors")["items"][0]["row"])
        wide = (','.join(f'column-{index}' for index in range(65)) + '\n').encode()
        job = self.wait(self.create(wide))
        self.assertEqual(job["state"], "failed")
        error = self.api(f"{IMPORTS}/{job['id']}/errors")["items"][0]
        self.assertEqual(error["row"], 1)
        self.assertEqual(error["column"], 64)
        self.assertEqual(error["code"], "COLUMN_LIMIT_EXCEEDED")

    def test_cancel_payload_cleanup_eviction_and_graceful_shutdown(self):
        content = b'id,name,ti,in,out,unit,description\n' + b''.join(f'p{i},Point {i},1,{i},{i + 10000},,\n'.encode() for i in range(6000))
        job = self.create(content)
        cancelled = self.api(f"{IMPORTS}/{job['id']}/cancel", "POST", {})
        self.assertIn(cancelled["state"], ("cancelling", "cancelled"))
        cancelled = self.wait(job, ("cancelled",))
        self.assertEqual(self.api(f"{IMPORTS}/{job['id']}/rows")["total"], 0)
        self.commit(cancelled, status=409)
        small = b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\n'
        for _ in range(4):
            self.assertEqual(self.wait(self.create(small))["state"], "ready")
        self.api(f"{IMPORTS}/{job['id']}", status=404)
        pending = self.create(content)
        self.api("/api/v1/health/live")
        self.assertEqual(self.service.stop(), 0)
        self.service.start()
        self.api(f"{IMPORTS}/{pending['id']}", status=404)
        self.assertEqual(self.api("/api/v1/config/import-history")["total"], 0)

    def test_provenance_write_failure_rolls_back_revision_and_audit_then_allows_retry(self):
        job = self.wait(self.create(b'id,name,ti,in,out,unit,description\np1,Good,1,10,20,,\n'))
        database = self.service.data / "forwarder.db"
        with sqlite3.connect(database) as connection:
            revision_count = connection.execute("SELECT COUNT(*) FROM revisions").fetchone()[0]
            connection.execute("CREATE TRIGGER fail_import_history BEFORE INSERT ON import_history BEGIN SELECT RAISE(FAIL, 'owned test failure'); END")
        for trigger in ("fail_import_history", "fail_import_audit"):
            self.assertEqual(self.commit(job, status=503)["code"], "STORAGE_UNAVAILABLE")
            with sqlite3.connect(database) as connection:
                self.assertEqual(connection.execute("SELECT COUNT(*) FROM revisions").fetchone()[0], revision_count)
                self.assertEqual(connection.execute("SELECT COUNT(*) FROM import_history").fetchone()[0], 0)
                self.assertEqual(connection.execute("SELECT COUNT(*) FROM audit WHERE action='config.point-import'").fetchone()[0], 0)
                connection.execute(f"DROP TRIGGER {trigger}")
                if trigger == "fail_import_history":
                    connection.execute("CREATE TRIGGER fail_import_audit BEFORE INSERT ON audit WHEN NEW.action='config.point-import' BEGIN SELECT RAISE(FAIL, 'owned audit failure'); END")
            self.assertEqual(self.api("/api/v1/config/status")["draftRevision"], job["baseRevision"])
        self.assertEqual(self.commit(job)["job"]["state"], "committed")

    def test_full_candidate_size_limit_and_pagination_query_guards(self):
        large = copy.deepcopy(self.base)
        large["vendor"]["bounded"] = "x" * (8 * 1024 * 1024 - 180000)
        self.config = self.save(large)
        content = b'id,name,ti,in,out,unit,description\n' + b''.join(f'p{i},Point {i},1,{i},{i + 10000},,\n'.encode() for i in range(600))
        job = self.wait(self.create(content))
        self.assertEqual(job["state"], "failed")
        self.assertEqual(job["error"]["code"], "PAYLOAD_TOO_LARGE")
        self.commit(job, status=409)
        self.assertEqual(self.api("/api/v1/config/status")["draftRevision"], job["baseRevision"])
        for suffix, code in (("rows?limit=101", "INVALID_PAGINATION"), ("errors?offset=-1", "INVALID_PAGINATION"),
                             ("rows?limit=1&limit=2", "INVALID_QUERY"), ("rows?unknown=1", "INVALID_QUERY")):
            self.assertEqual(self.api(f"{IMPORTS}/{job['id']}/{suffix}", status=400)["code"], code)
        self.assertEqual(self.api("/api/v1/config/import-history?unknown=1", status=400)["code"], "INVALID_QUERY")


def main():
    global EXECUTABLE, WEB_ROOT, VALIDATE_OPENAPI
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, default=EXECUTABLE)
    parser.add_argument("--web-root", type=Path, default=WEB_ROOT)
    parser.add_argument("--validate-openapi", action="store_true", help="Validate actual import responses with jsonschema Draft202012Validator (optional jsonschema dependency)")
    options, remaining = parser.parse_known_args()
    EXECUTABLE = options.executable.resolve()
    WEB_ROOT = options.web_root.resolve()
    VALIDATE_OPENAPI = options.validate_openapi
    if not VALIDATE_OPENAPI:
        unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
    else:
        program = unittest.main(argv=[sys.argv[0], *remaining], verbosity=2, exit=False)
        print("Validated OpenAPI responses:", sum(CONTRACT_COUNTS.values()))
        print(json.dumps([{"method": key[0], "path": key[1], "status": key[2], "count": count}
                          for key, count in sorted(CONTRACT_COUNTS.items())], ensure_ascii=False))
        sys.exit(0 if program.result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()
