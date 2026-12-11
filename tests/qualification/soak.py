#!/usr/bin/env python3
"""Run or verify continuous wall-clock SDK fault-campaign evidence."""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import selectors
import subprocess
import sys
import time

from baseline import digest

FORMAT = 1
BATCH = 64
SECOND = 1_000_000_000
REQUIRED_SECONDS = 72 * 60 * 60
MAX_GAP_NS = 10 * SECOND
MAX_RESIDENT_GROWTH = 8 * 1024 * 1024
DEPLOYED_RATE_WINDOW_NS = 10 * SECOND
DEPLOYED_MIN_RATE_PERCENT = 95
PER_ROUND = ("samples", "expired", "bad_crc", "effects", "completions", "dropped")
WORKLOADS = ("sdk4", "fabric", "deployed")
IPC_COUNTERS = ("ipc_copies", "ipc_fences", "ipc_stale")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def json_file(path):
    return json.loads(path.read_text(encoding="utf-8"))


def save(path, data):
    stage = path.with_suffix(".tmp")
    stage.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    stage.replace(path)


def sha(value):
    return isinstance(value, str) and bool(re.fullmatch(r"[0-9a-f]{64}", value))


def revision(value):
    return isinstance(value, str) and bool(re.fullmatch(r"[0-9a-f]{40}", value)) and int(value, 16) != 0


def clock():
    return (time.monotonic_ns(), time.clock_gettime_ns(time.CLOCK_BOOTTIME))


def deployment_contract(manifest, scenario):
    from baseline import ROOT
    sys.path.insert(0, str(ROOT / "tools/config"))
    from verify_deployment import verify

    require(manifest.name == "manifest.json", "select a verified deployment manifest.json")
    root = manifest.parent
    verified = verify(root)
    plan = json_file(manifest)
    topology = json_file(root / "reports/topology.json")
    require(scenario in plan["scenarios"], "unknown deployed workload scenario")
    links = {row["name"]: row["id"] for row in plan["links"]}
    paths = topology["scenarios"][scenario]["paths"]
    expected = {"system_ir_sha256": verified["system_ir_sha256"], "scenario": scenario,
                "roles": {row["name"]: row.get("executor", row.get("publisher_budget", {}))["generation"]
                          for row in plan["runtimes"]},
                "paths": {str(row["id"]): [links[hop["link"]] for hop in paths[row["name"]]]
                          for row in plan["flows"]}}
    require(expected["roles"] and expected["paths"], "deployed workload needs roles and Flow paths")
    periods = {str(row["id"]): row["period_us"] for row in plan["flows"]}
    require(all(type(period) is int and 0 < period * 1000 < DEPLOYED_RATE_WINDOW_NS for period in periods.values()),
            "deployed workload needs observable bounded release periods")
    return {"deployment_manifest_sha256": digest(manifest), "periods_us": periods,
            "deployment_lock_sha256": digest(root / "deployment.lock"), "startup": expected}


def deployed_counters(sample, previous, keys):
    require(isinstance(sample, dict) and sample.keys() == keys and
            all(type(value) is int and value >= previous.get(key, 0) for key, value in sample.items()),
            "deployed worker counters are incomplete or went backwards")


def counters(sample, batch, workload):
    rounds = batch * BATCH
    expected = {"rounds", "restarts", "stale", *PER_ROUND}
    if workload == "fabric":
        expected.update(IPC_COUNTERS)
    require(isinstance(sample, dict) and sample.keys() == expected,
            "incomplete campaign counters")
    require(all(type(value) is int and value >= 0 for value in sample.values()), "invalid campaign counter")
    require(sample["rounds"] == rounds and all(sample[field] == rounds for field in PER_ROUND)
            and sample["restarts"] == sample["stale"] == batch,
            "counters lost a sample, rejection, single RPC effect or restart")
    if workload == "fabric":
        require(sample["ipc_copies"] == 4 * rounds + batch
                and sample["ipc_fences"] == sample["ipc_stale"] == batch,
                "IPC handoff, fence or stale-generation evidence disagrees")


def read_sample(ready, channel, timeout):
    end = time.monotonic() + timeout
    result = bytearray()
    while True:
        wait = end - time.monotonic()
        require(wait > 0 and ready.select(wait), "campaign progress watchdog expired")
        part = os.read(channel.fileno(), 1024)
        require(part, "campaign exited before its progress sample")
        result.extend(part)
        require(len(result) <= 4096, "campaign progress record exceeds 4096 bytes")
        if result.endswith(b"\n"):
            return json.loads(result)


def child_resources(pid):
    process = Path("/proc") / str(pid)
    pages = int((process / "statm").read_text(encoding="ascii").split()[1])
    return pages * os.sysconf("SC_PAGE_SIZE"), len(os.listdir(process / "fd"))


def child_cpu_ticks(pid):
    fields = (Path("/proc") / str(pid) / "stat").read_text(encoding="ascii").rsplit(")", 1)[1].split()
    return int(fields[11]) + int(fields[12])


def append(journal, row):
    journal.write(json.dumps(row, separators=(",", ":")) + "\n")
    journal.flush()


def run(program, manifest, output, commit, seconds, interval, workload="sdk4", scenario=None):
    require(revision(commit), "full nonzero Git revision required")
    require(type(seconds) is int and seconds > 0, "positive duration required")
    require(0.05 <= interval <= 5, "progress interval outside [0.05, 5] seconds")
    require(sys.platform == "linux", "soak runner requires Linux monotonic/boot clocks and process counters")
    require(workload in WORKLOADS, "unknown soak workload")
    binary = program.resolve(strict=True)
    manifest = manifest.resolve(strict=True)
    binary_hash, manifest_hash = digest(binary), digest(manifest)
    deployed = workload == "deployed"
    require(deployed == (scenario is not None), "select --scenario for the deployed workload")
    contract = deployment_contract(manifest, scenario) if deployed else {}
    output.mkdir(parents=True, exist_ok=False)
    run_file, progress = output / "run.json", output / "progress.jsonl"
    with (output / "worker.stderr").open("wb") as stderr, progress.open("w", encoding="utf-8") as journal:
        command = [binary, manifest, scenario] if deployed else [binary]
        child = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=stderr, bufsize=0)
        try:
            with selectors.DefaultSelector() as ready:
                ready.register(child.stdout, selectors.EVENT_READ)
                process_exe = Path("/proc") / str(child.pid) / "exe"
                if deployed:
                    require(read_sample(ready, child.stdout, timeout=5) == contract["startup"],
                            "running roles or paths differ from the verified compiled deployment")
                    require(digest(process_exe) == binary_hash, "started executable differs from the selected worker")
                before, boot_before = clock()
                config = {"format": FORMAT, "revision": commit, "binary_sha256": binary_hash,
                          "deployment_manifest_sha256": manifest_hash, "requested_seconds": seconds,
                          "started_at_utc": datetime.now(timezone.utc).isoformat(),
                          "host_boot_id": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
                          "process": child.pid, "start_ns": before, "boot_start_ns": boot_before, **contract}
                if workload != "sdk4":
                    config["workload"] = workload
                if deployed:
                    config["cpu_ticks_per_second"] = os.sysconf("SC_CLK_TCK")
                save(run_file, config)
                batch, previous, boot_previous, last_counts = 0, before, boot_before, {}
                while True:
                    batch += 1
                    child.stdin.write(b"step\n")
                    observed = read_sample(ready, child.stdout, timeout=5)
                    if deployed:
                        deployed_counters(observed, last_counts, contract["startup"]["paths"].keys())
                        last_counts = observed
                    else:
                        counters(observed, batch, workload)
                    measured, boottime = clock()
                    require(0 < measured - previous <= MAX_GAP_NS and
                            0 < boottime - boot_previous <= MAX_GAP_NS, "continuous progress gap exceeded")
                    rss, fds = child_resources(child.pid)
                    row = {"time_ns": measured, "boot_ns": boottime, "pid": child.pid,
                           "rss_bytes": rss, "open_fds": fds, "counters": observed}
                    if deployed:
                        row["cpu_ticks"] = child_cpu_ticks(child.pid)
                    append(journal, row)
                    if batch % 30 == 1:
                        os.fsync(journal.fileno())
                    if measured - before >= seconds * SECOND:
                        break
                    previous, boot_previous = measured, boottime
                    time.sleep(interval)
            child.stdin.write(b"stop\n")
            child.stdin.close()
            # Verify the deployment after the last sampling boundary as well.
            if deployed:
                require(deployment_contract(manifest, scenario) == contract, "compiled deployment changed during the run")
            require(child.wait(timeout=5) == 0 and child.stdout.read() == b"", "campaign did not stop cleanly")
            ended, boot_ended = clock()
            require(digest(binary) == binary_hash and digest(manifest) == manifest_hash,
                    "campaign binary or deployment changed during the run")
            os.fsync(journal.fileno())
            seal = {"format": FORMAT, "run_sha256": digest(run_file), "journal_sha256": digest(progress),
                    "mode": "duration-complete" if seconds >= REQUIRED_SECONDS else "smoke",
                    "stopped_ns": ended, "boot_stop_ns": boot_ended, "exit_status": child.returncode}
            # Verify measured resource and timing bounds before exposing success.
            outcome = check_journal(config, seal, progress)
            save(output / "seal.json", seal)
            return outcome
        except BaseException:
            if child.poll() is None:
                child.kill()
            child.wait(timeout=5)
            raise
        finally:
            child.stdout.close()
            child.stdin.close()


def check_journal(config, seal, journal):
    require(config["format"] == FORMAT and seal["format"] == FORMAT and seal["exit_status"] == 0,
            "invalid or unsuccessful soak execution")
    require(revision(config["revision"]) and sha(config["binary_sha256"]) and
            sha(config["deployment_manifest_sha256"]), "incomplete executable or deployment provenance")
    workload = config.get("workload", "sdk4")
    require(workload in WORKLOADS, "unknown soak workload")
    seconds = config["requested_seconds"]
    require(type(seconds) is int and seconds > 0, "invalid requested duration")
    qualified = seconds >= REQUIRED_SECONDS
    require(seal["mode"] == ("duration-complete" if qualified else "smoke"), "invalid duration label")
    expected_pid = config["process"]
    require(type(expected_pid) is int and expected_pid > 0 and bool(config["host_boot_id"]), "missing process provenance")
    first, boot_first = config["start_ns"], config["boot_start_ns"]
    last, boot_last, worst_gap = first, boot_first, 0
    initial_rss = max_rss = descriptors = 0
    batches, counts = 0, {}
    if workload == "deployed":
        startup = config["startup"]
        require(sha(config["deployment_lock_sha256"]) and sha(startup["system_ir_sha256"]) and
                bool(startup["roles"]) and bool(startup["paths"]), "incomplete deployed worker identity")
        last_progress = dict.fromkeys(startup["paths"], first)
        periods = config["periods_us"]
        require(periods.keys() == last_progress.keys() and
                all(type(period) is int and 0 < period * 1000 < DEPLOYED_RATE_WINDOW_NS for period in periods.values()),
                "invalid deployed release periods")
        cpu_hz = config["cpu_ticks_per_second"]
        require(type(cpu_hz) is int and cpu_hz > 0, "invalid process CPU tick frequency")
        cpu_first = cpu_last = 0
        rate_start, rate_counts, windows = first, dict.fromkeys(periods, 0), 0
    with journal.open(encoding="utf-8") as rows:
        for row in rows:
            sample = json.loads(row)
            require(sample["pid"] == expected_pid, "campaign process changed during the run")
            current, boot = sample["time_ns"], sample["boot_ns"]
            gap, boot_gap = current - last, boot - boot_last
            require(0 < gap <= MAX_GAP_NS and 0 < boot_gap <= MAX_GAP_NS and
                    abs(boot_gap - gap) < SECOND, "continuity gap, clock jump or system suspend")
            last, boot_last = current, boot
            worst_gap = max(worst_gap, boot_gap)
            batches += 1
            if workload == "deployed":
                deployed_counters(sample["counters"], counts, last_progress.keys())
                for key, value in sample["counters"].items():
                    require(current - last_progress[key] <= MAX_GAP_NS, f"deployed Flow {key} stopped progressing")
                    if value > counts.get(key, 0):
                        last_progress[key] = current
                cpu = sample["cpu_ticks"]
                require(type(cpu) is int and cpu >= cpu_last, "deployed process CPU ticks went backwards")
                if batches == 1:
                    cpu_first = cpu
                cpu_last = cpu
                if current - rate_start >= DEPLOYED_RATE_WINDOW_NS:
                    for key, period in periods.items():
                        expected = (current - rate_start) // (period * 1000)
                        completed = sample["counters"][key] - rate_counts[key]
                        require(completed * 100 >= expected * DEPLOYED_MIN_RATE_PERCENT,
                                f"deployed Flow {key} failed its sustained work rate")
                    rate_start, rate_counts = current, sample["counters"]
                    windows += 1
            else:
                counters(sample["counters"], batches, workload)
            counts = sample["counters"]
            rss, fds = sample["rss_bytes"], sample["open_fds"]
            require(type(rss) is int and rss > 0 and type(fds) is int and fds >= 3, "invalid worker resource measurement")
            if batches == 1:
                initial_rss, descriptors = rss, fds
            require(fds == descriptors, "worker descriptor inventory changed")
            require(rss - initial_rss <= MAX_RESIDENT_GROWTH, "worker resident use grew beyond the permitted margin")
            max_rss = max(max_rss, rss)
    require(batches > 1 and last - first >= seconds * SECOND and boot_last - boot_first >= seconds * SECOND,
            "observed continuous progress is shorter than the requested duration")
    if workload == "deployed":
        require(all(counts.values()), "one or more deployed Flows never completed work")
    require(0 <= seal["stopped_ns"] - last <= MAX_GAP_NS and
            0 <= seal["boot_stop_ns"] - boot_last <= MAX_GAP_NS, "worker clean exit exceeded the watchdog")
    return {"format": FORMAT, "result": seal["mode"], "revision": config["revision"],
            "workload": workload,
            "binary_sha256": config["binary_sha256"], "deployment_manifest_sha256": config["deployment_manifest_sha256"],
            "observed_elapsed_ns": last - first, "worst_progress_gap_ns": worst_gap,
            "batches": batches, "final_counters": counts,
            **({**{key: config[key] for key in ("startup", "deployment_lock_sha256", "periods_us")},
                "rate_windows": windows, "cpu_ticks": cpu_last - cpu_first, "cpu_ticks_per_second": cpu_hz}
               if workload == "deployed" else {}),
            "initial_rss_bytes": initial_rss, "peak_rss_bytes": max_rss, "worker_open_fds": descriptors}


def verify(directory):
    run_file, progress = directory / "run.json", directory / "progress.jsonl"
    config, seal = json_file(run_file), json_file(directory / "seal.json")
    require(digest(run_file) == seal["run_sha256"] and digest(progress) == seal["journal_sha256"],
            "soak configuration or progress hash mismatch")
    return check_journal(config, seal, progress)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    start = commands.add_parser("run", help="create a new continuous run and progress journal")
    start.add_argument("--campaign", required=True, type=Path)
    start.add_argument("--deployment", required=True, type=Path, help="compiled deployment manifest.json")
    start.add_argument("--revision", required=True)
    start.add_argument("--output", required=True, type=Path, help="new evidence directory")
    start.add_argument("--seconds", type=int, default=REQUIRED_SECONDS,
                       help="shorter runs are marked smoke and do not qualify")
    start.add_argument("--interval", type=float, default=2, help="seconds between progress checks")
    start.add_argument("--workload", choices=WORKLOADS, default="sdk4")
    start.add_argument("--scenario", help="one compiled scenario for a deployed workload")
    inspect = commands.add_parser("verify", help="recheck the journal independently")
    inspect.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "run":
            result = run(args.campaign, args.deployment, args.output, args.revision,
                         args.seconds, args.interval, args.workload, args.scenario)
        else:
            result = verify(args.directory)
        print(json.dumps(result, indent=2))
    except KeyboardInterrupt:
        sys.exit("soak: interrupted, no continuous-duration seal")
    except (ValueError, OSError, KeyError, TypeError, subprocess.SubprocessError) as error:
        sys.exit(f"soak: {error}")


if __name__ == "__main__":
    main()
