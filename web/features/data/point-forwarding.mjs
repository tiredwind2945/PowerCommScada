// Configuration describes intent, never delivery or current connection state.
export function pointForwardingMappings(configuration, pointId, inputs) {
  const destinations = new Map(configuration.destinations.map(destination => [destination.destinationId, destination]));
  const rows = [];
  const add = (destinationId, enabled, address, key, sourceEnabled = true) => {
    const destination = destinations.get(destinationId);
    if (!destination) return;
    const endpoint = destination[destination.protocol];
    const host = endpoint?.listenAddress ?? endpoint?.remoteAddress;
    const port = endpoint?.port ?? endpoint?.remotePort;
    rows.push({key, name: destination.name, endpoint: host != null && port != null ? `${host}:${port}` : '未提供', address,
      status: !destination.enabled ? '目标已停用' : !enabled ? '映射已停用' : !sourceEnabled ? '来源已停用' : '映射已启用'});
  };
  for (const mapping of configuration.mappings) {
    if (mapping.sourcePointId !== pointId) continue;
    const address = mapping.iec104Address ? `IOA ${mapping.iec104Address.ioa} · 类型 ${mapping.iec104Address.typeId}`
      : mapping.modbusAddress ? `站号 ${mapping.modbusAddress.unitId} · ${mapping.modbusAddress.table} · 偏移 ${mapping.modbusAddress.offset}`
      : mapping.udpAddress ? `输出键 ${mapping.udpAddress.key}${mapping.udpAddress.monitorIndex != null ? ` · 索引 ${mapping.udpAddress.monitorIndex}` : ''}` : '未提供';
    add(mapping.destinationId, mapping.enabled, address, mapping.mappingId);
  }
  for (const range of configuration.iec104Ranges) for (const input of inputs || []) {
    if (input.channelId !== range.sourceChannelId || input.typeId !== range.sourceTypeId || input.ioa < range.firstInputIoa || input.ioa > range.lastInputIoa) continue;
    add(range.destinationId, range.enabled, `IOA ${range.firstOutputIoa + input.ioa - range.firstInputIoa} · 类型 ${range.outputTypeId}`, `${range.rangeId}:${input.bindingId}`, input.enabled);
  }
  return rows;
}
