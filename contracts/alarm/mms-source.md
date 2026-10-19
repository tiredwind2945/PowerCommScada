# MMS 告警来源约束

复用既有规则 schema 与输入身份，不新增跨进程字段。首范围：已保存且与当前草稿行版本一致的高级 MMS schema6 工件中的唯一启用观察输入，单点支持 booleanEquals/qualityAbnormal，浮点支持 analogHigh/analogLow/compound/qualityAbnormal。不接受整数、双点或 heartbeatTimeout；MMS报告不保证周期输入。

规则保存核对逻辑点、节点、通道、绑定、协议和类型；保存递增草稿版本后工件过期，必须重新校验保存高级工件才能发布。重新保存工件逐条核对所有MMS告警引用，删除/禁用/改绑引用输入拒绝。点位与通道修改也保留引用检查。沿用原授权、发布、状态/转换、回差/延时和包参与器；补发不通知或执行动作。没有自动识别SCL设备语义或新增MMS控制。
