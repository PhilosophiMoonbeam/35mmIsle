#!/usr/bin/env python3
"""ROMless falsifiers for the isolated replay-stop seat (Linux with Xvfb).

Run through tools/verification_workspace.py with the reviewed Xvfb SHA-256.
No inherited display, game, controller data, mock X11, or network service.
"""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import resource
import select
import signal
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from replay_stop_operator import Operator, OperatorError
from replay_stop_seat import ProcessIdentity, Seat, SeatError
from replay_stop_watchdog import WatchdogError, run_guarded
from replay_stop_x11 import Observer
from replay_stop_x11_fixture import create_synthetic_damage_mailbox


FIXTURE = Path(__file__).with_name("replay_stop_x11_fixture.py")
WINDOW = (640, 480)
COLORS_A = (0xD42351, 0x34B27A, 0x426BD9, 0xF4C04C)
COLORS_B = (0x16454C, 0xEF7656, 0x849F28, 0x7E43B6)
XVFB = Path("/usr/bin/Xvfb")
XVFB_SHA = ""


class Peer:
    """One real independent client with bounded text replies and owned wait."""

    def __init__(self, environment, *args):
        self.child = subprocess.Popen(
            [sys.executable, "-B", FIXTURE, *args],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            env=environment,
        )
        assert self.child.stdin is not None and self.child.stdout is not None
        self.input = self.child.stdin
        self.output = self.child.stdout
        self.pending = bytearray()

    def __enter__(self):
        return self

    def __exit__(self, kind, *_):
        self.input.close()
        try:
            status = self.child.wait(timeout=3)
        finally:
            self.output.close()
        if kind is None and status != 0:
            raise AssertionError(f"X11 fixture exited {status}")

    def read(self):
        fd = self.output.fileno()
        limit = time.monotonic() + 2
        while self.pending.find(b"\n") < 0:
            remaining = limit - time.monotonic()
            if remaining <= 0 or not select.select((fd,), (), (), remaining)[0]:
                raise AssertionError("X11 fixture did not reply")
            block = os.read(fd, 128)
            if not block:
                raise AssertionError("X11 fixture exited before replying")
            self.pending.extend(block)
            if len(self.pending) > 256:
                raise AssertionError("unbounded X11 fixture reply")
        line, separator, rest = self.pending.partition(b"\n")
        assert separator
        self.pending = rest
        return line.decode("ascii")

    def send(self, message):
        self.input.write(message.encode("ascii") + b"\n")
        self.input.flush()

    def request(self, message):
        self.send(message)
        return self.read()

    @property
    def identity(self):
        return ProcessIdentity.capture(self.child.pid)


class ReplayStopSeatTests(unittest.TestCase):
    @contextmanager
    def seat(self):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"]).resolve(strict=True)
        if root != Path.cwd():
            raise AssertionError("start the test through verification_workspace.py")
        with tempfile.TemporaryDirectory(prefix="replay-seat-", dir=root) as temp:
            work = Path(temp)
            endpoint = before = None
            seat = Seat(work, XVFB, XVFB_SHA)
            try:
                with seat:
                    env = {"PATH": "/usr/bin:/bin", "HOME": temp, "LC_ALL": "C", **seat.child_environment()}
                    endpoint = Path(f"/tmp/.X11-unix/X{seat.display[1:]}")
                    before = endpoint.lstat()
                    yield seat, work, env
            finally:
                if endpoint is not None and before is not None:
                    self.assertFalse(seat.authority.exists(), "the owned cookie survived the server wait")
                    try:
                        after = endpoint.lstat()
                    except FileNotFoundError:
                        pass
                    else:
                        self.assertNotEqual((before.st_dev, before.st_ino), (after.st_dev, after.st_ino),
                                            "the owned socket survived reaping")

    @contextmanager
    def painter(self, env, *args):
        with Peer(env, "painter", *args) as child:
            greeting = child.read().split()
            self.assertEqual(greeting[0], "READY")
            self.assertGreater(int(greeting[1]), 0)
            yield child, int(greeting[1])

    def observer(self, seat, child, **options):
        return Observer(seat.display, seat.authority, seat.identity, child.identity, seat.check_audit,
                        **options)

    def pixels(self, image, colors):
        width, height = WINDOW
        self.assertEqual(len(image), width * height * 3)
        for (x, y), color in zip(((100, 100), (480, 100), (100, 340), (480, 340)), colors):
            i = (y * width + x) * 3
            self.assertEqual(image[i:i + 3], color.to_bytes(3, "big"))

    def test_auth_idle_changed_and_same_pixel_repaint(self):
        with self.seat() as (seat, work, env), self.painter(env, "--no-pid") as (child, _):
            no_cookie = work / "empty-authority"
            no_cookie.touch(mode=0o600)
            rejected = subprocess.run(
                [sys.executable, "-B", FIXTURE, "peer"], input=b"", timeout=2,
                capture_output=True, env={**env, "XAUTHORITY": str(no_cookie)},
            )
            self.assertNotEqual(rejected.returncode, 0)
            self.assertNotIn(b"READY", rejected.stdout)
            with self.observer(seat, child) as x11:
                x11.arm()
                with self.assertRaises(TimeoutError):
                    x11.collect()
                x11.arm()
                self.assertEqual(child.request("REPAINT"), "ACK")
                first = x11.collect()
                self.pixels(first, COLORS_A)
                x11.arm()
                self.assertEqual(child.request("CHANGE"), "ACK")
                changed = x11.collect()
                self.pixels(changed, COLORS_B)
                self.assertNotEqual(first, changed)
                x11.arm()
                self.assertEqual(child.request("REPAINT"), "ACK")
                self.assertEqual(x11.collect(), changed)

    def test_managed_focus_is_opt_in(self):
        with self.seat() as (seat, _, env), self.painter(env, "--startup-unfocused") as (child, _):
            with self.assertRaisesRegex(SeatError, "focused X11 window"):
                with self.observer(seat, child):
                    self.fail("the default observer changed the painter's focus")

    def test_managed_observer_rejects_ambiguous_owned_windows(self):
        for wait_for_map in (False, True):
            with self.subTest(wait_for_map=wait_for_map), self.seat() as (seat, _, env), self.painter(
                env, "--startup-unfocused"
            ) as (child, _):
                self.assertEqual(child.request("OVERLAY"), "ACK")
                started = time.monotonic()
                options = {"managed_window_deadline": started + 8} if wait_for_map else {}
                detail = "more than one" if wait_for_map else "one"
                with self.assertRaisesRegex(SeatError, f"{detail} viewable target root child"):
                    with self.observer(seat, child, manage_window=True, **options):
                        self.fail("more than one target-owned visible root child was admitted")
                self.assertLess(time.monotonic() - started, 2.0)

    def test_managed_observer_waits_for_one_real_delayed_map(self):
        with self.seat() as (seat, _, env), self.painter(env, "--startup-unmapped") as (child, xid):
            repeat = child.request("REPEAT")
            delay_ms = 3500
            started = time.monotonic()
            child.send(f"DELAY_MAP {delay_ms}")
            with self.observer(seat, child, manage_window=True, managed_window_deadline=started + 8) as x11:
                self.assertGreaterEqual(time.monotonic() - started, delay_ms / 1000)
                self.assertEqual(x11.window, xid)
                self.assertEqual(child.read(), repeat, "repeat changed before the target mapped")
                self.assertEqual(child.request("READ"), "EMPTY")
                with self.assertRaisesRegex(TimeoutError, "no fresh X11 target damage before capture deadline"):
                    x11.capture(0.15)
                x11.arm()
                self.assertEqual(child.request("REPAINT"), "ACK")
                self.pixels(x11.collect(), COLORS_A)
            self.assertEqual(child.request("REPEAT"), repeat)

    def test_managed_observer_no_map_times_out_and_closes_the_connection(self):
        with self.seat() as (seat, _, env), self.painter(
            env, "--startup-unmapped", "--advertise-close"
        ) as (child, _):
            repeat = child.request("REPEAT")
            descriptors = set(os.listdir("/proc/self/fd"))
            deadline = time.monotonic() + 0.4
            with self.assertRaisesRegex(SeatError, "managed window deadline expired with no viewable target root child"):
                with self.observer(seat, child, manage_window=True, managed_window_deadline=deadline):
                    self.fail("an unmapped target root child was admitted")
            finished = time.monotonic()
            self.assertGreaterEqual(finished, deadline)
            self.assertLess(finished, deadline + 0.6)
            self.assertEqual(set(os.listdir("/proc/self/fd")), descriptors, "failed admission leaked a descriptor")
            self.assertEqual(child.request("REPEAT"), repeat)
            self.assertEqual(child.request("KEYMAP"), "KEYMAP EMPTY")
            self.assertEqual(child.request("READ"), "EMPTY")
        self.assertTrue(seat.retired)
        self.assertEqual(seat.wait_status, 0)

    def test_managed_observer_focuses_and_sends_one_close_on_clean_exit(self):
        with self.seat() as (seat, work, env), self.painter(
            env, "--startup-unfocused", "--advertise-close"
        ) as (child, _):
            with self.observer(seat, child, manage_window=True) as x11:
                code = x11.keycode(ord(" "))
                with Operator(x11, work / "managed-actions.jsonl", {"space": ord(" ")}) as operator:
                    operator.arm()
                    self.assertEqual(child.request("REPAINT"), "ACK")
                    current, image = operator.collect()
                    self.pixels(image, COLORS_A)
                    operator.keydown(1, current, "space")
                    self.assertEqual(child.request("READ"), f"KEY +{code}")
                    operator.keyup(2, "space")
                    self.assertEqual(child.request("READ"), f"KEY -{code}")
                self.assertEqual(x11.keymap(), frozenset())
                x11.request_window_close()
                self.assertEqual(child.request("READ"), "EMPTY")
            self.assertEqual(child.request("READ"), "WM_CLOSE")
            self.assertEqual(child.request("READ"), "EMPTY")

    def test_managed_stalled_writer_cannot_delay_key_release(self):
        scenarios = (
            ("close", OperatorError, "neutralized, but the journal is not durable"),
            ("release", TimeoutError, "deadline"),
            ("refusal", OperatorError, "already held"),
        )
        for operation, error, detail in scenarios:
            with self.subTest(operation=operation), self.seat() as (seat, work, env), self.painter(env) as (child, _):
                repeat = child.request("REPEAT")
                with self.observer(seat, child) as x11:
                    code = x11.keycode(ord(" "))
                    program = Operator(x11, work / "held-actions.jsonl", {"space": ord(" ")},
                                       isolate_journal=True)
                    with self.assertRaisesRegex(error, detail):
                        with program:
                            program.arm()
                            self.assertEqual(child.request("REPAINT"), "ACK")
                            current, _ = program.collect()
                            program.keydown(1, current, "space")
                            pressed = child.request("READ_TIME").split()
                            self.assertEqual(pressed[:2], ["KEY", f"+{code}"])
                            writer = program.writer_pid
                            assert writer is not None
                            with os.fdopen(os.pidfd_open(writer), "rb") as owned:
                                signal.pidfd_send_signal(owned.fileno(), signal.SIGSTOP)
                            if operation == "release":
                                program.keyup(2, "space")
                            elif operation == "refusal":
                                program.keydown(2, current, "space")
                    released = child.request("READ_TIME").split()
                    self.assertEqual(released[:2], ["KEY", f"-{code}"])
                    # X11 stamps both actual events independently of the writer.
                    self.assertLess((int(released[2]) - int(pressed[2])) & 0xffffffff, 3000)
                    self.assertEqual(x11.keymap(), frozenset())
                    with self.assertRaises(ChildProcessError):
                        os.waitpid(writer, os.WNOHANG)
                self.assertEqual(child.request("REPEAT"), repeat)

    def test_managed_initial_paint_waits_for_delayed_peer_without_arming_capture(self):
        with self.seat() as (seat, _, env), self.painter(env, "--startup-unfocused") as (child, xid):
            with self.observer(seat, child, manage_window=True) as x11:
                self.assertEqual(x11.window, xid)
                # The peer sleeps past the 2.5s capture deadline and paints
                # independently while readiness blocks.
                delay_ms = 3500
                started = time.monotonic()
                child.send(f"DELAY_REPAINT {delay_ms}")
                self.assertIsNone(x11.wait_for_initial_paint())
                elapsed = time.monotonic() - started
                self.assertGreaterEqual(elapsed, delay_ms / 1000)
                self.assertLess(elapsed, 15.0)
                self.assertEqual(child.read(), "ACK")
                self.assertEqual(child.request("READ"), "EMPTY")
                self.assertEqual(x11.keymap(), frozenset())

                with self.assertRaisesRegex(TimeoutError, "no fresh X11 target damage before capture deadline"):
                    x11.capture(0.15)

                # REPAINT preserves the delayed peer's changed pattern, but
                # only this new draw can authorize an ordinary capture of it.
                x11.arm()
                self.assertEqual(child.request("REPAINT"), "ACK")
                self.pixels(x11.collect(), COLORS_B)
                x11.arm()
                self.assertEqual(child.request("CHANGE"), "ACK")
                self.pixels(x11.collect(), COLORS_A)

    def test_managed_initial_paint_timeout_cannot_rearm_observer(self):
        with self.seat() as (seat, _, env), self.painter(env, "--startup-unfocused") as (child, _):
            with self.observer(seat, child, manage_window=True) as x11:
                with self.assertRaisesRegex(
                    TimeoutError,
                    r"^no verified fresh X11 target damage before initial paint deadline\b.*"
                    r"\bXDamage prearm=[0-9]+ armed=0 synthetic=0 stale_serial=0 "
                    r"foreign_resource=0 shape_or_extent=0 eligible=0$",
                ):
                    x11.wait_for_initial_paint(0.15)
                self.assertEqual(child.request("READ"), "EMPTY")
                with self.assertRaisesRegex(SeatError, "initial paint may be attempted only once"):
                    x11.wait_for_initial_paint(0.15)
                with self.assertRaisesRegex(SeatError, "initial paint deadline"):
                    x11.arm()

    def test_managed_initial_paint_counts_but_refuses_synthetic_damage(self):
        with self.seat() as (seat, _, env), self.painter(env, "--startup-unfocused") as (child, xid):
            with self.observer(seat, child, manage_window=True) as x11:
                code = x11.keycode(ord(" "))
                mailbox = create_synthetic_damage_mailbox(x11._dpy, x11._root)
                # Leave time to arm before the XSendEvent and to drain it before the deadline.
                child.send(f"SYNTH {mailbox} {xid} {x11.damage} {x11.damage_event_type} 750")
                with self.assertRaises(TimeoutError) as refused:
                    try:
                        x11.wait_for_initial_paint(2.0)
                    finally:
                        self.assertEqual(child.read(), "ACK")
                self.assertRegex(
                    str(refused.exception),
                    r"^no verified fresh X11 target damage before initial paint deadline\b.*"
                    r"\bXDamage prearm=[0-9]+ armed=1 synthetic=1 stale_serial=0 "
                    r"foreign_resource=0 shape_or_extent=0 eligible=0$",
                )
                with self.assertRaisesRegex(SeatError, "initial paint deadline"):
                    x11.arm()
                with self.assertRaisesRegex(SeatError, "initial paint deadline"):
                    x11.transition(code, True, frozenset())
                self.assertEqual(child.request("KEYMAP"), "KEYMAP EMPTY")
                self.assertEqual(child.request("READ"), "EMPTY")

    def test_managed_observer_refuses_unadvertised_close(self):
        with self.seat() as (seat, _, env), self.painter(
            env, "--startup-unfocused", "--advertise-close"
        ) as (child, _):
            self.assertEqual(child.request("WITHDRAW_CLOSE"), "ACK")
            with self.observer(seat, child, manage_window=True) as x11:
                with self.assertRaisesRegex(SeatError, "does not advertise WM_DELETE_WINDOW"):
                    x11.request_window_close()
            self.assertEqual(child.request("READ"), "EMPTY")

    def test_managed_observer_withholds_close_after_advertisement_withdrawal(self):
        with self.seat() as (seat, _, env), self.painter(
            env, "--startup-unfocused", "--advertise-close"
        ) as (child, _):
            with self.assertRaisesRegex(SeatError, "does not advertise WM_DELETE_WINDOW"):
                with self.observer(seat, child, manage_window=True) as x11:
                    x11.request_window_close()
                    self.assertEqual(child.request("WITHDRAW_CLOSE"), "ACK")
            self.assertEqual(child.request("READ"), "EMPTY")

    def test_managed_observer_does_not_send_queued_close_on_exception(self):
        class Aborted(Exception):
            pass

        with self.seat() as (seat, _, env), self.painter(
            env, "--startup-unfocused", "--advertise-close"
        ) as (child, _):
            with self.assertRaises(Aborted):
                with self.observer(seat, child, manage_window=True) as x11:
                    x11.request_window_close()
                    raise Aborted
            self.assertEqual(child.request("READ"), "EMPTY")

    def test_managed_observer_does_not_send_queued_close_after_focus_loss(self):
        with self.seat() as (seat, _, env), self.painter(
            env, "--startup-unfocused", "--advertise-close"
        ) as (child, _):
            with self.assertRaisesRegex(SeatError, "focus"):
                with self.observer(seat, child, manage_window=True) as x11:
                    x11.request_window_close()
                    self.assertEqual(child.request("BLUR"), "ACK")
            self.assertEqual(child.request("READ"), "EMPTY")

    def test_exact_two_target_connections_and_no_post_lock_clone(self):
        with self.seat() as (seat, _, env), self.painter(env, "--two-connections") as (child, _):
            # The wrong expected count must fail even if both sockets belong
            # to the right process. Use independent sessions for the positive.
            with self.assertRaisesRegex(SeatError, "unexpected X11 client count"):
                with self.observer(seat, child):
                    self.fail("a second connection was not predeclared")
        with self.assertRaisesRegex(SeatError, "extra successful X11 connection"):
            with self.seat() as (seat, _, env), self.painter(env, "--two-connections") as (child, _):
                with self.observer(seat, child, target_connections=2) as x11:
                    x11.arm()
                    self.assertEqual(child.request("REPAINT"), "ACK")
                    self.pixels(x11.collect(), COLORS_A)
                    self.assertEqual(child.request("CLONE"), "ACK")
                    x11.arm()

    def test_private_rgb888_colormap_is_exact_but_directcolor_is_not_trusted(self):
        with self.seat() as (seat, _, env), self.painter(env, "--private-truecolor") as (child, _):
            with self.observer(seat, child) as x11:
                x11.arm()
                self.assertEqual(child.request("REPAINT"), "ACK")
                self.pixels(x11.collect(), COLORS_A)
        with self.seat() as (seat, _, env), self.painter(env, "--directcolor") as (child, _):
            with self.assertRaisesRegex(SeatError, "require compatible RGB888 TrueColor visuals"):
                with self.observer(seat, child):
                    self.fail("a writable DirectColor component map was admitted")

    def test_matching_synthetic_damage_is_not_fresh(self):
        with self.seat() as (seat, _, env), self.painter(env) as (child, xid):
            with self.observer(seat, child) as x11:
                mailbox = create_synthetic_damage_mailbox(x11._dpy, x11._root)
                x11.arm()
                self.assertEqual(
                    child.request(f"SYNTH {mailbox} {xid} {x11.damage} {x11.damage_event_type}"), "ACK"
                )
                with self.assertRaisesRegex(TimeoutError, "no fresh X11 target damage before capture deadline"):
                    x11.collect(0.15)

    def test_matching_pid_hint_does_not_authorize_wrong_window_owner(self):
        with self.seat() as (seat, _, env):
            with subprocess.Popen(
                [sys.executable, "-B", "-c", "import sys; sys.stdin.buffer.read()"],
                stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env,
            ) as selected:
                assert selected.stdin is not None
                try:
                    identity = ProcessIdentity.capture(selected.pid)
                    with Peer(env, "peer", "--fake-pid", str(identity.pid)) as outsider:
                        self.assertNotEqual(outsider.read(), "READY 0")
                        with self.assertRaises(SeatError):
                            with Observer(seat.display, seat.authority, seat.identity, identity, seat.check_audit):
                                self.fail("a spoofed window owner was admitted")
                finally:
                    selected.stdin.close()

    def test_authority_in_place_change_rejects_new_use(self):
        with self.seat() as (seat, _, _):
            with seat.authority.open("r+b") as authority:
                authority.write(b"\x00")
                authority.flush()
                os.fsync(authority.fileno())
            with self.assertRaisesRegex(SeatError, "authority"):
                seat.child_environment()

    def test_short_lived_authenticated_client_is_not_invisible_to_census(self):
        with self.assertRaisesRegex(SeatError, "extra successful X11 connection"):
            with self.seat() as (seat, _, env), self.painter(env) as (child, _):
                with self.observer(seat, child) as x11:
                    with Peer(env, "peer") as unwanted:
                        self.assertEqual(unwanted.read(), "READY 0")
                    # After the other client is reaped, XRes alone can no
                    # longer distinguish the client sets. The audit must.
                    x11.arm()

    def test_restored_focus_overlay_and_conflicting_owner_hint_fail_closed(self):
        for mutations in (("BLUR", "FOCUS"), ("OVERLAY", "UNOCCLUDE"), ("UNMAP", "MAP"),
                          ("SHAPE", "UNSHAPE"), ("REMAP",), (f"PID {os.getpid()}",)):
            with self.subTest(mutations=mutations):
                with self.seat() as (seat, _, env), self.painter(env) as (child, _):
                    with self.observer(seat, child) as x11:
                        for action in mutations:
                            self.assertEqual(child.request(action), "ACK")
                        with self.assertRaises(SeatError):
                            x11.arm()

    def test_unmap_after_final_operation_is_not_a_healthy_close(self):
        with self.seat() as (seat, _, env), self.painter(env) as (child, _):
            initial_repeat = child.request("REPEAT")
            with self.assertRaises(SeatError):
                with self.observer(seat, child) as x11:
                    self.assertEqual(x11.keymap(), frozenset())
                    self.assertEqual(child.request("UNMAP"), "ACK")
            self.assertEqual(child.request("REPEAT"), initial_repeat)

    def test_input_neutrality_and_stale_capture_refusal(self):
        with self.seat() as (seat, work, env), self.painter(env) as (child, _):
            initial_repeat = child.request("REPEAT")
            self.assertIn(initial_repeat, ("REPEAT 0", "REPEAT 1"))
            with self.observer(seat, child) as x11:
                self.assertEqual(child.request("REPEAT"), "REPEAT 0")
                code = x11.keycode(ord("a"))
                journal = work / "actions.jsonl"
                with Operator(x11, journal, {"a": ord("a")}) as operator:
                    operator.arm()
                    self.assertEqual(child.request("REPAINT"), "ACK")
                    first, _ = operator.collect()
                    operator.arm()
                    self.assertEqual(child.request("CHANGE"), "ACK")
                    current, image = operator.collect()
                    self.pixels(image, COLORS_B)
                    with self.assertRaisesRegex(OperatorError, "stale_capture"):
                        operator.keydown(1, first, "a")
                    self.assertEqual(child.request("READ"), "EMPTY")
                    operator.keydown(2, current, "a")
                    self.assertEqual(child.request("READ"), f"KEY +{code}")
                    self.assertEqual(x11.keymap(), frozenset((code,)))
                self.assertEqual(child.request("READ"), f"KEY -{code}")
                self.assertEqual(x11.keymap(), frozenset())
                rows = [json.loads(line) for line in journal.read_text().splitlines()]
                commands = [(r["event"], r["command_id"]) for r in rows if "command_id" in r]
                self.assertEqual(commands, [("no_input", 1), ("intent", 2), ("observed", 2)])
                self.assertEqual(rows[-1]["event"], "neutralized")
                self.assertEqual(rows[-1]["held"], [])
                self.assertEqual(rows[-1]["uncertain"], [])
            self.assertEqual(child.request("REPEAT"), initial_repeat)

    def test_malformed_capture_id_is_terminal_without_input(self):
        with self.seat() as (seat, work, env), self.painter(env) as (child, _):
            with self.observer(seat, child) as x11:
                with Operator(x11, work / "bad-action.jsonl", {"a": ord("a")}) as operator:
                    operator.arm()
                    self.assertEqual(child.request("REPAINT"), "ACK")
                    ready, _ = operator.collect()
                    with self.assertRaisesRegex(OperatorError, "invalid capture ID"):
                        operator.keydown(1, True, "a")
                    with self.assertRaisesRegex(OperatorError, "operator is not active"):
                        operator.keydown(2, ready, "a")
                    self.assertEqual(child.request("READ"), "EMPTY")

    def test_rejected_transition_never_releases_foreign_key(self):
        with self.seat() as (seat, work, env), self.painter(env) as (child, _):
            with self.observer(seat, child) as x11:
                code = x11.keycode(ord("a"))
                operator = Operator(x11, work / "foreign-key.jsonl", {"a": ord("a")})
                try:
                    with self.assertRaisesRegex(OperatorError, "unresolved keycodes"):
                        with operator:
                            operator.arm()
                            self.assertEqual(child.request("REPAINT"), "ACK")
                            current, _ = operator.collect()
                            # Settle Xvfb's first-XTEST device notification
                            # before the separate client holds the next key.
                            operator.keydown(1, current, "a")
                            self.assertEqual(child.request("READ"), f"KEY +{code}")
                            operator.keyup(2, "a")
                            self.assertEqual(child.request("READ"), f"KEY -{code}")
                            self.assertEqual(child.request(f"FOREIGN DOWN {code}"), "ACK")
                            self.assertEqual(child.request("READ"), f"KEY +{code}")
                            with self.assertRaisesRegex(SeatError, "expected held keys"):
                                operator.keydown(3, current, "a")
                    self.assertEqual(child.request("READ"), "EMPTY")
                finally:
                    self.assertEqual(child.request(f"FOREIGN UP {code}"), "ACK")
                self.assertEqual(child.request("READ"), f"KEY -{code}")

    def test_stalled_xserver_uses_real_watchdog_and_reaps_owned_seat(self):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"])
        with tempfile.TemporaryDirectory(prefix="timed-seat-", dir=root) as temp:
            stamp = Path(temp) / "server.json"
            # Only enough slots for the supervisor's three reserves, pipe,
            # pidfd and exact filesystem endpoint plus its lock.
            fd_limit = len(os.listdir("/proc/self/fd")) - 1 + 7
            limits = resource.getrlimit(resource.RLIMIT_NOFILE)
            try:
                resource.setrlimit(resource.RLIMIT_NOFILE, (fd_limit, limits[1]))
                with self.assertRaisesRegex(WatchdogError, r"guarded call timeout \(scope=observer\)"):
                    run_guarded([sys.executable, "-B", __file__, "--xvfb", str(XVFB),
                                 "--xvfb-sha256", XVFB_SHA, "--stalled-server", str(stamp)], timeout=16)
            finally:
                resource.setrlimit(resource.RLIMIT_NOFILE, limits)
            mark = json.loads(stamp.read_text())
            for pid in (mark["first_pid"], mark["worker_pid"], mark["server_pid"], mark["painter_pid"]):
                self.assertFalse(Path(f"/proc/{pid}").exists(), "a timed-out owned process survived reaping")
            for path, device, inode in mark["endpoints"]:
                try:
                    live = Path(path).lstat()
                except FileNotFoundError:
                    continue
                self.assertNotEqual((live.st_dev, live.st_ino), (device, inode),
                                    "a timed-out seat left its X11 endpoint")

    def test_failed_journal_cannot_prevent_a_real_key_release(self):
        with self.seat() as (seat, work, env), self.painter(env) as (child, _):
            with self.observer(seat, child) as x11:
                journal = work / "failing-actions.jsonl"
                code = x11.keycode(ord("a"))
                limits = resource.getrlimit(resource.RLIMIT_FSIZE)
                handler = signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                try:
                    with self.assertRaisesRegex(OperatorError, "neutralized, but the journal is not durable"):
                        with Operator(x11, journal, {"a": ord("a")}) as operator:
                            operator.arm()
                            self.assertEqual(child.request("REPAINT"), "ACK")
                            ready, _ = operator.collect()
                            operator.keydown(1, ready, "a")
                            self.assertEqual(child.request("READ"), f"KEY +{code}")
                            resource.setrlimit(resource.RLIMIT_FSIZE, (journal.stat().st_size, limits[1]))
                finally:
                    resource.setrlimit(resource.RLIMIT_FSIZE, limits)
                    signal.signal(signal.SIGXFSZ, handler)
                self.assertEqual(child.request("READ"), f"KEY -{code}")
                self.assertEqual(x11.keymap(), frozenset())


def stall_owned_server(stamp):
    # Constrain only the supervisor; the fixture must reach a real XSync.
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    working = 128 if hard == resource.RLIM_INFINITY else min(128, hard)
    if soft < working:
        resource.setrlimit(resource.RLIMIT_NOFILE, (working, hard))
    with Seat(stamp.parent, XVFB, XVFB_SHA) as departed:
        # The independent watchdog has already pinned this seat before ready.
        first_pid = departed.identity.pid
    if not departed.retired or departed.wait_status != 0:
        raise AssertionError("first seat did not retire before the guarded stall")
    with Seat(stamp.parent, XVFB, XVFB_SHA) as seat:
        env = {"PATH": "/usr/bin:/bin", "HOME": str(stamp.parent), "LC_ALL": "C", **seat.child_environment()}
        with Peer(env, "painter") as child:
            if not child.read().startswith("READY "):
                raise AssertionError("independent painter failed")
            with Observer(seat.display, seat.authority, seat.identity, child.identity, seat.check_audit) as x11:
                number = seat.display[1:]
                endpoints = []
                for path in (Path(f"/tmp/.X11-unix/X{number}"), Path(f"/tmp/.X{number}-lock")):
                    if path.exists():
                        info = path.lstat()
                        endpoints.append((str(path), info.st_dev, info.st_ino))
                stamp.write_text(json.dumps(dict(worker_pid=os.getpid(), server_pid=seat.identity.pid,
                                                 first_pid=first_pid, painter_pid=child.child.pid,
                                                 endpoints=endpoints)))
                fd = os.pidfd_open(seat.identity.pid)
                try:
                    signal.pidfd_send_signal(fd, signal.SIGSTOP)
                    x11.arm()  # Actual XSync against the independently stopped owned server.
                finally:
                    os.close(fd)
                raise AssertionError("stopped Xvfb unexpectedly serviced a synchronous call")


class GuardedTestProgram(unittest.TestProgram):
    """Run selected conventional and managed tests in separate bounded owners."""

    def runTests(self):
        def selected(suite):
            for case in suite:
                if isinstance(case, unittest.TestSuite):
                    yield from selected(case)
                else:
                    yield case

        worker = [sys.executable, "-B", sys.argv[0], "--guarded-worker",
                  "--xvfb", str(XVFB), "--xvfb-sha256", XVFB_SHA]
        worker += ["-v"] if self.verbosity > 1 else ["-q"] if not self.verbosity else []
        worker += ["-f"] if self.failfast else []
        worker += ["-b"] if self.buffer else []
        for flag in ("catchbreak", "tb_locals"):
            if getattr(self, flag, False):
                worker.append("-c" if flag == "catchbreak" else "--locals")
        groups: tuple[list[str], list[str]] = ([], [])
        for case in selected(self.test):
            name = case.id().partition(".")[2]
            groups[name.rsplit(".", 1)[-1].startswith("test_managed_")].append(name)
        if not any(groups):
            return super().runTests()
        for names in groups:
            if names:
                status = run_guarded([*worker, *names])
                if status:
                    sys.exit(status)
        sys.exit(0)


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__, add_help=False)
    args.add_argument("--xvfb", type=Path, default=XVFB)
    args.add_argument("--xvfb-sha256", required=True)
    args.add_argument("--guarded-worker", action="store_true", help=argparse.SUPPRESS)
    args.add_argument("--stalled-server", type=Path, help=argparse.SUPPRESS)
    settings, test_args = args.parse_known_args()
    XVFB, XVFB_SHA = settings.xvfb, settings.xvfb_sha256
    if settings.stalled_server:
        stall_owned_server(settings.stalled_server)
    program = unittest.TestProgram if settings.guarded_worker else GuardedTestProgram
    program(argv=[sys.argv[0], *test_args])
