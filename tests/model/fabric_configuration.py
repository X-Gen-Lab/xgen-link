#!/usr/bin/env python3
"""Explore two member activations with a durable barrier and uncertain writes."""
from collections import deque
from dataclasses import dataclass, replace


@dataclass(frozen=True)
class Member:
    generation: int = 1
    fenced: bool = False
    target: bool = False
    report: int = 0
    opened: bool = True


@dataclass(frozen=True)
class State:
    members: tuple[Member, Member] = (Member(), Member())
    decision: str = "none"
    known: bool = True


def change(state, index, peer):
    members = list(state.members)
    members[index] = peer
    return replace(state, members=tuple(members))


def successors(state):
    if state.decision == "none":
        if all(peer.fenced for peer in state.members):
            yield replace(state, decision="commit")
            yield replace(state, decision="commit", known=False)
        yield replace(state, decision="abort")
        yield replace(state, decision="abort", known=False)
        yield replace(state, known=False)
    if not state.known:
        yield replace(state, known=True)

    for index, peer in enumerate(state.members):
        if peer.generation == 1:
            yield change(state, index, replace(peer, generation=2, fenced=False,
                                               report=0, opened=False))
        if not peer.fenced:
            yield change(state, index, replace(peer, fenced=True, opened=False))
        if state.known and state.decision == "commit":
            if peer.fenced and not peer.target:
                yield change(state, index, replace(peer, target=True, opened=False))
            if peer.fenced and peer.target and peer.report != peer.generation:
                yield change(state, index, replace(peer, report=peer.generation))
            if all(other.target and other.report == other.generation
                   for other in state.members) and not peer.opened:
                yield change(state, index, replace(peer, opened=True))
        if state.known and state.decision == "abort" and peer.fenced and not peer.opened:
            yield change(state, index, replace(peer, opened=True))


def verify(state):
    for peer in state.members:
        if peer.target:
            assert state.decision == "commit"
        if peer.report:
            assert peer.target and peer.report == peer.generation
        if peer.opened and peer.target:
            assert all(other.target for other in state.members)
    open_peers = [peer for peer in state.members if peer.opened]
    assert not open_peers or all(peer.target == open_peers[0].target for peer in open_peers)


def main():
    start = State()
    seen, queue = {start}, deque([start])
    transitions = 0
    while queue:
        state = queue.popleft()
        verify(state)
        for candidate in successors(state):
            assert state.decision == "none" or state.decision == candidate.decision
            transitions += 1
            if candidate not in seen:
                seen.add(candidate)
                queue.append(candidate)
    assert any(state.decision == "commit" and all(p.opened and p.target for p in state.members) for state in seen)
    assert any(state.decision == "abort" and all(p.opened for p in state.members) for state in seen)
    assert any(state.decision == "commit" and not state.known and
               not any(p.opened for p in state.members) for state in seen)
    print(f"configuration model: {len(seen)} states, {transitions} transitions")


if __name__ == "__main__":
    main()
