#!/usr/bin/env python3
"""Exercise the Linux replay-stop watchdog with authored Python workers only."""

import os
from pathlib import Path
import select
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from replay_stop_watchdog import WatchdogError, guarded_call, run_guarded


CONTROL_FD_ENV = "REPLAY_STOP_WATCHDOG_FD"
WORKER_TIMEOUT = 12.0
STALL = 6.0


def _fork_ready_child(release):
    ready_read, ready_write = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(ready_read)
        os.close(int(os.environ[CONTROL_FD_ENV]))
        release_fd = os.open(release, os.O_RDONLY | os.O_NONBLOCK)
        os.write(ready_write, b"R")
        os.close(ready_write)
        # The test process, not the worker, holds the write end. Killing the
        # worker cannot release this descendant; the test can release it on failure.
        select.select([release_fd], [], [], WORKER_TIMEOUT)
        os._exit(0)
    os.close(ready_write)
    try:
        if os.read(ready_read, 1) != b"R":
            raise RuntimeError("authored descendant exited before becoming ready")
    finally:
        os.close(ready_read)
    return pid


def _worker(mode, work):
    receipt = work / "receipt"
    if mode == "ack":
        with guarded_call(cleanup=False):
            receipt.write_text("guarded work completed\n", encoding="ascii")
        # A missing completion ACK would let the three-second timer fire here.
        time.sleep(3.35)
        return 23
    if mode == "eof":
        os.close(int(os.environ[CONTROL_FD_ENV]))
        # Leave the worker alive after EOF so EOF cannot stand in for a wait.
        time.sleep(0.25)
        receipt.write_text(f"{os.getpid()} natural exit\n", encoding="ascii")
        return 0
    if mode == "fault":
        child = _fork_ready_child(work / "release")
        started = time.monotonic()
        try:
            with guarded_call(fail_closed=True):
                receipt.write_text(
                    f"{os.getpid()} {child} {os.getpgrp()} {started}\n", encoding="ascii"
                )
                raise RuntimeError("physical release could not be verified")
        except RuntimeError:
            # The scope's failure record, not worker exit, must retire this tree.
            time.sleep(STALL)
        return 0
    if mode in {"stall", "short"}:
        child = _fork_ready_child(work / "release")
        started = time.monotonic()
        deadline = started + 0.4 if mode == "short" else None
        with guarded_call(deadline=deadline):
            receipt.write_text(
                f"{os.getpid()} {child} {os.getpgrp()} {started}\n", encoding="ascii"
            )
            time.sleep(STALL)
        return 0
    if mode in {"nested-done", "nested-stall"}:
        child = _fork_ready_child(work / "release")
        started = time.monotonic()
        identity = f"{os.getpid()} {child} {os.getpgrp()} {started}\n"
        with guarded_call(deadline=started + 2.0, fail_closed=True):
            with guarded_call(deadline=started + 0.4, fail_closed=True, nested=True):
                with guarded_call():
                    if mode == "nested-stall":
                        receipt.write_text(identity, encoding="ascii")
                        time.sleep(STALL)
            receipt.write_text(identity, encoding="ascii")
            time.sleep(STALL)
        return 0
    raise ValueError(f"unknown watchdog fixture mode: {mode}")


class ReplayStopWatchdogTests(unittest.TestCase):
    def run_worker(self, mode, work):
        return run_guarded(
            [sys.executable, "-I", "-B", str(Path(__file__).resolve()), "--worker", mode, str(work)],
            timeout=WORKER_TIMEOUT,
            environment={"LC_ALL": "C"},
        )

    def assert_reaped(self, pid):
        self.assertFalse(Path(f"/proc/{pid}").exists(), f"owned PID {pid} was not reaped")

    def test_completed_call_ack_disarms_deadline(self):
        with tempfile.TemporaryDirectory(prefix="replay-watchdog-") as temp:
            work = Path(temp)
            self.assertEqual(self.run_worker("ack", work), 23)
            self.assertEqual((work / "receipt").read_text(encoding="ascii"), "guarded work completed\n")

    def test_unarmed_eof_still_waits_for_natural_exit(self):
        with tempfile.TemporaryDirectory(prefix="replay-watchdog-") as temp:
            work = Path(temp)
            self.assertEqual(self.run_worker("eof", work), 0)
            pid, outcome = (work / "receipt").read_text(encoding="ascii").split(" ", 1)
            self.assertEqual(outcome, "natural exit\n")
            self.assert_reaped(int(pid))

    def assert_stall_ends(self, mode, minimum, maximum, reason="timeout"):
        with tempfile.TemporaryDirectory(prefix="replay-watchdog-") as temp:
            work = Path(temp)
            release = work / "release"
            os.mkfifo(release, 0o600)
            release_fd = os.open(release, os.O_RDWR | os.O_CLOEXEC)
            try:
                with self.assertRaisesRegex(WatchdogError, "guarded call " + reason):
                    self.run_worker(mode, work)
                stopped = time.monotonic()
                worker, child, group, started = (work / "receipt").read_text(encoding="ascii").split()
                elapsed = stopped - float(started)
                self.assertGreaterEqual(elapsed, minimum, "the watchdog fired before the absolute bound")
                self.assertLess(elapsed, maximum, "the watchdog did not interrupt the actual stall in time")
                self.assertEqual(int(group), os.getpgrp())
                self.assert_reaped(int(worker))
                self.assert_reaped(int(child))
            finally:
                os.close(release_fd)

    def test_call_deadline_fails_and_reaps_prearmed_descendant(self):
        self.assert_stall_ends("stall", 2.5, STALL)

    def test_short_absolute_deadline_interrupts_operation_and_reaps(self):
        self.assert_stall_ends("short", 0.35, 1.5)

    def test_failed_guard_forces_retirement_without_waiting_for_worker_exit(self):
        self.assert_stall_ends("fault", 0, 1.5, "failed closed")

    def test_nested_completion_leaves_outer_deadline_armed(self):
        self.assert_stall_ends("nested-done", 1.9, 4.0)

    def test_stalled_nested_call_retires_tree_before_outer_deadline(self):
        self.assert_stall_ends("nested-stall", 0.35, 1.5)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--worker"]:
        raise SystemExit(_worker(sys.argv[2], Path(sys.argv[3])))
    unittest.main()
