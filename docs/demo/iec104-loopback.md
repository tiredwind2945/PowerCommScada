# IEC 104 loopback: engineering verification clip

[Video file on GitHub](powercommscada-demo.mp4) · [Download 77-second MP4](https://raw.githubusercontent.com/tiredwind2945/PowerCommScada/main/docs/demo/powercommscada-demo.mp4) · [English project README](../../README.md) · [中文项目首页](../../README.zh-CN.md)

A silent, captioned walkthrough. The first part records the real Web UI, local services, and independent IEC 104 receiver in an isolated loopback run. The auxiliary and central sections are separate product screen examples, not the same live project. No field devices or control commands were used.

演示为英文画面字幕，无需声音。前半段是真实 Web 界面、独立 Forward 与 IEC 104 接收端的本机隔离录屏；辅控、集控是各自独立的界面示例，不是同一套工程。没有连接现场设备，也没有下发命令。

| Time | Segment | 内容 |
| --- | --- | --- |
| 00:05 | Import a one-row point table | 导入一行模拟点表，采集点号为 1 |
| 00:14 | Map and publish the upstream point | 映射到上送点号 101，保存并生效 |
| 00:27 | See the simulator's change in the live point table | 模拟装置变位，网页实时值由 0 变为 1 |
| 00:36 | Independently verify the IEC 104 output | 接收端核对总召基准和主动变位 |
| 00:44 | Auxiliary overview and floor plan | 辅控站区与楼层示例 |
| 00:58 | Central single-line diagram and report | 集控接线图与模拟量报表示例 |

## What the receiver verified / 接收端核对结果

The independent IEC 104 client decoded a single-point indication (TI1, CA 1, IOA 101) with good quality. It received state 0 in the interrogation response (COT 20) and subsequently state 1 as a spontaneous change (COT 3). The loopback proves this mapping for one simulated point; it is not field acceptance or a throughput test.

独立接收端解析到品质良好的单点遥信（TI1、CA 1、IOA 101）。总召响应（COT 20）读到状态 0，随后收到主动变位（COT 3）的状态 1。本次只验证这一模拟点的链路，不是现场验收或吞吐量测试。
