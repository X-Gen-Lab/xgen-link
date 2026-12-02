"""Live ROS 2 graph and two-way UDP bridge; run in a sourced ROS installation."""

import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from xlink.wire import Kind, Packet, decode, encode


class BridgeTest(unittest.TestCase):
    def test_udp_to_topic_and_topic_to_udp(self):
        import rclpy
        from rclpy.qos import qos_profile_sensor_data
        from std_msgs.msg import UInt8MultiArray

        env = os.environ.copy()
        env["PYTHONPATH"] = str(ROOT / "tools") + os.pathsep + env.get("PYTHONPATH", "")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
            peer.bind(("127.0.0.1", 0))
            peer.setblocking(False)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reserve:
                reserve.bind(("127.0.0.1", 0))
                bind_address = reserve.getsockname()
            proc = subprocess.Popen([sys.executable, "-m", "xlink", "ros2-bridge", "--node", "9",
                                     "--destination", "2", "--port", "4352", "--session", "44",
                                     "--listen", f"127.0.0.1:{bind_address[1]}",
                                     "--peer", f"127.0.0.1:{peer.getsockname()[1]}"], env=env)
            rclpy.init()
            node = rclpy.create_node("xlink_conformance_observer")
            got = []
            try:
                node.create_subscription(UInt8MultiArray, "/xlink/rx",
                                         lambda value: got.append(bytes(value.data)), qos_profile_sensor_data)
                pub = node.create_publisher(UInt8MultiArray, "/xlink/tx", qos_profile_sensor_data)
                until = time.monotonic() + 18
                outgoing = None
                while time.monotonic() < until and (not got or outgoing is None):
                    self.assertIsNone(proc.poll(), "ROS bridge exited")
                    if pub.get_subscription_count():
                        msg = UInt8MultiArray()
                        msg.data = [17, 231]
                        pub.publish(msg)
                        frame = Packet(Kind.EVENT, 2, 9, 4352, 3, 65, b"\x09\x14")
                        peer.sendto(encode(frame), bind_address)
                    rclpy.spin_once(node, timeout_sec=0.04)
                    try:
                        outgoing = decode(peer.recv(2048))
                    except BlockingIOError:
                        pass
                self.assertIn(b"\x09\x14", got)
                self.assertIsNotNone(outgoing)
                self.assertEqual((outgoing.source, outgoing.destination, outgoing.port, outgoing.payload,
                                  outgoing.type, outgoing.session), (9, 2, 4352, b"\x11\xe7", Kind.EVENT, 44))
            finally:
                node.destroy_node()
                rclpy.shutdown()
                if proc.poll() is None:
                    proc.send_signal(signal.SIGINT)
                    try:
                        proc.wait(timeout=6)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()


if __name__ == "__main__":
    unittest.main()
