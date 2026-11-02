import importlib.util
import json
import select
import socket
import subprocess
import sys
import unittest
from pathlib import Path

path = Path(__file__).resolve().parents[1] / "acceptance" / "patrol_udp_receiver.py"
spec = importlib.util.spec_from_file_location("patrol_udp_receiver", path)
receiver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(receiver)


class PatrolReceiverTests(unittest.TestCase):
    def test_status_and_analog_golden_vectors(self):
        status = receiver.decode_point(bytes.fromhex(
            "eb90eb9055341278560104b8e6d6aa02bacf397f1711080a1ace"))
        self.assertEqual((status["station"], status["monitor"], status["value"]),
                         (0x1234, 0x5678, "合"))
        self.assertEqual(status["wireTime"], "2026-10-08T17:23:32.569")
        analog = receiver.decode_point(bytes.fromhex(
            "eb90eb9055341278560008d4dacfdfbce0b2e20a2d31322e333435363738397f1711080a1abd"))
        self.assertEqual((analog["type"], analog["value"]), ("analog", "-12.345678"))
        self.assertEqual(analog["quality"], "未携带")

    def test_rejects_corruption_and_truncation(self):
        packet = bytearray.fromhex("eb90eb9055341278560104b8e6d6aa02bacf397f1711080a1ace")
        packet[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "校验和"):
            receiver.decode_point(packet)
        with self.assertRaises(ValueError):
            receiver.decode_point(packet[:10])

    def test_receiver_process_accepts_datagram(self):
        process = subprocess.Popen(
            [sys.executable, "-u", str(path), "--port", "0"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            self.assertTrue(select.select([process.stdout], [], [], 5)[0], "接收进程未启动")
            ready = json.loads(process.stdout.readline())
            self.assertEqual(ready["status"], "listening")
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
                sender.sendto(bytes.fromhex(
                    "eb90eb9055341278560104b8e6d6aa02bacf397f1711080a1ace"),
                    ("127.0.0.1", ready["port"]))
            self.assertTrue(select.select([process.stdout], [], [], 5)[0], "未收到数据报")
            event = json.loads(process.stdout.readline())
            self.assertEqual((event["status"], event["monitor"], event["value"]),
                             ("received", 0x5678, "合"))
        finally:
            process.terminate()
            process.communicate(timeout=5)


if __name__ == "__main__":
    unittest.main()
