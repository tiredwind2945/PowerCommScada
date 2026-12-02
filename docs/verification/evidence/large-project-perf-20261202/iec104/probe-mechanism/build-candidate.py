"""Build the experimental Forward against copies of the exact locked source and archives."""
import difflib
import hashlib
import json
import os
import shlex
import shutil
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
PHASES = HERE.parent
BUILD = Path(os.environ.get("FORWARD_BUILD_DIR", "/tmp/powercomm-perf-delivery-0kRV6T/build"))
FW = Path(next(l.split("=", 1)[1] for l in (BUILD/"CMakeCache.txt").read_text().splitlines()
               if l.startswith("POWERCOMMFRAMEWORK_SOURCE_DIR:PATH=")))
diag = PHASES/"diagnostic/libpowercommforwarder_scada.a"
assert diag.is_file()
plans = subprocess.check_output(["ninja", "-C", BUILD, "-t", "commands", "powercommforwarder"], text=True).splitlines()
patches = []
objects = []
def replace_once(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError(f"locked source does not match: {old}")
    return text.replace(old, new)
def overlay(file, edits):
    original_path = FW / file
    original = original_path.read_text()
    revised = original
    for old, new in edits:
        revised = replace_once(revised, old, new)
    patches.extend(difflib.unified_diff(original.splitlines(True), revised.splitlines(True),
                                        fromfile="a/"+file, tofile="b/"+file))
    dst = HERE/"src"/file
    dst.parent.mkdir(exist_ok=True, parents=True)
    dst.write_text(revised)
    cc = shlex.split(next(cmd for cmd in plans if " -c " in cmd and cmd.endswith(str(original_path))))
    obj = HERE/(dst.name+".o")
    for flag, value in (("-MT",str(obj)),("-MF",str(obj)+".d"),("-o",str(obj)),("-c",str(dst))):
        cc[cc.index(flag)+1] = value
    cc[1:1] = ["-iquote",str(original_path.parent)]
    subprocess.run(cc, cwd=BUILD, check=True)
    objects.append(obj)

overlay("app/src/protocol/iec104endpoints.cpp", [
    ('''    { return m_server.setInterrogationBusyFlag(std::move(flag)); }''',
     '''    {
        // Enable bounded protocol writes only for an endpoint given the host's
        // observed-output barrier. Keep its per-target readiness definition.
        const bool observed = bool(flag);
        const bool installed = m_server.setInterrogationBusyFlag(std::move(flag));
        if (installed && observed && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVED_BATCH")==1)
            m_batchOutput = true;
        return installed;
    }''')])
overlay("app/src/runtime/channelmanager.cpp", [
    ('''if (m_preservePublishOrder && next.forwardRuleId && forwardedBindings.contains(next.bindingId.value)) break;
        if (m_preservePublishOrder && next.forwardRuleId) forwardedBindings.insert(next.bindingId.value);''',
     '''if (next.forwardRuleId && forwardedBindings.contains(next.bindingId.value)) break;
        if (next.forwardRuleId) forwardedBindings.insert(next.bindingId.value);''')])
overlay("app/src/runtime/projectruntime.cpp", [
    ('''if(!m_orderedOutput && outcome.disposition!=RequestDisposition::Succeeded''',
     '''const bool observedBatch = m_interrogationBarriers.contains(outcome.channelId.value)
                        && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVED_BATCH")==1;
                    if(!m_orderedOutput && outcome.disposition!=RequestDisposition::Succeeded
                        && (!observedBatch || (outcome.effect==EffectCertainty::NotApplied
                            && outcome.evidence==CompletionEvidence::None
                            && state->latest.propagation.propagationId==outcome.propagation.propagationId))'''),
    ('''            if (m_orderedOutput) {
                it->batchInFlight.insert''',
     '''            if (m_orderedOutput || (m_interrogationBarriers.contains(channelId.value)
                && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OBSERVED_BATCH")==1)) {
                it->batchInFlight.insert''')])
(HERE/"candidate.patch").write_text("".join(patches))
archive = HERE/"libpowercomm_app.a"
shutil.copy2(BUILD/"framework/app/libpowercomm_app.a", archive)
subprocess.run(["ar", "rs", str(archive), *map(str, objects)], check=True)
link=shlex.split(next(cmd for cmd in plans if " -o server/forward/powercomm-forwarderd " in cmd))
link=link[link.index("&&")+1:link.index("&&",2)]
for default, name in [(True,"default"),(False,"candidate")]:
    command=list(link)
    command[command.index("-o")+1]=str(HERE/("powercomm-forwarderd-"+name))
    command=[str(diag) if x=="server/forward/libpowercommforwarder_scada.a" else
             str(archive) if not default and x=="framework/app/libpowercomm_app.a" else x for x in command]
    subprocess.run(command, cwd=BUILD, check=True)
def sha(p):
    with p.open("rb") as f: return hashlib.file_digest(f, "sha256").hexdigest()
meta={"lockSource":str(FW),"sourceCommit":subprocess.check_output(["git","-C",FW,"rev-parse","HEAD"],text=True).strip(),
      "scadaProbeArchiveSha256":sha(diag),"originalAppArchiveSha256":sha(BUILD/"framework/app/libpowercomm_app.a"),
      "candidateAppArchiveSha256":sha(archive),"patchedObjects":{o.name:sha(o) for o in objects},
      "defaultForwardSha256":sha(HERE/"powercomm-forwarderd-default"),"candidateForwardSha256":sha(HERE/"powercomm-forwarderd-candidate")}
(HERE/"build.json").write_text(json.dumps(meta,indent=2)+"\n")
