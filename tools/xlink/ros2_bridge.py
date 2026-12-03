"""ROS 2 standard byte-array topics over an explicitly bound, trusted UDP peer."""

from dataclasses import dataclass
import socket

from .wire import Kind, Packet, WireError, decode
from .udp import Sequence, _unicast, _validate_mtu, datagram


@dataclass(frozen=True, slots=True)
class TopicBinding:
    local: int
    remote: int
    port: int

    def __post_init__(self):
        _unicast(self.local)
        _unicast(self.remote)
        if self.local == self.remote or not 0 <= self.port <= 65535:
            raise ValueError("bridge requires distinct nodes and a uint16 port")

    def inbound(self, packet):
        if (packet.type not in (Kind.DATA, Kind.EVENT) or packet.flags != 0 or
                (packet.source, packet.destination, packet.port) != (self.remote, self.local, self.port)):
            return None
        return packet.payload

    def outbound(self, payload, *, session, sequence):
        return Packet(Kind.EVENT, self.local, self.remote, self.port, sequence, session, payload)


def run_bridge(binding, peer, listen, from_ros, to_ros, mtu=1200, session=None):
    """Bridge two distinct ROS topics; run in the foreground until ROS shuts down."""
    if from_ros == to_ros:
        raise ValueError("the inbound and outbound ROS topics must differ")
    _validate_mtu(mtu)
    try:
        import rclpy
        from rclpy.node import Node
        from rclpy.qos import qos_profile_sensor_data
        from std_msgs.msg import UInt8MultiArray
    except ImportError as exc:
        raise RuntimeError("source a ROS 2 environment with rclpy and std_msgs installed") from exc
    address = socket.getaddrinfo(peer[0], peer[1], type=socket.SOCK_DGRAM)[0]
    family, mode, proto, _, remote_address = address
    sequence = Sequence(session)
    with socket.socket(family, mode, proto) as sock:
        local_address = socket.getaddrinfo(listen[0], listen[1], family, mode, proto)[0][4]
        sock.bind(local_address)
        sock.connect(remote_address)
        sock.setblocking(False)
        rclpy.init(args=[])
        node = None
        try:
            node = Node(f"xlink_bridge_{binding.local}")
            publisher = node.create_publisher(UInt8MultiArray, to_ros, qos_profile_sensor_data)

            def outbound(message):
                try:
                    packet = binding.outbound(bytes(message.data), session=sequence.session,
                                              sequence=sequence.take())
                    sock.send(datagram(packet, mtu))
                except (OSError, ValueError, OverflowError) as exc:
                    node.get_logger().warning(f"outbound message dropped: {exc}")

            def inbound():
                for _ in range(16):
                    try:
                        packet = decode(sock.recv(mtu + 1), max_size=mtu)
                    except BlockingIOError:
                        break
                    except OSError as exc:
                        node.get_logger().warning(f"UDP receive failed: {exc}")
                        break
                    except WireError:
                        continue
                    payload = binding.inbound(packet)
                    if payload is not None:
                        message = UInt8MultiArray()
                        message.data = list(payload)
                        publisher.publish(message)

            node.create_subscription(UInt8MultiArray, from_ros, outbound, qos_profile_sensor_data)
            node.create_timer(0.01, inbound)
            rclpy.spin(node)
        finally:
            if node is not None:
                node.destroy_node()
            if rclpy.ok():
                rclpy.shutdown()
