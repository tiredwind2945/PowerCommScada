# 实时点组摘要 v1

GET `/api/v1/realtime/points/summary?projectId=...&revisionId=...&groups=...`

`groups` 为 JSON 数组：`[{"key":"group-1","points":[{"nodeId":"node-1","pointId":"point-1"}]}]`。key 是调用方分组标签，不构成服务端设备归属证明。页面只使用已授权发布目录的设备角色生成组。

每次最多64组、128个去重后的点引用、32768查询字符；每组非空，同组点引用不得重复。按原point.read逐点授权，任一点拒绝则整请求失败；沿当前范围图与最终出站授权栅栏。revisionId必须与所有可读状态修订一致，变化返回409。无值、陈旧、坏质量、测试或替代值计unknown；不泄漏点值。

返回schemaVersion=1、projectId、configRevision及groups，每组包含key、total、current、unknown，current+unknown=total。current仅表示该组点的数据可用性，不表示设备正常、无告警或可执行控制。

辅控大范围页面分批请求；一次轮次全部完成后替换摘要，拒权/失败清除旧摘要，隐藏停止轮询。单批点数、并发和总范围均有界，设备详情继续沿原32点实时订阅。采集来源和数据库实体不变。

客户端同一发布目录范围最多 40000 个点；单批串行，整轮最多60秒，成功或失败后间隔15秒再读。同一范围复用已读取的授权元数据，范围变化或失败时重读；每一批摘要仍由服务端重新授权。多批结果是一次有界采样轮次，并非全站同一时刻的原子快照。
