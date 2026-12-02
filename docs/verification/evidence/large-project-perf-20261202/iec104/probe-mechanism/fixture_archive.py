"""Read and move the formal 200K loopback test fixture, retaining its original authority evidence."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import tempfile

NODE, PROJECT, REVISION = "formal-node-200000-gi", "formal-200000-gi", "formal-revision-200000-gi"
PUBLISH, OWNER = "formal-batch-200000-gi", "formal-test"
HEADS = ("applied.json", "applied.json.bundles/committed.json", "authority.json")
STAGE = Path("applied.json.bundles") / hashlib.sha256(PUBLISH.encode()).hexdigest()


def check(ok, message):
    if not ok: raise ValueError(message)


def read(base, subpath):
    path = base / subpath
    check(not path.is_symlink() and path.resolve().is_relative_to(base.resolve()) and path.is_file(),
          f"missing or unsafe fixture member {subpath}")
    return path.read_bytes()


def verify_digest(obj, key):
    fields = dict(obj)
    supplied = fields.pop(key)
    canonical = json.dumps(fields, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode()
    check(hashlib.sha256(canonical).hexdigest() == supplied, f"invalid {key}")


def inspect(archive, expected_manifest, original_snapshot, exhaustive):
    heads = {key: read(archive,key) for key in HEADS}
    snapshot, commit, book = (json.loads(heads[k]) for k in HEADS)
    verify_digest(snapshot,"snapshotSha256"); verify_digest(commit,"receiptSha256"); verify_digest(book,"sha256")
    authority=book["changes"][-1]["state"]
    check(authority["ownerId"]==OWNER and authority["mode"]=="managed" and authority["nodeId"]==NODE
          and authority["snapshotPath"]==str(original_snapshot) and authority["generation"]==1,
          "original authority does not identify this snapshot/node")
    check(snapshot["formatVersion"]==2 and snapshot["nodeId"]==NODE and snapshot["projectId"]==PROJECT
          and snapshot["configRevision"]==REVISION and snapshot["publicationId"]==commit["publicationId"]==PUBLISH
          and snapshot["bundleGeneration"]==commit["generation"] and snapshot["manifestSha256"]==commit["manifestSha256"]==expected_manifest,
          "unexpected published fixture identity")
    manifest_raw=read(archive,STAGE/"manifest.json")
    check(hashlib.sha256(manifest_raw).hexdigest()==expected_manifest,"manifest content SHA mismatch")
    m=json.loads(manifest_raw)
    check((m["projectId"],m["nodeId"],m["revisionId"],m["mode"])==(PROJECT,NODE,REVISION,"realtimeOnly"),"unexpected project")
    parts={p["partitionId"]:p["channelId"] for p in m["partitions"] if p["pointCount"]==2500}
    check(len(parts)==len(m["partitions"])==80 and len(m["blocks"])==400,"expected 80 × 2500 formal fixture")
    counts={part:0 for part in parts}; inputs={}; outputs=set()
    for i, desc in enumerate(m["blocks"]):
        part=desc["partitionId"]
        if not exhaustive and counts[part]:
            counts[part]+=desc["pointCount"]
            continue
        counts[part]+=desc["pointCount"]
        block=read(archive,STAGE/f"block-{i}.json")
        check(len(block)==desc["byteCount"] and hashlib.sha256(block).hexdigest()==desc["sha256"],"block SHA mismatch")
        model=json.loads(block)
        check(len(model["channels"])==2,"expected only one loopback source and one output per block")
        for channel in model["channels"]:
            cfg=channel["config"]
            if cfg["type"]=="iec104-client":
                p=cfg["port"]
                check(cfg["remoteAddress"]=="127.0.0.1" and cfg.get("localAddress","") in ("","127.0.0.1")
                      and cfg["commonAddress"]==1 and channel["id"]==parts[part]
                      and inputs.setdefault(channel["id"],p)==p,"unexpected source route")
            else:
                check(cfg["type"]=="iec104-server" and cfg["listenAddress"]=="127.0.0.1" and cfg["commonAddress"]==1,
                      "unexpected output route")
                outputs.add(cfg["port"])
    check(all(n==2500 for n in counts.values()) and len(inputs)==80 and len(outputs)==1 and len(set(inputs.values())|outputs)==81,
          "unexpected endpoint count or population")
    out,=outputs
    ports={"inputs":[inputs[f"channel-{i}"] for i in range(80)],"output":out}
    return heads, m, ports


def export(source, destination, expected):
    source=source.resolve(); destination=destination.resolve()
    check(not destination.exists() and not destination.is_relative_to(source),"destination must be new and outside the source")
    destination.parent.mkdir(parents=True,exist_ok=True)
    stage=Path(tempfile.mkdtemp(prefix=".fixture-export-",dir=destination.parent))
    try:
        # Keep the original private head bytes for provenance and recheck them after copying immutable blocks.
        heads,m,_=inspect(source,expected,source/"applied.json",False)
        for key,data in heads.items():
            p=stage/key
            p.parent.mkdir(parents=True,exist_ok=True)
            p.write_bytes(data);p.chmod(0o600)
        (stage/STAGE).mkdir(parents=True)
        for f in ["manifest.json",*(f"block-{i}.json" for i in range(len(m["blocks"])))]:
            (stage/STAGE/f).write_bytes(read(source,STAGE/f))
        check(all(read(source,key)==data for key,data in heads.items()),"authority/committed publication changed during export")
        inspect(stage,expected,source/"applied.json",True)
        (stage/"fixture-origin.json").write_text(json.dumps({"originalSnapshot":str(source/"applied.json"),
            "manifestSha256":expected,"authoritySha256":hashlib.sha256(heads["authority.json"]).hexdigest()}, indent=2)+"\n")
        os.rename(stage,destination)
    finally:
        if stage.exists(): shutil.rmtree(stage)


if __name__=="__main__":
    import argparse
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path);p.add_argument("destination",type=Path);p.add_argument("expected_manifest_sha256")
    a=p.parse_args();export(a.source,a.destination,a.expected_manifest_sha256)
