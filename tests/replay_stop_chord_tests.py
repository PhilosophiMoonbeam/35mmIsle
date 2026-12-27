#!/usr/bin/env python3
"""ROMless signed zoom/shutter replay on a guarded, owned Xvfb seat."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from functools import partial
import hashlib
import json
import os
from pathlib import Path
import resource
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

from replay_stop_publisher_tests import IO_SECONDS, author_report, receive_reply
from replay_stop_seat_tests import COLORS_A, COLORS_B, Peer
from replay_stop_operator import Operator, OperatorError
from replay_stop_publisher import (
    DOMAIN, FINISH, GET, HOLD, PULSE, RELEASE, WIRE, AuthorBinding, PublisherError, serve,
)
from replay_stop_seat import ProcessIdentity, Seat
from replay_stop_watchdog import WatchdogError, run_guarded
from replay_stop_x11 import Observer


SCRIPT = Path(__file__).resolve()
XVFB = Path("/usr/bin/Xvfb")
XVFB_SHA = ""
COLORS_C = (0x401650, 0xCAAA31, 0x245FB5, 0xC03459)
BINDING = hashlib.sha256(b"ROMless zoom and shutter author").digest()
EMPTY = (0, bytes(32))
KEYS = {3: "z", 4: "x", 2: "b"}
ZOOM, SHUTTER, OTHER = 3, 4, 2
ZOOM_MS, SHUTTER_MS = 2000, 300
REJECTED = {
    "wrong", "second-zoom", "held-shutter", "stale-outer", "stale-inner", "past-outer",
    "malformed", "duplicate", "long", "eof", "unzoomed",
}
LIFECYCLE_PIPE = {"malformed", "eof"}


def await_eof(sock):
    sock.settimeout(IO_SECONDS)
    assert not sock.recv(1), "refused or finished publisher sent an extra reply"


def author_exchange(sock, mode, secret, nonce):
    seq = 0

    def send(op, view=EMPTY, *, key=0, duration=0):
        nonlocal seq
        seq += 1
        capture, digest = view
        body = WIRE.pack(nonce, BINDING, seq, capture, digest, op, key, duration)
        sock.settimeout(IO_SECONDS)
        sock.sendall(body + secret.sign(DOMAIN + body))
        return seq

    def get(colors):
        return receive_reply(sock, GET, send(GET), colors)

    def finish():
        receive_reply(sock, FINISH, send(FINISH))
        await_eof(sock)

    # The author has no fixture credentials, events, or pixel source other
    # than the signed stream. Every action is gated by the RGB it receives.
    base = get(COLORS_A)
    if mode == "unzoomed":
        send(PULSE, base, key=SHUTTER, duration=SHUTTER_MS)
        await_eof(sock)
        return
    hold_started = time.monotonic()
    receive_reply(sock, HOLD, send(HOLD, base, key=ZOOM, duration=ZOOM_MS))
    if mode == "budget":
        # Leave less than a full 500 ms pulse before the *scheduled* zoom
        # release, while obtaining a fresh C capture with the lease still live.
        time.sleep(max(0, hold_started + 1.5 - time.monotonic()))
    zoomed = get(COLORS_C)
    assert zoomed[0] > base[0] and zoomed[1] != base[1], "zoom did not change the published view"

    if mode == "wrong":
        send(PULSE, zoomed, key=OTHER, duration=SHUTTER_MS)
    elif mode == "second-zoom":
        send(HOLD, zoomed, key=ZOOM, duration=SHUTTER_MS)
    elif mode == "held-shutter":
        send(HOLD, zoomed, key=SHUTTER, duration=SHUTTER_MS)
    elif mode == "stale-outer":
        send(PULSE, base, key=SHUTTER, duration=SHUTTER_MS)
    elif mode == "stale-inner":
        newer = get(COLORS_C)
        assert newer[0] > zoomed[0] and newer[1] == zoomed[1], "same-pixel repaint did not supersede the view"
        send(PULSE, zoomed, key=SHUTTER, duration=SHUTTER_MS)
    elif mode == "past-outer":
        receive_reply(sock, RELEASE, send(RELEASE, key=ZOOM))
        receive_reply(sock, HOLD, send(HOLD, get(COLORS_A), key=ZOOM, duration=ZOOM_MS))
        newer = get(COLORS_C)
        assert newer[0] > zoomed[0] and newer[1] == zoomed[1], "new zoom did not issue its own view"
        send(PULSE, zoomed, key=SHUTTER, duration=SHUTTER_MS)
    elif mode == "malformed":
        send(GET, key=SHUTTER)  # Valid signature and sequence, invalid GET fields.
    elif mode == "long":
        send(PULSE, zoomed, key=SHUTTER, duration=501)
    elif mode == "eof":
        send(PULSE, zoomed, key=SHUTTER, duration=500)
        # This lifecycle-only trigger is sent after the separate receiving
        # painter observes X-down. It chooses no key and carries no scene data.
        assert sys.stdin.buffer.readline(16) == b"WITHDRAW\n", "missing live withdrawal trigger"
        sock.shutdown(socket.SHUT_WR)
    elif mode == "budget":
        pulse = send(PULSE, zoomed, key=SHUTTER, duration=500)
        # A budget refusal is valid; an admitted pulse must be shortened.
        if sock.recv(1, socket.MSG_PEEK):
            receive_reply(sock, PULSE, pulse)
            time.sleep(max(0, hold_started + ZOOM_MS / 1000 + 0.1 - time.monotonic()))
            finish()
        return
    else:
        receive_reply(sock, PULSE, send(PULSE, zoomed, key=SHUTTER, duration=SHUTTER_MS))
        if mode == "release":
            print(f"PULSE {time.monotonic_ns()}", flush=True)
        shutter = get(COLORS_B)
        assert shutter[0] > zoomed[0] and shutter[1] != zoomed[1], "shutter did not change the zoomed view"
        if mode == "duplicate":
            # A new signature and fresh B view must not buy another shutter.
            send(PULSE, shutter, key=SHUTTER, duration=SHUTTER_MS)
        else:
            if mode == "release":
                receive_reply(sock, RELEASE, send(RELEASE, key=ZOOM))
            else:
                time.sleep(max(0, hold_started + ZOOM_MS / 1000 + 0.1 - time.monotonic()))
            neutral = get(COLORS_A)
            assert neutral[0] > shutter[0], "the neutral view did not advance"
            finish()
            return
    await_eof(sock)


def author_main(mode, address, nonce):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

    assert not {"DISPLAY", "XAUTHORITY", "REPLAY_STOP_WATCHDOG_FD"}.intersection(os.environ)
    secret = Ed25519PrivateKey.generate()
    public = secret.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)
    os.umask(0o077)
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(str(address))
        try:
            listener.listen(1)
            listener.settimeout(IO_SECONDS)
            print(f"PUBLIC {public.hex()}", flush=True)
            sock, _ = listener.accept()
            with sock:
                author_exchange(sock, mode, secret, nonce)
            if mode in LIFECYCLE_PIPE:
                assert sys.stdin.buffer.readline(16) == b"EXIT\n", "author exited before physical neutrality"
        finally:
            address.unlink(missing_ok=True)


@contextmanager
def author_peer(work, mode, nonce, env):
    address = work / "author.sock"
    child = subprocess.Popen(
        [sys.executable, "-B", SCRIPT, "--author", mode, address, nonce.hex()],
        env=env, stdin=subprocess.PIPE if mode in LIFECYCLE_PIPE else subprocess.DEVNULL, stdout=subprocess.PIPE,
    )
    assert child.stdout is not None
    try:
        yield child, address
    finally:
        if child.stdin is not None:
            child.stdin.close()
        try:
            status = child.wait(timeout=IO_SECONDS)
        finally:
            child.stdout.close()
    assert status == 0, f"independent author exited with wait status {status}"
    assert not address.exists(), "author's listener pathname survived its wait"


def tell_author(child, command):
    assert child.stdin is not None
    child.stdin.write(command + b"\n")
    child.stdin.flush()


def physical_trace(painter, finished, on_shutter_down, x_down):
    events = []
    while True:
        done = finished.is_set()
        event = painter.request("READ")
        if event == "EMPTY":
            if done:
                return events
            finished.wait(0.01)
        else:
            events.append((event, time.monotonic()))
            if on_shutter_down is not None and event == x_down:
                on_shutter_down()
                on_shutter_down = None


class ReplayStopChordTests(unittest.TestCase):
    def exercise(self, mode, stall_receipt=None):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"]).resolve(strict=True)
        self.assertEqual(root, Path.cwd(), "start through tools/verification_workspace.py")
        with tempfile.TemporaryDirectory(prefix="chord-", dir=root) as path:
            work = Path(path)
            env = {"PATH": "/usr/bin:/bin", "HOME": path, "LC_ALL": "C"}
            nonce = secrets.token_bytes(32)
            with Seat(work, XVFB, XVFB_SHA) as seat:
                with Peer({**env, **seat.child_environment()}, "painter", "--zoom-shutter") as painter:
                    self.assertRegex(painter.read(), r"^READY [1-9][0-9]*$")
                    with Observer(seat.display, seat.authority, seat.identity, painter.identity, seat.check_audit) as x11:
                        z, x = (x11.keycode(ord(key)) for key in ("z", "x"))
                        z_down, x_down, x_up, z_up = f"KEY +{z}", f"KEY +{x}", f"KEY -{x}", f"KEY -{z}"
                        with author_peer(work, mode, nonce, env) as (child, address):
                            public = author_report(child)
                            self.assertRegex(public, r"^PUBLIC [0-9a-f]{64}$")
                            binding = AuthorBinding(ProcessIdentity.capture(child.pid), nonce, BINDING,
                                                    bytes.fromhex(public[7:]))
                            operator = Operator(x11, work / "actions.jsonl", {key: ord(key) for key in KEYS.values()})
                            finished = threading.Event()

                            def stop_at_live_shutter(receipt):
                                endpoint = Path(f"/tmp/.X11-unix/X{seat.display[1:]}")
                                info = endpoint.lstat()
                                os.kill(seat.identity.pid, signal.SIGSTOP)
                                receipt.write_text(json.dumps({
                                    "pids": [os.getpid(), seat.identity.pid, painter.identity.pid, child.pid],
                                    "path": str(endpoint), "inode": [info.st_dev, info.st_ino],
                                    "stopped": time.monotonic(),
                                }), encoding="ascii")

                            on_shutter = None
                            if stall_receipt is not None:
                                on_shutter = partial(stop_at_live_shutter, stall_receipt)
                            elif mode == "eof":
                                on_shutter = partial(tell_author, child, b"WITHDRAW")
                            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
                                sock.settimeout(IO_SECONDS)
                                sock.connect(str(address))
                                with ThreadPoolExecutor(max_workers=1) as thread:
                                    trace = thread.submit(physical_trace, painter, finished, on_shutter, x_down)
                                    refused = False
                                    try:
                                        serve(sock, binding, operator, KEYS, timeout=5.0, zoom_shutter=(3, 4))
                                    except PublisherError:
                                        if mode not in REJECTED and mode != "budget":
                                            raise
                                        refused = True
                                    finally:
                                        finished.set()
                                    events = trace.result(timeout=IO_SECONDS)
                            if mode != "budget":
                                self.assertEqual(refused, mode in REJECTED)
                            expected = [] if mode == "unzoomed" else [z_down, z_up]
                            if mode == "past-outer":
                                expected *= 2
                            elif mode in {"release", "lease", "duplicate", "eof"} or (mode == "budget" and not refused):
                                expected = [z_down, x_down, x_up, z_up]
                            self.assertEqual([event for event, _ in events], expected)
                            self.assertEqual(x11.keymap(), frozenset(), "physical keys remained held before teardown")
                            if mode == "release":
                                report = author_report(child)
                                self.assertRegex(report, r"^PULSE [0-9]+$")
                                acknowledged = int(report[6:]) / 1_000_000_000
                                # READ polls the separate painter; allow receipt to
                                # precede its report, but not the real shutter hold.
                                self.assertGreaterEqual(acknowledged, events[2][1] - 0.04,
                                                        "publisher acknowledged while X was physically down")
                            if mode in LIFECYCLE_PIPE:
                                tell_author(child, b"EXIT")
            self.assertTrue(seat.retired)
            self.assertEqual(seat.wait_status, 0)
            self.assertFalse(seat.authority.exists())
        return [observed for _, observed in events]

    def test_rgb_drives_zoom_then_shutter_before_signed_release(self):
        z_down, x_down, x_up, z_up = self.exercise("release")
        self.assertLessEqual(z_up - z_down, ZOOM_MS / 1000 + 0.08)
        self.assertGreater(x_up - x_down, 0.1, "the normal shutter was not physically held")
        self.assertLessEqual(x_up - x_down, SHUTTER_MS / 1000 + 0.08)

    def test_expiry_neutralizes_and_near_expiry_shutter_cannot_extend_zoom(self):
        lease = self.exercise("lease")
        budget = self.exercise("budget")
        # Compare physical expiry with and without a late, longer request;
        # scheduling a short X-up is not permission to extend the Z lease.
        lease_span = lease[-1] - lease[0]
        self.assertLessEqual(lease_span, ZOOM_MS / 1000 + 0.08)
        self.assertLessEqual(budget[-1] - budget[0], lease_span + 0.08)

    def test_signed_overlap_is_limited_to_one_fresh_bounded_shutter(self):
        for mode in ("unzoomed", "wrong", "second-zoom", "held-shutter", "duplicate",
                     "stale-outer", "stale-inner", "past-outer", "long"):
            with self.subTest(mode=mode):
                self.exercise(mode)

    def test_malformed_request_or_live_chord_eof_neutralizes_before_author_exit(self):
        for mode in ("malformed", "eof"):
            with self.subTest(mode=mode):
                self.exercise(mode)

    def test_failed_chord_journal_still_releases_shutter_before_zoom(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="chord-journal-") as path:
            work = Path(path)
            env = {"PATH": "/usr/bin:/bin", "HOME": path, "LC_ALL": "C"}
            with Seat(work, XVFB, XVFB_SHA) as seat, Peer(
                {**env, **seat.child_environment()}, "painter", "--zoom-shutter",
            ) as painter:
                self.assertRegex(painter.read(), r"^READY [1-9][0-9]*$")
                with Observer(seat.display, seat.authority, seat.identity, painter.identity, seat.check_audit) as x11:
                    z, x = (x11.keycode(ord(key)) for key in ("z", "x"))
                    journal = work / "failing-actions.jsonl"
                    limits = resource.getrlimit(resource.RLIMIT_FSIZE)
                    handler = signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                    try:
                        with self.assertRaisesRegex(OperatorError, "neutralized, but the journal is not durable"):
                            with Operator(x11, journal, {"z": ord("z"), "x": ord("x")}) as operator:
                                operator.keydown(1, operator.capture()[0], "z")
                                operator.keydown(2, operator.capture()[0], "x")
                                self.assertEqual(x11.keymap(), {z, x})
                                resource.setrlimit(resource.RLIMIT_FSIZE, (journal.stat().st_size, limits[1]))
                    finally:
                        resource.setrlimit(resource.RLIMIT_FSIZE, limits)
                        signal.signal(signal.SIGXFSZ, handler)
                    self.assertEqual([painter.request("READ") for _ in range(4)],
                                     [f"KEY +{z}", f"KEY +{x}", f"KEY -{x}", f"KEY -{z}"])
                    self.assertEqual(x11.keymap(), frozenset())

    def test_stalled_live_shutter_retires_before_the_zoom_deadline(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="chord-stall-") as path:
            receipt = Path(path) / "actual-shutter"
            with self.assertRaisesRegex(WatchdogError, r"guarded call timeout \(scope=shutter_lease\)"):
                run_guarded([sys.executable, "-B", SCRIPT, "--stalled-shutter-worker",
                             str(XVFB), XVFB_SHA, str(receipt)], timeout=5)
            result = json.loads(receipt.read_text(encoding="ascii"))
            self.assertLess(time.monotonic() - result["stopped"], 0.95,
                            "stalled X release was not retired independently of the zoom")
            for pid in result["pids"]:
                self.assertFalse(Path(f"/proc/{pid}").exists(), f"owned PID {pid} was not retired")
            try:
                info = Path(result["path"]).lstat()
            except FileNotFoundError:
                pass
            else:
                self.assertNotEqual([info.st_dev, info.st_ino], result["inode"], "retired seat still owns its endpoint")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--stalled-shutter-worker"]:
        XVFB, XVFB_SHA = Path(sys.argv[2]), sys.argv[3]
        ReplayStopChordTests().exercise("eof", Path(sys.argv[4]))
        raise SystemExit("stalled shutter unexpectedly returned")
    if sys.argv[1:2] == ["--author"]:
        mode, address, nonce = sys.argv[2:]
        author_main(mode, Path(address), bytes.fromhex(nonce))
    else:
        args = argparse.ArgumentParser(description=__doc__, add_help=False)
        args.add_argument("--xvfb", type=Path, default=XVFB)
        args.add_argument("--xvfb-sha256", required=True)
        args.add_argument("--guarded-worker", action="store_true", help=argparse.SUPPRESS)
        settings, test_args = args.parse_known_args()
        XVFB, XVFB_SHA = settings.xvfb, settings.xvfb_sha256
        if not settings.guarded_worker:
            sys.exit(run_guarded([sys.executable, "-B", SCRIPT, *sys.argv[1:], "--guarded-worker"], timeout=26.0))
        unittest.main(argv=[sys.argv[0], *test_args])
