"""Link the no_std Rust consumer with the installed Tiny SDK and run it in QEMU."""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    args = parser.parse_args()
    firmware = ROOT / "tests/integration/firmware"
    with tempfile.TemporaryDirectory(prefix="xlink-rust-arm-") as tmp:
        target = Path(tmp)
        env = {**os.environ, "CARGO_TARGET_DIR": str(target),
               "XLINK_SDK_DIR": str(args.sdk.resolve()),
               "XLINK_CMAKE_TOOLCHAIN_FILE": str(ROOT / "cmake/toolchains/cortex-m0.cmake")}
        subprocess.run(["cargo", "build", "--manifest-path",
                        ROOT / "bindings/rust/tests/cortex_m0/Cargo.toml", "--locked", "--offline",
                        "--release", "--target", "thumbv6m-none-eabi"], env=env, check=True)
        image = target / "wire.elf"
        subprocess.run(["arm-none-eabi-gcc", "-mcpu=cortex-m0", "-mthumb", "-Os", "-nostartfiles",
                        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections,-z,noexecstack",
                        "-T", firmware / "cortex-m0.ld", firmware / "cortex_m0.c",
                        target / "thumbv6m-none-eabi/release/libxlink_rust_probe.a",
                        "-o", image], check=True)
        subprocess.run([sys.executable, ROOT / "scripts/ci/firmware.py", "arm", image],
                       check=True)


if __name__ == "__main__":
    main()
