"use strict";

// Configure only an unpublished draft through shipped, authenticated APIs.
// The caller owns device seeding, explicit publication and all measurements.
const assert = require("node:assert/strict");

const projectId = "default-project", revisionId = "loop-revision", nodeId = "loop-node";
const physicalCount = 4080, booleanCount = 3072, calculationCount = 16;
const historyPolicy = Object.freeze({schemaVersion: 1, onValueChange: true,
  onQualityChange: true, periodicMillis: null, maximumGapMillis: null,
  floatDeadband: 0, inputSource: "realtime"});

async function setup({context, origin, login, createdPoint}) {
  assert.ok(context?.request && typeof origin === "string" && login?.csrfToken);
  assert.equal(createdPoint.projectId, projectId);
  assert.equal(createdPoint.revisionId, revisionId);
  assert.equal(createdPoint.type, "single_point");
  assert.equal(createdPoint.iec104Inputs.length, 1);
  const originalInput = createdPoint.iec104Inputs[0];
  const channelId = originalInput.channelId;
  const query = new URLSearchParams({projectId, revisionId});
  const headers = {Origin: origin, "X-CSRF-Token": login.csrfToken};
  const request = async (method, route, data, status = 200) => {
    const response = await context.request[method](origin + route,
      data === undefined ? {} : {headers, data});
    const text = await response.text();
    assert.equal(response.status(), status, `${method.toUpperCase()} ${route}: ${text}`);
    const body = JSON.parse(text);
    assert.equal(body.projectId, projectId);
    if (body.revisionId !== undefined) assert.equal(body.revisionId, revisionId);
    return body;
  };

  const engineering = await request("get", `/api/v1/engineering/setup?${query}`);
  assert.equal(engineering.setup.historyRecordingEnabled, true, "mixed workload requires project history recording");
  const initial = await request("get", `/api/v1/draft-points/list?${query}`);
  assert.equal(initial.points.length, 1, "mixed fixture requires its original single draft point");
  assert.equal(initial.points[0].pointId, createdPoint.pointId);
  assert.equal(initial.nextAfterPointId, null);
  let revision = BigInt(initial.revisionRowVersion);
  const channels = await request("get", `/api/v1/draft-channels/list?${query}`);
  assert.equal(BigInt(channels.revisionRowVersion), revision);
  const channel = channels.channels.find(item => item.channelId === channelId);
  assert.ok(channel?.enabled && channel.iec104Client, "existing enabled IEC104 channel");
  assert.equal(channel.nodeId, nodeId);
  if (channel.iec104Client.stationTimeZone !== "UTC") {
    await request("put", "/api/v1/draft-channels", {schemaVersion: "1", projectId,
      revisionId, channelId, nodeId, expectedRevisionRowVersion: String(revision),
      expectedChannelRowVersion: channel.rowVersion, enabled: true,
      iec104Client: {...channel.iec104Client, stationTimeZone: "UTC"}});
    ++revision;
  }

  const physicalPoints = Array.from({length: physicalCount}, (_, index) => {
    const analog = index >= booleanCount && index < physicalCount - 1;
    const soe = index === physicalCount - 1;
    const history = index < 32 || index >= booleanCount && index < booleanCount + 32;
    const label = soe ? "混合SOE" : analog ? history ? "混合历史量测" : "混合量测"
      : history ? "混合历史遥信" : "混合遥信";
    return {index, pointId: index ? `aux-mixed-${String(index).padStart(4, "0")}`
      : createdPoint.pointId, type: analog ? "analog" : "single_point",
      name: `${label}${String(index).padStart(4, "0")}`, unit: "",
      bindingId: index ? `aux-mixed-binding-${index}` : originalInput.bindingId,
      channelId, nodeId, ioa: soe ? 6001 : 1001 + index,
      typeId: soe ? 30 : analog ? 13 : 1, historyPolicy: history ? {...historyPolicy} : null};
  });
  const pointPayload = point => ({schemaVersion: "1", projectId, revisionId,
    pointId: point.pointId, type: point.type, name: point.name, unit: point.unit,
    expectedRevisionRowVersion: String(revision), historyPolicy: point.historyPolicy,
    iec104Inputs: [{bindingId: point.bindingId, channelId, ioa: point.ioa,
      typeId: point.typeId, enabled: true}]});
  const first = await request("put", "/api/v1/draft-points", {
    ...pointPayload(physicalPoints[0]), expectedPointRowVersion: initial.points[0].rowVersion});
  assert.deepEqual(first.iec104Inputs, pointPayload(physicalPoints[0]).iec104Inputs);
  assert.deepEqual(first.historyPolicy, historyPolicy);
  ++revision;
  for (const point of physicalPoints.slice(1)) {
    const saved = await request("post", "/api/v1/draft-points", pointPayload(point), 201);
    assert.equal(saved.pointId, point.pointId);
    assert.equal(saved.type, point.type);
    assert.deepEqual(saved.iec104Inputs, pointPayload(point).iec104Inputs);
    assert.deepEqual(saved.historyPolicy, point.historyPolicy);
    ++revision;
    if (point.index % 512 === 0)
      console.log(`Auxiliary mixed draft: ${point.index + 1}/${physicalCount} physical inputs`);
  }

  const analogInputs = physicalPoints.slice(booleanCount, booleanCount + 32);
  const definitions = Array.from({length: calculationCount}, (_, index) => {
    const inputs = analogInputs.slice(index * 2, index * 2 + 2);
    return {pointId: `aux-mixed-average-${String(index).padStart(2, "0")}`,
      valueType: "float64", unit: "", maxSkewMillis: 30000,
      inputs: inputs.map(point => ({pointId: point.pointId, nodeId,
        valueType: "float64", unit: "", maxAgeMillis: 60000})),
      expression: {op: "divide", args: [{op: "add", args:
        inputs.map(point => ({op: "ref", pointId: point.pointId}))},
      {op: "constant", valueType: "float64", value: 2}]}};
  });
  for (const [index, definition] of definitions.entries()) {
    const saved = await request("post", "/api/v1/draft-points", {schemaVersion: "1",
      projectId, revisionId, pointId: definition.pointId, type: "analog",
      name: `混合中心平均${String(index).padStart(2, "0")}`, unit: "",
      sourceKind: "unbound", expectedRevisionRowVersion: String(revision),
      iec104Inputs: [], historyPolicy: {...historyPolicy}}, 201);
    assert.equal(saved.pointId, definition.pointId);
    assert.deepEqual(saved.iec104Inputs, []);
    assert.deepEqual(saved.historyPolicy, historyPolicy);
    ++revision;
  }
  const calculationDraft = await request("get", `/api/v1/calculations/draft?${query}`);
  assert.equal(BigInt(calculationDraft.revisionRowVersion), revision);
  assert.equal(calculationDraft.configuration.definitions.length, 0);
  const configuration = {schemaVersion: 1, projectId, revisionId, definitions};
  const operationId = "aux-mixed-calculation-setup";
  const calculationReceipt = await request("put", "/api/v1/calculations/draft", {
    schemaVersion: 1, projectId, revisionId, expectedRevisionRowVersion: String(revision),
    expectedConfigurationRowVersion: calculationDraft.configurationRowVersion,
    operationId, configuration});
  assert.equal(calculationReceipt.operationId, operationId);
  assert.equal(calculationReceipt.replayed, false);
  ++revision;
  assert.equal(BigInt(calculationReceipt.revisionRowVersion), revision);

  const alarmDraft = await request("get", `/api/v1/alarms/draft?${query}`);
  assert.equal(BigInt(alarmDraft.revisionRowVersion), revision);
  assert.equal(alarmDraft.rules.length, 0, "mixed fixture must start without unrelated rules");
  const rules = physicalPoints.slice(0, 32).map((point, index) => ({schemaVersion: 1,
    projectId, nodeId, ruleId: `aux-mixed-alarm-${String(index).padStart(2, "0")}`,
    ruleVersion: "v1", configRevision: revisionId, pointId: point.pointId,
    bindingId: point.bindingId, channelId, kind: "booleanEquals", booleanValue: true,
    doublePointValue: "on", threshold: 0, hysteresis: 0,
    activationDelayMillis: 0, recoveryDelayMillis: 0}));
  for (const rule of rules) {
    const saved = await request("put", "/api/v1/alarms/draft", {schemaVersion: 1,
      projectId, revisionId, expectedRevisionRowVersion: String(revision),
      expectedRuleRowVersion: "0", enabled: true, rule});
    assert.deepEqual(saved.record.rule, rule);
    assert.equal(saved.record.enabled, true);
    ++revision;
    assert.equal(BigInt(saved.revisionRowVersion), revision);
  }

  // Read every saved point through the bounded product list, rather than
  // inferring the final inventory from the number of successful POST calls.
  const savedPoints = [];
  let afterPointId = "";
  do {
    const pageQuery = new URLSearchParams({projectId, revisionId, limit: "100",
      ...(afterPointId ? {afterPointId} : {})});
    const page = await request("get", `/api/v1/draft-points/list?${pageQuery}`);
    assert.equal(BigInt(page.revisionRowVersion), revision);
    savedPoints.push(...page.points);
    assert.ok(page.nextAfterPointId === null || page.nextAfterPointId > afterPointId);
    afterPointId = page.nextAfterPointId;
  } while (afterPointId);
  assert.equal(savedPoints.length, 4096);
  assert.equal(new Set(savedPoints.map(point => point.pointId)).size, 4096);
  assert.equal(savedPoints.filter(point => point.iec104Inputs.length === 1).length, physicalCount);
  assert.equal(savedPoints.filter(point => point.historyPolicy !== null).length, 80);
  const storedConfiguration = await request("get", `/api/v1/calculations/draft?${query}`);
  assert.deepEqual(storedConfiguration.configuration, configuration);
  const storedAlarms = await request("get", `/api/v1/alarms/draft?${query}`);
  assert.deepEqual(storedAlarms.rules.map(record => record.rule.ruleId).sort(),
    rules.map(rule => rule.ruleId).sort());
  assert.ok(storedAlarms.rules.every(record => record.enabled
    && !Object.hasOwn(record.rule, "timingPolicy")), "ordinary online alarm semantics");
  console.log("Auxiliary mixed draft: 4080 inputs + 16 calculations, 64 physical + 16 calculated history policies, 32 ordinary alarms");
  const browserGroups = [physicalPoints.slice(0, 32), analogInputs];
  return {projectId, revisionId, nodeId, channelId, revisionRowVersion: String(revision),
    physicalPoints, physicalPointIds: physicalPoints.map(point => point.pointId),
    calculatedPointIds: definitions.map(definition => definition.pointId),
    historyPointIds: physicalPoints.filter(point => point.historyPolicy).map(point => point.pointId),
    calculatedHistoryPointIds: definitions.map(definition => definition.pointId),
    rules, ruleIds: rules.map(rule => rule.ruleId), configuration, calculationReceipt,
    soePoint: physicalPoints.at(-1),
    browserPointSets: browserGroups.map(points => points.map(point => ({nodeId, pointId: point.pointId}))),
    browserSearches: ["混合历史遥信", "混合历史量测"]};
}

module.exports = {setup};
