import json
import sys
from pathlib import Path

run = Path(sys.argv[1])
rows = [json.loads(s) for s in (run/"timeline.jsonl").read_text().splitlines() if s]
rows.sort(key=lambda r:r["monoUs"])
def first(event, pred=lambda r:True):
    return next((r for r in rows if r.get("event")==event and pred(r)),None)
spawn = first("forward_restart_spawn")
if not spawn:
    raise SystemExit("no recorded Forward spawn")
def ts(row): return round((row["monoUs"]-spawn["monoUs"])/1e6,6) if row else None
def level(key,n): return lambda r:r.get(key)==n
def secdiff(a,b): return round(ts(b)-ts(a),6) if a and b else None
inputs=[first("input_observed",level("unique",n)) for n in (1,100000,200000)]
outputs=[first("output_modeled",level("unique",n)) for n in (1,100000,200000)]
admitted=first("gi_act_con",lambda r:not r["negative"])
sent=first("gi_sent",level("attempt",admitted["attempt"])) if admitted else None
lines=[json.loads(s) for s in (run/"resources.jsonl").read_text().splitlines() if s]
finish=first("gi_finished",lambda r:r["passed"])
meta=json.loads((run/"run.json").read_text())
result={
    "boundary":meta["boundary"],"mode":run.name,"observedBatch":meta["observedBatch"],"exitCode":meta.get("exitCode"),
    "strictSuccess":bool(first("isolated_node_restart_verified")),"attempts":sum(r["event"]=="gi_sent" for r in rows),
    "negativeACT_CON":sum(r["event"]=="gi_act_con" and r["negative"] for r in rows),"source":first("receiver_input_coverage_ready"),
    "receiver":finish,"inputObservedSeconds":list(map(ts,inputs)),"outputModelledSeconds":list(map(ts,outputs)),
    "receiverConnectSeconds":ts(first("secondary_receiver_connect")),"receiverConnectedSeconds":ts(first("secondary_receiver_connected")),
    "firstGiSendSeconds":ts(first("gi_sent")),"successfulGiSentSeconds":ts(sent),"acceptedACT_CONSeconds":ts(admitted),
    "receiverFirstPointSeconds":ts(first("gi_received",level("unique",1))),
    "receiverLastPointSeconds":ts(first("gi_received",level("unique",200000))),
    "giCompletedSeconds":ts(finish),"verifiedSeconds":ts(first("isolated_node_restart_verified")),
    "acquisitionToOutputSeconds":secdiff(inputs[-1],outputs[-1]),"acceptedGIToFinishSeconds":secdiff(admitted,finish),
    "forwardPeakMemoryKiB":max((p.get("VmHWM",0) for l in lines for p in l["children"].values()),default=0),
    "fixturePeakMemoryKiB":max((l["fixture"].get("VmHWM",0) for l in lines),default=0),
    "inputCoverage":first("input_delivery_counters"),"outputCoverage":first("output_delivery_counters"),
    "outcomeDiagnosis":first("batch_outcomes_complete"),"wireDiagnosis":first("failure_diagnosis_gi")}
print(json.dumps(result,indent=2))
