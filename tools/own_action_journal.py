"""One write-only action journal, served by a private local subprocess.

The caller serializes operations and supplies an absolute monotonic deadline.
Only a matched receipt accepted before that deadline advances the journal. A
failed append can leave bytes on disk, but it cannot be retried or accepted.
"""

from __future__ import annotations

from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import time


_JOURNAL_BYTES = 512 * 1024
_PACKET_BYTES = 32 * 1024
_REQUEST = struct.Struct('=QQQ')  # sequence, row size, absolute deadline
_REPLY = struct.Struct('=QQQQQ')  # sequence, total size, deadline, written, synced
_TRUNCATED = socket.MSG_TRUNC | socket.MSG_CTRUNC
_EOF_WAIT_NS = 250_000_000
_KILL_WAIT_NS = 250_000_000


class JournalError(RuntimeError):
    """Journal I/O or retirement could not be established."""


@dataclass(frozen=True, slots=True)
class WriteReceipt:
    sequence: int
    written_ns: int
    synced_ns: int
    accepted_ns: int


def _before(deadline_ns: int) -> int:
    now = time.monotonic_ns()
    if now >= deadline_ns:
        raise TimeoutError('action journal deadline expired')
    return now


def _set_timeout(sock: socket.socket, deadline_ns: int) -> None:
    sock.settimeout((deadline_ns - _before(deadline_ns)) / 1_000_000_000)


def _send(sock: socket.socket, packet: bytes | memoryview, deadline_ns: int) -> None:
    _set_timeout(sock, deadline_ns)
    _before(deadline_ns)
    if sock.send(packet) != len(packet):
        raise JournalError('short action journal packet')


def _receive(sock: socket.socket, size: int) -> bytes:
    packet, _, flags, _ = sock.recvmsg(size)
    if flags & _TRUNCATED or (packet and len(packet) != size):
        raise JournalError('invalid action journal packet')
    return packet


def _validate_deadline(deadline_ns: int) -> int:
    if type(deadline_ns) is not int or not 0 <= deadline_ns < 2**63:
        raise JournalError('invalid action journal deadline')
    return _before(deadline_ns)


def _accept(sock: socket.socket, seq: int, total: int, started_ns: int,
            deadline_ns: int) -> WriteReceipt:
    _set_timeout(sock, deadline_ns)
    packet = _receive(sock, _REPLY.size)
    _before(deadline_ns)
    if not packet:
        raise JournalError('action journal writer closed before a receipt was accepted')
    received_seq, received_total, received_deadline, written_ns, synced_ns = _REPLY.unpack(packet)
    accepted_ns = _before(deadline_ns)
    if ((received_seq, received_total, received_deadline) != (seq, total, deadline_ns)
            or not started_ns <= written_ns <= synced_ns <= accepted_ns):
        raise JournalError('action journal receipt does not match the outstanding request')
    return WriteReceipt(seq, written_ns, synced_ns, accepted_ns)


class DurableJournal:
    """A single-use writer; close it even if open or append fails."""

    def __init__(self, path: Path):
        self._path = path
        self._state = 'new'
        self._socket: socket.socket | None = None
        self._process: subprocess.Popen[bytes] | None = None
        self._last_receipt: WriteReceipt | None = None
        self._total = 0
        self._retirement_error: str | None = None

    @property
    def pid(self) -> int | None:
        return self._process.pid if self._process is not None else None

    @property
    def last_receipt(self) -> WriteReceipt | None:
        return self._last_receipt

    def _disconnect(self) -> None:
        sock, self._socket = self._socket, None
        if sock is not None:
            sock.close()

    @contextmanager
    def _attempt(self, operation: str):
        try:
            yield
        except BaseException as error:
            self._state = 'failed'
            self._disconnect()
            if isinstance(error, TimeoutError):
                raise TimeoutError(f'action journal {operation} deadline expired; receipt not accepted') from None
            if isinstance(error, OSError):
                raise JournalError(f'action journal {operation} I/O failed; receipt not accepted') from error
            raise

    def open(self, deadline_ns: int) -> None:
        if self._state != 'new':
            raise JournalError('action journal is single-use')
        with self._attempt('open'):
            started_ns = _validate_deadline(deadline_ns)
            parent, child = socket.socketpair(type=socket.SOCK_SEQPACKET)
            self._socket = parent
            with child:
                parent.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, _PACKET_BYTES)
                argv = [sys.executable, '-I', '-S', os.path.abspath(__file__),
                        str(child.fileno()), str(deadline_ns), os.fspath(self._path)]
                _before(deadline_ns)
                self._process = subprocess.Popen(
                    argv, env={}, pass_fds=(child.fileno(),), close_fds=True,
                    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                )
            _accept(parent, 0, 0, started_ns, deadline_ns)
            _before(deadline_ns)
            self._state = 'open'

    def append(self, seq: int, row: bytes, deadline_ns: int) -> WriteReceipt:
        if self._state != 'open':
            raise JournalError('action journal cannot accept any further records')
        with self._attempt('append'):
            started_ns = _validate_deadline(deadline_ns)
            expected = self._last_receipt.sequence + 1 if self._last_receipt is not None else 1
            if type(seq) is not int or seq != expected:
                raise JournalError('action journal sequence is not the next position')
            if type(row) is not bytes or not row:
                raise JournalError('action journal row must be nonempty bytes')
            total = self._total + len(row)
            if total > _JOURNAL_BYTES:
                raise JournalError('action journal budget exhausted')
            sock = self._socket
            assert sock is not None
            _send(sock, _REQUEST.pack(seq, len(row), deadline_ns), deadline_ns)
            payload = memoryview(row)
            for offset in range(0, len(payload), _PACKET_BYTES):
                _send(sock, payload[offset:offset + _PACKET_BYTES], deadline_ns)
            receipt = _accept(sock, seq, total, started_ns, deadline_ns)
            _before(deadline_ns)  # Check again after local acceptance, before publishing it.
            self._total = total
            self._last_receipt = receipt
            return receipt

    def _wait(self, process: subprocess.Popen[bytes], deadline_ns: int) -> int | None:
        while True:
            pid, status = os.waitpid(process.pid, os.WNOHANG)
            if pid:
                process.returncode = os.waitstatus_to_exitcode(status)
                self._process = None
                return process.returncode
            left = deadline_ns - time.monotonic_ns()
            if left <= 0:
                return None
            time.sleep(min(left / 1_000_000_000, 0.005))

    def _retire(self, process: subprocess.Popen[bytes], eof_ns: int, reap_ns: int) -> None:
        status = self._wait(process, eof_ns)
        if status is None:
            self._retirement_error = 'action journal writer required forced termination'
            try:
                os.kill(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass  # Only the subsequent wait can establish retirement.
            if self._wait(process, reap_ns) is None:
                self._retirement_error = 'action journal writer not reaped after forced termination'
        elif status and self._retirement_error is None:
            self._retirement_error = f'action journal writer exited with status {status}'

    def _finish_interrupted_close(self, process: subprocess.Popen[bytes], reap_ns: int,
                                  already_failed: bool) -> None:
        # Defer another terminal interrupt only while finishing this child's
        # retirement. Any signal delivered when unmasking cannot replace the first.
        mask = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT})
        try:
            self._disconnect()
            while self._process is not None:
                now = time.monotonic_ns()
                try:
                    if already_failed:
                        self._wait(process, now)
                    else:
                        self._retire(process, now, reap_ns)
                    return
                except KeyboardInterrupt:
                    # With another unmasked thread, Python can still deliver
                    # a process-directed interrupt to this thread.
                    if time.monotonic_ns() >= reap_ns:
                        self._retirement_error = 'action journal writer wait interrupted before reap'
                        return
        finally:
            try:
                signal.pthread_sigmask(signal.SIG_SETMASK, mask)
            except KeyboardInterrupt:
                pass

    def close(self) -> None:
        self._state = 'closed'
        process = self._process
        started_ns = time.monotonic_ns()
        eof_ns = started_ns + _EOF_WAIT_NS
        reap_ns = eof_ns + _KILL_WAIT_NS
        already_failed = self._retirement_error is not None
        try:
            self._disconnect()  # The idle writer retires on ordinary packet EOF.
            if process is not None:
                if already_failed:
                    self._wait(process, started_ns)  # Do not renew a failed retirement.
                else:
                    self._retire(process, eof_ns, reap_ns)
        except KeyboardInterrupt as interrupt:
            if process is not None and self._process is not None:
                try:
                    self._finish_interrupted_close(process, reap_ns, already_failed)
                except OSError:
                    self._retirement_error = 'could not establish action journal writer retirement'
            if self._retirement_error is not None:
                raise interrupt from JournalError(self._retirement_error)
            raise
        except OSError as error:
            self._retirement_error = 'could not establish action journal writer retirement'
            raise JournalError(self._retirement_error) from error
        if self._retirement_error is not None:
            raise JournalError(self._retirement_error)


def _read_row(sock: socket.socket, size: int, deadline_ns: int) -> memoryview:
    row = memoryview(bytearray(size))
    for offset in range(0, size, _PACKET_BYTES):
        chunk = row[offset:offset + _PACKET_BYTES]
        _set_timeout(sock, deadline_ns)
        received, _, flags, _ = sock.recvmsg_into((chunk,))
        if received != len(chunk) or flags & _TRUNCATED:
            raise JournalError('incomplete action journal row')
    return row


def _write_rows(sock: socket.socket, fd: int) -> None:
    expected = 1
    total = 0
    while True:
        sock.settimeout(None)
        request = _receive(sock, _REQUEST.size)
        if not request:
            return
        seq, size, deadline_ns = _REQUEST.unpack(request)
        _validate_deadline(deadline_ns)
        if seq != expected or not 0 < size <= _JOURNAL_BYTES - total:
            raise JournalError('invalid action journal sequence or size')
        row = _read_row(sock, size, deadline_ns)
        while row:
            _before(deadline_ns)
            written = os.write(fd, row)
            if not written:
                raise JournalError('short action journal write')
            total += written
            row = row[written:]
        written_ns = _before(deadline_ns)
        os.fsync(fd)
        synced_ns = _before(deadline_ns)
        _send(sock, _REPLY.pack(seq, total, deadline_ns, written_ns, synced_ns), deadline_ns)
        expected += 1


def _worker(control_fd: int, deadline_ns: int, path: Path) -> None:
    with socket.socket(fileno=control_fd) as sock, ExitStack() as resources:
        _validate_deadline(deadline_ns)
        directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            _before(deadline_ns)
            fd = os.open(path.name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_APPEND,
                         0o600, dir_fd=directory)
            resources.callback(os.close, fd)
            _before(deadline_ns)
            os.fchmod(fd, 0o600)
            written_ns = _before(deadline_ns)
            os.fsync(fd)
            _before(deadline_ns)
            os.fsync(directory)
            synced_ns = _before(deadline_ns)
        finally:
            os.close(directory)
        _send(sock, _REPLY.pack(0, 0, deadline_ns, written_ns, synced_ns), deadline_ns)
        _write_rows(sock, fd)


if __name__ == '__main__':
    try:
        _worker(int(sys.argv[1]), int(sys.argv[2]), Path(sys.argv[3]))
    except (IndexError, OSError, ValueError, JournalError):
        raise SystemExit(1) from None
