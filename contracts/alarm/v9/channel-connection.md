# 采集通道连接中断规则 v9

`schemaVersion:9 / kind:channelConnectionLost`，沿用既有告警规则和点范围授权；pointId/bindingId 是同一已发布通道内的真实授权锚点，channelId 是被监视的采集通道。等级必填，发生延时100～86400000毫秒，恢复延时、阈值、回差为0。不参与跨点组合、抑制来源或自动设备动作。

只接受中心挑战校验后的 channelStateV1 当前观测；同一中心进程、Forward实例、会话与通道代次内先观察 running，后明确 disconnected 才累计发生延时。starting/connecting/initializing/stopped/stopping/error/unavailable、证据过期、节点失联或配置变化均转未知，取消未完成延时，不推断故障或恢复。未知后必须重新观察 running 才能启动新发生；已有发生及确认保留，只有新鲜 running 才恢复。延时同时检查中心UTC和单调时间，任务执行与持久提交前重新核验当前证据。

connection 证据版本2，在原版本1字段外增加 channel，内容为原受验证的9字段通道证据，原样保留Forward实例/会话/修订/挑战ID/序号/通道代次/采样时刻与原状态。runtimeId 是中心进程ID；sessionEpoch 是原会话；observedTime 为中心最初观察本次连续断开阶段的时刻，绝非设备故障时刻。sequence/lastSequence 使用通道观测批次序号；identity.streamId=channel-connection、instanceId=runtimeId；point/lastPoint=null，不伪造点值或质量。连接规则使用既有运行/转换外层版本2、检查点4，规则v9及证据v2阻止旧消费者误解。

复用已有告警状态、转换与审计事务和工程包参与器，不新增实体或DDL。保存草稿不生效，发布仍走原授权路径；克隆只重写规则目录引用，不移植运行发生。重启检查点陈旧，取消计时，不从历史采样重放事件、通知或控制。此链路为有界周期观测，不承诺捕获采样间所有短暂断开，也不等同设备离线。
