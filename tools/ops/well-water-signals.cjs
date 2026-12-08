"use strict";

const {randomUUID} = require("node:crypto");
const {isDeepStrictEqual} = require("node:util");
const simulation = require("../../config/examples/drainage/simulated-water-signals.json");

const identifier = value => typeof value === "string" && /^[a-zA-Z0-9][a-zA-Z0-9._:-]{0,63}$/.test(value);

function checkProfile(profile) {
  const {signals, pumpEquipmentId, probeEquipmentId, terminalEquipmentId, trenchAreaId} = profile;
  const optionalPumpFaults = ["motorPowerFault", "controlCircuitFault"].filter(role => Object.hasOwn(signals ?? {}, role));
  const roles = ["high", "wet", "fault", "summary", "auto", ...optionalPumpFaults];
  const alarmRoles = ["wet", "fault", "summary", ...optionalPumpFaults];
  const ids = [pumpEquipmentId, probeEquipmentId, terminalEquipmentId];
  if (profile.schemaVersion !== 1 || !ids.every(identifier) || new Set(ids).size !== 3 || !identifier(trenchAreaId))
    throw new Error("给排水设备和电缆沟须有独立的工程标识。");
  for (const role of roles) {
    const s = signals?.[role];
    if (!s || ![s.pointId, s.bindingId, s.slotId].every(identifier) || !Number.isInteger(s.ioa) ||
        s.ioa < 1 || s.ioa > 16777215 || typeof s.name !== "string" || !s.name.trim())
      throw new Error("给排水信号的测点、槽位或采集地址无效：" + role);
  }
  for (const key of ["pointId", "bindingId", "ioa"]) {
    if (new Set(roles.map(role => signals[role][key])).size !== roles.length)
      throw new Error("各水情信号须有独立来源：" + key);
  }
  if (new Set(alarmRoles.map(role => signals[role].ruleId)).size !== alarmRoles.length)
    throw new Error("水情告警规则标识重复。");
  for (const role of alarmRoles) {
    const s = signals[role];
    if (!identifier(s.ruleId) || typeof s.activeValue !== "boolean" || typeof s.guidance !== "string" ||
        s.guidance.length > 1024 || !["information","warning","major","critical"].includes(s.severity))
      throw new Error("水情告警规则、极性、等级或处置提示无效：" + role);
  }
  return {roles, alarmRoles, optionalPumpFaults};
}

function checkPoint(point, signal, channelId) {
  const sources = point.iec104Inputs.filter(input => input.enabled);
  const input = sources[0];
  if (point.pointId !== signal.pointId || point.type !== "single_point" || point.unit !== "" ||
      sources.length !== 1 || input.bindingId !== signal.bindingId || input.channelId !== channelId ||
      input.ioa !== signal.ioa || input.typeId !== 1)
    throw new Error("水情点与指定的 IEC 104 单点输入不符：" + signal.pointId);
}

function addSlot(device, signal) {
  const {slotId, pointId, name} = signal;
  device.slots.push({slotId, name, allowedPointTypes:["single_point"], unit:"", required:true});
  device.pointBindings.push({bindingId:pointId+"-slot", slotId, pointId});
}

function checkSlot(device, signal) {
  const slot = device.slots.find(s => s.slotId === signal.slotId);
  const binding = device.pointBindings.find(b => b.slotId === signal.slotId);
  if (!slot || slot.unit !== "" || !slot.allowedPointTypes.includes("single_point") || binding?.pointId !== signal.pointId)
    throw new Error("水情设备点槽绑定与点表不符：" + signal.pointId);
}

function prepareDirectory(directory, {stationId, areaId, floorId}, profile, create, optionalPumpFaults) {
  const {signals, trenchAreaId, pumpEquipmentId, probeEquipmentId, terminalEquipmentId} = profile;
  const area = id => directory.areas.find(a => a.areaId === id);
  if (area(floorId)?.type !== "floor" || area(floorId).stationId !== stationId || area(areaId)?.stationId !== stationId ||
      area(areaId).parentAreaId !== floorId || areaId === trenchAreaId)
    throw new Error("所选集水井、楼层和电缆沟位置不符。");
  let changed = false;
  if (!area(trenchAreaId) && create) {
    directory.areas.push({areaId:trenchAreaId, stationId, parentAreaId:floorId, type:"room", name:"1 号集水井电缆沟",
      code:"T1", description:"", sortOrder:2});
    changed = true;
  }
  if (area(trenchAreaId)?.stationId !== stationId || area(trenchAreaId).parentAreaId !== floorId)
    throw new Error("水浸探头所在区域和指定楼层不符。");
  for (const [id, location, category, code, name, selected] of [
    [pumpEquipmentId, areaId, "pump", "P1", "1 号排水泵", ["high","auto",...optionalPumpFaults]],
    [probeEquipmentId, trenchAreaId, "water", "WD1", "1 号电缆沟水浸探头", ["wet","fault"]],
    [terminalEquipmentId, areaId, "water", "DT1", "1 号给排水终端", ["summary"]]
  ]) {
    let device = directory.equipment.find(d => d.equipmentId === id);
    if (!device && create && id !== pumpEquipmentId) {
      device = {equipmentId:id, stationId, areaId:location, name, category, code, description:"", configurationStatus:"ready",
        attributeDefinitions:[], attributeValues:[], slots:[], pointBindings:[]};
      for (const role of selected) addSlot(device, signals[role]);
      directory.equipment.push(device);
      changed = true;
    }
    if (!device || device.stationId !== stationId || device.areaId !== location)
      throw new Error("所选泵、给排水终端或探头的安装位置不符：" + id);
    for (const role of selected) {
      const signal = signals[role];
      if (create && id === pumpEquipmentId && role !== "high" && !device.slots.some(s => s.slotId === signal.slotId) &&
          !device.pointBindings.some(b => b.slotId === signal.slotId || b.pointId === signal.pointId)) {
        addSlot(device, signal);
        changed = true;
      }
      checkSlot(device, signal);
    }
  }
  return changed;
}

async function saveDirectory(api, draft, catalog, version) {
  const operationId = randomUUID();
  const request = {schemaVersion:1, ...draft, operationId, expectedRevisionRowVersion:version,
    expectedDirectoryRowVersion:catalog.rowVersion, directory:catalog.directory};
  const matches = result => result?.operationId === operationId && result.projectId === draft.projectId &&
    result.revisionId === draft.revisionId && result.directoryRowVersion === String(BigInt(catalog.rowVersion)+1n) &&
    result.revisionRowVersion === String(BigInt(version)+1n);
  let saved;
  try {
    saved = await api("PUT", "/api/v1/equipment/draft", request, [200,400,401,403,404,409,413,422]);
  } catch {
    // An interrupted response can follow a committed save.
  }
  if (saved?.code) throw new Error("水情设备目录未保存：" + saved.code);
  if (!matches(saved)) {
    const path = "/api/v1/equipment/operations?" + new URLSearchParams({projectId:draft.projectId, operationId});
    try {
      saved = await api("GET", path);
      if (!matches(saved)) throw new Error("水情设备目录操作回执不匹配。");
    } catch (cause) {
      throw new Error("水情设备目录结果待核查，请按原操作查询 " + path, {cause});
    }
  }
  return saved.revisionRowVersion;
}

async function configure(context, profile, create) {
  const {api, projectId, revisionId, nodeId, channelId} = context;
  const {roles, alarmRoles, optionalPumpFaults} = checkProfile(profile);
  const draft = {projectId, revisionId};
  const query = fields => new URLSearchParams({...draft, ...fields});
  const channel = await api("GET", "/api/v1/draft-channels?" + query({channelId}));
  if (channel.nodeId !== nodeId || !channel.enabled || channel.protocolId !== "iec104" ||
      !["acquisition","bidirectional"].includes(channel.role) || !channel.iec104Client ||
      (create && channel.iec104Client.remoteAddress !== "127.0.0.1"))
    throw new Error("所选水情采集通道与工程不符。");
  const catalog = await api("GET", "/api/v1/equipment/draft?" + query());
  const initial = await api("GET", "/api/v1/alarms/draft?" + query());
  let version = catalog.revisionRowVersion;
  if (version !== initial.revisionRowVersion) throw new Error("读取水情配置时草稿已变更。");
  const directoryChanged = prepareDirectory(catalog.directory, context, profile, create, optionalPumpFaults);
  const missing = [];
  for (const role of roles) {
    const signal = profile.signals[role];
    const point = await api("GET", "/api/v1/draft-points?" + query({pointId:signal.pointId}), undefined, [200,404]);
    if (point.pointId) checkPoint(point, signal, channelId);
    else if (create && role !== "high") missing.push(signal);
    else throw new Error("所选井缺少已绑定的水情采集点：" + signal.pointId);
  }
  const pending = [];
  for (const role of alarmRoles) {
    const s = profile.signals[role];
    const rule = {schemaVersion:3, projectId, configRevision:revisionId, nodeId, channelId, pointId:s.pointId,
      bindingId:s.bindingId, ruleId:s.ruleId, ruleVersion:"v1", kind:"booleanEquals", booleanValue:s.activeValue,
      doublePointValue:"on", threshold:0, hysteresis:0, activationDelayMillis:0, recoveryDelayMillis:0,
      severity:s.severity, guidance:s.guidance};
    const old = initial.rules.find(entry => entry.rule.ruleId === rule.ruleId);
    if (!old) pending.push(rule);
    else if (!old.enabled || !isDeepStrictEqual(old.rule,rule)) throw new Error("水情规则已存在且定义不同：" + rule.ruleId);
  }
  for (const s of missing) {
    const created = await api("POST", "/api/v1/draft-points", {schemaVersion:"1", ...draft, pointId:s.pointId,
      name:s.name, type:"single_point", unit:"", expectedRevisionRowVersion:version, historyPolicy:null,
      iec104Inputs:[{bindingId:s.bindingId, channelId, ioa:s.ioa, typeId:1, enabled:true}]}, [201]);
    checkPoint(created,s,channelId);
    version = String(BigInt(version)+1n);
  }
  if (directoryChanged) version = await saveDirectory(api, draft, catalog, version);
  for (const rule of pending) {
    const saved = await api("PUT", "/api/v1/alarms/draft", {schemaVersion:1, ...draft, rule, enabled:true,
      expectedRevisionRowVersion:version, expectedRuleRowVersion:"0"});
    if (!saved.record.enabled || !isDeepStrictEqual(saved.record.rule, rule)) throw new Error("水情规则回执不符：" + rule.ruleId);
    version = saved.revisionRowVersion;
  }
  return profile;
}

// Apply to the two original targets before the normal target-set draft save.
function bindWellPumpAutomaticMode(targetSet, profile, {startSceneId, stopSceneId, sourceGeneration, automaticValue}) {
  const {auto, high} = profile.signals;
  if (targetSet.schemaVersion !== 1 || !identifier(profile.pumpEquipmentId) ||
      ![startSceneId, stopSceneId, auto?.pointId, auto?.bindingId, high?.pointId, high?.bindingId].every(identifier) ||
      startSceneId === stopSceneId || auto.pointId === high.pointId || auto.bindingId === high.bindingId ||
      typeof sourceGeneration !== "string" || !/^[1-9][0-9]{0,19}$/.test(sourceGeneration) || typeof automaticValue !== "boolean")
    throw new Error("请选择原有的高水位启停场景，并指定泵柜自动档的独立反馈、来源代次和允许值。");
  const permit = {role:"permit", pointId:auto.pointId, bindingId:auto.bindingId,
    sourceGeneration, expectedValue:automaticValue, automaticOnly:true};
  const selected = new Set();
  for (const [sceneId,action,value] of [[startSceneId,"start","true"],[stopSceneId,"stop","false"]]) {
    const scene = targetSet.scenes.find(s => s.sceneId === sceneId);
    const t = scene?.trigger;
    const target = targetSet.targets.find(item => item.targetId === scene?.steps[0]?.targetId);
    if (!t || t.kind !== "pointBoolean" || t.pointId !== high.pointId || t.bindingId !== high.bindingId || t.value !== value ||
        scene.steps.length !== 1 || target?.action !== action || target.nodeId !== t.nodeId ||
        target.equipmentId !== profile.pumpEquipmentId || target.executionMode !== "protocol" || !target.feedback ||
        !["remote","maintenance","fault"].every(role => target.permissives?.some(p => p.role === role)))
      throw new Error("水位开关、泵的启停目标、反馈或闭锁条件不匹配：" + sceneId);
    selected.add(target.targetId);
  }
  if (targetSet.scenes.some(s => s.trigger && ![startSceneId,stopSceneId].includes(s.sceneId) && s.steps.some(step => selected.has(step.targetId))))
    throw new Error("此泵的目标同时用于其他自动场景，请先核对这些场景的运行方式许可。");
  return {...targetSet, targets:targetSet.targets.map(target => {
    if (!selected.has(target.targetId)) return target;
    const existing = target.permissives.find(p => p.role === "permit" || p.pointId === auto.pointId || p.bindingId === auto.bindingId);
    if (!existing) return {...target,permissives:[...target.permissives,permit]};
    if (!isDeepStrictEqual(existing,permit)) throw new Error("泵控制目标已有不同的运行许可：" + target.targetId);
    return target;
  })};
}

module.exports = {
  bindWellPumpAutomaticMode,
  provisionSimulatedWaterSignals: context => configure(context, simulation, true),
  configureWaterSignalAlarms: context => configure(context, context.profile, false)
};
