#!/usr/bin/env python3
"""ROMless publisher checks on owned Xvfb, via tools/verification_workspace.py."""

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, contextmanager, nullcontext
import hashlib
import json
import os
from pathlib import Path
import secrets
import select
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from replay_stop_operator import Operator
from replay_stop_publisher import (
    DOMAIN, FINISH, GET, HOLD, PULSE, RELEASE, REPLY, WIRE,
    AuthorBinding, PublisherError, serve,
)
from replay_stop_seat import ProcessIdentity, Seat
from replay_stop_seat_tests import COLORS_A, COLORS_B, WINDOW, Peer
from replay_stop_watchdog import WatchdogError, run_guarded
from replay_stop_x11 import Observer


SCRIPT = Path(__file__).resolve()
XVFB = Path("/usr/bin/Xvfb")
XVFB_SHA = ""
IO_SECONDS = 3.0
RGB_SIZE = WINDOW[0] * WINDOW[1] * 3
EMPTY = (0, bytes(32))
BINDING = hashlib.sha256(b"ROMless replay publisher / semantic painter").digest()
HOLD_CASES = {"disconnect", "lease", "release", "signer", "partial", "overlap", "backpressure"}
REFUSALS = {
    "peer": "peer credentials",
    "nonce": "binding or sequence",
    "binding": "binding or sequence",
    "signature": "signature",
    "digest": "stale capture",
    "stale": "stale capture",
    "used": "stale capture",
    "sequence": "binding or sequence",
    "exec": "author process identity does not match",
    "disconnect": "disconnected before FINISH",
    "partial": "disconnected before FINISH",
    "signer": "signature",
    "overlap": "invalid down request",
}


def receive(sock, size):
    deadline = time.monotonic() + IO_SECONDS
    data = bytearray(size)
    rest = memoryview(data)
    while rest:
        left = deadline - time.monotonic()
        if left <= 0:
            raise AssertionError("publisher reply exceeded its deadline")
        sock.settimeout(left)
        count = sock.recv_into(rest)
        if not count:
            raise AssertionError("publisher reply was truncated")
        rest = rest[count:]
    return data


def receive_reply(sock, op, seq, colors=None):
    actual_op, actual_seq, capture, digest, size = REPLY.unpack(receive(sock, REPLY.size))
    assert (actual_op, actual_seq) == (op, seq), "wrong reply operation or sequence"
    if colors is None:
        assert (capture, digest) == EMPTY and size == 0, "action reply disclosed capture data"
    else:
        assert capture > 0 and size == RGB_SIZE, "wrong RGB extent"
        pixels = receive(sock, size)
        assert hashlib.sha256(pixels).digest() == digest, "RGB did not match its advertised digest"
        # Independent fixture semantics, not publisher metadata or a requested key.
        width, _ = WINDOW
        offsets = ((y * width + x) * 3 for x, y in ((100, 100), (480, 100), (100, 340), (480, 340)))
        samples = tuple(int.from_bytes(pixels[i:i + 3], "big") for i in offsets)
        assert samples == colors, "unexpected semantic painter palette"
    return capture, digest


def changed(value):
    return bytes([value[0] ^ 1]) + value[1:]


def expect_eof(sock):
    sock.settimeout(IO_SECONDS)
    assert not sock.recv(1), "rejected or finished stream sent extra data"


def author_command(expected):
    assert sys.stdin.buffer.readline(16) == expected + b"\n", "missing independent input observation"


def author_exchange(sock, mode, secret, nonce, binding, address, other_signer=None):
    if mode == "peer":
        expect_eof(sock)  # Must reject the peer before waiting for any request.
        return

    seq = 0

    def send(op, *, view=EMPTY, key=0, duration=0, fault=None, replaced=False, short=False):
        nonlocal seq
        seq += 1
        capture, digest = view
        body = WIRE.pack(
            changed(nonce) if fault == "nonce" else nonce,
            changed(binding) if fault == "binding" else binding,
            seq, capture, changed(digest) if fault == "digest" else digest, op, key, duration,
        )
        signature = (other_signer if other_signer is not None and fault == "signer" else secret).sign(DOMAIN + body)
        packet = body + (changed(signature) if fault == "signature" else signature)
        if replaced:
            # The socket, PID, sequence and signature survive, but the executable
            # changes before it can write this request to the connected stream.
            fd = os.memfd_create("signed-test-request", os.MFD_CLOEXEC)
            assert os.write(fd, packet) == len(packet)
            os.lseek(fd, 0, os.SEEK_SET)
            address.unlink()
            sock.setblocking(True)
            os.dup2(sock.fileno(), 0)
            os.dup2(sock.fileno(), 1)
            os.dup2(fd, 3)
            os.execve("/bin/sh", ["sh", "-c", "cat <&3; exec cat >/dev/null"], os.environ)
        sock.settimeout(IO_SECONDS)
        sock.sendall(packet[:len(packet) // 2] if short else packet)
        return packet

    get = send(GET)
    view = receive_reply(sock, GET, seq, COLORS_A)
    # Only a recognized A palette permits choosing key a (wire index 1).
    if mode == "sequence":
        sock.sendall(get)  # Replaying an exact signed GET isolates the sequence check.
    elif mode == "exec":
        send(PULSE, view=view, key=1, duration=200, replaced=True)
    elif mode == "stale":
        send(GET)
        newer = receive_reply(sock, GET, seq, COLORS_A)
        assert newer[0] > view[0] and newer[1] == view[1], "same-pixel repaint did not advance the view"
        send(PULSE, view=view, key=1, duration=50)
    elif mode in {"nonce", "binding", "signature", "digest"}:
        send(PULSE, view=view, key=1, duration=50, fault=mode)
    elif mode in HOLD_CASES or mode == "stall":
        send(HOLD, view=view, key=1, duration=450 if mode in {"lease", "backpressure"} else 1900)
        receive_reply(sock, HOLD, seq)
        print("HELD", flush=True)
        if mode in {"disconnect", "partial"}:
            author_command(b"ACT")
            if mode == "partial":
                send(RELEASE, key=1, short=True)
            return  # Close the stream, not the author process, during the hold.
        if mode in {"signer", "overlap", "release", "backpressure"}:
            author_command(b"ACT")
            if mode == "overlap":
                send(GET)
                newer = receive_reply(sock, GET, seq, COLORS_B)
                send(PULSE, view=newer, key=2, duration=200)
            elif mode == "backpressure":
                send(GET)
                # Do not drain the deliberately small reply window until the
                # separate painter has already witnessed actual keyup.
                author_command(b"FINISH")
                receive_reply(sock, GET, seq, COLORS_B)
            else:
                send(RELEASE, key=1, fault=mode)
                if mode == "release":
                    receive_reply(sock, RELEASE, seq)
        if mode not in {"signer", "overlap"}:
            if mode != "backpressure":
                author_command(b"FINISH")  # The painter has seen the actual keyup.
            send(FINISH)
            receive_reply(sock, FINISH, seq)
    else:
        send(PULSE, view=view, key=1, duration=300)
        receive_reply(sock, PULSE, seq)
        if mode == "used":
            send(PULSE, view=view, key=1, duration=50)  # New seq; the view was consumed.
        else:
            send(GET)
            updated = receive_reply(sock, GET, seq, COLORS_B)
            assert updated[0] > view[0] and updated[1] != view[1], "key did not produce a new view"
            send(FINISH)
            receive_reply(sock, FINISH, seq)
    expect_eof(sock)


def author_main(mode, address, nonce, binding):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

    assert not {"DISPLAY", "XAUTHORITY", "REPLAY_STOP_WATCHDOG_FD"}.intersection(os.environ)
    secret = Ed25519PrivateKey.generate()
    other_signer = Ed25519PrivateKey.generate() if mode == "signer" else None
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
                author_exchange(sock, mode, secret, nonce, binding, address, other_signer)
            if mode in {"disconnect", "partial"}:
                author_command(b"EXIT")  # Remain alive until X11 independently observes neutral input.
        finally:
            address.unlink(missing_ok=True)


@contextmanager
def author_peer(work, mode, nonce, env, binding_digest=BINDING):
    address = work / "author.sock"
    child = subprocess.Popen(
        [sys.executable, "-B", SCRIPT, "--author", mode, address, nonce.hex(), binding_digest.hex()],
        env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    )
    assert child.stdin is not None and child.stdout is not None
    try:
        yield child, address
    finally:
        child.stdin.close()
        try:
            status = child.wait(timeout=IO_SECONDS)
        finally:
            child.stdout.close()
    assert status == 0, f"independent author exited with wait status {status}"
    assert not address.exists(), "author's listener pathname survived its wait"


def author_report(child):
    assert child.stdout is not None
    fd = child.stdout.fileno()
    deadline = time.monotonic() + IO_SECONDS
    line = bytearray()
    while len(line) < 80:
        left = deadline - time.monotonic()
        if left <= 0 or not select.select((fd,), (), (), left)[0]:
            raise AssertionError("independent author did not report before its deadline")
        byte = os.read(fd, 1)
        if byte == b"\n":
            return line.decode("ascii")
        if not byte:
            raise AssertionError("independent author exited before its report")
        line.extend(byte)
    raise AssertionError("unbounded independent author report")


def tell_author(child, command):
    assert child.stdin is not None
    child.stdin.write(command + b"\n")
    child.stdin.flush()


class ReplayStopPublisherTests(unittest.TestCase):
    def await_key(self, painter, expected):
        deadline = time.monotonic() + 0.9
        while time.monotonic() < deadline:
            event = painter.request("READ")
            if event != "EMPTY":
                self.assertLess(time.monotonic(), deadline, "late physical key transition")
                self.assertEqual(event, expected)
                return
            time.sleep(0.015)
        self.fail(f"painter did not receive {expected} before its deadline")

    def observe_hold(self, painter, code, child, mode, seat, receipt):
        # This thread owns only the two fixture pipes; seat/Operator stay in
        # the guarded worker thread. Wait for real X11 events, not journal text.
        self.assertEqual(author_report(child), "HELD")
        self.await_key(painter, f"KEY +{code}")
        if receipt is not None:
            server = seat.identity.pid
            endpoint = Path(f"/tmp/.X11-unix/X{seat.display[1:]}")
            info = endpoint.lstat()
            os.kill(server, signal.SIGSTOP)
            receipt.write_text(json.dumps({
                "pids": [os.getpid(), server, child.pid, painter.identity.pid],
                "path": str(endpoint), "dev": info.st_dev, "ino": info.st_ino,
                "stopped": time.monotonic(),
            }), encoding="ascii")
            return
        if mode != "lease":
            self.assertEqual(painter.request("READ"), "EMPTY", "hold was released before withdrawal")
            tell_author(child, b"ACT")
        self.await_key(painter, f"KEY -{code}")
        if mode in {"disconnect", "partial"}:
            tell_author(child, b"EXIT")
        elif mode not in {"signer", "overlap"}:
            tell_author(child, b"FINISH")

    def check_journal(self, journal, authority, mode):
        credential = authority.read_bytes().partition(b"MIT-MAGIC-COOKIE-1")[2]
        self.assertTrue(len(credential) == 18 and credential[:2] == b"\x00\x10")
        cookie = credential[2:]
        data = journal.read_bytes()
        self.assertLess(len(data), 8192, "raw capture data must stay out of the action journal")
        for value in (cookie, os.fsencode(authority), *(c.to_bytes(3, "big") * 12 for c in COLORS_A + COLORS_B)):
            self.assertFalse(any(encoded in data for encoded in (value, value.hex().encode(), base64.b64encode(value))),
                             "journal disclosed X11 credentials or RGB data")
        rows = [json.loads(line) for line in data.splitlines()]
        captures = [row for row in rows if row["event"] == "capture"]
        self.assertEqual(len(captures), 0 if mode == "peer" else 2 if mode in
                         {"valid", "stale", "overlap", "backpressure"} else 1)
        for capture in captures:
            self.assertEqual(capture["size"], RGB_SIZE)
            self.assertRegex(capture["sha256"], r"^[0-9a-f]{64}$")
        actions = [row["action"] for row in rows if row["event"] == "observed"]
        if mode in {"disconnect", "partial", "signer", "overlap"}:
            self.assertEqual(actions, ["keydown"])
        else:
            pressed = mode in HOLD_CASES or mode in {"valid", "used"}
            self.assertEqual(actions, ["keydown", "keyup"] if pressed else [])
        self.assertEqual((rows[-1]["event"], rows[-1]["held"], rows[-1]["uncertain"]), ("neutralized", [], []))

    def exercise(self, mode, receipt=None):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"]).resolve(strict=True)
        self.assertEqual(root, Path.cwd(), "start through tools/verification_workspace.py")
        with tempfile.TemporaryDirectory(prefix="publisher-", dir=root) as path:
            work = Path(path)
            env = {"PATH": "/usr/bin:/bin", "HOME": path, "LC_ALL": "C"}
            nonce = secrets.token_bytes(32)
            journal = work / "actions.jsonl"
            with Seat(work, XVFB, XVFB_SHA) as seat:
                with Peer({**env, **seat.child_environment()}, "painter", "--semantic-choice") as painter:
                    self.assertRegex(painter.read(), r"^READY [1-9][0-9]*$")
                    with Observer(seat.display, seat.authority, seat.identity, painter.identity, seat.check_audit) as x11:
                        code = x11.keycode(ord("a"))
                        with author_peer(work, mode, nonce, env) as (child, address), ExitStack() as lifetime:
                            public = author_report(child)
                            self.assertRegex(public, r"^PUBLIC [0-9a-f]{64}$")
                            peer = painter.identity if mode == "peer" else ProcessIdentity.capture(child.pid)
                            binding = AuthorBinding(peer, nonce, BINDING, bytes.fromhex(public[7:]))
                            sock = lifetime.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_STREAM))
                            sock.settimeout(IO_SECONDS)
                            if mode == "backpressure":
                                sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 2048)
                            sock.connect(str(address))
                            hold = None
                            if mode in HOLD_CASES or receipt is not None:
                                fixture = lifetime.enter_context(ThreadPoolExecutor(max_workers=1))
                                hold = fixture.submit(self.observe_hold, painter, code, child, mode, seat, receipt)
                            refusal = self.assertRaisesRegex(PublisherError, REFUSALS[mode]) if mode in REFUSALS else nullcontext()
                            with refusal:
                                serve(sock, binding, Operator(x11, journal, {"a": ord("a"), "b": ord("b")}),
                                      {1: "a", 2: "b"}, timeout=5.0)
                            if hold is not None:
                                hold.result(timeout=IO_SECONDS)
                        if mode in {"valid", "used"}:
                            self.await_key(painter, f"KEY +{code}")
                            self.await_key(painter, f"KEY -{code}")
                        self.assertEqual(painter.request("READ"), "EMPTY", "uncommanded input reached the painter")
                        self.assertEqual(x11.keymap(), frozenset(), "key release must precede observer teardown")
                        if mode != "peer" or journal.exists():
                            self.check_journal(journal, seat.authority, mode)
            self.assertTrue(seat.retired)
            self.assertEqual(seat.wait_status, 0)
            self.assertFalse(seat.authority.exists())

    def test_author_chooses_one_real_pulse_from_rgb(self):
        self.exercise("valid")

    def test_wrong_author_or_signed_binding_is_refused_without_input(self):
        for mode in ("peer", "nonce", "binding", "signature", "exec"):
            with self.subTest(mode=mode):
                self.exercise(mode)

    def test_stale_or_replayed_authorization_cannot_reach_input(self):
        for mode in ("digest", "stale", "used", "sequence"):
            with self.subTest(mode=mode):
                self.exercise(mode)

    def test_short_hold_releases_without_another_capture(self):
        self.exercise("lease")

    def test_short_hold_releases_while_capture_reply_is_blocked(self):
        self.exercise("backpressure")

    def test_holds_release_before_finish_or_author_exit(self):
        for mode in sorted(HOLD_CASES - {"lease", "backpressure"}):
            with self.subTest(mode=mode):
                self.exercise(mode)

    def test_stalled_release_retires_the_actual_seat(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd(), prefix="stall-receipt-") as path:
            receipt = Path(path) / "held"
            with self.assertRaisesRegex(WatchdogError, r"guarded call timeout \(scope=key_lease\)"):
                run_guarded([sys.executable, "-B", SCRIPT, "--stalled-release-worker",
                             str(XVFB), XVFB_SHA, str(receipt)], timeout=5.0)
            result = json.loads(receipt.read_text(encoding="ascii"))
            self.assertLess(time.monotonic() - result["stopped"], 2.4, "release outlived the 1.9-second lease")
            for pid in result["pids"]:
                self.assertFalse(Path(f"/proc/{pid}").exists(), f"owned PID {pid} was not retired")
            try:
                info = Path(result["path"]).lstat()
            except FileNotFoundError:
                pass
            else:
                self.assertNotEqual((info.st_dev, info.st_ino), (result["dev"], result["ino"]),
                                    "stalled Xvfb still owned its endpoint")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--stalled-release-worker"]:
        XVFB, XVFB_SHA = Path(sys.argv[2]), sys.argv[3]
        ReplayStopPublisherTests().exercise("stall", Path(sys.argv[4]))
        raise SystemExit("stalled release unexpectedly returned")
    if sys.argv[1:2] == ["--author"]:
        mode, address, nonce, binding = sys.argv[2:]
        author_main(mode, Path(address), bytes.fromhex(nonce), bytes.fromhex(binding))
    else:
        args = argparse.ArgumentParser(description=__doc__, add_help=False)
        args.add_argument("--xvfb", type=Path, default=XVFB)
        args.add_argument("--xvfb-sha256", required=True)
        args.add_argument("--guarded-worker", action="store_true", help=argparse.SUPPRESS)
        settings, test_args = args.parse_known_args()
        XVFB, XVFB_SHA = settings.xvfb, settings.xvfb_sha256
        if not settings.guarded_worker:
            sys.exit(run_guarded([sys.executable, "-B", SCRIPT, *sys.argv[1:], "--guarded-worker"], timeout=25.0))
        unittest.main(argv=[sys.argv[0], *test_args])
