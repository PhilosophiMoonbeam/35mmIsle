#!/usr/bin/env python3
"""ROMless durable writer tests; run through tools/verification_workspace.py."""

from contextlib import suppress
import os
from pathlib import Path
import signal
import stat
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import own_action_journal
from own_action_journal import DurableJournal, JournalError


_OPENED = b'{"seq":1,"event":"opened"}\n'
_CAPTURED = b'{"seq":2,"event":"captured"}\n'
_SECOND = 1_000_000_000


def deadline():
    return time.monotonic_ns() + 3 * _SECOND


def stalled_owner(_signum, _frame):
    raise AssertionError("the initiating owner remained blocked on a stopped writer")


class DurableJournalTests(unittest.TestCase):
    def setUp(self):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"]).resolve(strict=True)
        work = tempfile.TemporaryDirectory(prefix="own-action-journal-", dir=root)
        self.addCleanup(work.cleanup)
        self.path = Path(work.name) / "actions.jsonl"

    def assert_reaped(self, pid):
        with self.assertRaises(ChildProcessError):
            os.waitid(os.P_PID, pid, os.WEXITED | os.WNOHANG | os.WNOWAIT)

    def test_receipts_match_written_order_and_natural_close_reaps_writer(self):
        journal = DurableJournal(self.path)
        until = deadline()
        try:
            journal.open(until)
            pid = journal.pid
            assert pid is not None
            expected = b""
            for seq, row in enumerate((_OPENED, _CAPTURED), 1):
                started = time.monotonic_ns()
                receipt = journal.append(seq, row, until)
                returned = time.monotonic_ns()
                expected += row
                self.assertEqual(self.path.read_bytes(), expected)
                self.assertEqual(receipt.sequence, seq)
                self.assertLessEqual(started, receipt.written_ns)
                self.assertLessEqual(receipt.written_ns, receipt.synced_ns)
                self.assertLessEqual(receipt.synced_ns, receipt.accepted_ns)
                self.assertLessEqual(receipt.accepted_ns, returned)
                self.assertLess(receipt.accepted_ns, until)
                self.assertEqual(journal.last_receipt, receipt)
            self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o600)
        finally:
            journal.close()

        self.assertIsNone(journal.pid)
        self.assert_reaped(pid)
        self.assertEqual(journal.last_receipt, receipt)
        self.assertEqual(self.path.read_bytes(), _OPENED + _CAPTURED)

    def test_expired_absolute_deadline_is_not_replaced_with_a_fresh_budget(self):
        journal = DurableJournal(self.path)
        try:
            journal.open(deadline())
            with self.assertRaises(TimeoutError):
                journal.append(1, _OPENED, time.monotonic_ns())
            with self.assertRaises(JournalError):
                journal.append(1, _OPENED, deadline())
        finally:
            journal.close()

        self.assertIsNone(journal.last_receipt)
        self.assertEqual(self.path.read_bytes(), b"")

    def test_receipt_read_before_deadline_cannot_be_accepted_after_it(self):
        journal = DurableJournal(self.path)
        try:
            journal.open(deadline())
            pid = journal.pid
            assert pid is not None
            accepted = journal.append(1, _OPENED, deadline())
            receive = own_action_journal._receive
            until = time.monotonic_ns() + _SECOND

            def delay_after_read(sock, size):
                # The actual writer fsyncs before sending this packet. Delay
                # only the broker, after its real socket read has completed.
                packet = receive(sock, size)
                received = time.monotonic_ns()
                self.assertTrue(packet)
                self.assertLess(received, until)
                time.sleep((until - received) / _SECOND)
                self.assertGreaterEqual(time.monotonic_ns(), until)
                return packet

            with patch.object(own_action_journal, "_receive", delay_after_read):
                with self.assertRaisesRegex(TimeoutError, "receipt not accepted"):
                    journal.append(2, _CAPTURED, until)
            self.assertEqual(journal.last_receipt, accepted)
            with self.assertRaises(JournalError):
                journal.append(2, _CAPTURED, deadline())
        finally:
            journal.close()
        self.assert_reaped(pid)
        self.assertEqual(self.path.read_bytes(), _OPENED + _CAPTURED)

    def test_stopped_writer_times_out_without_later_acceptance(self):
        journal = DurableJournal(self.path)
        try:
            journal.open(deadline())
            accepted = journal.append(1, _OPENED, deadline())
            pid = journal.pid
            assert pid is not None
            pidfd = os.pidfd_open(pid)
            self.addCleanup(os.close, pidfd)
            previous = signal.signal(signal.SIGALRM, stalled_owner)
            try:
                # Give an infinite socket wait a bounded failure, independently
                # of the much shorter actual request deadline under test.
                signal.alarm(2)
                signal.pidfd_send_signal(pidfd, signal.SIGSTOP)
                stopped = os.waitid(os.P_PID, pid, os.WSTOPPED)
                assert stopped is not None
                self.assertEqual(stopped.si_status, signal.SIGSTOP)
                until = time.monotonic_ns() + _SECOND // 10
                with self.assertRaises(TimeoutError):
                    journal.append(2, _CAPTURED, until)
                self.assertGreaterEqual(time.monotonic_ns(), until)
                self.assertEqual(journal.last_receipt, accepted)
            finally:
                signal.alarm(0)
                signal.signal(signal.SIGALRM, previous)
                signal.pidfd_send_signal(pidfd, signal.SIGCONT)

            with self.assertRaises(JournalError):
                journal.append(2, _CAPTURED, deadline())
        finally:
            # A queued request can cause a nonzero exit upon seeing its expired
            # deadline; if preempted before sending, the writer just sees EOF.
            with suppress(JournalError):
                journal.close()

        self.assertIsNone(journal.pid)
        self.assert_reaped(pid)
        self.assertEqual(journal.last_receipt, accepted)
        self.assertEqual(self.path.read_bytes(), _OPENED)

    def test_interrupt_during_close_does_not_lose_writer_wait(self):
        journal = DurableJournal(self.path)
        journal.open(deadline())
        pid = journal.pid
        assert pid is not None
        pidfd = os.pidfd_open(pid)
        self.addCleanup(os.close, pidfd)
        signal.pidfd_send_signal(pidfd, signal.SIGSTOP)
        stopped = os.waitid(os.P_PID, pid, os.WSTOPPED)
        assert stopped is not None
        self.assertEqual(stopped.si_status, signal.SIGSTOP)

        def interrupt(_signal, _frame):
            os.kill(os.getpid(), signal.SIGINT)

        previous = signal.signal(signal.SIGALRM, interrupt)
        try:
            signal.setitimer(signal.ITIMER_REAL, 0.05)
            with self.assertRaises(KeyboardInterrupt):
                journal.close()
            self.assert_reaped(pid)
            self.assertIsNone(journal.pid)
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
            signal.signal(signal.SIGALRM, previous)
            if journal.pid is not None:
                signal.pidfd_send_signal(pidfd, signal.SIGCONT)
                with suppress(JournalError):
                    journal.close()

    def test_same_path_collision_preserves_live_and_closed_journal(self):
        def reject_collision():
            contender = DurableJournal(self.path)
            try:
                with self.assertRaises(JournalError):
                    contender.open(deadline())
            finally:
                pid = contender.pid
                # The collision may be reported as EOF followed by a nonzero exit.
                with suppress(JournalError):
                    contender.close()
                self.assertIsNone(contender.pid)
                if pid is not None:
                    self.assert_reaped(pid)

        journal = DurableJournal(self.path)
        try:
            journal.open(deadline())
            journal.append(1, _OPENED, deadline())
            original = self.path.stat()
            reject_collision()
            self.assertTrue(os.path.samestat(self.path.stat(), original))
            self.assertEqual(self.path.read_bytes(), _OPENED)
            journal.append(2, _CAPTURED, deadline())
        finally:
            journal.close()

        reject_collision()
        self.assertTrue(os.path.samestat(self.path.stat(), original))
        self.assertEqual(self.path.read_bytes(), _OPENED + _CAPTURED)


if __name__ == "__main__":
    unittest.main()
