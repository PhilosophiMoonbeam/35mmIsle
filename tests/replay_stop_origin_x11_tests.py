#!/usr/bin/env python3
"""ROMless sealed-origin / real X11 integration; run in verification_workspace.py.

Pass --audit-module with the built custody auditor and --xvfb-sha256 with the
reviewed Xvfb digest. Requires a C compiler, Xlib headers and the real X11 seat
extensions. No consumer is run to discover libraries, and RGB stays in memory.
"""

import argparse
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import select
import socket
import subprocess
import sys
import tempfile
import time
import unittest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
from replay_stop_operator import Operator
from replay_stop_origin import accept_origin, prepare_grant
from replay_stop_publisher import AuthorBinding, serve
from replay_stop_publisher_tests import author_peer, author_report
from replay_stop_seat import ProcessIdentity, Seat, SeatError
from replay_stop_watchdog import run_guarded
from replay_stop_x11 import Observer
from runtime_elf import digest as file_sha256, elf_identity


PAINTER = r'''
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

static void paint(Display *d, Window w, Pixmap frame, GC gc, int alternate) {
    static const unsigned long colors[2][4] = {
        {0xd42351, 0x34b27a, 0x426bd9, 0xf4c04c},
        {0x16454c, 0xef7656, 0x849f28, 0x7e43b6}
    };
    for (int i = 0; i < 4; ++i) {
        XSetForeground(d, gc, colors[alternate][i]);
        XFillRectangle(d, frame, gc, (i % 2) * 320, (i / 2) * 240, 320, 240);
    }
    XCopyArea(d, frame, w, gc, 0, 0, 640, 480, 0, 0);
    XSync(d, False);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    int stop = open(argv[1], O_RDONLY | O_NONBLOCK);
    int events = open(argv[2], O_WRONLY | O_NONBLOCK);
    Display *d = XOpenDisplay(NULL);
    if (stop < 0 || events < 0 || !d || DefaultDepth(d, DefaultScreen(d)) != 24) return 3;
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 17, 23, 640, 480, 0, 0, 0);
    Pixmap frame = XCreatePixmap(d, w, 640, 480, 24);
    XGCValues settings = {.graphics_exposures = False};
    GC gc = XCreateGC(d, w, GCGraphicsExposures, &settings);
    XSelectInput(d, w, KeyPressMask | KeyReleaseMask);
    XMapWindow(d, w);
    XSetInputFocus(d, w, RevertToParent, CurrentTime);
    paint(d, w, frame, gc, 0);
    if (write(events, "R", 1) != 1) return 4;
    int alternate = 0;
    for (;;) {
        struct pollfd input = {stop, POLLIN, 0};
        if (poll(&input, 1, 50) < 0) {
            if (errno == EINTR) continue;
            return 5;
        }
        if (input.revents) {
            char command;
            if (read(stop, &command, 1) != 1 || command != 'Q') return 6;
            XFreeGC(d, gc);
            XFreePixmap(d, frame);
            XCloseDisplay(d);
            close(events);
            close(stop);
            return 0;
        }
        while (XPending(d)) {
            XEvent event;
            XNextEvent(d, &event);
            if ((event.type == KeyPress || event.type == KeyRelease) && !event.xany.send_event &&
                XLookupKeysym(&event.xkey, 0) == XK_a) {
                if (event.type == KeyPress) alternate = 1;
                if (write(events, event.type == KeyPress ? "D" : "U", 1) != 1) return 7;
            }
        }
        paint(d, w, frame, gc, alternate);
    }
}
'''


def image_entry(role, path, *aliases):
    return {"role": role, "path": str(path), "expected_sha256": file_sha256(path),
            "size": path.stat().st_size, "aliases": list(dict.fromkeys(aliases))}


def runtime_images(application, auditor):
    # Resolve only the transitive DT_NEEDED names. ldconfig -p reads the cache;
    # readelf (via elf_identity) inspects files without running the consumer.
    selected = {}
    cache = subprocess.check_output(["/sbin/ldconfig", "-p"], text=True,
                                    env={"LC_ALL": "C"})
    for line in cache.splitlines():
        match = re.fullmatch(r"\s+(\S+) \(libc6,x86-64\) => (/.+)", line)
        if match:
            name, path = match.groups()
            selected.setdefault(name, Path(path))
    app_info = elf_identity(application)
    loader_name, = app_info["interpreters"]
    loader = Path(loader_name)  # PT_INTERP spelling is contractual, not realpath.
    loader_info = elf_identity(loader)
    loader_aliases = [loader_name]
    if soname := loader_info["dynamic"]["soname"]:
        loader_aliases.append(soname)
    images = [image_entry("application", application, str(application)),
              image_entry("loader", loader, *loader_aliases),
              image_entry("auditor", auditor, str(auditor))]
    aliases = {alias for image in images for alias in image["aliases"]}
    pending = [app_info, loader_info, elf_identity(auditor)]
    for info in pending:
        for needed in info["dynamic"]["needed"]:
            if needed in aliases:
                continue
            if needed not in selected:
                raise RuntimeError(f"no native ldconfig entry for exact DT_NEEDED {needed}")
            cache_path = selected[needed]
            path = cache_path.resolve(strict=True)
            dependency = elf_identity(path)
            if dependency["dynamic"]["soname"] != needed:
                raise RuntimeError(f"DT_NEEDED {needed} does not match the SONAME of {path}")
            entry = image_entry("provider", path, needed, str(cache_path), str(path))
            images.append(entry)
            aliases.update(entry["aliases"])
            pending.append(dependency)
    return images


def rgb_frame(colors):
    pixels = [bytes.fromhex(color) for color in colors.split()]
    return (pixels[0] * 320 + pixels[1] * 320) * 240 + (pixels[2] * 320 + pixels[3] * 320) * 240


class ReplayOriginX11Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        root = Path(os.environ["ISLE_VERIFICATION_WORKSPACE"]).resolve(strict=True)
        if root != Path.cwd():
            raise RuntimeError("start this test through verification_workspace.py")
        build = tempfile.TemporaryDirectory(prefix="origin-x11-build-", dir=root)
        cls.addClassCleanup(build.cleanup)
        cls.root = root
        source = Path(build.name) / "painter.c"
        cls.application = source.with_suffix("")
        source.write_text(PAINTER, encoding="ascii")
        subprocess.run([OPTIONS.cc, "-O2", "-fPIE", "-pie", "-Wl,-z,relro,-z,now", str(source),
                        "-o", str(cls.application), "-lX11"], check=True)
        cls.images = runtime_images(cls.application, OPTIONS.audit_module)

    def expect_painter_event(self, fd, event):
        self.assertTrue(select.select([fd], [], [], 3)[0], f"painter did not emit {event!r}")
        self.assertEqual(os.read(fd, 1), event)

    @contextmanager
    def painter(self):
        with tempfile.TemporaryDirectory(prefix="origin-x11-", dir=self.root) as tmp, ExitStack() as stack:
            work = Path(tmp)
            seat = stack.enter_context(Seat(work, OPTIONS.xvfb, OPTIONS.xvfb_sha256))
            stop, events = work / "stop", work / "events"
            for fifo in (stop, events):
                os.mkfifo(fifo, 0o600)
            stop_fd = os.open(stop, os.O_RDWR | os.O_CLOEXEC | os.O_NONBLOCK)
            stack.callback(os.close, stop_fd)
            event_fd = os.open(events, os.O_RDWR | os.O_CLOEXEC | os.O_NONBLOCK)
            stack.callback(os.close, event_fd)
            manifest, record = work / "manifest.json", work / "receipt.json"
            payload = json.dumps({"schema_version": 1, "images": self.images, "cwd": tmp,
                                  "environment": {"LC_ALL": "C", **seat.child_environment()}}).encode("ascii")
            manifest.write_bytes(payload)
            digest = hashlib.sha256(payload).digest()
            grant = prepare_grant(manifest, digest.hex())
            channel, inherited = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
            stack.enter_context(channel)
            with inherited:
                worker = subprocess.Popen(
                    [sys.executable, "-B", str(TOOLS / "runtime_custody.py"), "launch",
                     "--manifest", str(manifest), "--record", str(record), "--timeout", "12",
                     "--origin-fd", str(inherited.fileno()), "--audit-module", str(OPTIONS.audit_module),
                     "--", str(self.application), str(stop), str(events)], pass_fds=(inherited.fileno(),),
                    env={"PATH": "/usr/bin:/bin", "LC_ALL": "C"},
                )

            requested = False

            def release():
                nonlocal requested
                if not requested:
                    os.write(stop_fd, b"Q")
                    requested = True

            try:
                origin = accept_origin(channel, ProcessIdentity.capture(worker.pid), grant, time.monotonic() + 5)
                self.expect_painter_event(event_fd, b"R")

                def audit(slots):
                    origin.check()
                    seat.check_audit(slots)

                observer = Observer(seat.display, seat.authority, seat.identity, origin.target, audit)
                yield origin, observer, channel, event_fd, release, worker, record, work, digest
            except Exception:
                channel.close()
                release()
                worker.wait(timeout=15)
                if record.is_file():
                    receipt = json.loads(record.read_text())
                    print(f"custody failure: {receipt.get('failure')!r}; "
                          f"stderr: {receipt.get('streams', {}).get('stderr', {}).get('preview_utf8')!r}",
                          file=sys.stderr)
                raise
            finally:
                release()
                worker.wait(timeout=15)

    def assert_natural_exit(self, origin, worker, record, release):
        release()
        self.assertEqual(worker.wait(timeout=5), 0)
        receipt = json.loads(record.read_text())
        self.assertEqual(receipt["pid"], origin.target.pid)
        self.assertTrue(receipt["admitted"], receipt.get("failure"))
        self.assertTrue(receipt["owned_tree_retired"])
        self.assertEqual(receipt["target_exit_code"], 0)

    def test_sealed_painter_captures_responds_to_a_and_exits_naturally(self):
        with self.painter() as (origin, observer, _, events, release, worker, record, work, digest):
            nonce = secrets.token_bytes(32)
            env = {"PATH": "/usr/bin:/bin", "HOME": str(work), "LC_ALL": "C"}
            journal = work / "actions.jsonl"
            with observer, author_peer(work, "valid", nonce, env, digest) as (author, address):
                public = author_report(author)
                self.assertRegex(public, r"^PUBLIC [0-9a-f]{64}$")
                binding = AuthorBinding(ProcessIdentity.capture(author.pid), nonce, digest, bytes.fromhex(public[7:]))
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as stream:
                    stream.settimeout(3)
                    stream.connect(str(address))
                    serve(stream, binding, Operator(observer, journal, {"a": ord("a")}), {1: "a"}, timeout=5)
                self.expect_painter_event(events, b"D")
                self.expect_painter_event(events, b"U")
                self.assertEqual(observer.keymap(), frozenset())
                self.assertFalse(select.select([events], [], [], 0)[0], "unexpected additional key transition")
                rows = [json.loads(line) for line in journal.read_text().splitlines()]
                self.assertEqual([row["sha256"] for row in rows if row["event"] == "capture"], [
                    hashlib.sha256(rgb_frame("d42351 34b27a 426bd9 f4c04c")).hexdigest(),
                    hashlib.sha256(rgb_frame("16454c ef7656 849f28 7e43b6")).hexdigest(),
                ])
            self.assert_natural_exit(origin, worker, record, release)

    def test_withdrawn_origin_rejects_late_capture_and_rearm(self):
        with self.painter() as (origin, observer, channel, _, _, worker, record, _, _):
            with self.assertRaises(SeatError):
                with observer:
                    observer.capture()  # Establish the live, valid consumer first.
                    observer.arm()
                    channel.shutdown(socket.SHUT_RDWR)
                    with self.assertRaises(SeatError):
                        origin.check()
                    with self.assertRaises(SeatError):
                        observer.collect()
                    # Propagate the terminal loss through close, not a healthy
                    # final observer close after authority was withdrawn.
                    observer.arm()
            self.assertEqual(worker.wait(timeout=5), 126)
            receipt = json.loads(record.read_text())
            self.assertFalse(receipt["admitted"])
            self.assertTrue(receipt["owned_tree_retired"])
            self.assertIn("origin", receipt["failure"].lower())

    def test_target_exit_before_observer_close_is_not_a_healthy_close(self):
        with self.painter() as (origin, observer, _, _, release, worker, record, _, _):
            # Leave the channel open and ask the actual painter to exit first.
            # Even without a failed capture in flight, close can no longer
            # certify the previous focused target.
            with ExitStack() as observer_scope:
                observer_scope.enter_context(observer)
                observer.capture()
                self.assert_natural_exit(origin, worker, record, release)
                with self.assertRaises(SeatError):
                    origin.target.check()
                with self.assertRaises(SeatError):
                    observer_scope.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, add_help=False)
    parser.add_argument("--audit-module", required=True, type=Path)
    parser.add_argument("--xvfb", default=Path("/usr/bin/Xvfb"), type=Path)
    parser.add_argument("--xvfb-sha256", required=True)
    parser.add_argument("--cc", default="cc")
    parser.add_argument("--guarded-worker", action="store_true", help=argparse.SUPPRESS)
    OPTIONS, test_args = parser.parse_known_args()
    OPTIONS.audit_module = OPTIONS.audit_module.resolve(strict=True)
    if not OPTIONS.guarded_worker:
        sys.exit(run_guarded([sys.executable, "-B", *sys.argv, "--guarded-worker"]))
    unittest.main(argv=[sys.argv[0], *test_args])
