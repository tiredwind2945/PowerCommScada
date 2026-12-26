"use strict";

// Capacity scenarios use authenticated draft APIs to create the same IEC104
// input before bulk loading their scene-specific measurements.
const assert = require("node:assert/strict");

module.exports = ({context, origin, login}) => {
  const projectId = "default-project", nodeId = "loop-node", channelId = "loop-channel";
  const draft = {projectId, revisionId:"loop-revision"};
  const nodeDraft = {...draft, nodeId};
  const headers = {Origin: origin, "X-CSRF-Token": login.csrfToken};
  const get = async (path, scope = nodeDraft) => {
    const response = await context.request.get(origin + path + "?" + new URLSearchParams(scope));
    assert.equal(response.status(), 200, path);
    return response.json();
  };
  const submit = async (path, data, statuses = [201]) => {
    const response = await context.request.post(origin + path, {headers, maxRedirects:0, maxRetries:0, data:{schemaVersion:"1", ...data}});
    const body = await response.json();
    const fencedDispatch = path === "/api/v1/publication-tasks/dispatch" && statuses.includes(202)
      && response.status() === 503 && body.code === "SCOPE_RESULT_UNKNOWN";
    assert.ok(statuses.includes(response.status()) || fencedDispatch, path + " " + (body.code || response.status()) + " " + (body.message || ""));
    return body;
  };
  async function configure(port) {
    await submit("/api/v1/draft-revisions", {...draft, expectedActiveRevisionId:null,
      expectedProjectRowVersion:"1", changeNote:"isolated first-publication acceptance"});
    const setup = "/api/v1/engineering/setup";
    const current = await get(setup, draft);
    const saved = await submit(setup + "?projectId=" + projectId, {...draft, operationId:"capacity-station",
      expectedSetupRowVersion:current.setupRowVersion, expectedRevisionRowVersion:current.revisionRowVersion,
      setup:{schemaVersion:1, projectId, scheme:process.env.POWERCOMMSCADA_LOOP_COLLECTOR==="1"?"central":"auxiliary",
        ...(process.env.POWERCOMMSCADA_LOOP_AUX_MIXED === "1" ? {historyRecordingEnabled:true} : {}),
        sources:[], drawings:[], resolutions:{},stationInfo:{name:"隔离模拟站", voltageLevel:"110", city:"上海"}}}, [200,201]);
    const channel = await submit("/api/v1/draft-channels", {...nodeDraft, channelId,
      expectedRevisionRowVersion:saved.revisionRowVersion, enabled:true, iec104Client:{schemaVersion:1,
        configType:"iec104Client", remoteAddress:"127.0.0.1", port, localAddress:"",
        commonAddress:1, stationTimeZone:"UTC", autoReconnect:true, reconnectIntervalMs:200,
        automaticGeneralInterrogation:true}});
    assert.equal(channel.channelId, channelId);
    return submit("/api/v1/draft-points", {...draft, pointId:"loop-point", name:"模拟开关",
      type:"single_point", unit:"", expectedRevisionRowVersion:(await get("/api/v1/draft-points/list", draft)).revisionRowVersion,
      ...(process.env.POWERCOMMSCADA_LOOP_COLLECTOR==="1"?{stateSemantics:{schemaVersion:1,
        falseText:"分",trueText:"合",origin:"manual",ruleVersion:"",category:""}}:{}),
      iec104Inputs:[{bindingId:"loop-binding", channelId, ioa:1001, typeId:1, enabled:true}],
      historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,
        maximumGapMillis:null,floatDeadband:0,inputSource:"realtime"}});
  }
  async function publish(publicationId) {
    const artifact = await get("/api/v1/draft-artifacts");
    await submit("/api/v1/draft-artifacts", {...nodeDraft, expectedRevisionRowVersion:artifact.revisionRowVersion,
      expectedArtifactRowVersion:artifact.artifactRowVersion}, [200, 201]);
    const source = await get("/api/v1/publication-sources");
    assert.equal(source.activationRequired, true);
    await submit("/api/v1/activation-tasks", {...nodeDraft, publicationId, sourceRowVersion:source.sourceRowVersion,
      artifactRowVersion:source.artifactRowVersion, expectedActualRevision:source.expectedActualRevision});
    return submit("/api/v1/publication-tasks/dispatch", {projectId,nodeId,publicationId}, [202]);
  }
  return {configure, publish};
};
