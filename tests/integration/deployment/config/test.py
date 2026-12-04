#!/usr/bin/env python3
"""Exercise the one-slot commissioning endpoint through the native file interface."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def command(exe, *args, success=True):
    run = subprocess.run([exe, *args], capture_output=True, check=False)
    if (run.returncode == 0) != success:
        raise RuntimeError(f"{args}: rc={run.returncode} stdout={run.stdout!r} stderr={run.stderr!r}")
    return run.stdout.decode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xlink-config-") as temporary:
        directory = Path(temporary)
        request, response = directory / "request.bin", directory / "reply.bin"
        bad, other = directory / "damaged.bin", directory / "other.bin"
        for value in (1, 1200, 2000):
            command(args.executable, "request", request, str(value))
            line = command(args.executable, "serve", request, response)
            if "writes=1" not in line or "full=1" not in line or "replays=1" not in line:
                raise RuntimeError(f"missing server evidence: {line}")
            if "first_ingress_us=8500 retry_ingress_us=18500 reply_ingress_us=27000" not in line:
                raise RuntimeError(f"inconsistent modeled path and retry chronology: {line}")
            if f"limit={value}" not in command(args.executable, "verify", request, response):
                raise RuntimeError("pending RPC did not finish with its requested value")
            wire = request.read_bytes()
            reply = response.read_bytes()
            framed_reply = len(reply).to_bytes(2, "little") + reply
            live = subprocess.run([args.executable, "client", str(value)], input=framed_reply,
                                  capture_output=True, timeout=5, check=True)
            if live.stdout != 2 * (len(wire).to_bytes(2, "little") + wire) or b"completions=1" not in live.stderr:
                raise RuntimeError("client did not send the original pending request at both opportunities")
            for feedback in (b"", framed_reply[:1], framed_reply[:-1]):
                if subprocess.run([args.executable, "client", str(value)], input=feedback,
                                  capture_output=True, check=False, timeout=5).returncode == 0:
                    raise RuntimeError("live client accepted an incomplete feedback transfer")
            command(args.executable, "verify", request, response, "29999")
            command(args.executable, "verify", request, response, "30000", success=False)
            for sample in (wire[:-1], wire + b"\0", bytes(1000), reply, wire[:-1] + bytes([wire[-1] ^ 1])):
                bad.write_bytes(sample)
                command(args.executable, "serve", bad, other, success=False)
                if other.exists():
                    raise RuntimeError("failed input published a response")
            bad.write_bytes(response.read_bytes()[:-1])
            command(args.executable, "verify", request, bad, success=False)
        command(args.executable, "request", other, "1201")
        command(args.executable, "verify", other, response, success=False)
        command(args.executable, "serve", request, bad, other, success=False)
        for value in ("0", "2001", "-1", "0x42", "999999999999", "12x"):
            command(args.executable, "request", request, value, success=False)
    print("Commissioning: one lost reply, one write, full history protected, cached outcome correlated.")


if __name__ == "__main__":
    main()
