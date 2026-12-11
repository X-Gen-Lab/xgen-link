#!/usr/bin/env python3
"""Exercise the production campaign and reject incomplete soak evidence."""

import argparse
import copy
import json
from pathlib import Path
import shutil
import sys
import tempfile

QUALIFICATION = Path(__file__).resolve().parents[1] / "qualification"
sys.path.insert(0, str(QUALIFICATION))
import soak


def denied(folder, message):
    try:
        soak.verify(folder)
    except (ValueError, OSError) as error:
        if message not in str(error):
            raise
        return
    raise AssertionError(f"accepted corrupt soak bundle {folder.name}")


def watchdog():
    """A delayed hardware or process provider must not masquerade as progress."""
    import selectors
    import os
    read, write = os.pipe()
    with (os.fdopen(read, "rb") as receive, os.fdopen(write, "wb"),
          selectors.DefaultSelector() as ready):
        ready.register(receive, selectors.EVENT_READ)
        try:
            soak.read_sample(ready, receive, timeout=0.05)
        except ValueError as error:
            assert "watchdog" in str(error)
        else:
            raise AssertionError("idle worker escaped the watchdog")


def test(campaign, workload):
    with tempfile.TemporaryDirectory(prefix="xlink-campaign-") as temp:
        directory = Path(temp)
        deployment = directory / "manifest.json"
        deployment.write_text('{"format":1,"name":"synthetic campaign smoke"}\n', encoding="utf-8")
        good = directory / "smoke"
        measured = soak.run(campaign, deployment, good, "1" * 40, 1, 0.1, workload)
        verified = soak.verify(good)
        assert measured == verified and verified["result"] == "smoke" and verified["batches"] >= 2
        assert verified["observed_elapsed_ns"] >= soak.SECOND
        trace = [json.loads(row) for row in (good / "progress.jsonl").read_text().splitlines()]
        original = soak.json_file(good / "run.json")
        original_seal = soak.json_file(good / "seal.json")

        def trial(name, error, edit, *, rehash=True):
            config, seal, rows = copy.deepcopy((original, original_seal, trace))
            edit(config, seal, rows)
            case = directory / name
            shutil.copytree(good, case)
            soak.save(case / "run.json", config)
            journal = case / "progress.jsonl"
            journal.write_text("".join(json.dumps(row) + "\n" for row in rows), encoding="utf-8")
            if rehash:
                seal["run_sha256"] = soak.digest(case / "run.json")
                seal["journal_sha256"] = soak.digest(journal)
            soak.save(case / "seal.json", seal)
            denied(case, error)

        def claim_duration(config, seal, _):
            config["requested_seconds"] = soak.REQUIRED_SECONDS
            seal["mode"] = "duration-complete"

        trial("continuity", "continuity gap",
              lambda config, seal, rows: rows[1].update(boot_ns=rows[1]["boot_ns"] + 11 * soak.SECOND))
        trial("effect", "counters lost", lambda config, seal, rows: rows[-1]["counters"].update(effects=0))
        trial("pid", "process changed", lambda config, seal, rows: rows[0].update(pid=-1))
        trial("duration", "shorter than the requested duration", claim_duration)
        trial("early-exit", "clean exit exceeded",
              lambda config, seal, rows: seal.update(stopped_ns=seal["stopped_ns"] + 11 * soak.SECOND))
        trial("fds", "descriptor inventory changed",
              lambda config, seal, rows: rows[-1].update(open_fds=rows[-1]["open_fds"] + 1))
        trial("memory", "resident use grew",
              lambda config, seal, rows: rows[-1].update(rss_bytes=rows[0]["rss_bytes"] +
                                                        soak.MAX_RESIDENT_GROWTH + 1))
        trial("hash", "hash mismatch", lambda config, seal, rows: rows.pop(), rehash=False)
        if workload == "fabric":
            trial("ipc", "IPC handoff",
                  lambda config, seal, rows: rows[-1]["counters"].update(ipc_fences=0))
        (good / "seal.json").unlink()
        denied(good, "seal.json")
        watchdog()
        print(f"{verified['final_counters']['rounds']} production fault rounds and ten rejection paths passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--campaign", required=True, type=Path)
    parser.add_argument("--workload", choices=soak.WORKLOADS, default="sdk4")
    args = parser.parse_args()
    test(args.campaign, args.workload)
