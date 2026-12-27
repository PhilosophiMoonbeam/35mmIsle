"""Private Linux watchdog for the authored replay-stop worker."""

from __future__ import annotations

from contextlib import ExitStack, contextmanager
import ctypes
import errno
from enum import IntEnum
import math
import os
from pathlib import Path
import re
import select
import signal
import socket
import stat
import struct
import subprocess
import sys
import threading
import time
from typing import cast


class WatchdogError(RuntimeError):
    """Supervision failed; this is not evidence of key neutrality."""


class GuardPhase(IntEnum):
    OBSERVER = 0
    PUBLISHER_ADMISSION = 1
    PUBLISHER_REQUEST = 2
    CAPTURE = 3
    IDLE_CHECK = 4
    KEY_LEASE = 5
    SHUTTER_LEASE = 6
    PUBLISHER_CLOSE = 7


def _guard_failure(message: str, phase: GuardPhase) -> WatchdogError:
    return WatchdogError(f"replay-stop guarded call {message} (scope={phase.name.lower()})")


_CONTROL_FD = "REPLAY_STOP_WATCHDOG_FD"
_CALL, _CLEANUP, _DONE, _ENDPOINT, _FAULT, _NESTED = range(1, 7)
_FRAME = struct.Struct("=BQQQQQ")  # One atomic local packet, including endpoint records.
_SECOND = 10**9
_WALL = 0x40000000  # Linux wait for all children, including clone children.
_SET_SUBREAPER, _GET_SUBREAPER = 36, 37
_PEERCRED = struct.Struct("=iII")
_MAX_ENDPOINTS = 24
_active = threading.local()
_last_server: tuple[int, int] | None = None


def _send(kind, *fields):
    try:
        fd = int(os.environ[_CONTROL_FD])
        os.set_inheritable(fd, False)
        if os.write(fd, _FRAME.pack(kind, *fields, *(0,) * (5 - len(fields)))) != _FRAME.size:
            raise WatchdogError("short replay-stop control message")
    except (KeyError, ValueError, OSError) as error:
        raise WatchdogError("replay-stop control channel is unavailable") from error
    return fd


@contextmanager
def guarded_call(
    cleanup: bool = False, *, deadline: float | None = None, fail_closed: bool = False,
    nested: bool = False, phase: GuardPhase = GuardPhase.OBSERVER,
):
    """Bound one synchronous worker operation.

    Implicit nesting keeps the current limit. Explicit nesting requires one
    outer scope, fail_closed=True and a strictly earlier absolute deadline.
    Scope exit is not success: a fail-closed exceptional exit requests immediate
    retirement. Use one calling thread for seat operations; overlapping scopes
    from different threads are invalid. The phase is diagnostic only and
    never extends or replaces the owning scope's deadline.
    """
    outer = getattr(_active, "scope", None)
    if outer is not None and not nested:
        yield
        return
    if nested and (outer is None or outer[2] or deadline is None or not fail_closed or cleanup):
        raise WatchdogError("nested guarded call requires one outer scope and a fail-closed deadline")
    start = time.monotonic_ns()
    end = start + (8 if cleanup else 3) * _SECOND
    if deadline is not None:
        if not math.isfinite(deadline):
            raise WatchdogError("invalid guarded call deadline")
        requested = int(deadline * _SECOND)
        if outer is not None and not (outer[0] < start and requested < outer[1]):
            raise WatchdogError("nested guarded call deadline must be inside the outer scope")
        end = min(end, requested)
    if end <= start:
        raise TimeoutError("replay-stop guarded call deadline already expired")
    _send(_NESTED if nested else _CLEANUP if cleanup else _CALL, start, end, phase)
    _active.scope = start, end, nested
    try:
        yield
    except BaseException:
        _send(_FAULT if fail_closed else _DONE, time.monotonic_ns(), start)
        raise
    else:
        finished = time.monotonic_ns()
        _send(_DONE, finished, start)
        if finished >= end:
            raise _guard_failure("timeout", phase)
    finally:
        _active.scope = outer


def _process_identity(pid):
    fields = Path(f"/proc/{pid}/stat").read_bytes().rsplit(b") ", 1)[1].split()
    return int(fields[1]), int(fields[19])  # PPID and start time.


def _owned_socket(info):
    return stat.S_ISSOCK(info.st_mode) and info.st_uid == os.geteuid()


def register_endpoint(path: Path, server_pid: int, peer: socket.socket):
    """Register an Xvfb socket using the worker's existing filesystem probe."""
    global _last_server
    match = re.fullmatch(r"/tmp/\.X11-unix/X(0|[1-9][0-9]{0,4})", str(path))
    if not match or int(match[1]) > 59535 or server_pid <= 0:
        raise WatchdogError("invalid replay-stop Xvfb endpoint")
    try:
        if (peer.family != socket.AF_UNIX or peer.type != socket.SOCK_STREAM
                or cast(object, peer.getpeername()) != str(path)
                or _PEERCRED.unpack(peer.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, _PEERCRED.size))
                != (server_pid, os.geteuid(), os.getegid())):
            raise WatchdogError("replay-stop Xvfb probe peer does not match the endpoint")
        if _last_server is not None:
            previous_pid, previous_start = _last_server
            try:
                _, still_present = _process_identity(previous_pid)
            except FileNotFoundError:
                pass
            else:
                if still_present == previous_start:
                    raise WatchdogError("previous replay-stop Xvfb server has not been reaped")
        parent, started = _process_identity(server_pid)
        info = path.lstat()
    except OSError as error:
        raise WatchdogError("cannot identify replay-stop Xvfb endpoint") from error
    if parent != os.getpid() or not _owned_socket(info):
        raise WatchdogError("replay-stop Xvfb endpoint is not owned by the worker")
    fd = _send(_ENDPOINT, int(match[1]), server_pid, started, info.st_dev, info.st_ino)
    poll = select.poll()
    poll.register(fd, select.POLLIN)
    if not poll.poll(2000) or os.read(fd, 1) != b"\x01":
        raise WatchdogError("replay-stop endpoint pin was not acknowledged")
    _last_server = server_pid, started


def _pin_endpoint(resources, worker, display, pid, started, device, inode):
    if display > 59535 or not 0 < pid < 2**31:
        raise WatchdogError("invalid replay-stop Xvfb endpoint receipt")
    path = Path(f"/tmp/.X11-unix/X{display}")
    try:
        fd = os.open(path, os.O_PATH | os.O_NOFOLLOW)
    except FileNotFoundError:
        return None  # The worker may have already retired the server normally.
    info = os.fstat(fd)
    if (info.st_dev, info.st_ino) != (device, inode):
        os.close(fd)
        return None  # A replacement is never ours to remove.
    resources.callback(os.close, fd)
    try:
        parent, current = _process_identity(pid)
    except OSError as error:
        raise WatchdogError("cannot verify replay-stop Xvfb owner") from error
    if current != started or parent not in (worker, os.getpid()) or not _owned_socket(info):
        raise WatchdogError("replay-stop Xvfb endpoint ownership mismatch")
    lock = Path(f"/tmp/.X{display}-lock")
    try:
        lock_fd = os.open(lock, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    except FileNotFoundError:
        return path, info, None
    resources.callback(os.close, lock_fd)
    return path, info, (lock, lock_fd, str(pid).encode("ascii"))


def _unlink_socket(path, pinned):
    def still_owned():
        current = path.lstat()
        return _owned_socket(current) and os.path.samestat(current, pinned)

    try:
        if not still_owned():
            return
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM | socket.SOCK_NONBLOCK) as probe:
            result = probe.connect_ex(str(path))
        if not still_owned():
            return
        if result != errno.ECONNREFUSED:
            raise WatchdogError("cannot verify retired replay-stop Xvfb socket is inactive")
        path.unlink()
    except FileNotFoundError:
        pass


def _unlink_endpoint(path, pinned, lock):
    _unlink_socket(path, pinned)
    if lock is None:
        return
    path, fd, pid = lock
    pinned = os.fstat(fd)
    if (not stat.S_ISREG(pinned.st_mode) or pinned.st_uid != os.geteuid()
            or pinned.st_nlink != 1 or not 0 < pinned.st_size <= 32
            or os.pread(fd, 33, 0).strip() != pid):
        return
    try:
        if os.path.samestat(path.lstat(), pinned):
            path.unlink()
    except FileNotFoundError:
        pass


@contextmanager
def _isolated():
    if (sys.platform != "linux" or not hasattr(os, "P_PIDFD")
            or not hasattr(signal, "pidfd_send_signal")
            or len(os.listdir("/proc/self/task")) != 1
            or signal.getsignal(signal.SIGCHLD) != signal.SIG_DFL):
        raise WatchdogError("watchdog requires an isolated Linux wait owner with default SIGCHLD")
    try:
        os.waitid(os.P_ALL, 0, os.WEXITED | os.WNOHANG | os.WNOWAIT | _WALL)
    except ChildProcessError:
        pass
    else:
        raise WatchdogError("watchdog owner already has children")

    libc = ctypes.CDLL(None, use_errno=True)
    previous = ctypes.c_int()

    def prctl(option, value):
        if libc.prctl(option, value, 0, 0, 0) == -1:
            raise OSError(ctypes.get_errno(), "cannot configure watchdog child subreaper")

    prctl(_GET_SUBREAPER, ctypes.byref(previous))
    if not previous.value:
        prctl(_SET_SUBREAPER, 1)
    try:
        yield
    finally:
        if not previous.value:
            prctl(_SET_SUBREAPER, previous.value)


def _retire(worker):
    """Retire only direct children, iterating when orphan descendants are adopted."""
    deadline = time.monotonic() + 5
    sigchld = {signal.SIGCHLD}
    previous = signal.pthread_sigmask(signal.SIG_BLOCK, sigchld)
    children = Path(f"/proc/self/task/{os.getpid()}/children")
    forced = False
    try:
        while time.monotonic() < deadline:
            try:
                pid, status = os.waitpid(-1, os.WNOHANG | _WALL)
            except ChildProcessError:
                if worker.returncode is None:
                    raise WatchdogError("no actual wait status for replay-stop worker") from None
                return forced
            if pid:
                if pid == worker.pid and (os.WIFEXITED(status) or os.WIFSIGNALED(status)):
                    worker.returncode = os.waitstatus_to_exitcode(status)
                continue
            # Census can omit a racing adoption. Only kernel ECHILD proves
            # retirement; only a waitable child identity may receive a signal.
            for child in children.read_text().split():
                try:
                    fd = os.pidfd_open(int(child))
                    try:
                        if os.waitid(os.P_PIDFD, fd, os.WEXITED | os.WNOHANG | os.WNOWAIT | _WALL) is None:
                            signal.pidfd_send_signal(fd, signal.SIGKILL)
                            forced = True
                    finally:
                        os.close(fd)
                except (ChildProcessError, ProcessLookupError):
                    pass
            signal.sigtimedwait(sigchld, max(0, min(0.05, deadline - time.monotonic())))
        raise WatchdogError("could not prove replay-stop worker-tree retirement before deadline")
    except OSError as error:
        raise WatchdogError("cannot verify or retire replay-stop descendants") from error
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, previous)


def run_guarded(argv, timeout: float = 30.0, *, environment=None) -> int:
    """Supervise a trusted local worker and return its actual exit code.

    Call from a dedicated single-threaded Linux parent with no other children,
    child creators, or wait consumers. Worker descendants must stay in the same
    process group, must not delegate the control FD, and normally retire before
    the worker exits. The trusted seat excludes concurrent writers replacing its
    socket pathname during cleanup. Forced retirement never implies neutrality.
    """
    budget = timeout * _SECOND
    if not math.isfinite(budget) or budget < 1:
        raise ValueError("watchdog timeout must be positive and finite")
    deadline = time.monotonic_ns() + int(budget)
    with _isolated(), ExitStack() as resources, ExitStack() as retirement_reserve:
        # Registration can consume the last available descriptor. Keep
        # retirement's proc read and per-child pidfd allocations available.
        for _ in range(2):
            retirement_reserve.callback(os.close, os.open(os.devnull, os.O_RDONLY | os.O_CLOEXEC))
        registration_reserve = resources.enter_context(ExitStack())
        registration_reserve.callback(os.close, os.open(os.devnull, os.O_RDONLY | os.O_CLOEXEC))
        env = dict(os.environ if environment is None else environment)
        parent, child = socket.socketpair(type=socket.SOCK_SEQPACKET | socket.SOCK_NONBLOCK | socket.SOCK_CLOEXEC)
        reader, writer = parent.detach(), child.detach()
        resources.callback(os.close, reader)
        try:
            env[_CONTROL_FD] = str(writer)
            process = subprocess.Popen(argv, env=env, pass_fds=(writer,))
        finally:
            os.close(writer)
        eof = False
        scopes = []
        last_timed = 0
        registrations = set()
        endpoint = previous_server = None
        pins = resources.enter_context(ExitStack())
        try:
            pidfd = os.pidfd_open(process.pid)
            resources.callback(os.close, pidfd)
            poll = select.poll()
            poll.register(pidfd, select.POLLIN)
            poll.register(reader, select.POLLIN)
            while True:
                until = min(deadline, scopes[-1][1]) if scopes else deadline
                left = until - time.monotonic_ns()
                ready = dict(poll.poll(max(0, min(2**31 - 1, (left + 999999) // 10**6))))
                if reader in ready:
                    data = os.read(reader, _FRAME.size + 1)
                    if not data:
                        if scopes:
                            raise WatchdogError("truncated replay-stop control protocol")
                        eof = True
                        poll.unregister(reader)
                    elif len(data) != _FRAME.size:
                        raise WatchdogError("invalid replay-stop control packet")
                    else:
                        kind, first, *rest = _FRAME.unpack(data)
                        if kind == _ENDPOINT:
                            record = (first, *rest)
                            if len(registrations) == _MAX_ENDPOINTS or record in registrations:
                                raise WatchdogError("repeated or excessive replay-stop endpoint registration")
                            registrations.add(record)
                            # Keep a slot for the previous server's proc identity
                            # even when both obsolete endpoint pins are live.
                            registration_reserve.close()
                            if previous_server is not None:
                                pid, started = previous_server
                                try:
                                    _, live = _process_identity(pid)
                                except FileNotFoundError:
                                    pass
                                else:
                                    if live == started:
                                        raise WatchdogError("previous replay-stop server still owns its endpoint")
                            obsolete_error = None
                            if endpoint is not None:
                                try:
                                    _unlink_endpoint(*endpoint)
                                except (OSError, WatchdogError) as error:
                                    obsolete_error = error
                            pins.close()
                            endpoint = None
                            endpoint = _pin_endpoint(pins, process.pid, *record)
                            if endpoint is None:
                                raise WatchdogError("replay-stop endpoint disappeared before pinning")
                            previous_server = rest[0], rest[1]
                            registration_reserve.callback(os.close, os.open(os.devnull, os.O_RDONLY | os.O_CLOEXEC))
                            if obsolete_error is not None:
                                raise WatchdogError("could not retire previous replay-stop endpoint") from obsolete_error
                            if os.write(reader, b"\x01") != 1:
                                raise WatchdogError("could not acknowledge replay-stop endpoint pin")
                        else:
                            value, phase_id, reserved_a, reserved_b = rest
                            if (reserved_a or reserved_b or not 0 < first <= time.monotonic_ns()
                                    or first < last_timed):
                                raise WatchdogError("invalid replay-stop control record")
                            last_timed = first
                            if kind in (_CALL, _CLEANUP, _NESTED):
                                try:
                                    phase = GuardPhase(phase_id)
                                except ValueError:
                                    raise WatchdogError("invalid replay-stop guarded call scope") from None
                                if kind == _NESTED and len(scopes) == 1:
                                    outer_start, outer_end, _ = scopes[0]
                                    if not (outer_start < first < value < outer_end and value - first <= 3 * _SECOND):
                                        raise WatchdogError("invalid nested replay-stop guarded call deadline")
                                elif kind in (_CALL, _CLEANUP) and not scopes:
                                    if not first < value <= first + (8 if kind == _CLEANUP else 3) * _SECOND:
                                        raise WatchdogError("invalid replay-stop guarded call deadline")
                                else:
                                    raise WatchdogError("invalid replay-stop control sequence")
                                scopes.append((first, value, phase))
                            elif kind in (_DONE, _FAULT) and not phase_id and scopes and value == scopes[-1][0]:
                                if first >= scopes[-1][1]:
                                    raise _guard_failure("timeout", scopes[-1][2])
                                if kind == _FAULT:
                                    raise _guard_failure("failed closed", scopes[-1][2])
                                scopes.pop()
                            else:
                                raise WatchdogError("invalid replay-stop control sequence")
                if pidfd in ready and eof:
                    pid, status = os.waitpid(process.pid, os.WNOHANG)
                    if not pid:
                        raise WatchdogError("replay-stop pidfd readiness without an actual wait")
                    process.returncode = os.waitstatus_to_exitcode(status)
                    if time.monotonic_ns() >= deadline:
                        raise WatchdogError("replay-stop worker timeout")
                    break
                if pidfd in ready and reader not in ready:
                    raise WatchdogError("replay-stop control channel remained open after worker exit")
                now = time.monotonic_ns()
                if now >= deadline:
                    raise WatchdogError("replay-stop worker timeout")
                if scopes and now >= scopes[-1][1]:
                    # A timely completion may already follow the packet just
                    # read. Drain queued records without waiting after expiry.
                    if reader in ready and not eof:
                        continue
                    raise _guard_failure("timeout", scopes[-1][2])
        finally:
            registration_reserve.close()
            retirement_reserve.close()
            forced = _retire(process)
            if endpoint is not None:
                try:
                    _unlink_endpoint(*endpoint)
                except (OSError, WatchdogError) as error:
                    raise WatchdogError("could not clean retired replay-stop Xvfb endpoint") from error
        if forced:
            raise WatchdogError("replay-stop worker left running descendants")
        return process.returncode
