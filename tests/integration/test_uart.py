"""Run the serial query and two-node responder through real terminal devices."""

import argparse
from contextlib import ExitStack
import os
import pty
import select
import subprocess
import termios
import time


def launch(stack, executable, role, fd, session):
    child = stack.enter_context(subprocess.Popen(
        [executable, role, os.ttyname(fd), str(session)],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True))
    # A failed assertion must also release a long-running responder.
    stack.callback(child.kill)
    return child


def exchange(executable, host, board, session):
    initial = [termios.tcgetattr(terminal[1]) for terminal in (host, board)]
    with ExitStack() as processes:
        server = launch(processes, executable, "serve", board[1], session)
        assert select.select([server.stdout], [], [], 5)[0], "local RPC timed out"
        ready = server.stdout.readline().strip()
        assert ready == f"local node=11 session={session} instance=11", ready
        settings = termios.tcgetattr(board[1])
        assert settings[0:2] == [0, 0] and settings[3] == 0
        assert settings[4:6] == [termios.B115200, termios.B115200]
        assert settings[2] & termios.CSIZE == termios.CS8
        assert not settings[2] & (termios.PARENB | termios.CSTOPB |
                                  getattr(termios, "CRTSCTS", 0))
        client = launch(processes, executable, "query", host[1], session + 100)
        master = {host[0]: board[0], board[0]: host[0]}
        # Forward at most seven bytes to exercise incremental COBS over the tty.
        deadline = time.monotonic() + 6
        while client.poll() is None:
            assert time.monotonic() < deadline, "remote RPC timed out"
            readable, _, _ = select.select(list(master), [], [], 0.05)
            for fd in readable:
                data = os.read(fd, 7)
                assert data and os.write(master[fd], data) == len(data)
        assert client.returncode == 0, client.returncode
        assert client.stdout.read().splitlines() == [
            f"remote node={node} session={session} instance={node}"
            for node in (10, 11)]
        server.terminate()
        assert server.wait(timeout=3) == 0
    assert [termios.tcgetattr(fd) for _, fd in (host, board)] == initial


def run(executable):
    with ExitStack() as descriptors:
        host = pty.openpty()
        for fd in host:
            descriptors.callback(os.close, fd)
        board = pty.openpty()
        for fd in board:
            descriptors.callback(os.close, fd)
        for session in (201, 202):
            exchange(executable, host, board, session)
        tty_before = termios.tcgetattr(host[1])
        silent = subprocess.run([executable, "query", os.ttyname(host[1]), "303"],
                                capture_output=True, text=True, timeout=5)
        assert silent.returncode != 0 and not silent.stdout
        assert "device-info node=10 timed out" in silent.stderr
        assert termios.tcgetattr(host[1]) == tty_before
    print("PTY: two starts, four remote replies, two local replies, silent peer timed out")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable")
    run(parser.parse_args().executable)
