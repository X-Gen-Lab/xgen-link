#!/usr/bin/env python3
"""Run the heterogeneous reference deployment and retain its exact wire records."""
import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
TARGETS = Path(__file__).resolve().parent / "firmware"


def execute(*command):
    proc = subprocess.run(command, capture_output=True, text=True, timeout=180)
    if proc.returncode:
        raise ValueError(f"{Path(command[0]).name} failed ({proc.returncode}): "
                         f"{proc.stdout}{proc.stderr}")
    return proc.stdout.strip()


@contextmanager
def session(command, log):
    # Diagnostics have a separate FD so a full diagnostic pipe cannot stall the owner.
    with log.open("wb") as errors:
        proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=errors, bufsize=0)
        try:
            yield proc
            proc.stdin.close()
            proc.stdin = None
            tail, _ = proc.communicate(timeout=10)
            if proc.returncode or tail:
                raise ValueError(f"{command[0].name} session ended with code "
                                 f"{proc.returncode} and {len(tail)} extra bytes")
        except BaseException:
            proc.kill()
            proc.wait()
            details = log.read_text(errors="replace").strip()
            if details:
                print(details, file=sys.stderr)
            raise
        finally:
            if proc.stdin:
                proc.stdin.close()
            proc.stdout.close()


def read_record(proc):
    deadline = time.monotonic() + 10

    def exact(size):
        result = bytearray()
        while len(result) < size:
            wait = max(0, deadline - time.monotonic())
            if not select.select([proc.stdout], [], [], wait)[0]:
                raise TimeoutError(f"{proc.args[0].name} timed out")
            data = os.read(proc.stdout.fileno(), size - len(result))
            if not data:
                raise ValueError(f"{proc.args[0].name} ended inside an exchange")
            result.extend(data)
        return bytes(result)

    size = int.from_bytes(exact(2), "little")
    if not 0 < size <= 96:
        raise ValueError(f"invalid reference pipe record size {size}")
    return exact(size)


def send_record(proc, data):
    # Each fixture write fits in PIPE_BUF. Network ports see only the record bytes.
    packet = len(data).to_bytes(2, "little") + data
    if proc.stdin.write(packet) != len(packet):
        raise OSError("incomplete fixture write")
    proc.stdin.flush()


def forward(router, wire):
    send_record(router, wire)
    received = read_record(router)
    if (len(wire) != len(received) or wire[0] != 2 or received[0] != 1
            or wire[1:-4] != received[1:-4]):
        raise ValueError("the router changed the immutable PDU or the wrong hop count")
    return received


def run(build, config, directory, emulated, vcan):
    binaries = build / "examples/robot" / config

    def role(name):
        binary = binaries / ("xlink_ref_" + name)
        if not binary.is_file():
            raise ValueError(f"missing {binary}; build the Linux reference examples first")
        return binary

    def firmware(name, arguments, result):
        output = directory / name
        summary = execute(sys.executable, TARGETS / name / "run.py", *arguments, "--output", output)
        shutil.copyfile(output / result, directory / result)
        return summary.splitlines()[-1]

    relay = [role("relay")]
    if vcan:
        relay.extend(["--vcan", vcan])
    compact, status = directory / "leaf.bin", directory / "status.bin"
    if emulated:
        leaf_result = firmware("leaf", [], compact.name)
        controller_result = firmware("controller", ["--input", compact], status.name)
    else:
        leaf_result = execute(role("leaf"), compact)
        controller_result = execute(role("controller"), compact, status)

    client_log = directory / "client.log"
    relay_log = directory / "relay.log"
    with session([*relay, "session"], relay_log) as router:
        with session([role("config"), "client"], client_log) as client:
            for name in ("request", "retry"):
                record = read_record(client)
                (directory / f"{name}.bin").write_bytes(record)
                (directory / f"routed-{name}.bin").write_bytes(forward(router, record))
            request, retry = directory / "routed-request.bin", directory / "routed-retry.bin"
            if request.read_bytes() != retry.read_bytes():
                raise ValueError("the retry differs from the original commissioned operation")
            reply = directory / "reply.bin"
            if emulated:
                config_result = firmware("config", ["--input", request, "--retry", retry], reply.name)
            else:
                config_result = execute(role("config"), "serve", request, reply, retry)
            returned = forward(router, reply.read_bytes())
            (directory / "routed-reply.bin").write_bytes(returned)
            send_record(client, returned)
        routed_status = directory / "routed-status.bin"
        routed_status.write_bytes(forward(router, status.read_bytes()))

    observation = json.loads(execute(role("monitor"), routed_status))
    raw = compact.read_bytes()
    if (len(raw) != 8 or int.from_bytes(raw[:4], "little") != observation["sequence"]
            or observation["linear_mm_s"] != -100 or observation["angular_mrad_s"] != 45):
        raise ValueError(f"unexpected Linux adoption: {observation}")
    artifacts = {}
    for path in sorted(directory.glob("*.bin")):
        data = path.read_bytes()
        artifacts[path.name] = {"bytes": len(data), "sha256": sha256(data).hexdigest()}
    trace = {"execution": "simavr+qemu+linux" if emulated else "native-linux",
             "device_link": f"vcan:{vcan}" if vcan else "loopback-udp",
             "linux_status": observation, "client": client_log.read_text().splitlines(),
             "relay": relay_log.read_text().splitlines(), "records": artifacts,
             "roles": {name: result for name, result in (("leaf", leaf_result),
                       ("controller", controller_result), ("config", config_result)) if result}}
    (directory / "trace.json").write_text(json.dumps(trace, indent=2) + "\n")
    return trace


def print_result(output, trace):
    observation = trace["linux_status"]
    print(f"Linux adopted sequence {observation['sequence']}: "
          f"{observation['linear_mm_s']} mm/s, {observation['angular_mrad_s']} mrad/s")
    print(f"Commissioning request, retry and matched response completed over {trace['device_link']}")
    print(output / "trace.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True, help="configured and built Linux SDK examples")
    parser.add_argument("--config", default="", help="configuration in a multi-config CMake build")
    parser.add_argument("--output", type=Path, required=True, help="new or empty result directory")
    parser.add_argument("--emulated", action="store_true", help="run the three MCU roles on AVR/Arm simulators")
    parser.add_argument("--vcan", help="active Classic CAN vcan interface for the admitted device link")
    args = parser.parse_args()
    output = args.output.absolute()
    if output.is_symlink() or (output.exists() and (not output.is_dir() or any(output.iterdir()))):
        parser.error(f"{output} must be new or empty")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".xlink-robot-") as staging:
        stage = Path(staging)
        trace = run(args.build.resolve(), args.config, stage, args.emulated, args.vcan)
        stage.replace(output)
    print_result(output, trace)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
