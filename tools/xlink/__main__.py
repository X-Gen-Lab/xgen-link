"""Command-line entry for schema generation, RPC, observation and the ROS 2 bridge."""

import argparse
from contextlib import contextmanager
from dataclasses import asdict
import json
from pathlib import Path
import socket
import sys

from .idl import generate
from .monitor import Monitor
from .ota import PROGRESS, Progress, inspect_image, sign_image, transfer_image
from .security import SecurePeer
from .ros2_bridge import TopicBinding, run_bridge
from .udp import Client, DEFAULT_PORT, RemoteError, Simulator, _validate_mtu


def _integer(value):
    try:
        return int(value, 0)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected a decimal or 0x-prefixed integer") from exc


def _address(value):
    host, sep, port = value.rpartition(":")
    host = host.removeprefix("[").removesuffix("]")
    try:
        port = int(port)
        if not sep or not host or not 0 <= port <= 65535:
            raise ValueError
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected host:port or [IPv6]:port") from exc
    return host, port


def _listener(addr):
    family, mode, proto, _, address = socket.getaddrinfo(*addr, type=socket.SOCK_DGRAM)[0]
    sock = socket.socket(family, mode, proto)
    try:
        sock.bind(address)
    except BaseException:
        sock.close()
        raise
    return sock


@contextmanager
def _client(args):
    security = None
    if (args.association is None) != (args.state is None):
        raise ValueError("provide both --association and --state")
    if args.association is not None:
        security = SecurePeer(args.association, args.state)
    try:
        with Client(args.peer, args.node, session=args.session, mtu=args.mtu, security=security) as client:
            yield client
    finally:
        if security is not None:
            security.close()


def _sign(args):
    sign_image(args.image, args.out, args.key, target=args.target, version=args.version)
    with args.out.open("rb") as stream:
        print(json.dumps(inspect_image(stream)))


def _transfer(args):
    with _client(args) as client:
        result = transfer_image(client, args.destination, args.image, args.transfer_id,
                                chunk=args.chunk, activate=args.activate, public_key=args.public_key,
                                peer_payload=args.peer_payload, timeout=args.timeout, retries=args.retries)
    print(json.dumps(asdict(result)))


def _progress(args):
    with _client(args) as client:
        raw = client.request(args.destination, PROGRESS, b"", timeout=args.timeout, retries=args.retries)
        print(json.dumps(asdict(Progress.decode(raw))))


def _rpc(args):
    with _client(args) as client:
        response = client.request(args.destination, args.port, bytes.fromhex(args.hex),
                                  timeout=args.timeout, retries=args.retries)
        print(response.hex())


def _simulate(args):
    if args.count < 0:
        raise ValueError("count must be nonnegative")
    simulator = Simulator(args.node, args.session, {args.port: lambda payload: payload}, mtu=args.mtu,
                          cache_size=args.cache_size, cache_seconds=args.cache_seconds)
    with _listener(args.listen) as sock:
        print(json.dumps({"listening": sock.getsockname(), "node": args.node}), flush=True)
        count = 0
        while not args.count or count < args.count:
            count += simulator.serve_once(sock)


def _monitor(args):
    if args.count < 0:
        raise ValueError("count must be nonnegative")
    monitor = Monitor(args.node_limit, args.mtu)
    _validate_mtu(args.mtu)
    with _listener(args.listen) as sock:
        print(json.dumps({"listening": sock.getsockname()}), flush=True)
        if args.timeout:
            sock.settimeout(args.timeout)
        try:
            while not args.count or monitor.packets + monitor.invalid < args.count:
                raw, peer = sock.recvfrom(args.mtu + 1)
                event = monitor.observe(raw)
                if event:
                    event["peer"] = list(peer[:2])
                    print(json.dumps(event), flush=True)
        except (KeyboardInterrupt, socket.timeout):
            pass
    print(json.dumps(monitor.summary()), flush=True)


def _ros(args):
    run_bridge(TopicBinding(args.node, args.destination, args.port), args.peer,
               args.listen, args.from_ros, args.to_ros, args.mtu, args.session)


def main(argv=None):
    parser = argparse.ArgumentParser(prog="xlinkctl", description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    idl = sub.add_parser("idl", help="generate C and Python application codecs")
    idl.add_argument("schema", type=Path)
    idl.add_argument("--out", type=Path, required=True)
    idl.set_defaults(action=lambda args: generate(args.schema, args.out))
    rpc = sub.add_parser("rpc", help="call a unicast RPC and print its response in hex")
    rpc.add_argument("--hex", required=True)
    rpc.set_defaults(action=_rpc)
    sim = sub.add_parser("simulate", help="run a bounded UDP echo service")
    sim.add_argument("--cache-size", type=int, default=16)
    sim.add_argument("--cache-seconds", type=float, default=10.0)
    sim.set_defaults(action=_simulate)
    monitor = sub.add_parser("monitor", help="listen for a mirrored UDP stream")
    monitor.add_argument("--node-limit", type=int, default=256)
    monitor.add_argument("--timeout", type=float, help="seconds to wait for the next datagram")
    monitor.set_defaults(action=_monitor)
    ros = sub.add_parser("ros2-bridge", help="map a pair of ROS 2 UInt8MultiArray topics to a port")
    ros.add_argument("--from-ros", default="/xlink/tx")
    ros.add_argument("--to-ros", default="/xlink/rx")
    ros.set_defaults(action=_ros)
    sign = sub.add_parser("ota-sign", help="sign a firmware payload as XLI1")
    sign.add_argument("image", type=Path)
    sign.add_argument("--out", type=Path, required=True)
    sign.add_argument("--key", type=Path, required=True, help="Ed25519 signing key PEM")
    sign.add_argument("--target", type=_integer, required=True)
    sign.add_argument("--version", type=_integer, required=True)
    sign.set_defaults(action=_sign)
    transfer = sub.add_parser("ota-send", help="resume a signed image on the device and verify it")
    transfer.add_argument("image", type=Path)
    transfer.add_argument("--transfer-id", type=_integer, required=True, help="stable ID for exactly this signed image")
    transfer.add_argument("--chunk", type=int, default=512, help="maximum image bytes per write RPC")
    transfer.add_argument("--peer-payload", type=int, help="static peer payload budget; defaults to GetDeviceInfo")
    transfer.add_argument("--public-key", type=Path, help="trusted Ed25519 public PEM for local validation")
    transfer.add_argument("--activate", action="store_true", help="select the verified staged image for boot")
    transfer.set_defaults(action=_transfer)
    progress = sub.add_parser("ota-progress", help="read the node's durable update checkpoint")
    progress.set_defaults(action=_progress)
    for cmd in (rpc, transfer, progress):
        cmd.add_argument("--timeout", type=float, default=0.5, help="seconds per attempt")
        cmd.add_argument("--retries", type=int, default=2)
        cmd.add_argument("--association", type=Path, help="trusted directional AEAD association JSON")
        cmd.add_argument("--state", type=Path, help="persistent SQLite nonce, receive and sequence state")
    for cmd in (rpc, sim, monitor, ros, transfer, progress):
        cmd.add_argument("--mtu", type=int, default=1200, help="maximum complete UDP packet bytes")
    for cmd in (rpc, sim, ros, transfer, progress):
        cmd.add_argument("--node", type=_integer, required=True, help="local unicast ID")
        cmd.add_argument("--session", type=_integer, help="fresh nonzero local session ID")
    for cmd in (rpc, sim, ros):
        cmd.add_argument("--port", type=_integer, required=True, help="logical service or topic ID")
    for cmd in (rpc, ros, transfer, progress):
        cmd.add_argument("--peer", type=_address, required=True)
        cmd.add_argument("--destination", type=_integer, required=True)
    for cmd in (sim, monitor, ros):
        cmd.add_argument("--listen", type=_address, default=("127.0.0.1", DEFAULT_PORT))
    for cmd in (sim, monitor):
        cmd.add_argument("--count", type=int, default=0, help="stop after this many datagrams; 0 runs continuously")
    args = parser.parse_args(argv)
    try:
        args.action(args)
    except KeyboardInterrupt:
        return 130
    except (RemoteError, OSError, RuntimeError, ValueError, OverflowError) as exc:
        print(f"xlinkctl: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
