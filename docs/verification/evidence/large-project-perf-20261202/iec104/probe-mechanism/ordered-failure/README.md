# 有序批量模式的失败回执

在真实已提交工程工件 aodbse 的一次新副本上，80 路 IEC 104 模拟站点提供 200,000 个输入。节点仍用单点输入和既有的有序批量输出。专项诊断在接收器连接后观察全部 200,000 个出口请求的终态，然后发出一次总召。该次运行未要求总召通过，以便完整记录失败分组；本轮不参与重启耗时比较。

公开的 ChannelManager 信号给出 108,406 个失败回执。它们全部返回 InvalidState、NotApplied、无模型更新证据，且没有 ProtocolSubmitted 进度。回执送达时，全部来源代次与请求的来源代次相同。其中 107,803 项的来源状态仍是 Initializing，另外 603 项送达时已是 Running。失败信息均为“批量发送前授权、时限或代次失效”。前一组前三例从 Accepted 进度通知到失败回执间隔为 7 ms，后一组三例为 1 ms。后续总召收到否定激活确认，独立接收端收到 0 点。

Framework 的 ProjectRuntime::externalPublishAllowed 对这些有序转发的有效值检查来源的 Running 状态。ChannelManager::pumpPublishBatch 在调用端点前执行检查；ChannelManager::finish 将完成信号排入事件循环，因此回执状态是通知送达时的快照。该证据支持有序路径会在源初始化阶段拒绝已接收的首值。单凭这些公开回执不能为已切换到 Running 的 603 项确定更细的内部判因。正式联合重启轮的失败数是 104,958，本次复现采用独立副本和更早连接的接收端。

原始请求分组、每类逐项样例与本次单次 GI 响应见 [timeline.jsonl](timeline.jsonl)。构建摘要、环境和运行边界见 [run.json](run.json)。

复现使用同一目录上级的运行器及其归档，重新构建安装了 FormalOutputFailureProbe 的诊断节点，然后运行下列命令。隔离实测只在声明确认的回环工件可用时启动。

```sh
POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS=1 python3 run.py --archive aodbse --mode 1 --forward "$PROFILED_FORWARD"
```
