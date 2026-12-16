"""Manual input gate for one independently owned replay-stop observer.

The caller must service poll_idle() and supervise blocking observer calls. This
class starts no watchdog: it cannot release keys while its caller or an Xlib
call is stalled. An owner must enforce the three-second call limit separately
and retire the seat if neutralization cannot be verified. Use the operator
inside the observer's own context so it can clean up before the observer exits.
"""

from __future__ import annotations

from collections.abc import Mapping
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import threading
import time


_CALL_SECONDS = 2.5
_IDLE_SECONDS = 300.0
_MAX_IDS = 1024
_JOURNAL_BYTES = 512 * 1024


class OperatorError(RuntimeError):
    pass


class _Refused(OperatorError):
    pass


class _NoInput(OperatorError):
    """A verified, neutral refusal; no input request reached the display."""


class Operator:
    """One journal, one thread, and command IDs 1 through 1024 in order.

    Only the latest accepted capture can authorize a keydown; keyup needs
    ownership of the physical key instead. An arm may only be collected, not
    replaced or interleaved with input. A stale or idle keydown consumes its
    command ID without injecting input only if neutrality is still verified.
    Other refusals are terminal; releases then belong to close.
    """

    def __init__(self, observer, path: Path, keysyms: Mapping[str, int]):
        self._observer = observer
        self._path = path
        self._keysyms = dict(keysyms)
        if not 0 < len(self._keysyms) <= 248 or any(
            type(key) is not str or not 0 < len(key) <= 64
            or type(sym) is not int or not 0 < sym <= 0xffffffff
            for key, sym in self._keysyms.items()
        ):
            raise OperatorError('invalid approved keysym map')
        self._thread = threading.current_thread()
        self._busy = False
        self._state = 'new'
        self._fd = None
        self._journal_failed = False
        self._seq = 0
        self._bytes_written = 0
        self._last_activity = 0.0
        self._capture_id = 0
        self._next_command = 1
        self._idle = False
        self._armed = False
        self._arm_expired = False
        self._held = frozenset()
        self._uncertain = frozenset()
        self._cleanup_error = None

    @contextmanager
    def _serial(self):
        if threading.current_thread() is not self._thread or self._busy:
            raise OperatorError('operator requires its original thread and no concurrent operations')
        self._busy = True
        try:
            yield
        finally:
            self._busy = False

    def _record(self, event, *, uncertain=None, **fields):
        fd = self._fd
        if fd is None or self._journal_failed:
            raise OperatorError('journal cannot accept any further records')
        try:
            self._seq += 1
            row = {
                'seq': self._seq, 'monotonic_ns': time.monotonic_ns(), 'event': event,
                'held': sorted(self._held),
                'uncertain': sorted(self._uncertain if uncertain is None else uncertain),
                **fields,
            }
            data = memoryview((json.dumps(row, separators=(',', ':')) + '\n').encode('ascii'))
            if self._bytes_written + len(data) > _JOURNAL_BYTES:
                raise OperatorError('action journal budget exhausted')
            while data:
                size = os.write(fd, data)
                if not size:
                    raise OperatorError('short journal write')
                self._bytes_written += size
                data = data[size:]
            os.fsync(fd)
        except BaseException:
            self._journal_failed = True
            raise

    def _open_journal(self):
        directory = os.open(self._path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            self._fd = os.open(self._path.name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_APPEND,
                               0o600, dir_fd=directory)
            os.fchmod(self._fd, 0o600)
            os.fsync(self._fd)
            os.fsync(directory)
        except BaseException:
            self._journal_failed = True
            raise
        finally:
            os.close(directory)

    def _close_journal(self):
        fd, self._fd = self._fd, None
        if fd is not None:
            os.close(fd)

    def _failure(self, action, error, **fields):
        self._state = 'failed'
        if self._fd is not None and not self._journal_failed and self._cleanup_error is None:
            refused = isinstance(error, _Refused)
            self._record('refused' if refused else 'failed', action=action,
                         reason=str(error) if refused else type(error).__name__, **fields)

    def __enter__(self):
        with self._serial():
            if self._state != 'new':
                raise OperatorError('operator is single-use')
            try:
                self._open_journal()
                if self._observer.keymap():
                    raise _Refused('operator requires an initially empty physical keymap')
                self._codes = {key: self._observer.keycode(sym) for key, sym in self._keysyms.items()}
                if (any(type(code) is not int or not 8 <= code <= 255 for code in self._codes.values())
                        or len(set(self._codes.values())) != len(self._codes)):
                    raise _Refused('approved keysyms must map to distinct physical keycodes')
                self._record('opened', keysyms=self._keysyms, keycodes=self._codes)
                self._last_activity = time.monotonic()
                self._state = 'active'
            except BaseException as error:
                try:
                    self._failure('open', error)
                finally:
                    if self._fd is not None:
                        self._close_journal()
                raise
            return self

    def __exit__(self, *_):
        self.close()

    @contextmanager
    def _active(self, action, **fields):
        with self._serial():
            if self._state != 'active':
                raise OperatorError('operator is not active')
            try:
                yield
            except _NoInput:
                raise
            except BaseException as error:
                self._failure(action, error, **fields)
                raise

    def _idle_due(self):
        return not self._idle and time.monotonic() - self._last_activity >= _IDLE_SECONDS

    def _neutralize(self, reason):
        owned = self._held | self._uncertain
        self._uncertain = owned
        journal_error = None
        try:
            self._record('neutralize_intent', reason=reason)
        except BaseException as error:
            # Never let a full or failed journal prevent releasing owned keys.
            journal_error = error
        try:
            self._observer.neutralize(owned)
        except BaseException as error:
            self._cleanup_error = (f'{reason} cleanup failed; unresolved keycodes: '
                                   f'{sorted(self._held | self._uncertain)}')
            if not self._journal_failed:
                try:
                    self._record('cleanup_failed', reason=reason, error=type(error).__name__)
                except BaseException as record_error:
                    raise OperatorError(self._cleanup_error + '; failure record not durable') from record_error
            raise OperatorError(self._cleanup_error) from error
        self._held = self._uncertain = frozenset()
        if journal_error is not None:
            raise OperatorError(f'{reason} neutralized, but the journal is not durable') from journal_error
        self._record('neutralized', reason=reason)

    def _poll_idle(self):
        if self._idle_due():
            self._idle = True
            self._arm_expired = self._armed
            self._neutralize('idle')
        return self._idle

    def poll_idle(self) -> bool:
        """Service expiry; return whether neutralized and still awaiting a fresh capture."""
        with self._active('poll_idle'):
            return self._poll_idle()

    def _arm(self):
        if self._armed:
            raise _Refused('capture is already armed')
        if self._capture_id >= _MAX_IDS:
            raise _Refused('capture budget exhausted')
        self._poll_idle()
        self._observer.arm()
        self._armed = True
        self._record('armed', capture_id=self._capture_id + 1)

    def arm(self):
        """Arm one genuine capture without waiting for the painter."""
        with self._active('arm'):
            self._arm()

    @staticmethod
    def _validate_timeout(timeout):
        if type(timeout) not in (int, float) or not 0 < timeout <= _CALL_SECONDS:
            raise _Refused('capture timeout must be in (0, 2.5] seconds')

    def _collect(self, timeout):
        if not self._armed:
            raise _Refused('no capture is armed')
        if self._arm_expired or self._idle_due():
            raise _Refused('armed capture crossed idle expiry; frame not accepted')
        pixels = self._observer.collect(timeout)
        if type(pixels) is not bytes or not pixels:
            raise _Refused('observer returned no frame bytes')
        capture_id = self._capture_id + 1
        digest = hashlib.sha256(pixels).hexdigest()
        if self._idle_due():
            raise _Refused('idle expired during capture; frame not accepted')
        self._record('capture', capture_id=capture_id, sha256=digest, size=len(pixels))
        self._capture_id = capture_id
        self._armed = self._idle = False
        self._last_activity = time.monotonic()
        return capture_id, pixels

    def collect(self, timeout: float = _CALL_SECONDS) -> tuple[int, bytes]:
        with self._active('collect'):
            self._validate_timeout(timeout)
            return self._collect(timeout)

    def capture(self, timeout: float = _CALL_SECONDS) -> tuple[int, bytes]:
        with self._active('capture'):
            self._validate_timeout(timeout)
            self._arm()
            return self._collect(timeout)

    def keydown(self, command_id: int, capture_id: int, key: str, *, deadline: float | None = None):
        self._transition(command_id, capture_id, key, down=True, deadline=deadline)

    def keyup(self, command_id: int, key: str):
        self._transition(command_id, None, key, down=False, deadline=None)

    def _transition(self, command_id, capture_id, key, *, down, deadline):
        event = 'keydown' if down else 'keyup'
        fields = {}
        if type(command_id) is int and 1 <= command_id <= _MAX_IDS:
            fields['command_id'] = command_id
        if type(capture_id) is int and 1 <= capture_id <= _MAX_IDS:
            fields['capture_id'] = capture_id
        if type(key) is str and key in self._keysyms:
            fields['key'] = key
        with self._active(event, **fields):
            if fields.get('command_id') != self._next_command:
                raise _Refused('command ID is outside the next position of the fixed sequence')
            if self._armed:
                raise _Refused('input cannot interleave with an armed capture')
            if 'key' not in fields:
                raise _Refused('key is outside the approved mapping')
            if down and 'capture_id' not in fields:
                raise _Refused('invalid capture ID')
            idle = self._poll_idle()
            if down and (idle or not self._capture_id or fields.get('capture_id') != self._capture_id):
                if self._held or self._uncertain or self._observer.keymap():
                    raise _Refused('cannot establish neutral refusal')
                reason = 'idle_requires_fresh_capture' if idle else 'stale_capture'
                self._record('no_input', action=event, reason=reason, **fields)
                self._next_command += 1
                raise _NoInput(reason)
            code = self._codes[key]
            if (code in self._held) == down:
                raise _Refused('physical key is already held' if down else 'physical key is not owned')
            if self._observer.keycode(self._keysyms[key]) != code:
                raise _Refused('approved physical mapping changed')
            pending = frozenset((code,))
            if self._idle_due():
                raise _Refused('idle expired before input intent')
            self._record('intent', action=event, keycode=code, uncertain=pending, **fields)
            if self._idle_due():
                raise _Refused('idle expired before input; no transition attempted')
            self._next_command += 1
            self._uncertain = pending
            self._observer.transition(code, down, self._held, deadline=deadline)
            self._held = self._held | pending if down else self._held - pending
            self._uncertain = frozenset()
            self._record('observed', action=event, keycode=code, **fields)
            self._last_activity = time.monotonic()

    def close(self):
        with self._serial():
            self._state = 'closed'
            try:
                if self._cleanup_error is not None:
                    raise OperatorError(self._cleanup_error)
                if self._fd is not None:
                    self._neutralize('close')
            finally:
                if self._fd is not None:
                    self._close_journal()
