# Framework 单点遥控接口增量（2026-10-18）

## 范围

按用户“补吧”的要求，在外部 `powercommframework/app` 增加 App 0.8 类型化 IEC104 单点控制接口。Core 未修改，也未复制进产品仓。产品安装依赖更新为 App 0.8；公共请求及回执布局变化要求消费者重建，工程 JSON 仍为 v6。

每个选择/执行阶段有独立 RequestId，关联宿主 commandId、显式命令 IOA、方向、通道 generation 和截止时间。每阶段必须提供发送前当前授权回调；拒绝积压、缺少授权和过期请求。执行绑定已确认选择且选择凭据仅消耗一次，断线/停止使其失效。请求进度和结果保留完整类型化控制上下文。成功执行的证据最多为 ProtocolConfirmed / MayHaveApplied，物理反馈留给产品独立核验。

外部接口说明为 `powercommframework/app/IEC104_CONTROL_V1.md`；本仓的接入与剩余边界见 [IEC104 控制接入前置边界](../interfaces/IEC104控制接入前置边界.md)。

## 验证

Linux / Qt 6.10.0，在回环地址上由 Core IEC104 Server 作为模拟对端，App Manager 通过真实 TCP 连接复用 Core Client 执行。该测试是同进程独立协议对端，不是独立厂商装置或现场互操作证明。

新增 `AppTests::iec104ControlStagesAndAuthorization` 验证：

- 无授权回调不受理，受理后撤权不会发送；通道忙不积压控制。
- 选择确认不自动执行；准确 RequestId、宿主身份、阶段和代次回传。
- 执行参数与选择不一致时不发送，执行前再次撤权不发送。
- 显式重新授权后的执行获得协议确认；重复执行不会再发。
- 过期及旧代次请求拒绝；未配置命令地址的否定确认不作为成功。
- 受理后、实际提交前过期不发送。

协议专项通过，SCADA 服务及 FORWARD 可执行程序消费构建通过，SCADA 控制 HTTP 单测通过。App 全量单测与生产风险测试通过；安装与独立消费结果另见下方最终记录。临时日志 `/tmp/app-control-wire.log`、`/tmp/app-control-ctest.log`、`/tmp/scada-app08-build.log`、`/tmp/forward-app08-build.log`、`/tmp/scada-app08-test.log` 不属于交付归档。

## 尚未关闭

本次补的是公共执行接口，不是完整产品协议控制。Forward 的持久执行意图/去重、SCADA 命令地址及方向配置、新能力协商、中心每阶段授权接线和结果/独立反馈闭环仍需后续实现。SCADA 默认关闭控制且仍只提供模拟执行，不开放现场协议选项。Windows、现场设备及容量未验证。两仓修改未提交，发布前必须提交并锁定新的外部依赖版本。

最终验证：`ctest --test-dir ../powercommframework/.build/build-default -R '^powercomm_app_(tests|risk_tests|package_consumer_test)$' --output-on-failure` 三组全部通过，耗时约 96.78 秒。package consumer 包含安装后运行目标与纯模型目标消费、App 独立源码入口构建/测试及再次安装消费；新增消费者编译链接并调用控制门面，未配置运行时按预期拒绝。两仓 `git diff --check` 通过。
