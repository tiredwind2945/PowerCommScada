# 巡视主机 UDP 接收模拟器

```bash
python3 tests/acceptance/patrol_udp_receiver.py --host 127.0.0.1 --port 9300
```

该进程默认只监听本机，逐行输出 JSON：启动时显示实际监听端口，收到数据报时显示站号、监控索引、遥信或遥测值及报文中的时间；不符合 EV8000 候选格式的数据报输出拒绝原因。端口设为 0 时由系统自动分配。按 Ctrl+C 停止。

报文没有质量和时区标记，因此输出明确标记“未携带”；程序不会将报文时间认定为源时标。它只模拟接收并验证当前项目实现的候选点值格式，不模拟真实巡视主机的业务、确认或持久化，不证明现场兼容。

测试：`python3 -m unittest tests/forward/patrol_udp_receiver_test.py`。进程测试需要本机回环 UDP 权限。
