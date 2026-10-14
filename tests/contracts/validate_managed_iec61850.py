#!/usr/bin/env python3
"""Validate captured real MMS acceptance HTTP responses and negotiated wire examples."""
import argparse,json
from pathlib import Path
import jsonschema

ROOT=Path(__file__).resolve().parents[2]
MAPPING={
 ("POST","/api/v1/auth/login"):"auth-session.schema.json",
 ("POST","/api/v1/auth/password"):"auth-password-change-response.schema.json",
 ("POST","/api/v1/draft-revisions"):"draft-revision-response.schema.json",
 ("POST","/api/v1/draft-channels"):"draft-channel-response.schema.json",
 ("POST","/api/v1/draft-points"):"draft-point-response.schema.json",
 ("POST","/api/v1/draft-artifacts"):"draft-artifact-saved.schema.json",
 ("GET","/api/v1/draft-artifacts"):"draft-artifact-versions.schema.json",
 ("GET","/api/v1/publication-sources"):"publication-source-response.schema.json",
 ("POST","/api/v1/activation-tasks"):"publication-task-response.schema.json",
 ("POST","/api/v1/publication-tasks"):"publication-task-response.schema.json",
 ("GET","/api/v1/publication-tasks"):"publication-task-response.schema.json",
 ("POST","/api/v1/publication-tasks/dispatch"):"publication-dispatch-response.schema.json",
 ("POST","/api/v1/publication-tasks/reconcile"):"publication-reconcile-response.schema.json",
 ("GET","/api/v1/realtime/points/latest"):"realtime-point-response.schema.json",
 ("GET","/api/v1/projects"):"project-directory-response.schema.json",
}
def main(path):
 files={p.name:p for p in (ROOT/"contracts").rglob("*.schema.json")}
 store={json.loads(p.read_text()).get("$id",p.as_uri()):json.loads(p.read_text()) for p in files.values()}
 count=0
 for item in json.loads(Path(path).read_text()):
  if item["status"]>=300:continue
  name=MAPPING[(item["method"],item["path"].split("?")[0])]
  p=files[name];schema=json.loads(p.read_text())
  jsonschema.Draft202012Validator(schema,resolver=jsonschema.RefResolver(p.as_uri(),schema,store=store)).validate(item["body"]);count+=1
 p=files["forward-welcome.schema.json"];schema=json.loads(p.read_text());validator=jsonschema.Draft202012Validator(schema)
 for name in ["forward-welcome.json","forward-welcome-negotiated.json"]:validator.validate(json.loads((p.parent/"examples"/name).read_text()))
 point=json.loads(files["draft-point-create.schema.json"].read_text());validator=jsonschema.Draft202012Validator(point,resolver=jsonschema.RefResolver(files["draft-point-create.schema.json"].as_uri(),point,store=store))
 body={"schemaVersion":"1","projectId":"project-1","revisionId":"revision-1","pointId":"point-1","type":"single_point","name":"MMS status","unit":"","expectedRevisionRowVersion":"1","iec104Inputs":[],"historyPolicy":None,"inputProtocol":"iec61850"}
 validator.validate(body)
 for wrong in [{k:v for k,v in body.items() if k!="inputProtocol"},{**body,"type":"double_point"}]:
  assert list(validator.iter_errors(wrong)),"invalid MMS/old create shape accepted"
 print(f"PASS: {count} captured real HTTP responses, old/new Welcome, MMS/legacy request bounds")
if __name__=="__main__":
 parser=argparse.ArgumentParser(description=__doc__);parser.add_argument("responses");main(parser.parse_args().responses)
