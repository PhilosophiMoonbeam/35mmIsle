"""Owned, authenticated Linux Xvfb transport for ROMless replay-stop work.

This assumes a trusted local account and one PID namespace. The audit is
connectivity evidence, not a defense against credential or FD delegation, and
this module grants no gameplay or input authority.
"""

from __future__ import annotations

import ctypes
import errno
import hashlib
import os
import re
import resource
import secrets
import select
import signal
import socket
import stat
import struct
import subprocess
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path

from replay_stop_watchdog import register_endpoint


class SeatError(RuntimeError):
    pass


@dataclass(frozen=True)
class ProcessIdentity:
    pid: int
    start_time: int
    exe_dev: int
    exe_ino: int

    @classmethod
    def capture(cls, pid: int) -> ProcessIdentity:
        if type(pid) is not int or pid <= 0:
            raise SeatError("invalid process identity PID")
        # A proc directory FD does not retarget if the numeric PID is reused.
        try:
            proc = os.open(f"/proc/{pid}", os.O_RDONLY | os.O_DIRECTORY)
            try:
                def start_time() -> int:
                    with os.fdopen(os.open("stat", os.O_RDONLY, dir_fd=proc), "rb") as stream:
                        data = stream.read(8192)
                    pid_field, _, _ = data.partition(b" (")
                    _, sep, tail = data.rpartition(b") ")
                    fields = tail.split()
                    if int(pid_field) != pid or not sep or fields[0] in (b"Z", b"X", b"x"):
                        raise ValueError
                    return int(fields[19])  # stat field 22; tail begins at field 3

                start = start_time()
                image = os.stat("exe", dir_fd=proc)
                if start_time() != start:
                    raise ValueError
            finally:
                os.close(proc)
        except (OSError, ValueError, IndexError):
            raise SeatError("cannot establish live process identity") from None
        return cls(pid, start, image.st_dev, image.st_ino)

    def check(self) -> None:
        if self.capture(self.pid) != self:
            raise SeatError("process identity changed")


_AUTH = b"MIT-MAGIC-COOKIE-1"
_STARTUP = 5.0
_AUDIT_LIMIT = 256 * 1024
_AUDIT_LINE_LIMIT = 512
_PREFIX = rb"AUDIT: [A-Z][a-z]{2} [A-Z][a-z]{2} [ 0-9][0-9] [0-9]{2}:[0-9]{2}:[0-9]{2} [0-9]{4}: ([1-9][0-9]{0,9}): client ([1-9][0-9]{0,9}) "
_CONNECTION = re.compile(
    _PREFIX + rb"(connected|rejected) from local host \( uid=([0-9]{1,10}) gid=([0-9]{1,10}) pid=([1-9][0-9]{0,9}) \)"
)
_DISCONNECT = re.compile(_PREFIX + rb"disconnected")
_AUTH_RECORD = re.compile(rb"  Auth name: MIT-MAGIC-COOKIE-1 ID: ([1-9][0-9]{0,9})")
_LISTENER_BUSY = (
    b"_XSERVTransSocketUNIXCreateListener: ...SocketCreateListener() failed",
    b"_XSERVTransMakeAllCOTSServerListeners: server already running",
)


def _remaining(deadline: float) -> float:
    left = deadline - time.monotonic()
    if left <= 0:
        raise SeatError("seat operation exceeded its deadline")
    return left


def _readable(fd: int, deadline: float) -> None:
    poll = select.poll()
    poll.register(fd, select.POLLIN)
    if not poll.poll(max(1, int(_remaining(deadline) * 1000))):
        raise SeatError("seat operation exceeded its deadline")


def _file_identity(info: os.stat_result) -> tuple[int, ...]:
    return info.st_dev, info.st_ino, info.st_mode, info.st_uid, info.st_gid


def _file_snapshot(info: os.stat_result) -> tuple[int, ...]:
    return (*_file_identity(info), info.st_nlink, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def _reserve_audit(fd: int) -> None:
    # Reserve disk/quota up front without extending the readable log. Xorg
    # cannot attest to records lost to an ordinary stderr ENOSPC.
    libc = ctypes.CDLL(None, use_errno=True)
    try:
        fallocate = libc.fallocate64
    except AttributeError:
        raise SeatError("seat requires Linux audit space reservation") from None
    fallocate.argtypes = (ctypes.c_int, ctypes.c_int, ctypes.c_int64, ctypes.c_int64)
    fallocate.restype = ctypes.c_int
    if fallocate(fd, 0x01, 0, _AUDIT_LIMIT) != 0:  # FALLOC_FL_KEEP_SIZE
        raise SeatError("could not reserve bounded Xvfb audit space")


def _receive(sock: socket.socket, length: int, deadline: float) -> bytes:
    reply = bytearray(length)
    remaining = memoryview(reply)
    while remaining:
        sock.settimeout(_remaining(deadline))
        received = sock.recv_into(remaining)
        if received == 0:
            raise SeatError("X11 setup reply was truncated")
        remaining = remaining[received:]
    return bytes(reply)


class Seat:
    """One fresh server, with exactly the predeclared XRes client slots.

    Call check_audit after a synchronized observer census, and after subsequent
    synchronized checks. Successful connects after that first census are terminal
    even if their clients have already disappeared. Only actual setup rejections
    (not successful connects) are excluded from the client set.
    """

    display: str
    authority: Path
    identity: ProcessIdentity

    def __init__(self, workspace: Path, xvfb: Path, expected_sha256: str):
        self._workspace = Path(workspace).absolute()
        self._xvfb = Path(xvfb).absolute()
        self._expected_sha256 = expected_sha256
        self._used = False
        self._ready = False
        self._root: Path | None = None
        self._root_identity: tuple[int, ...] | None = None
        self._root_snapshot: tuple[int, ...] | None = None
        self._authority_identity: tuple[int, ...] | None = None
        self._authority_snapshot: tuple[int, ...] | None = None
        self._process: subprocess.Popen[bytes] | None = None
        self._pidfd: int | None = None
        self._status: int | None = None
        self._endpoint: tuple[Path, tuple[int, ...]] | None = None
        self._endpoint_verified = False
        self._audit_fd: int | None = None
        self._audit_identity: tuple[int, ...] | None = None
        self._audit_offset = 0
        self._audit_tail = b""
        self._audit_problem: str | None = None
        self._failure: str | None = None
        self._retired = False
        self._active: dict[int, int] = {}
        self._rejected: set[int] = set()
        self._retired_client = False
        self._locked: dict[int, int] | None = None
        self._auth_record_due = False
        self._rejected_auth_optional = False
        self._auth_id: int | None = None
        self._listener_lines = 0
        self._preflight_expected: bytes | None = None
        self._preflight_slot: int | None = None
        self._preflight_receipt: list[tuple[bytes, int, int]] = []

    def __enter__(self) -> Seat:
        if self._used:
            raise SeatError("seat contexts are single-use")
        self._used = True
        try:
            self._start()
        except BaseException as error:
            if isinstance(error, (OSError, subprocess.SubprocessError)):
                clean_error = SeatError("could not start authenticated Xvfb seat")
                self._close_preserving(clean_error)
                raise clean_error from clean_error.__cause__
            self._close_preserving(error)
            raise
        self._ready = True
        return self

    def _start(self) -> None:
        if not re.fullmatch(r"[0-9a-fA-F]{64}", self._expected_sha256):
            raise SeatError("invalid prospective Xvfb digest")
        if not hasattr(os, "pidfd_open") or not hasattr(signal, "pidfd_send_signal"):
            raise SeatError("seat requires Linux pidfd support")
        if signal.getsignal(signal.SIGCHLD) != signal.SIG_DFL:
            raise SeatError("seat requires exclusive wait ownership of its Xvfb child")
        workspace = self._workspace.lstat()
        if (not stat.S_ISDIR(workspace.st_mode) or workspace.st_uid != os.geteuid()
                or workspace.st_mode & 0o077):
            raise SeatError("seat workspace must be an owned private directory")

        self._root = Path(tempfile.mkdtemp(prefix="replay-seat-", dir=self._workspace))
        self._root_identity = _file_identity(self._root.lstat())
        self.authority = self._root / "authority"
        cookie = secrets.token_bytes(16)
        with os.fdopen(os.open(self.authority, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600),
                       "wb") as stream:
            self._authority_identity = _file_identity(os.fstat(stream.fileno()))
            stream.write(struct.pack("!HHH", 65535, 0, 0))  # FamilyWild, unset address/number
            for field in (_AUTH, cookie):
                stream.write(struct.pack("!H", len(field)))
                stream.write(field)
            stream.flush()
            self._authority_snapshot = _file_snapshot(os.fstat(stream.fileno()))

        self._audit_fd = os.open(self._root / "audit", os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_APPEND, 0o600)
        self._audit_identity = _file_identity(os.fstat(self._audit_fd))
        _reserve_audit(self._audit_fd)
        with os.fdopen(os.open(self._xvfb, os.O_RDONLY | os.O_NONBLOCK), "rb") as executable:
            image = os.fstat(executable.fileno())
            if not stat.S_ISREG(image.st_mode) or not 0 < image.st_size <= 64 * 1024 * 1024:
                raise SeatError("invalid prospective Xvfb executable")
            digest = hashlib.sha256()
            remaining = image.st_size
            while remaining:
                data = executable.read(min(remaining, 128 * 1024))
                if not data:
                    raise SeatError("prospective Xvfb executable changed while hashing")
                digest.update(data)
                remaining -= len(data)
            if executable.read(1) or digest.hexdigest() != self._expected_sha256.lower():
                raise SeatError("prospective Xvfb digest mismatch")
            snapshot = image.st_size, image.st_mtime_ns, image.st_ctime_ns
            read_fd, write_fd = os.pipe()
            try:
                deadline = time.monotonic() + _STARTUP
                try:
                    self._process = subprocess.Popen(
                        [str(self._xvfb), "-displayfd", str(write_fd), "-screen", "0", "800x600x24",
                         "-nolisten", "tcp", "-auth", str(self.authority), "-audit", "2",
                         "-noreset", "-s", "0", "-nocursor", "-extension", "GLX",
                         "-extension", "MIT-SHM"],
                        executable=f"/proc/self/fd/{executable.fileno()}",
                        pass_fds=(executable.fileno(), write_fd), cwd=self._root,
                        env={"PATH": "/usr/bin:/bin", "LANG": "C", "LC_ALL": "C",
                             "HOME": str(self._root)},
                        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=self._audit_fd,
                    )
                finally:
                    os.close(write_fd)
                self._pidfd = os.pidfd_open(self._process.pid)
                # Limit only our owned child, not the caller. Stock Xvfb's
                # synchronous stderr writes cannot fill a pipe and wedge XSync.
                cap = (_AUDIT_LIMIT, _AUDIT_LIMIT)
                resource.prlimit(self._process.pid, resource.RLIMIT_FSIZE, cap)
                if resource.prlimit(self._process.pid, resource.RLIMIT_FSIZE) != cap:
                    raise SeatError("could not cap Xvfb audit storage")
                number = self._display_number(read_fd, deadline)
            finally:
                os.close(read_fd)
            self.identity = ProcessIdentity.capture(self._process.pid)
            live_image = os.fstat(executable.fileno())
            if ((self.identity.exe_dev, self.identity.exe_ino) != (image.st_dev, image.st_ino)
                    or (live_image.st_size, live_image.st_mtime_ns, live_image.st_ctime_ns) != snapshot):
                raise SeatError("live Xvfb does not match the prospective executable")

        self.display = f":{number}"
        path = Path(f"/tmp/.X11-unix/X{number}")
        endpoint = path.lstat()
        if not stat.S_ISSOCK(endpoint.st_mode) or endpoint.st_uid != os.geteuid():
            raise SeatError("invalid Xvfb filesystem endpoint")
        self._endpoint = path, _file_snapshot(endpoint)
        wrong = bytes([cookie[0] ^ 1]) + cookie[1:]
        # Xlib may choose Linux's abstract socket instead of the filesystem one.
        # Validate both addresses, including their actual peer and auth policy.
        for address in (str(path), "\0" + str(path)):
            for presented, expected in ((cookie, 1), (None, 0), (wrong, 0)):
                self._probe(address, presented, expected, deadline)
        root = self._root.lstat()
        if _file_identity(root) != self._root_identity:
            raise SeatError("seat root identity changed during preflight")
        self._root_snapshot = _file_snapshot(root)
        self._check_files()
        self._drain_audit()
        if self._failure is not None:
            raise SeatError(self._failure)
        if (self._active or self._rejected or self._retired_client or self._audit_tail
                or self._auth_record_due):
            raise SeatError("unexpected X11 audit state during preflight")

    def _display_number(self, fd: int, deadline: float) -> int:
        data = b""
        while True:
            _readable(fd, deadline)
            part = os.read(fd, 8 - len(data))
            if not part:
                break
            data += part
            if len(data) >= 8:
                raise SeatError("invalid Xvfb display receipt")
        if not re.fullmatch(rb"(?:0|[1-9][0-9]{0,4})\n", data) or int(data) > 59535:
            raise SeatError("invalid Xvfb display receipt")
        return int(data)

    def _probe(self, address: str, cookie: bytes | None, expected: int, deadline: float) -> None:
        self._preflight_expected = b"connected" if expected else b"rejected"
        before = len(self._preflight_receipt)
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(_remaining(deadline))
            client.connect(address)
            peer = client.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("=iII"))
            if struct.unpack("=iII", peer) != (self.identity.pid, os.geteuid(), os.getegid()):
                raise SeatError("X11 socket is not owned by the admitted server")
            if not address.startswith("\0"):
                assert self._endpoint is not None
                path, expected_socket = self._endpoint
                if _file_snapshot(path.lstat()) != expected_socket:
                    raise SeatError("Xvfb filesystem endpoint changed during preflight")
                self._endpoint_verified = True
            name, credential = (_AUTH, cookie) if cookie is not None else (b"", b"")
            client.settimeout(_remaining(deadline))
            client.sendall(struct.pack("<BBHHHHH", ord("l"), 0, 11, 0, len(name), len(credential), 0)
                           + name + b"\0" * (-len(name) % 4) + credential)
            status, reason_length, major, minor, words = struct.unpack("<BBHHH", _receive(client, 8, deadline))
            payload_length = words * 4
            if (status != expected or (major, minor) != (11, 0)
                    or (status == 0 and (not reason_length or payload_length != ((reason_length + 3) & ~3)))
                    or (status == 1 and payload_length < 32)):
                raise SeatError("X11 setup did not return the required authorization result")
            _receive(client, payload_length, deadline)
            if expected == 1 and not address.startswith("\0"):
                self._endpoint_verified = True
                register_endpoint(Path(address), self.identity.pid, client)
        while len(self._preflight_receipt) == before:
            self._drain_audit()
            if self._failure is not None:
                raise SeatError(self._failure)
            if len(self._preflight_receipt) == before:
                time.sleep(min(0.005, _remaining(deadline)))

    def _audit_line(self, line: bytes) -> None:
        # With -displayfd Xvfb can reject a busy candidate and choose a
        # different listener. Recognize only its complete startup pairs;
        # both sockets of the chosen server still need peer and cookie proof.
        if self._auth_id is None:
            if line == _LISTENER_BUSY[self._listener_lines % 2] and self._listener_lines < 16:
                self._listener_lines += 1
                return
            if self._listener_lines % 2:
                raise SeatError("incomplete Xvfb listener selection audit")
        if self._rejected_auth_optional:
            self._rejected_auth_optional = False
            # No-cookie requests omit the continuation; wrong cookies
            # explicitly log the rejected MIT authorization ID.
            if line == b"  Auth name: MIT-MAGIC-COOKIE-1 ID: -1":
                return
        if self._auth_record_due:
            auth = _AUTH_RECORD.fullmatch(line)
            if auth is None:
                raise SeatError("authenticated X11 client has no matching MIT-cookie audit")
            auth_id = int(auth[1])
            if self._auth_id is not None and self._auth_id != auth_id:
                raise SeatError("X11 client used a different authorization")
            self._auth_id = auth_id
            self._auth_record_due = False
            return
        record = _CONNECTION.fullmatch(line)
        if record:
            server, slot, event, uid, gid, pid = record.groups()
            slot, pid = int(slot), int(pid)
            if (self._process is None or int(server) != self._process.pid
                    or slot in self._active or slot in self._rejected or slot == self._preflight_slot):
                raise SeatError("unqualified X11 connection audit record")
            own_credentials = int(uid) == os.geteuid() and int(gid) == os.getegid()
            probe = (self._preflight_expected is not None and self._preflight_slot is None
                     and own_credentials and pid == os.getpid() and event == self._preflight_expected)
            if self._preflight_expected is not None and not probe:
                self._failure = self._failure or "unexpected X11 connection during authorization preflight"
            if probe:
                self._preflight_slot = slot
            elif event == b"rejected":
                self._rejected.add(slot)
            else:
                if not own_credentials or self._locked is not None:
                    self._failure = self._failure or "extra successful X11 connection"
                self._active[slot] = pid
            self._auth_record_due = event == b"connected"
            self._rejected_auth_optional = event == b"rejected"
            return
        record = _DISCONNECT.fullmatch(line)
        if not record or self._process is None or int(record[1]) != self._process.pid:
            raise SeatError("malformed Xvfb audit record")
        slot = int(record[2])
        if slot == self._preflight_slot:
            assert self._preflight_expected is not None
            self._preflight_receipt.append((self._preflight_expected, slot, os.getpid()))
            self._preflight_expected = None
            self._preflight_slot = None
        elif slot in self._rejected:
            self._rejected.remove(slot)
        elif slot in self._active:
            del self._active[slot]
            self._retired_client = True
        else:
            raise SeatError("unmatched X11 disconnect audit record")

    def _drain_audit(self, *, retiring: bool = False) -> None:
        assert self._audit_fd is not None
        try:
            info = os.fstat(self._audit_fd)
            if (_file_identity(info) != self._audit_identity or info.st_nlink != 1
                    or info.st_size < self._audit_offset):
                raise SeatError("Xvfb audit spool identity or extent changed")
            if info.st_size >= _AUDIT_LIMIT:
                self._audit_problem = self._audit_problem or "Xvfb audit budget exhausted"
            end = min(info.st_size, _AUDIT_LIMIT)
            while self._audit_offset < end:
                data = os.pread(self._audit_fd, min(4096, end - self._audit_offset), self._audit_offset)
                if not data:
                    raise SeatError("Xvfb audit spool shortened while reading")
                self._audit_offset += len(data)
                lines = (self._audit_tail + data).split(b"\n")
                self._audit_tail = lines.pop()
                if len(self._audit_tail) > _AUDIT_LINE_LIMIT:
                    self._audit_problem = self._audit_problem or "oversized Xvfb audit record"
                    self._audit_tail = b""
                for line in lines:
                    try:
                        if len(line) > _AUDIT_LINE_LIMIT:
                            raise SeatError("oversized Xvfb audit record")
                        self._audit_line(line)
                    except SeatError as error:
                        self._audit_problem = self._audit_problem or str(error)
            # Reaching the current end of a regular file is not server EOF.
            # The final extent is meaningful only after the actual wait status.
            if retiring and (self._status is None or _file_snapshot(os.fstat(self._audit_fd)) != _file_snapshot(info)
                             or self._audit_tail or self._auth_record_due or self._active or self._rejected
                             or self._preflight_slot is not None):
                raise SeatError("Xvfb audit did not reach a complete retirement")
        except OSError:
            self._audit_problem = self._audit_problem or "could not read Xvfb audit spool"
        except SeatError as error:
            self._audit_problem = self._audit_problem or str(error)
        if self._audit_problem is not None:
            self._failure = self._failure or self._audit_problem
            raise SeatError(self._audit_problem) from None

    def _check_files(self) -> None:
        assert self._root is not None
        try:
            self.identity.check()
            if (_file_snapshot(self._root.lstat()) != self._root_snapshot
                    or _file_snapshot(self.authority.lstat()) != self._authority_snapshot):
                raise SeatError("seat root or authority file changed")
        except OSError:
            raise SeatError("seat root or authority file unavailable") from None

    def _check_available(self) -> None:
        if self._failure is not None:
            raise SeatError(self._failure)
        if not self._ready:
            raise SeatError("seat is not available")
        try:
            self._check_files()
            self._drain_audit()
            if self._failure is not None:
                raise SeatError(self._failure)
        except SeatError as error:
            self._failure = self._failure or str(error)
            raise

    def child_environment(self) -> dict[str, str]:
        self._check_available()
        return {"DISPLAY": self.display, "XAUTHORITY": str(self.authority)}

    def check_audit(self, client_slots: dict[int, int]) -> None:
        self._check_available()
        if (self._audit_tail or self._auth_record_due or self._retired_client
                or self._active != client_slots
                or (self._locked is not None and self._locked != self._active)):
            self._failure = "X11 audit disagrees with the admitted client census"
            raise SeatError(self._failure)
        if self._locked is None:
            self._locked = self._active.copy()

    def _wait(self, duration: float) -> bool:
        assert self._process is not None
        deadline = time.monotonic() + duration
        while self._status is None:
            pid, status = os.waitpid(self._process.pid, os.WNOHANG)
            if pid:
                self._status = os.waitstatus_to_exitcode(status)
                self._process.returncode = self._status
                break
            left = deadline - time.monotonic()
            if left <= 0:
                return False
            if self._pidfd is None:
                time.sleep(min(left, 0.01))
            else:
                poll = select.poll()
                poll.register(self._pidfd, select.POLLIN)
                poll.poll(max(1, int(left * 1000)))
        return True

    def _signal(self, sig: signal.Signals) -> None:
        assert self._process is not None
        try:
            if self._pidfd is not None:
                signal.pidfd_send_signal(self._pidfd, sig)
            else:
                # Failed pidfd acquisition during startup: still our unreaped
                # child. This owner must not have another child reaper.
                os.kill(self._process.pid, sig)
        except ProcessLookupError:
            pass  # Only an actual wait status can complete retirement.

    @property
    def retired(self) -> bool:
        """Whether an actual wait, final audit and owned resource cleanup completed."""
        return self._retired

    @property
    def wait_status(self) -> int | None:
        """Wait-derived exit code (negative for signal death), never inferred from I/O."""
        return self._status

    def _unlink_socket(self) -> None:
        if self._endpoint is None:
            return
        path, expected = self._endpoint
        try:
            endpoint = path.lstat()
        except FileNotFoundError:
            return
        if _file_identity(endpoint)[:2] != expected[:2]:
            return  # Now somebody else's pathname.
        if not self._endpoint_verified or _file_snapshot(endpoint) != expected:
            raise SeatError("unverified Xvfb socket left in place after retirement")
        # Check inactivity before unlinking a pathname in the shared socket directory.
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as probe:
            probe.settimeout(0.1)
            if probe.connect_ex(str(path)) != errno.ECONNREFUSED:
                raise SeatError("Xvfb socket inactivity could not be established")
        if _file_snapshot(path.lstat()) != expected:
            raise SeatError("Xvfb socket changed before removal")
        path.unlink()
        try:
            endpoint = path.lstat()
        except FileNotFoundError:
            return
        if _file_identity(endpoint)[:2] == expected[:2]:
            raise SeatError("owned Xvfb socket survived removal")

    def _unlink_private_files(self) -> None:
        if self._root is None:
            return
        if _file_identity(self._root.lstat()) != self._root_identity:
            raise SeatError("seat workspace identity changed during retirement")
        changed = False
        for name, identity in (("authority", self._authority_identity), ("audit", self._audit_identity)):
            if identity is None:
                continue
            path = self._root / name
            try:
                info = path.lstat()
            except FileNotFoundError:
                changed = True
                continue
            # In-place changes do not relinquish ownership; replacement does.
            if _file_identity(info)[:2] != identity[:2]:
                changed = True
                continue
            path.unlink()
        if changed:
            raise SeatError("seat private file identity changed during retirement")
        self._root.rmdir()

    def _close(self) -> None:
        self._ready = False
        prior_failure = self._failure
        errors: list[str] = []
        complete = True
        if self._process is not None:
            try:
                if self._wait(0):
                    errors.append("owned Xvfb exited before retirement")
                else:
                    self._signal(signal.SIGTERM)
                    if not self._wait(2):
                        self._signal(signal.SIGKILL)
                        errors.append("owned Xvfb required forced termination" if self._wait(2)
                                      else "owned Xvfb did not retire before the deadline")
            except OSError:
                errors.append("could not establish owned Xvfb retirement status")
            if self._status is None:
                complete = False
                errors.append("owned Xvfb wait unproven; private files and socket retained")
            else:
                if self._status != 0:
                    errors.append(f"owned Xvfb returned wait status {self._status}")
                    if not self._endpoint_verified:
                        complete = False
                        errors.append("startup failed before Xvfb endpoint retirement could be verified")
                try:
                    self._drain_audit(retiring=True)
                except SeatError as error:
                    complete = False
                    errors.append(str(error))
        for fd in (self._audit_fd, self._pidfd):
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    complete = False
                    errors.append("could not close an owned seat descriptor")
        self._audit_fd = self._pidfd = None
        if self._process is None or self._status is not None:
            for remove in (self._unlink_socket, self._unlink_private_files):
                try:
                    remove()
                except SeatError as error:
                    complete = False
                    errors.append(str(error))
                except OSError:
                    complete = False
                    errors.append("could not remove an owned seat resource")
        self._retired = self._process is not None and complete
        if prior_failure is None and self._failure is not None and self._failure not in errors:
            errors.append(self._failure)
        if errors:
            raise SeatError("; ".join(errors)) from None

    def _close_preserving(self, primary: BaseException) -> None:
        try:
            self._close()
        except SeatError as error:
            add_note = getattr(primary, "add_note", None)
            if add_note is not None:
                add_note(str(error))
            else:
                primary.__cause__ = error

    def __exit__(self, exc_type, exc_value, traceback) -> None:
        if exc_value is None:
            self._close()
        else:
            self._close_preserving(exc_value)
