"""Exercise the documented reference deployment from a fresh result directory."""
from pathlib import Path
import subprocess
import sys
import tempfile

from evidence import verify

ROOT = Path(__file__).resolve().parents[3]
with tempfile.TemporaryDirectory(prefix="xlink-robot-test-") as temp:
    output = Path(temp) / "result"
    build = Path(sys.argv[1])
    # Single-config generators place executables directly in the runtime directory.
    config = sys.argv[2] if (build / "examples/robot" / sys.argv[2] / "xlink_ref_relay").is_file() else ""
    runner = [sys.executable, ROOT / "examples/robot/run.py", "--build", build,
              "--config", config, "--output", output]
    subprocess.run(runner, check=True, timeout=60)
    verify(output)
    original = (output / "trace.json").read_bytes()
    if subprocess.run(runner, capture_output=True).returncode == 0 or (output / "trace.json").read_bytes() != original:
        raise SystemExit("a second run overwrote a published trace")
