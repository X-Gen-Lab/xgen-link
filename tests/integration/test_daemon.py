"""Exercise a real Unix-datagram to UDP router in both directions."""
import argparse
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time


def packet(source, destination, seq, hops):
    payload = b'cross-link'
    fields = bytearray(struct.pack('<BBBBHHHHIH', 0x11, 2, hops, 18, source,
                                   destination, 0x300, seq, 31, len(payload)) + payload)
    canonical = fields.copy()
    canonical[2] = 0
    crc = 0xFFFFFFFF
    for byte in canonical:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82F63B78 if crc & 1 else 0)
    return fields + struct.pack('<I', crc ^ 0xFFFFFFFF)


def run(executable):
    with tempfile.TemporaryDirectory() as d, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp, socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as ipc:
        ipc_name, server = str(Path(d)/'client.sock'), str(Path(d)/'daemon.sock')
        ipc.bind(ipc_name)
        udp.bind(('127.0.0.1', 0))
        for s in (udp, ipc):
            s.settimeout(3)
        conf = Path(d)/'routes.txt'
        conf.write_text(f'1 unix {ipc_name}\n20 udp 127.0.0.1 {udp.getsockname()[1]}\n')
        with subprocess.Popen([executable, '0', server, str(conf)], stdout=subprocess.PIPE, text=True) as child:
            try:
                line = child.stdout.readline()
                assert line.startswith('udp-port '), (line, child.poll())
                addr = ('127.0.0.1', int(line.split()[1]))
                ipc.sendto(packet(1, 20, 0, 9), server)
                assert udp.recv(2048) == packet(1, 20, 0, 8)
                udp.sendto(packet(20, 1, 3, 4), addr)
                assert ipc.recv(2048) == packet(20, 1, 3, 3)
                # An unregistered source must not impersonate a configured neighbor.
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as stranger:
                    stranger.sendto(packet(20, 1, 7, 4), addr)
                ipc.settimeout(0.15)
                try:
                    ipc.recv(2048)
                    raise AssertionError('unconfigured neighbor forwarded')
                except TimeoutError:
                    pass
            finally:
                child.terminate()
                child.wait(timeout=3)
        assert not Path(server).exists()
        assert Path(ipc_name).exists()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('daemon')
    run(parser.parse_args().daemon)
