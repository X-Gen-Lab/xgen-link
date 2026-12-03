#!/usr/bin/env python3
"""Recompute the M0 time and memory examples using integer units."""

import argparse
import json
from pathlib import Path


def ceil_ratio(numerator, denominator):
    return -(-numerator // denominator)


def frame_cost(case):
    frames = ceil_ratio(case["record_bytes"], case["bytes_per_frame"])
    busy_us = ceil_ratio(frames * case["bits_per_frame"] * 1_000_000, case["bitrate"])
    return {
        "frames": frames,
        "busy_us": busy_us,
        "utilization_ppm": ceil_ratio(busy_us * 1_000_000, case["period_us"]),
    }


def response_time(case):
    blocking = case["blocking_us"]
    if blocking is None:
        return {"decision": "unknown_bound"}
    base = blocking + case["channel_us"]
    fixed = sum(case["other_costs_us"].values())
    deadline = case["deadline_us"]

    # Each nonstationary iterate increases by at least one microsecond.
    # Reaching the limit refuses a guarantee without predicting an actual miss.
    response = base
    while response + fixed < deadline:
        interference = 0
        for flow in case["higher"]:
            arrivals = flow["burst"] - 1 + ceil_ratio(
                response + flow["jitter_us"], flow["period_us"]
            )
            interference += arrivals * flow["cost_us"]
        next_response = base + interference
        if next_response == response:
            total = response + fixed
            return {
                "decision": "conditional_fit",
                "channel_response_us": response,
                "total_us": total,
                "slack_us": deadline - total,
            }
        response = next_response
    return {"decision": "deadline_unproven"}


def source_age(case):
    method = case["method"]
    if method == "remote_receipt_only":
        return {"decision": "unknown_age"}
    if method == "residence":
        path = case["generation_to_receipt_us"]
        if path is None or not case["trusted_current_path"]:
            return {"decision": "unknown_age"}
        upper = path + case["since_receipt_upper_us"]
    elif method == "mapped":
        if not case["mapping_current"]:
            return {"decision": "unknown_age"}
        # Errors given at synchronization exclude subsequent relative drift.
        drift = ceil_ratio(case["since_sync_us"] * case["relative_drift_ppm"], 1_000_000)
        error = case["source_error_us"] + case["use_error_us"] + drift
        upper = case["use_us"] - case["source_us"] + error
        if upper < 0:
            return {"decision": "invalid_future"}
    else:
        raise ValueError(f"unknown time evidence {method}")
    return {
        "decision": "valid" if upper < case["limit_us"] else "expired",
        "age_upper_us": upper,
    }


def tick_interval(case):
    modulus = 1 << case["width"]
    elapsed = (case["now"] - case["then"]) % modulus
    bound = case["observation_bound_ticks"]
    if bound is None or bound >= modulus // 2 or elapsed > bound:
        return {"decision": "unknown_time"}
    return {"elapsed_ticks": elapsed}


def untimed_contract(case):
    if case["needs_timer"] or case["needs_source_age"]:
        return {"decision": "insufficient_clock"}
    return {"decision": "time_requirements_met"}


def scheduled_window(case):
    if not case["mapping_current"]:
        return {"decision": "clock_unavailable"}
    guard = case["clock_error_us"] + case["gate_jitter_us"] + case["driver_jitter_us"]
    usable = max(0, case["width_us"] - 2 * guard)
    decision = "conditional_fit" if case["record_us"] <= usable else "insufficient_slot"
    return {"decision": decision, "guard_per_edge_us": guard, "usable_us": usable}


def workspace_layout(case):
    maximum = (1 << case["size_bits"]) - 1
    end = case["prefix_bytes"]
    offsets = []
    for region in case["regions"]:
        if not region["count"]:
            continue
        alignment = region["align"]
        if case["base"] % alignment:
            return {"decision": "misaligned"}
        start = ceil_ratio(end, alignment) * alignment
        stride = ceil_ratio(region["size"], alignment) * alignment
        end = start + region["count"] * stride
        if end > maximum:
            return {"decision": "size_overflow"}
        offsets.append(start)
    decision = "fits" if end <= case["capacity_bytes"] else "too_short"
    return {"decision": decision, "offsets": offsets, "required_bytes": end}


def sram_target(case):
    allocated = case["communication"] + case["stack"] + case["application"]
    return {"allocated_bytes": allocated, "reserve_bytes": case["capacity"] - allocated}


def history_requirement(case):
    retained = case["retry_span_us"] + case["path_delay_us"]
    occupied = max(retained, case["handler_us"]) + case["release_delay_us"]
    # This is the declared closed-window arrival bound in specification 005.
    slots = case["extra_burst"] + ceil_ratio(case["rate_per_second"] * occupied, 1_000_000)
    return {"retention_us": retained, "occupancy_us": occupied, "slots": slots}


def check(path):
    vectors = json.loads(path.read_text(encoding="utf-8"))
    operations = {
        "frame_costs": frame_cost,
        "response_times": response_time,
        "source_ages": source_age,
        "tick_intervals": tick_interval,
        "untimed_contracts": untimed_contract,
        "scheduled_windows": scheduled_window,
        "workspace_layouts": workspace_layout,
        "sram_targets": sram_target,
        "history_requirements": history_requirement,
    }
    if vectors.keys() != operations.keys():
        raise ValueError("budget vector groups do not match the specification")
    seen = set()
    for group, operation in operations.items():
        if not vectors[group]:
            raise ValueError(f"empty vector group {group}")
        for case in vectors[group]:
            name = case["id"]
            if name in seen:
                raise ValueError(f"duplicate budget vector {name}")
            seen.add(name)
            actual = operation(case)
            if actual != case["expect"]:
                raise ValueError(f"{name}: expected {case['expect']}, calculated {actual}")
    return len(seen)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vectors", nargs="?", type=Path,
                        default=Path(__file__).with_name("budgets.json"))
    count = check(parser.parse_args().vectors)
    print(f"Verified {count} M0 budget vectors.")
