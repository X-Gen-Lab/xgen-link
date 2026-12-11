#!/usr/bin/env python3
"""Explore one coherent block across two activations and compare the C API.

The oracle tracks grants of access and a proof debt. It does not model the
implementation's counters, memory representation, synchronization provider or
storage layout. Payload and simultaneous-thread tests cover those separately.
"""

from collections import deque
from dataclasses import dataclass, replace
import subprocess
import sys


@dataclass(frozen=True)
class Grants:
    activation: int = 1
    open: bool = True
    installed: bool = True
    source_may_write: bool = False
    target_may_take: bool = False
    target_may_access: bool = False
    proof_debt: str = ""
    source_has_ticket: bool = False
    target_has_ticket: bool = False
    duplicate_ticket: bool = False


def transition(g, action):
    if action == "x":
        return ("D" if g.duplicate_ticket else "I"), g
    if action == "n":
        if g.installed:
            return "B", g
        return "K", replace(g, activation=2, open=True, installed=True)
    if action in "btrucwp" and action != "r":
        source_call = action in "btc"
        if not (g.source_has_ticket if source_call else g.target_has_ticket):
            return "I", g
    if not g.installed:
        return "D", g
    if action == "r":
        if not g.open:
            return "D", g
        if g.source_may_write or g.proof_debt:
            return "B", g
        return "K", replace(g, source_may_write=True, source_has_ticket=True)
    if action in "bt":
        if not (g.open and g.source_may_write):
            return "D", g
        return "K", replace(g, source_may_write=False, target_may_take=True,
                            proof_debt=action, target_has_ticket=True,
                            duplicate_ticket=g.target_has_ticket)
    if action == "u":
        if not g.target_may_take:
            return "D", g
        return "K", replace(g, target_may_take=False, target_may_access=True)
    if action in "wp":
        if not g.proof_debt:
            return "D", g
        if action == "w":
            return "B", replace(g, target_may_take=False)
        return "K", replace(g, target_may_take=False, target_may_access=False,
                            proof_debt="", source_may_write=g.proof_debt == "b")
    if action == "c":
        if not g.source_may_write:
            return "D", g
        return "K", replace(g, source_may_write=False)
    if action == "q":
        return "K", replace(g, open=False)
    if action in "fF":
        if g.open:
            return "D", g
        if action == "f" or g.source_may_write or g.proof_debt:
            return "B", g
        return "K", replace(g, installed=False)
    raise AssertionError(action)


def invariants(g):
    assert not (g.source_may_write and (g.target_may_access or g.target_may_take))
    assert not (g.target_may_access or g.target_may_take) or g.proof_debt
    assert g.installed or not (g.open or g.source_may_write or g.proof_debt)


def main(driver):
    initial = Grants()
    visited = {initial}
    pending = deque([(initial, "", "")])
    schedules = {}
    while pending:
        state, prefix, observations = pending.popleft()
        for action in "rbtuxwpcqfFn":
            if action == "n" and state.activation == 2:
                continue
            outcome, reached = transition(state, action)
            invariants(reached)
            trace, expected = prefix + action, observations + outcome
            schedules[trace] = expected
            if reached not in visited:
                visited.add(reached)
                pending.append((reached, trace, expected))
    execution = subprocess.run([driver], input="\n".join(schedules) + "\n",
                               text=True, capture_output=True, check=True, timeout=15)
    outcomes = execution.stdout.splitlines()
    assert len(outcomes) == len(schedules)
    for (trace, expected), actual in zip(schedules.items(), outcomes, strict=True):
        assert actual == expected, f"{trace}: expected {expected}, received {actual}"
    print(f"Fabric pool: {len(visited)} abstract states, {len(schedules)} C API replay schedules")


if __name__ == "__main__":
    main(sys.argv[1])
