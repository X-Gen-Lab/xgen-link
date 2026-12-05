"""Link the no_std Rust consumer with the installed XLink codec and run it in QEMU."""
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
    firmware = ROOT / "tools/support/firmware"
    with tempfile.TemporaryDirectory(prefix="xlink-rust-arm-") as tmp:
        target = Path(tmp)
        env = {**os.environ, "CARGO_TARGET_DIR": str(target),
               "XLINK_SDK_DIR": str(args.sdk.resolve()),
               "XLINK_CMAKE_TOOLCHAIN_FILE": str(ROOT / "cmake/toolchains/cortex-m0.cmake")}
        subprocess.run(["cargo", "build", "--manifest-path",
                        ROOT / "languages/rust/tests/cortex_m0/Cargo.toml", "--locked", "--offline",
                        "--release", "--target", "thumbv6m-none-eabi"], env=env, check=True)
        image = target / "compact.elf"
        subprocess.run(["arm-none-eabi-gcc", "-mcpu=cortex-m0", "-mthumb", "-Os", "-nostartfiles",
                        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections,-z,noexecstack",
                        "-T", firmware / "cortex-m0.ld", firmware / "cortex_m0.c",
                        target / "thumbv6m-none-eabi/release/libxlink_rust_probe.a",
                        "-o", image], check=True)
        listing = subprocess.check_output(["arm-none-eabi-nm", "--defined-only", image], text=True)
        symbols = {line.split()[-1] for line in listing.splitlines() if line.split()}
        if not {"xlink_compact_encode", "xlink_compact_decode"} <= symbols:
            raise SystemExit("installed Compact codec missing from the Rust firmware")
        allocations = {"malloc", "free", "calloc", "realloc", "_malloc_r", "_free_r", "_calloc_r",
                       "_realloc_r", "_sbrk", "sbrk", "__rust_alloc", "__rust_dealloc"}
        if any(name.startswith(("xlink_canonical_", "xlink_kernel_", "xlink_transport_"))
               or name in allocations for name in symbols):
            raise SystemExit("Compact-only firmware pulled in other SDK code or an allocator")
        subprocess.run([sys.executable, ROOT / "tools/support/firmware/observe.py", "arm", image],
                       check=True)


if __name__ == "__main__":
    main()
