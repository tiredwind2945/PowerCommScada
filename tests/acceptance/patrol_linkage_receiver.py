#!/usr/bin/env python3
"""Isolated EV8000 patrol action and reverse-file simulator."""

import argparse
import datetime as dt
import ipaddress
import json
import os
import selectors
import socket
import sys
import tempfile
from collections import deque
from pathlib import Path

from patrol_udp_receiver import MAX_DATAGRAM, decode_point


def decode_action(packet):
    if not 20 <= len(packet) <= MAX_DATAGRAM or packet[:5] != bytes.fromhex("eb90eb9055"):
        raise ValueError("invalid EV8000 action frame")
    if sum(packet[5:-1]) & 0xff != packet[-1]:
        raise ValueError("invalid action checksum")

    fields, cursor = [], 10
    time_start = len(packet) - 8
    for limit in (16, 32):
        if cursor >= time_start:
            raise ValueError("missing action field")
        length = packet[cursor]
        cursor += 1
        if not 0 < length <= limit or cursor + length > time_start:
            raise ValueError("invalid action field length")
        fields.append(packet[cursor:cursor + length].decode("gbk", errors="strict"))
        cursor += length
    if cursor != time_start:
        raise ValueError("unexpected bytes before action timestamp")

    millis = int.from_bytes(packet[cursor:cursor + 2], "little")
    minute, hour, day, month, year = packet[cursor + 2:cursor + 7]
    if millis >= 60000 or year > 99:
        raise ValueError("invalid action timestamp")
    timestamp = dt.datetime(2000 + year, month, day, hour, minute, millis // 1000,
                            (millis % 1000) * 1000)

    kind = packet[9]
    attribute, value = fields
    if kind in (1, 2) and (attribute, value) == ("动作", "巡视"):
        operation = "manual"
    elif ((kind == 1 and attribute == "变位" and value in ("合", "分"))
          or (kind == 2 and attribute == "越限" and value in ("上限", "下限"))):
        operation = "alarm"
    else:
        # The existing point-value transfer uses the same outer frame. It is
        # observable in this fixture without producing a patrol result file.
        return {**decode_point(packet), "operation": "point_value"}

    return {"operation": operation, "station": int.from_bytes(packet[5:7], "little"),
            "monitor": int.from_bytes(packet[7:9], "little"), "kind": kind,
            "attribute": attribute, "value": value,
            "wireTime": timestamp.isoformat(timespec="milliseconds")}


def write_reverse_file(directory, action, success, observation_only=False, result_only=False):
    station, monitor = action["station"], action["monitor"]
    wire_time = dt.datetime.fromisoformat(action["wireTime"])
    timestamp = wire_time.isoformat(sep=" ", timespec="seconds")
    lines = ["<!Entity=智能巡视 ver='V1.0'!>"]
    if not result_only:
        lines += ["<DeviceStatus::设备状态>", "@序号\t站序号\t监控索引号\t设备名称\tvalue\ttime",
                  f"#1\t{station}\t{monitor}\t模拟巡视对象\t1.25\t{timestamp}",
                  "</DeviceStatus::设备状态>"]
    if not observation_only:
        lines += ["<DeviceResult::设备联动结果信息>", "@序号\t站序号\t监控索引号\t结果",
                  f"#1\t{station}\t{monitor}\t{int(success)}", "</DeviceResult::设备联动结果信息>"]
    payload = ("\r\n".join(lines) + "\r\n").encode("gbk", errors="strict")
    with tempfile.NamedTemporaryFile(dir=directory, prefix="patrol-", suffix=".pending", delete=False) as stream:
        staging = Path(stream.name)
        try:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        except BaseException:
            staging.unlink(missing_ok=True)
            raise
    result = staging.with_suffix(".cime")
    try:
        os.replace(staging, result)
    finally:
        staging.unlink(missing_ok=True)
    return result.name


def emit(status, **fields):
    print(json.dumps({"status": status, **fields}, ensure_ascii=False), flush=True)


def receive(receiver, directory, mode, action_ids):
    packet, source = receiver.recvfrom(MAX_DATAGRAM + 1)
    try:
        action = decode_action(packet)
    except ValueError as error:
        emit("rejected", source=source[0], reason=str(error))
        return
    reply = None
    action_id = None
    if action["operation"] != "point_value":
        action_id = action_ids[-1][0] + 1 if action_ids else 1
        action_ids.append((action_id, action))
        if mode in ("success", "failure"):
            reply = write_reverse_file(directory, action, mode == "success")
    emit("received", source=source[0], sourcePort=source[1], actionId=action_id, file=reply, **action)


def reply_from_stdin(directory, action_ids):
    line = sys.stdin.readline()
    if not line:
        return False
    request = json.loads(line)
    action_id = request["actionId"]
    action = next(action for key, action in action_ids if key == action_id).copy()
    for field in ("station", "monitor", "wireTime"):
        if field in request:
            action[field] = request[field]
    success = request.get("success", True)
    file = write_reverse_file(directory, action, success, request.get("observationOnly", False),
                              request.get("resultOnly", False))
    emit("replied", actionId=action_id, station=action["station"], monitor=action["monitor"],
         wireTime=action["wireTime"], success=success, file=file)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", type=ipaddress.IPv4Address)
    parser.add_argument("--port", default=0, type=int)
    parser.add_argument("--reverse-dir", required=True, type=Path)
    parser.add_argument("--result", choices=("success", "failure", "none", "controlled"), default="success")
    args = parser.parse_args()
    if not args.host.is_loopback or not 0 <= args.port <= 65535:
        parser.error("the receiver requires an IPv4 loopback address and a port in 0–65535")
    if not args.reverse_dir.is_dir():
        parser.error("--reverse-dir must be an existing test directory")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as receiver, selectors.DefaultSelector() as events:
        receiver.bind((str(args.host), args.port))
        events.register(receiver, selectors.EVENT_READ)
        if args.result == "controlled":
            events.register(sys.stdin, selectors.EVENT_READ)
        action_ids = deque(maxlen=32)
        emit("listening", host=str(args.host), port=receiver.getsockname()[1])
        try:
            while True:
                for key, _ in events.select():
                    if key.fileobj is receiver:
                        receive(receiver, args.reverse_dir, args.result, action_ids)
                    elif not reply_from_stdin(args.reverse_dir, action_ids):
                        return 0
        except KeyboardInterrupt:
            return 0


if __name__ == "__main__":
    raise SystemExit(main())
