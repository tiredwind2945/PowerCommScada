"use strict";

const {randomUUID} = require("node:crypto");
const {isDeepStrictEqual} = require("node:util");
const simulation = require("../../config/examples/drainage/simulated-well-level.json");

function checkSource(profile, point, channel) {
  const sources = point.iec104Inputs.filter(input => input.enabled);
  const input = sources[0];
  if (point.pointId !== profile.pointId || point.type !== "analog" || point.unit !== "mm" || profile.unit !== point.unit ||
      sources.length !== 1 || input.bindingId !== profile.bindingId || input.channelId !== channel.channelId ||
      input.ioa !== profile.ioa || input.typeId !== profile.typeId || ![13, 14, 36].includes(input.typeId) ||
      !channel.enabled || channel.protocolId !== "iec104" || !["acquisition", "bidirectional"].includes(channel.role) || !channel.iec104Client) {
    throw new Error("毫米液位点或 IEC 104 采集来源与所选配置不符。");
  }
}

function boundSensor(directory, profile, stationId, areaId) {
  const sensor = directory.equipment.find(device => device.equipmentId === profile.equipmentId);
  const slot = sensor?.slots.find(slot => slot.slotId === profile.slotId);
  const binding = sensor?.pointBindings.find(binding => binding.slotId === profile.slotId);
  if (!sensor || sensor.stationId !== stationId || sensor.areaId !== areaId || slot?.unit !== "mm" ||
      !slot.allowedPointTypes.includes("analog") || binding?.pointId !== profile.pointId) {
    throw new Error("所选井、液位传感器或毫米槽位与草稿不符。");
  }
}

async function readWellLevelSensor({api, projectId, revisionId, nodeId, channelId, stationId, areaId, profile}) {
  const draft = {projectId, revisionId};
  if (profile.channelId && profile.channelId !== channelId) throw new Error("所选通道与液位配置不符。");
  const catalog = await api("GET", "/api/v1/equipment/draft?" + new URLSearchParams(draft));
  boundSensor(catalog.directory, profile, stationId, areaId);
  const point = await api("GET", "/api/v1/draft-points?" + new URLSearchParams({...draft, pointId:profile.pointId}));
  const channel = await api("GET", "/api/v1/draft-channels?" + new URLSearchParams({...draft, channelId}));
  if (channel.nodeId !== nodeId) throw new Error("液位采集通道的所属节点不符。");
  checkSource(profile, point, channel);
  return {point, revisionRowVersion:catalog.revisionRowVersion};
}

function levelRules(profile, draft, nodeId, channelId) {
  if (profile.schemaVersion !== 1 || !Array.isArray(profile.rules) || profile.rules.length !== 2) {
    throw new Error("液位整定须包含预警和高限两条规则。");
  }
  const [warning, high] = profile.rules;
  if (warning?.severity !== "warning" || !["major","critical"].includes(high?.severity) ||
      !(warning.threshold < high.threshold)) {
    throw new Error("两级液位规则须有递增的阈值及对应等级。");
  }
  const common = {projectId:draft.projectId, configRevision:draft.revisionId, nodeId, channelId,
    pointId:profile.pointId, bindingId:profile.bindingId, ruleVersion:"v1", booleanValue:true, doublePointValue:"on"};
  const ruleIds = new Set();
  function makeRule(setting, kind, threshold, hysteresis) {
    if (typeof setting?.ruleId !== "string" || !/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(setting.ruleId) ||
        ruleIds.has(setting.ruleId) || !["information","warning","major","critical"].includes(setting.severity) ||
        typeof setting.guidance !== "string" || setting.guidance.length > 1024 ||
        /[\u0000-\u0008\u000b\u000c\u000e-\u001f]/u.test(setting.guidance) ||
        ![setting.activationDelayMillis, setting.recoveryDelayMillis].every(ms =>
          Number.isInteger(ms) && ms >= (kind === "analogHigh" ? 1 : 0) && ms <= 86400000)) {
      throw new Error("液位告警标识须独立，等级、处置提示和延时须有效。");
    }
    ruleIds.add(setting.ruleId);
    return {...common, schemaVersion:kind === "channelConnectionLost" ? 9 : 3,
      kind, threshold, hysteresis, ruleId:setting.ruleId, severity:setting.severity,
      activationDelayMillis:setting.activationDelayMillis,
      recoveryDelayMillis:setting.recoveryDelayMillis, guidance:setting.guidance};
  }
  const rules = profile.rules.map(setting => {
    if (!Number.isFinite(setting.threshold) || !Number.isFinite(setting.hysteresis) || setting.hysteresis <= 0) {
      throw new Error("液位阈值或恢复回差无效。");
    }
    return makeRule(setting, "analogHigh", setting.threshold, setting.hysteresis);
  });
  if (Object.hasOwn(profile, "qualityAlarm")) {
    rules.push(makeRule(profile.qualityAlarm, "qualityAbnormal", 0, 0));
  }
  if (Object.hasOwn(profile, "channelAlarm")) {
    const channel = profile.channelAlarm;
    if (!channel || channel.activationDelayMillis < 100 || channel.recoveryDelayMillis !== 0) {
      throw new Error("通道中断告警的发生延时至少为 100 ms，恢复延时须为 0。");
    }
    rules.push(makeRule(channel, "channelConnectionLost", 0, 0));
  }
  return rules;
}

// Configure an explicitly selected, already bound sensor in a draft revision.
// api(method, path, body?, allowedStatuses?) uses the caller's authenticated engineering session.
async function configureWellLevelAlarms(context) {
  const {api, projectId, revisionId, nodeId, channelId, profile} = context;
  const draft = {projectId, revisionId};
  const query = new URLSearchParams(draft);
  const rules = levelRules(profile, draft, nodeId, channelId);
  const initial = await api("GET", "/api/v1/alarms/draft?" + query);
  const sensor = await readWellLevelSensor(context);
  if (initial.revisionRowVersion !== sensor.revisionRowVersion) throw new Error("液位配置期间工程草稿已变更。");
  const pending = rules.filter(rule => {
    const existing = initial.rules.find(entry => entry.rule.ruleId === rule.ruleId);
    if (!existing) return true;
    if (!existing.enabled || !isDeepStrictEqual(existing.rule, rule)) throw new Error("已有不同定义的告警规则：" + rule.ruleId);
    return false;
  });
  let revisionRowVersion = initial.revisionRowVersion;
  for (const rule of pending) {
    const saved = await api("PUT", "/api/v1/alarms/draft", {schemaVersion:1, ...draft,
      expectedRevisionRowVersion:revisionRowVersion, expectedRuleRowVersion:"0", enabled:true, rule});
    if (!saved.record.enabled || !isDeepStrictEqual(saved.record.rule, rule)) throw new Error("毫米液位告警保存回执不符。");
    revisionRowVersion = saved.revisionRowVersion;
  }
  return profile;
}

async function configureWellLevelHistory(context) {
  const {api, projectId, revisionId} = context;
  const {point, revisionRowVersion} = await readWellLevelSensor(context);
  if (!Object.hasOwn(point, "historyPolicy")) throw new Error("无法读取液位点现有留史策略。");
  const pointId = point.pointId;
  if (point.historyPolicy !== null) return {pointId, historyPolicy:point.historyPolicy, changed:false};

  const historyPolicy = {...simulation.historyPolicy};
  const operationId = randomUUID();
  const nextVersion = String(BigInt(revisionRowVersion) + 1n);
  const matches = row => row?.projectId === projectId && row.revisionId === revisionId &&
    row.operationId === operationId && row.revisionRowVersion === nextVersion && /^[a-f0-9]{64}$/.test(row.requestSha256);
  const request = {schemaVersion:1, projectId, revisionId, operationId, expectedRevisionRowVersion:revisionRowVersion,
    changes:[{pointId, historyPolicy}]};
  let saved;
  try {
    saved = await api("PUT", "/api/v1/history/selection", request, [200,400,401,403,404,409,413,422]);
  } catch {
    // A lost response may follow a committed write. Look up this operation below.
    saved = null;
  }
  if (saved?.code && saved.code !== "HISTORY_SELECTION_RESULT_UNKNOWN" && !saved.operationId) {
    throw new Error(`液位留史草稿未保存（${saved.code}）。`);
  }
  if (!matches(saved) || saved.schemaVersion !== 1 || typeof saved.replayed !== "boolean") {
    const path = "/api/v1/engineering/operation?" + new URLSearchParams({projectId, operationId});
    try {
      const receipt = await api("GET", path);
      if (!matches(receipt) || receipt.schemaVersion !== "1" || receipt.action !== "historySelect") {
        throw new Error("留史操作回执不匹配。");
      }
    } catch (cause) {
      throw new Error(`液位留史结果待核查，请按原操作号 ${operationId} 查询 ${path}。`, {cause});
    }
  }
  return {pointId, historyPolicy, changed:true, operationId};
}

async function provisionSimulatedWellLevel(context) {
  const {api, projectId, revisionId, nodeId, levelPort, levelReconnectIntervalMs = 200, stationId, areaId} = context;
  const profile = simulation;
  const {channelId} = profile;
  const draft = {projectId, revisionId};
  const query = new URLSearchParams(draft);
  const catalogPath = "/api/v1/equipment/draft?" + query;
  if (!Number.isInteger(levelPort) || levelPort < 1 || levelPort > 65535) {
    throw new Error("模拟液位采集端口无效。");
  }
  if (!Number.isInteger(levelReconnectIntervalMs) || levelReconnectIntervalMs < 1 || levelReconnectIntervalMs > 3600000) {
    throw new Error("模拟液位通道重连间隔须为 1～3600000 ms 的整数。");
  }
  let catalog = await api("GET", catalogPath);
  if (!catalog.directory.areas.some(area => area.areaId === areaId && area.stationId === stationId)) {
    throw new Error("模拟集水井尚未配置在指定站房。");
  }
  const settings = {schemaVersion:1, configType:"iec104Client", remoteAddress:"127.0.0.1", port:levelPort,
    localAddress:"", commonAddress:1, stationTimeZone:"UTC", autoReconnect:true, reconnectIntervalMs:levelReconnectIntervalMs,
    automaticGeneralInterrogation:true};
  let channel = await api("GET", "/api/v1/draft-channels?" + new URLSearchParams({...draft, channelId}), undefined, [200,404]);
  if (!channel.channelId) {
    channel = await api("POST", "/api/v1/draft-channels", {schemaVersion:"1", ...draft, nodeId, channelId,
      expectedRevisionRowVersion:catalog.revisionRowVersion, enabled:true, iec104Client:settings}, [201]);
    catalog = await api("GET", catalogPath);
  }
  if (channel.nodeId !== nodeId || !channel.enabled || channel.role !== "acquisition" ||
      channel.protocolId !== "iec104" || !isDeepStrictEqual(channel.iec104Client, settings)) {
    throw new Error("模拟液位专用采集通道的节点或端口配置不符。");
  }
  const existing = await api("GET", "/api/v1/draft-points?" + new URLSearchParams({...draft, pointId:profile.pointId}), undefined, [200,404]);
  if (existing.pointId) {
    checkSource(profile, existing, channel);
  } else {
    await api("POST", "/api/v1/draft-points", {schemaVersion:"1", ...draft, pointId:profile.pointId,
      name:"1 号集水井液位", type:"analog", unit:"mm", historyPolicy:null, expectedRevisionRowVersion:catalog.revisionRowVersion,
      iec104Inputs:[{bindingId:profile.bindingId, channelId, ioa:profile.ioa, typeId:profile.typeId, enabled:true}]}, [201]);
    catalog = await api("GET", catalogPath);
  }
  if (!catalog.directory.equipment.some(device => device.equipmentId === profile.equipmentId)) {
    catalog.directory.equipment.push({equipmentId:profile.equipmentId, stationId, areaId,
      name:"1 号集水井液位传感器", category:"level", code:"LT1", description:"", configurationStatus:"ready",
      attributeDefinitions:[], attributeValues:[], slots:[{slotId:profile.slotId, name:"井内液位",
        allowedPointTypes:["analog"], unit:profile.unit, required:true}],
      pointBindings:[{bindingId:"well-level-slot", slotId:profile.slotId, pointId:profile.pointId}]});
    await api("PUT", "/api/v1/equipment/draft", {schemaVersion:1, ...draft, operationId:randomUUID(),
      directory:catalog.directory, expectedDirectoryRowVersion:catalog.rowVersion, expectedRevisionRowVersion:catalog.revisionRowVersion});
  }
  const selected = {...context, channelId, profile};
  await configureWellLevelAlarms(selected);
  const {historyPolicy} = await configureWellLevelHistory(selected);
  return {...profile, historyPolicy};
}

module.exports = {configureWellLevelAlarms, configureWellLevelHistory, provisionSimulatedWellLevel};
