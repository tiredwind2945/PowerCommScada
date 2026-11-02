#!/usr/bin/env python3
"""Local test receiver for the EV8000-derived patrol point-value datagram.

This is a simulator, not a claim of compatibility with any deployed host.
"""

import argparse
import datetime as dt
import json
import socket
import sys

MAX_DATAGRAM = 1024


def decode_point(packet):
    if len(packet) < 20 or len(packet) > MAX_DATAGRAM:
        raise ValueError("报文长度无效")
    if packet[:5] != bytes.fromhex("eb90eb9055"):
        raise ValueError("报文头或功能码无效")
    if sum(packet[5:-1]) & 0xff != packet[-1]:
        raise ValueError("校验和错误")
    station = int.from_bytes(packet[5:7], "little")
    monitor = int.from_bytes(packet[7:9], "little")
    kind = packet[9]
    cursor = 10

    def field():
        nonlocal cursor
        if cursor >= len(packet) - 8:
            raise ValueError("字段长度缺失")
        length = packet[cursor]
        cursor += 1
        if cursor + length > len(packet) - 8:
            raise ValueError("字段超出报文")
        try:
            value = packet[cursor:cursor + length].decode("gbk", errors="strict")
        except UnicodeDecodeError as error:
            raise ValueError("字段不是有效 GBK") from error
        cursor += length
        return value

    attribute, value = field(), field()
    if cursor != len(packet) - 8:
        raise ValueError("时间字段长度无效")
    millis = int.from_bytes(packet[cursor:cursor + 2], "little")
    if millis >= 60000:
        raise ValueError("秒内毫秒无效")
    minute, hour, day, month, year = packet[cursor + 2:cursor + 7]
    if year > 99:
        raise ValueError("时间年份无效")
    try:
        timestamp = dt.datetime(2000 + year, month, day, hour, minute,
                                millis // 1000, (millis % 1000) * 1000)
    except ValueError as error:
        raise ValueError("时间字段无效") from error
    if kind == 1 and attribute == "告知" and value in ("合", "分"):
        point_type = "status"
    elif kind == 0 and attribute == "在线监测":
        import re
        if not re.fullmatch(r"-?\d+\.\d{6}", value):
            raise ValueError("遥测数值格式无效")
        point_type = "analog"
    else:
        raise ValueError("不支持的点值类型或字段")
    return {"station": station, "monitor": monitor, "type": point_type,
            "attribute": attribute, "value": value,
            "wireTime": timestamp.isoformat(timespec="milliseconds"),
            "timeZone": "未携带", "quality": "未携带"}


def main():
    parser = argparse.ArgumentParser(description="本地模拟巡视主机：校验并显示 EV8000 候选 UDP 点值")
    parser.add_argument("--host", default="127.0.0.1", help="接收地址，默认仅本机")
    parser.add_argument("--port", type=int, default=9300, help="接收端口，默认 9300；0 表示动态分配")
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("端口须为 0–65535")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver:
        receiver.bind((args.host, args.port))
        print(json.dumps({"status": "listening", "host": args.host,
                          "port": receiver.getsockname()[1]}, ensure_ascii=False), flush=True)
        try:
            while True:
                packet, source = receiver.recvfrom(MAX_DATAGRAM + 1)
                try:
                    result = {"status": "received", "source": source[0],
                              "sourcePort": source[1], **decode_point(packet)}
                except ValueError as error:
                    result = {"status": "rejected", "reason": str(error),
                              "source": source[0], "sourcePort": source[1]}
                print(json.dumps(result, ensure_ascii=False), flush=True)
        except KeyboardInterrupt:
            return 0


if __name__ == "__main__":
    sys.exit(main())
