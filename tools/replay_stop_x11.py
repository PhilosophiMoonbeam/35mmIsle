"""Exclusive Xvfb observation and input for the authenticated replay-stop seat.

Use from the dedicated, single-threaded owner: Xlib's error handler and the
open-time XAUTHORITY setting are process-global. A supervising process must
bound synchronous Xlib calls and retire the seat if the owner cannot clean up.
"""

from __future__ import annotations

import ctypes as C
import math
import os
import re
import select
import socket
import struct
import time
from collections.abc import Callable, Iterator
from contextlib import contextmanager
from functools import wraps
from pathlib import Path
from typing import NoReturn

from replay_stop_seat import ProcessIdentity, SeatError
from replay_stop_watchdog import guarded_call


_I, _U, _L, _XID, _P = C.c_int, C.c_uint, C.c_long, C.c_ulong, C.c_void_p
_IP, _XP = C.POINTER(_I), C.POINTER(_XID)
_WIDTH, _HEIGHT = 640, 480
_ROOT_SIZE = (800, 600)
_EVENT_LIMIT = 4096
# Keep the normal no-DAMAGE path inside the independent three-second
# watchdog, including the final checked guard and the control acknowledgement.
_CAPTURE_SECONDS = 2.5
_INITIAL_PAINT_SECONDS = 15.0
_MANAGED_WINDOW_SECONDS = 150.0
_MANAGED_WINDOW_POLL_SECONDS = 0.05
_MANAGED_WINDOW_PROBE_RESERVE_SECONDS = 0.025
_TREE_LIMIT = 64
_WM_PROTOCOL_LIMIT = 64
_NONEMPTY = 3
_VIEWABLE = 2
_ZPIXMAP = 2
_ATOM = 4
_CARDINAL = 6
_CLIENT_MESSAGE = 33
_POINTER_ROOT = 1
_REVERT_TO_NONE = 0
_CURRENT_TIME = 0
_TRUE_COLOR = 4
_RGB_MASKS = (0xFF0000, 0x00FF00, 0x0000FF)
_SHAPE_NOTIFY_MASK = 1
_VISIBILITY = 1 << 16
_STRUCTURE = 1 << 17
_SUBSTRUCTURE = 1 << 19
_FOCUS = 1 << 21
_PROPERTY = 1 << 22
_COLORMAP = 1 << 23


class _Visual(C.Structure):
    _fields_ = [
        ("extensions", _P), ("id", _XID), ("kind", _I),
        ("red", _XID), ("green", _XID), ("blue", _XID),
        ("bits_per_rgb", _I), ("map_entries", _I),
    ]


class _Attributes(C.Structure):
    _fields_ = [
        (name, _I) for name in ("x", "y", "width", "height", "border", "depth")
    ] + [
        ("visual", C.POINTER(_Visual)), ("root", _XID), ("kind", _I), ("bit_gravity", _I),
        ("win_gravity", _I), ("backing_store", _I), ("backing_planes", _XID),
        ("backing_pixel", _XID), ("save_under", _I), ("colormap", _XID),
        ("map_installed", _I), ("map_state", _I), ("all_event_masks", _L),
        ("your_event_mask", _L), ("do_not_propagate_mask", _L),
        ("override_redirect", _I), ("screen", _P),
    ]


class _Image(C.Structure):
    # Public XImage prefix; the methods table is not accessed.
    _fields_ = [
        ("width", _I), ("height", _I), ("xoffset", _I), ("format", _I), ("data", _P),
        ("byte_order", _I), ("bitmap_unit", _I), ("bitmap_bit_order", _I),
        ("bitmap_pad", _I), ("depth", _I), ("stride", _I), ("bpp", _I),
        ("red", _XID), ("green", _XID), ("blue", _XID),
    ]


class _Client(C.Structure):
    _fields_ = [("base", _XID), ("mask", _XID)]


class _ClientSpec(C.Structure):
    _fields_ = [("client", _XID), ("mask", _U)]


class _ClientValue(C.Structure):
    _fields_ = [("spec", _ClientSpec), ("length", _L), ("value", _P)]


class _Rectangle(C.Structure):
    _fields_ = [("x", C.c_short), ("y", C.c_short),
                ("width", C.c_ushort), ("height", C.c_ushort)]


class _EventHeader(C.Structure):
    _fields_ = [("type", _I), ("serial", _XID), ("synthetic", _I), ("display", _P)]


class _DamageEvent(_EventHeader):
    _fields_ = [("drawable", _XID), ("damage", _XID), ("level", _I), ("more", _I),
                ("timestamp", _XID), ("area", _Rectangle), ("geometry", _Rectangle)]


class _PropertyEvent(_EventHeader):
    _fields_ = [("window", _XID), ("atom", _XID)]


class _VisibilityEvent(_EventHeader):
    _fields_ = [("window", _XID), ("state", _I)]


class _ShapeEvent(_EventHeader):
    # Only the changed window and shape kind are used.
    _fields_ = [("window", _XID), ("kind", _I)]


class _DestroyEvent(_EventHeader):
    _fields_ = [("event", _XID), ("window", _XID)]


class _MappingEvent(_EventHeader):
    _fields_ = [("window", _XID), ("request", _I), ("first", _I), ("count", _I)]


class _ClientMessageData(C.Union):
    _fields_ = [("b", C.c_char * 20), ("s", C.c_short * 10), ("l", _L * 5)]


class _ClientMessageEvent(_EventHeader):
    _fields_ = [("window", _XID), ("message_type", _XID), ("format", _I),
                ("data", _ClientMessageData)]


class _Event(C.Union):
    _fields_ = [("header", _EventHeader), ("damage", _DamageEvent),
                ("property", _PropertyEvent), ("visibility", _VisibilityEvent),
                ("shape", _ShapeEvent), ("destroy", _DestroyEvent),
                ("mapping", _MappingEvent), ("client_message", _ClientMessageEvent),
                ("pad", _L * 24)]


class _Error(C.Structure):
    _fields_ = [("type", _I), ("display", _P), ("resource", _XID), ("serial", _XID),
                ("code", C.c_ubyte), ("request", C.c_ubyte), ("minor", C.c_ubyte)]


class _Keyboard(C.Structure):
    _fields_ = [("click", _I), ("bell", _I), ("pitch", _U), ("duration", _U),
                ("led", _XID), ("repeat", _I), ("auto_repeats", C.c_char * 32)]


class _Color(C.Structure):
    _fields_ = [("pixel", _XID), ("red", C.c_ushort), ("green", C.c_ushort),
                ("blue", C.c_ushort), ("flags", C.c_ubyte), ("pad", C.c_ubyte)]


class _Modifiers(C.Structure):
    _fields_ = [("width", _I), ("keys", C.POINTER(C.c_ubyte))]


_ERROR_HANDLER = C.CFUNCTYPE(_I, _P, C.POINTER(_Error))
_IMAGE_P = C.POINTER(_Image)
_CLIENT_P = C.POINTER(_Client)
_VALUE_P = C.POINTER(_ClientValue)


def _library(name: str, signatures: tuple) -> C.CDLL:
    # Prototypes are from the public Xlib/Xutil, XRes, Xdamage, XTest and Shape headers.
    try:
        library = C.CDLL(name)
        for symbol, result, *args in signatures:
            function = getattr(library, symbol)
            function.restype = result
            function.argtypes = args
    except (OSError, AttributeError) as exc:
        raise SeatError(f"required X11 ABI unavailable: {name}") from exc
    return library


def _supervised(*, cleanup=False):
    def decorate(method):
        @wraps(method)
        def invoke(*args, **kwargs):
            with guarded_call(cleanup=cleanup):
                return method(*args, **kwargs)
        return invoke
    return decorate


class Observer:
    """Bind one direct, visible, focused target window to the exact live seat.

    With window management enabled, a monotonic deadline lets admission wait
    for a missing viewable target window without holding the X server grab.
    """

    def __init__(self, display: str, authority: Path, server: ProcessIdentity,
                 target: ProcessIdentity, audit: Callable[[dict[int, int]], None],
                 *, target_connections: int = 1, manage_window: bool = False,
                 managed_window_deadline: float | None = None):
        if re.fullmatch(r":[0-9]{1,5}(?:\.0)?", display) is None:
            raise SeatError("replay-stop requires an explicit local display on screen zero")
        if len({os.getpid(), server.pid, target.pid}) != 3:
            raise SeatError("X server, observer, and target must be separate processes")
        if type(target_connections) is not int or target_connections not in (1, 2):
            raise SeatError("X11 target connection count must be prospectively pinned to one or two")
        if type(manage_window) is not bool:
            raise SeatError("X11 window management requires an explicit boolean")
        if managed_window_deadline is not None:
            if not manage_window:
                raise SeatError("X11 managed window deadline requires window management")
            if (type(managed_window_deadline) not in (int, float)
                    or not -math.inf < managed_window_deadline <= time.monotonic() + _MANAGED_WINDOW_SECONDS):
                raise SeatError("X11 managed window deadline must be finite and at most 150 seconds away")
        self._target_connections = target_connections
        self._manage_window = manage_window
        self._managed_window_deadline = managed_window_deadline
        self._close_requested = False
        self._close_advertisement: tuple[int, int, tuple[int, ...]] | None = None
        self._display = display.encode("ascii")
        self._authority = authority
        self._server = server
        self._target = target
        self._audit = audit
        self._dpy = None
        self._closed = False
        self._loss = None
        self._error = None
        self._repeat_before = None
        self._armed_serial = None
        self._initial_paint_attempted = False
        self._initial_damage_counts: dict[str, int] | None = None
        self._fresh = False
        self._remaining_events = _EVENT_LIMIT
        self._owned: dict[int, None] = {}  # Acquisition order, including unconfirmed downs.
        self._resolved: set[int] = set()
        self._mapping_serial = None
        self._handler = _ERROR_HANDLER(self._record_error)

    def _load(self) -> None:
        self._x = _library("libX11.so.6", (
            ("XOpenDisplay", _P, C.c_char_p), ("XCloseDisplay", _I, _P),
            ("XConnectionNumber", _I, _P), ("XSetErrorHandler", _ERROR_HANDLER, _ERROR_HANDLER),
            ("XScreenCount", _I, _P), ("XDefaultRootWindow", _XID, _P),
            ("XGrabServer", _I, _P), ("XUngrabServer", _I, _P), ("XSync", _I, _P, _I),
            ("XFlush", _I, _P), ("XNextRequest", _XID, _P),
            ("XEventsQueued", _I, _P, _I), ("XNextEvent", _I, _P, C.POINTER(_Event)),
            ("XGetWindowAttributes", _I, _P, _XID, C.POINTER(_Attributes)),
            ("XQueryTree", _I, _P, _XID, _XP, _XP, C.POINTER(_XP), C.POINTER(_U)),
            ("XSelectInput", _I, _P, _XID, _L), ("XGetInputFocus", _I, _P, _XP, _IP),
            ("XSetInputFocus", _I, _P, _XID, _I, _XID),
            ("XSendEvent", _I, _P, _XID, _I, _L, C.POINTER(_Event)),
            ("XInternAtom", _XID, _P, C.c_char_p, _I),
            ("XGetWindowProperty", _I, _P, _XID, _XID, _L, _L, _I, _XID,
             _XP, _IP, _XP, _XP, C.POINTER(_P)),
            ("XGetImage", _IMAGE_P, _P, _XID, _I, _I, _U, _U, _XID, _I),
            ("XDestroyImage", _I, _IMAGE_P), ("XFree", _I, _P),
            ("XQueryColors", _I, _P, _XID, C.POINTER(_Color), _I),
            ("XQueryKeymap", _I, _P, C.POINTER(C.c_ubyte)),
            ("XKeysymToKeycode", C.c_ubyte, _P, _XID),
            ("XDisplayKeycodes", _I, _P, _IP, _IP),
            ("XGetKeyboardMapping", _XP, _P, C.c_ubyte, _I, _IP),
            ("XGetModifierMapping", C.POINTER(_Modifiers), _P),
            ("XFreeModifiermap", _I, C.POINTER(_Modifiers)),
            ("XGetKeyboardControl", _I, _P, C.POINTER(_Keyboard)),
            ("XAutoRepeatOff", _I, _P), ("XAutoRepeatOn", _I, _P),
        ))
        self._res = _library("libXRes.so.1", (
            ("XResQueryVersion", _I, _P, _IP, _IP),
            ("XResQueryClients", _I, _P, _IP, C.POINTER(_CLIENT_P)),
            ("XResQueryClientIds", _I, _P, _L, C.POINTER(_ClientSpec),
             C.POINTER(_L), C.POINTER(_VALUE_P)),
            ("XResGetClientPid", _I, _VALUE_P),
            ("XResClientIdsDestroy", None, _L, _VALUE_P),
        ))
        self._damage_lib = _library("libXdamage.so.1", (
            ("XDamageQueryExtension", _I, _P, _IP, _IP),
            ("XDamageQueryVersion", _I, _P, _IP, _IP),
            ("XDamageCreate", _XID, _P, _XID, _I),
            ("XDamageSubtract", None, _P, _XID, _XID, _XID),
        ))
        self._shape = _library("libXext.so.6", (
            ("XShapeQueryExtension", _I, _P, _IP, _IP),
            ("XShapeQueryExtents", _I, _P, _XID, _IP, _IP, _IP, C.POINTER(_U), C.POINTER(_U),
             _IP, _IP, _IP, C.POINTER(_U), C.POINTER(_U)),
            ("XShapeSelectInput", None, _P, _XID, _XID),
        ))
        self._test = _library("libXtst.so.6", (
            ("XTestQueryExtension", _I, _P, _IP, _IP, _IP, _IP),
            ("XTestFakeKeyEvent", _I, _P, _U, _I, _XID),
        ))

    def __enter__(self) -> Observer:
        if self._closed or self._dpy:
            raise SeatError("X11 observer is single-use")
        deadline = self._managed_window_deadline
        try:
            if deadline is not None and time.monotonic() >= deadline:
                raise SeatError("X11 managed window deadline expired before admission")
            # Preserve the single combined open-and-bind guard for immediate admission.
            with guarded_call(deadline=deadline):
                self._open()
                with self._grab():
                    self._clients = self._census()
                    if self._x.XScreenCount(self._dpy) != 1:
                        raise SeatError("X11 seat must have exactly one screen")
                    self._root = self._x.XDefaultRootWindow(self._dpy)
                    if not self._root:
                        raise SeatError("missing X11 root")
                    if deadline is None:
                        self._read_pid_atom()
                        window = self._managed_window() if self._manage_window else self._focused_window()
                        if window is None:
                            raise SeatError("X11 window management requires one viewable target root child")
                        self._bind(window)
                        return self
                    if self._probe_managed_window(deadline):
                        return self

            # Leave time for the final synchronous probe under the same deadline.
            now = time.monotonic()
            reserve = min(_MANAGED_WINDOW_PROBE_RESERVE_SECONDS, max(0.0, deadline - now) / 4)
            passive_until = deadline - reserve
            while now < passive_until:
                # No input subscriptions or server grab while waiting for the target.
                time.sleep(min(passive_until - now, _MANAGED_WINDOW_POLL_SECONDS))
                if deadline - time.monotonic() <= reserve / 2:
                    break
                with guarded_call(deadline=deadline):
                    with self._grab():
                        if self._census() != self._clients:
                            raise SeatError("X11 client census changed")
                        if self._probe_managed_window(deadline):
                            return self
                now = time.monotonic()
            remaining = deadline - time.monotonic()
            if remaining > 0:
                time.sleep(remaining)
            raise SeatError("X11 managed window deadline expired with no viewable target root child")
        except BaseException as exc:
            self._closed = True
            if self._dpy:
                try:
                    self.__exit__(type(exc), exc, exc.__traceback__)
                except BaseException as cleanup:
                    exc.add_note(f"X11 cleanup failed: {cleanup}")
            raise

    def _open(self) -> None:
        self._server.check()
        self._target.check()
        self._load()
        old_authority = os.environ.get("XAUTHORITY")
        try:
            os.environ["XAUTHORITY"] = os.fspath(self._authority)
            self._dpy = self._x.XOpenDisplay(self._display)
        finally:
            if old_authority is None:
                os.environ.pop("XAUTHORITY", None)
            else:
                os.environ["XAUTHORITY"] = old_authority
        if not self._dpy:
            raise SeatError("could not open the authenticated X11 seat")
        self._previous_handler = self._x.XSetErrorHandler(self._handler)
        self._fd = self._x.XConnectionNumber(self._dpy)
        with socket.socket(fileno=os.dup(self._fd)) as connection:
            if connection.family != socket.AF_UNIX:
                raise SeatError("X11 seat connection is not UNIX-local")
            peer, _, _ = struct.unpack("3i", connection.getsockopt(
                socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i")))
        if peer != self._server.pid:
            raise SeatError("X11 socket peer is not the owned server")
        self._server.check()
        self._extensions()

    def _probe_managed_window(self, deadline: float) -> bool:
        self._server.check()
        self._target.check()
        self._check_audit()
        window = self._managed_window()
        if window is None:
            self._sync()
            return False
        if time.monotonic() >= deadline:
            raise SeatError("X11 managed window deadline expired before admission")
        self._read_pid_atom()
        self._bind(window)
        return True

    def _read_pid_atom(self) -> None:
        self._pid_atom = self._x.XInternAtom(self._dpy, b"_NET_WM_PID", True)

    def _bind(self, window: int) -> None:
        self._window = window
        self._geometry = self._inspect_window(check_focus=not self._manage_window)
        for colormap in set(self._geometry[4:6]):
            self._check_rgb_ramps(colormap)
        self._target.check()
        self._check_audit()
        self._x.XSelectInput(self._dpy, self._root, _STRUCTURE | _SUBSTRUCTURE | _COLORMAP)
        self._shape.XShapeSelectInput(self._dpy, self._root, _SHAPE_NOTIFY_MASK)
        self._shape.XShapeSelectInput(self._dpy, self._window, _SHAPE_NOTIFY_MASK)
        self._damage = self._damage_lib.XDamageCreate(self._dpy, self._window, _NONEMPTY)
        if not self._damage or self._read_keys():
            raise SeatError("X11 seat needs a damage subscription and an empty keymap")
        self._layout = self._keyboard_layout()
        repeat_before = self._repeat()
        if self._manage_window:
            self._bootstrap_focus()
        # PointerRoot can emit FocusOut on the window under the pointer
        # when we set focus; subscribe after bootstrap, before ungrabbing.
        self._x.XSelectInput(self._dpy, self._window,
                             _STRUCTURE | _SUBSTRUCTURE | _FOCUS | _PROPERTY
                             | _VISIBILITY | _COLORMAP)
        self._repeat_before = repeat_before
        self._x.XAutoRepeatOff(self._dpy)
        self._verify()

    @_supervised(cleanup=True)
    def __exit__(self, exc_type, exc, traceback) -> None:
        self._closed = True
        close = self._close_advertisement if exc_type is None and exc is None else None
        self._close_advertisement = None
        close_was_neutral = self._armed_serial is None and not self._owned
        self._armed_serial = None
        if not self._dpy:
            return
        try:
            if self._repeat_before is not None:
                neutralized = False
                try:
                    self.neutralize(frozenset(self._owned))
                    neutralized = True
                finally:
                    with self._grab(check_errors=False):
                        try:
                            if exc is None and (self._loss is None or close is not None):
                                self._verify()
                        finally:
                            restore = self._x.XAutoRepeatOn if self._repeat_before else self._x.XAutoRepeatOff
                            restore(self._dpy)
                            if self._repeat() != self._repeat_before:
                                raise SeatError("could not restore X11 keyboard repeat")
                            self._sync()
                        if neutralized and close is not None:
                            if not close_was_neutral or self._read_keys():
                                raise SeatError("X11 window close requires an unarmed, neutral seat")
                            if self._close_protocols() != close:
                                raise SeatError("X11 close protocol advertisement changed")
                            self._sync()
                            self._target.check()
                            self._send_window_close(close[0], close[1])
        except (SeatError, OSError) as cleanup:
            if exc is None:
                raise
            exc.add_note(f"X11 cleanup failed: {cleanup}")
        finally:
            try:
                self._x.XCloseDisplay(self._dpy)
            finally:
                self._dpy = None
                if hasattr(self, "_previous_handler"):
                    self._x.XSetErrorHandler(self._previous_handler)

    def _record_error(self, _display: int, error) -> int:
        if self._error is None:
            info = error.contents
            self._error = (info.code, info.request, info.minor)
        return 0

    def _sync(self) -> None:
        self._x.XSync(self._dpy, False)
        if self._error is not None:
            code, request, minor = self._error
            self._error = None
            self._invalidate(f"X error {code} on request {request}.{minor}")

    @contextmanager
    def _grab(self, *, check_errors: bool = True) -> Iterator[None]:
        if not self._dpy:
            raise SeatError("X11 observer is not connected")
        self._server.check()
        self._x.XGrabServer(self._dpy)
        try:
            # Cleanup starts with a reply-bearing request of its own. It must
            # attempt compensation before reporting a pending protocol error.
            if check_errors:
                self._sync()
            yield
        finally:
            self._x.XUngrabServer(self._dpy)
            self._x.XFlush(self._dpy)

    def _invalidate(self, reason: str) -> NoReturn:
        if self._loss is None:
            self._loss = reason
        raise SeatError(self._loss)

    def _extensions(self) -> None:
        event, error, major, minor = _I(), _I(), _I(), _I()
        if (not self._res.XResQueryVersion(self._dpy, C.byref(major), C.byref(minor))
                or (major.value, minor.value) < (1, 2)):
            raise SeatError("XRes 1.2 is required")
        if (not self._damage_lib.XDamageQueryExtension(self._dpy, C.byref(event), C.byref(error))
                or not self._damage_lib.XDamageQueryVersion(self._dpy, C.byref(major), C.byref(minor))
                or major.value != 1):
            raise SeatError("XDamage 1.x is required")
        self._damage_event = event.value  # XDamageNotify is event base + zero.
        if not self._shape.XShapeQueryExtension(self._dpy, C.byref(event), C.byref(error)):
            raise SeatError("X11 SHAPE is required")
        self._shape_event = event.value  # ShapeNotify is event base + zero.
        if (not self._test.XTestQueryExtension(self._dpy, C.byref(event), C.byref(error),
                                               C.byref(major), C.byref(minor))
                or (major.value, minor.value) < (2, 2)):
            raise SeatError("XTEST 2.2 is required")

    def _census(self) -> frozenset[tuple[int, int, int]]:
        """Server meta, one observer connection and the pinned target count."""
        expected = self._target_connections + 1
        count, clients = _I(), _CLIENT_P()
        if not self._res.XResQueryClients(self._dpy, C.byref(count), C.byref(clients)):
            raise SeatError("could not enumerate X11 client ranges")
        try:
            if count.value != expected + 1:
                raise SeatError("unexpected X11 client count")
            ranges = {entry.base: entry.mask for entry in clients[:count.value]}
        finally:
            self._x.XFree(clients)
        if (len(ranges) != expected + 1 or 0 not in ranges or len(set(ranges.values())) != 1
                or not ranges[0] or (ranges[0] + 1) & ranges[0]
                or any(base & mask for base, mask in ranges.items())):
            raise SeatError("unexpected X11 client resource ranges")
        bases = ranges.keys() - {0}
        specs = (_ClientSpec * expected)(*(_ClientSpec(base, 2) for base in bases))
        ids, values = _L(), _VALUE_P()
        # Unlike XResQueryClients, XResQueryClientIds returns Success (zero).
        if self._res.XResQueryClientIds(self._dpy, expected, specs, C.byref(ids), C.byref(values)) != 0:
            raise SeatError("could not resolve X11 LocalClientPID values")
        client_pids = {}
        try:
            if ids.value != expected or not values:
                raise SeatError("missing X11 LocalClientPID values")
            for index in range(ids.value):
                value = values[index]
                base = value.spec.client
                if base not in bases or value.spec.mask != 2 or value.length != 4 or not value.value:
                    raise SeatError("malformed X11 LocalClientPID value")
                pid = self._res.XResGetClientPid(C.byref(value))
                if base in client_pids or pid not in (os.getpid(), self._target.pid):
                    raise SeatError("unexpected or ambiguous X11 client ownership")
                client_pids[base] = pid
        finally:
            self._res.XResClientIdsDestroy(ids.value, values)
        if sum(pid == os.getpid() for pid in client_pids.values()) != 1:
            raise SeatError("unexpected X11 client process count")
        return frozenset((base, ranges[base], pid) for base, pid in client_pids.items())

    def _check_audit(self) -> None:
        # Xorg audit client indices are the high client bits of XRes bases.
        self._audit({base // (mask + 1): pid for base, mask, pid in self._clients})

    def _attributes(self, window: int) -> _Attributes:
        attrs = _Attributes()
        if not self._x.XGetWindowAttributes(self._dpy, window, C.byref(attrs)):
            raise SeatError("could not inspect X11 window attributes")
        return attrs

    def _tree(self, window: int) -> tuple[int, list[int]]:
        root, parent, children, count = _XID(), _XID(), _XP(), _U()
        status = self._x.XQueryTree(self._dpy, window, C.byref(root), C.byref(parent),
                                    C.byref(children), C.byref(count))
        try:
            if not status or root.value != self._root or count.value > _TREE_LIMIT:
                raise SeatError("invalid or excessive X11 window tree")
            return parent.value, children[:count.value] if count.value else []
        finally:
            if children:
                self._x.XFree(children)

    def _target_owns(self, window: int) -> bool:
        return any(pid == self._target.pid and window & ~mask == base
                   for base, mask, pid in self._clients)

    def _input_focus(self) -> int:
        focus, revert = _XID(), _I()
        self._x.XGetInputFocus(self._dpy, C.byref(focus), C.byref(revert))
        return focus.value

    def _focused_window(self) -> int:
        focus = self._input_focus()
        if not self._target_owns(focus):
            raise SeatError("focused X11 window does not belong to the admitted client range")
        return focus

    def _managed_window(self) -> int | None:
        window = None
        for child in self._tree(self._root)[1]:
            if self._target_owns(child) and self._attributes(child).map_state == _VIEWABLE:
                if window is not None:
                    raise SeatError("X11 window management found more than one viewable target root child")
                window = child
        return window

    def _bootstrap_focus(self) -> None:
        # Surface and seat admission are complete, under the same server grab.
        self._sync()
        self._events()
        focus = self._input_focus()
        if focus == self._window:
            return
        if focus not in (0, _POINTER_ROOT, self._root):
            raise SeatError("X11 window management will not take focus from another window")
        self._x.XSetInputFocus(self._dpy, self._window, _REVERT_TO_NONE, _CURRENT_TIME)

    def _check_pid_hint(self) -> None:
        if not self._pid_atom:
            # An atom persists for the life of this no-reset server. Never
            # create the optional atom or query property zero ourselves.
            if self._x.XInternAtom(self._dpy, b"_NET_WM_PID", True):
                raise SeatError("X11 PID atom appeared after admission")
            return
        actual, fmt, count, remaining, data = _XID(), _I(), _XID(), _XID(), _P()
        status = self._x.XGetWindowProperty(self._dpy, self._window, self._pid_atom, 0, 1,
                                           False, 0, C.byref(actual), C.byref(fmt),
                                           C.byref(count), C.byref(remaining), C.byref(data))
        try:
            if status != 0:
                raise SeatError("could not inspect the optional X11 PID property")
            if actual.value and (actual.value != _CARDINAL or fmt.value != 32 or count.value != 1
                                 or remaining.value or not data
                                 or C.cast(data, _XP)[0] != self._target.pid):
                raise SeatError("X11 PID property conflicts with the admitted client")
        finally:
            if data:
                self._x.XFree(data)

    def _check_shape(self, window: int) -> None:
        bounding, bx, by, bw, bh = _I(), _I(), _I(), _U(), _U()
        clip, cx, cy, cw, ch = _I(), _I(), _I(), _U(), _U()
        if not self._shape.XShapeQueryExtents(
                self._dpy, window, C.byref(bounding), C.byref(bx), C.byref(by),
                C.byref(bw), C.byref(bh), C.byref(clip), C.byref(cx), C.byref(cy),
                C.byref(cw), C.byref(ch)):
            raise SeatError("could not inspect X11 bounding and clip shapes")
        if bounding.value or clip.value:
            raise SeatError("X11 root and target require default bounding and clip shapes")

    @staticmethod
    def _true_color(attrs: _Attributes) -> int:
        if attrs.depth != 24 or not attrs.visual or not attrs.colormap:
            raise SeatError("X11 root and target require 24-bit colormaps")
        visual = attrs.visual.contents
        if (visual.kind != _TRUE_COLOR or (visual.red, visual.green, visual.blue) != _RGB_MASKS
                or visual.bits_per_rgb != 8 or visual.map_entries != 256):
            raise SeatError("X11 root and target require compatible RGB888 TrueColor visuals")
        return visual.id

    def _check_rgb_ramps(self, colormap: int) -> None:
        colors = (_Color * 256)()
        for i, color in enumerate(colors):
            color.pixel = (i << 16) | ((i ^ 0x55) << 8) | (i ^ 0xaa)
        if not self._x.XQueryColors(self._dpy, colormap, colors, len(colors)):
            raise SeatError("could not read the X11 TrueColor ramps")
        self._sync()
        for i, color in enumerate(colors):
            if (color.flags != 7 or (color.red, color.green, color.blue)
                    != (i * 257, (i ^ 0x55) * 257, (i ^ 0xaa) * 257)):
                raise SeatError("X11 TrueColor colormap is not canonical RGB888")

    def _inspect_window(self, *, check_focus: bool = True) -> tuple[int, int, int, int, int, int, int]:
        root = self._attributes(self._root)
        if (root.width, root.height) != _ROOT_SIZE or root.map_state != _VIEWABLE or not root.map_installed:
            raise SeatError("unexpected X11 seat root")
        root_visual = self._true_color(root)
        if check_focus and self._focused_window() != self._window:
            raise SeatError("admitted X11 window lost focus")
        parent, children = self._tree(self._window)
        _, siblings = self._tree(self._root)
        attrs = self._attributes(self._window)
        if (parent != self._root or attrs.root != self._root or self._window not in siblings
                or attrs.kind != 1 or attrs.map_state != _VIEWABLE or attrs.border != 0
                or (attrs.width, attrs.height) != (_WIDTH, _HEIGHT)
                or not 0 <= attrs.x <= _ROOT_SIZE[0] - _WIDTH
                or not 0 <= attrs.y <= _ROOT_SIZE[1] - _HEIGHT):
            raise SeatError("admitted X11 window is not a direct, viewable 640x480 surface")
        above = siblings[siblings.index(self._window) + 1:]
        if any(self._attributes(window).map_state == _VIEWABLE for window in (*above, *children)):
            raise SeatError("admitted X11 surface has a viewable sibling above it or a visible child")
        visual = self._true_color(attrs)
        self._check_shape(self._root)
        self._check_shape(self._window)
        self._check_pid_hint()
        return attrs.x, attrs.y, root_visual, visual, root.colormap, attrs.colormap, attrs.map_installed

    def _events(self) -> None:
        arm = self._armed_serial
        damage_counts = self._initial_damage_counts
        count = self._x.XEventsQueued(self._dpy, 0)  # QueuedAlready: do not block.
        limit = self._remaining_events if arm is not None else _EVENT_LIMIT
        if count > limit:
            self._invalidate("X11 event budget exceeded")
        if arm is not None:
            self._remaining_events -= count
        event = _Event()
        for _ in range(count):
            self._x.XNextEvent(self._dpy, C.byref(event))
            head = event.header
            if head.type == self._damage_event:
                if arm is None:
                    result = "prearm"
                elif head.synthetic:
                    result = "synthetic"
                elif head.serial < arm:
                    result = "stale_serial"
                else:
                    damage = event.damage
                    if damage.drawable != self._window or damage.damage != self._damage:
                        result = "foreign_resource"
                    else:
                        area, geometry = damage.area, damage.geometry
                        if (damage.level == _NONEMPTY
                                and geometry.x == self._geometry[0] and geometry.y == self._geometry[1]
                                and geometry.width == _WIDTH and geometry.height == _HEIGHT
                                and area.width and area.height and area.x < _WIDTH and area.y < _HEIGHT
                                and area.x + area.width > 0 and area.y + area.height > 0):
                            self._fresh = True
                            result = "eligible"
                        else:
                            result = "shape_or_extent"
                if damage_counts is not None:
                    if arm is not None:
                        damage_counts["armed"] += 1
                    damage_counts[result] += 1
            elif head.synthetic:
                continue
            elif head.type == self._shape_event:
                shape = event.shape
                if shape.window in (self._root, self._window) and shape.kind in (0, 1):
                    self._invalidate("X11 root or target bounding/clip shape changed")
            elif head.type == 34:  # MappingNotify from the virtual keyboard.
                mapping = event.mapping
                first, last = self._layout[:2]
                # Xvfb's first XTEST key republishes the full virtual-keyboard
                # map. Accept only the exact grabbed request and an unchanged
                # mapping, never asynchronously delivered or partial remaps.
                if (self._mapping_serial != head.serial or mapping.request != 1
                        or mapping.first != first or mapping.count != last - first + 1
                        or self._keyboard_layout() != self._layout):
                    self._invalidate("X11 input mapping changed")
                self._mapping_serial = None
            elif head.type in (10, 18, 19, 21, 22, 24, 26, 32):
                # FocusOut, Unmap, Map, Reparent, Configure, Gravity, Circulate,
                # or Colormap. The selected surface/root is now untrusted,
                # even when a later event restored the same observable state.
                self._invalidate("X11 focus, structure, or input mapping changed")
            elif head.type == 15 and event.visibility.state != 0:  # VisibilityNotify
                self._invalidate("admitted X11 window became obscured")
            elif head.type == 28 and event.property.atom == self._pid_atom:  # PropertyNotify
                self._invalidate("admitted X11 PID property changed")
            elif head.type == 17 and event.destroy.window == self._window:  # DestroyNotify
                self._invalidate("admitted X11 window was destroyed")

    def _verify(self) -> None:
        if self._loss is not None:
            raise SeatError(self._loss)
        try:
            self._sync()
            self._server.check()
            self._target.check()
            if self._census() != self._clients:
                raise SeatError("X11 client census changed")
            self._check_audit()
            if self._inspect_window() != self._geometry:
                raise SeatError("admitted X11 surface moved or changed visual/colormap")
            if self._repeat() != 0:
                raise SeatError("X11 keyboard repeat was re-enabled")
            if self._keyboard_layout() != self._layout:
                raise SeatError("X11 input mapping differs from the admitted layout")
            self._sync()
            self._events()
        except (OSError, SeatError) as exc:
            self._invalidate(str(exc))

    def _close_protocols(self) -> tuple[int, int, tuple[int, ...]]:
        protocols = self._x.XInternAtom(self._dpy, b"WM_PROTOCOLS", True)
        delete = self._x.XInternAtom(self._dpy, b"WM_DELETE_WINDOW", True)
        if not protocols or not delete:
            raise SeatError("admitted X11 window does not advertise WM_DELETE_WINDOW")
        actual, fmt, count, remaining, data = _XID(), _I(), _XID(), _XID(), _P()
        status = self._x.XGetWindowProperty(
            self._dpy, self._window, protocols, 0, _WM_PROTOCOL_LIMIT, False, _ATOM,
            C.byref(actual), C.byref(fmt), C.byref(count), C.byref(remaining), C.byref(data))
        try:
            if status != 0:
                raise SeatError("could not read X11 WM_PROTOCOLS")
            if not actual.value:
                raise SeatError("admitted X11 window does not advertise WM_DELETE_WINDOW")
            if (actual.value != _ATOM or fmt.value != 32 or remaining.value
                    or count.value > _WM_PROTOCOL_LIMIT or not data):
                raise SeatError("invalid or excessive X11 WM_PROTOCOLS property")
            advertised = tuple(C.cast(data, _XP)[:count.value])
            if delete not in advertised:
                raise SeatError("admitted X11 window does not advertise WM_DELETE_WINDOW")
            return protocols, delete, advertised
        finally:
            if data:
                self._x.XFree(data)

    def _send_window_close(self, protocols: int, delete: int) -> None:
        event = _Event()
        message = event.client_message
        message.type = _CLIENT_MESSAGE
        message.display = self._dpy
        message.window = self._window
        message.message_type = protocols
        message.format = 32
        message.data.l[0] = delete
        message.data.l[1] = _CURRENT_TIME
        if not self._x.XSendEvent(self._dpy, self._window, False, 0, C.byref(event)):
            raise SeatError("Xlib rejected the X11 WM_DELETE_WINDOW request")
        self._sync()  # Server-side error check, not a receipt from the target.

    def request_window_close(self) -> None:
        """After operator retirement, queue one advertised close for clean exit.

        The caller must wait for the target separately; sending is not receipt.
        """
        if not self._manage_window or not self._dpy or self._closed:
            raise SeatError("X11 window close requires an active managed observer")
        if self._close_requested:
            self._close_advertisement = None
            raise SeatError("X11 window close may be requested only once")
        self._close_requested = True
        with guarded_call(), self._grab():
            self._verify()
            if self._armed_serial is not None or self._owned or self._read_keys():
                raise SeatError("X11 window close requires an unarmed, neutral seat")
            advertisement = self._close_protocols()
            self._sync()
        self._close_advertisement = advertisement

    @property
    def window(self) -> int:
        """Validated target drawable XID."""
        return self._window

    @property
    def damage(self) -> int:
        """Observer's DAMAGE resource XID."""
        return self._damage

    @property
    def damage_event_type(self) -> int:
        """Core event number assigned to XDamageNotify on this connection."""
        return self._damage_event

    @_supervised()
    def arm(self) -> None:
        """Clear pending DAMAGE under guard; permit one subsequent collect."""
        if self._armed_serial is not None:
            raise SeatError("an X11 capture is already armed")
        with self._grab():
            self._verify()
            self._arm_damage()

    def _arm_damage(self) -> None:
        arm = self._x.XNextRequest(self._dpy)
        self._damage_lib.XDamageSubtract(self._dpy, self._damage, 0, 0)
        self._sync()
        self._events()  # Discard only old damage; process authority events.
        self._fresh = False
        self._remaining_events = _EVENT_LIMIT
        self._armed_serial = arm

    def wait_for_initial_paint(self, timeout: float = _INITIAL_PAINT_SECONDS) -> None:
        """Once on a managed observer, await a post-arm repaint without capturing."""
        if not self._manage_window or not self._dpy or self._closed or self._close_requested:
            raise SeatError("initial paint requires an active managed X11 observer")
        if self._initial_paint_attempted:
            raise SeatError("X11 initial paint may be attempted only once")
        if self._armed_serial is not None or self._owned:
            raise SeatError("X11 initial paint requires an unarmed, neutral seat")
        if not math.isfinite(timeout) or not 0 < timeout <= _INITIAL_PAINT_SECONDS:
            raise SeatError("X11 initial paint timeout must be in (0, 15] seconds")

        self._initial_paint_attempted = True
        deadline = time.monotonic() + timeout
        # Reserve part of the same deadline for a final audit on quiet seats.
        passive_until = deadline - min(0.25, timeout / 4)
        counts = dict.fromkeys(("prearm", "armed", "synthetic", "stale_serial",
                                "foreign_resource", "shape_or_extent", "eligible"), 0)
        self._initial_damage_counts = counts
        try:
            with guarded_call(deadline=deadline), self._grab():
                self._verify_initial_paint_seat()
                self._arm_damage()
                self._events()
            while not self._fresh:
                if not self._remaining_events:
                    self._invalidate("X11 initial paint event budget exhausted")
                left = passive_until - time.monotonic()
                # The passive wait is not a synchronous Xlib operation.
                if left <= 0 or not select.select([self._fd], [], [], left)[0]:
                    break
                with guarded_call(deadline=deadline):
                    self._x.XEventsQueued(self._dpy, 1)  # QueuedAfterReading.
                    self._events()

            with guarded_call(deadline=deadline), self._grab():
                self._verify_initial_paint_seat()
            if not self._fresh or time.monotonic() >= deadline:
                raise TimeoutError
        except TimeoutError:
            self._loss = (
                "no verified fresh X11 target damage before initial paint deadline; XDamage "
                + " ".join(f"{name}={value}" for name, value in counts.items())
            )
            raise TimeoutError(self._loss) from None
        except OSError as exc:
            self._invalidate(f"X11 observation I/O failed: {exc}")
        finally:
            self._initial_damage_counts = None
            self._armed_serial = None
            self._fresh = False

    def _verify_initial_paint_seat(self) -> None:
        self._verify()
        if self._read_keys():
            self._invalidate("X11 initial paint requires an unarmed, neutral seat")

    @staticmethod
    def _validate_timeout(timeout: float) -> None:
        if not math.isfinite(timeout) or not 0 < timeout <= _CAPTURE_SECONDS:
            raise SeatError("X11 capture timeout must be in (0, 2.5] seconds")

    @_supervised()
    def capture(self, timeout: float = _CAPTURE_SECONDS) -> bytes:
        """Arm and collect one new root-visible RGB888 image."""
        self._validate_timeout(timeout)
        self.arm()
        return self.collect(timeout)

    @_supervised()
    def collect(self, timeout: float = _CAPTURE_SECONDS) -> bytes:
        """Consume the arm and read row-major RGB888 after post-arm DAMAGE.

        An identical-pixel repaint qualifies; a changed framebuffer without
        target DAMAGE does not. DAMAGE is not a Native frame receipt.
        """
        if self._armed_serial is None:
            raise SeatError("no X11 capture is armed")
        try:
            self._validate_timeout(timeout)
            return self._collect(time.monotonic() + timeout)
        except TimeoutError:
            raise
        except OSError as exc:
            self._invalidate(f"X11 observation I/O failed: {exc}")
        finally:
            self._armed_serial = None
            self._fresh = False

    def _collect(self, deadline: float) -> bytes:
        while time.monotonic() < deadline:
            self._events()
            if self._fresh:
                image = None
                try:
                    with self._grab():
                        self._verify()
                        x, y, *_ = self._geometry
                        image = self._x.XGetImage(self._dpy, self._root, x, y, _WIDTH, _HEIGHT,
                                                  _XID(-1).value, _ZPIXMAP)
                        self._verify()
                    if not image:
                        self._invalidate("could not read the X11 root image")
                    pixels = self._rgb(image.contents)
                    if time.monotonic() > deadline:
                        raise TimeoutError("fresh X11 image exceeded the capture deadline")
                    return pixels
                finally:
                    if image:
                        self._x.XDestroyImage(image)
            if not self._remaining_events:
                self._invalidate("X11 capture event budget exhausted")
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self._fd], [], [], left)[0]:
                break
            self._x.XEventsQueued(self._dpy, 1)  # QueuedAfterReading: socket is readable.
        # Timed-out captures still check for loss and unaudited transient clients.
        with self._grab():
            self._verify()
        raise TimeoutError("no fresh X11 target damage before capture deadline")

    def _rgb(self, image: _Image) -> bytes:
        if ((image.width, image.height, image.xoffset, image.format, image.depth,
             image.bpp, image.stride, image.red, image.green, image.blue)
                != (_WIDTH, _HEIGHT, 0, _ZPIXMAP, 24, 32, _WIDTH * 4, *_RGB_MASKS)
                or image.byte_order not in (0, 1) or not image.data):
            self._invalidate("unexpected Xvfb ZPixmap layout")
        raw = (C.c_ubyte * (image.stride * _HEIGHT)).from_address(image.data)
        source = memoryview(raw).cast("B")
        rgb = bytearray(_WIDTH * _HEIGHT * 3)
        offsets = (2, 1, 0) if image.byte_order == 0 else (1, 2, 3)
        for channel, offset in enumerate(offsets):
            rgb[channel::3] = source[offset::4]
        return bytes(rgb)

    def _read_keys(self) -> frozenset[int]:
        bitmap = (C.c_ubyte * 32)()
        if not self._x.XQueryKeymap(self._dpy, bitmap):
            raise SeatError("could not read the X11 keymap")
        return frozenset(byte * 8 + bit for byte, mask in enumerate(bitmap) if mask
                         for bit in range(8) if mask & (1 << bit))

    def _keyboard_layout(self) -> tuple[int, int, int, tuple[int, ...], tuple[int, ...]]:
        first, last, width = _I(), _I(), _I()
        self._x.XDisplayKeycodes(self._dpy, C.byref(first), C.byref(last))
        if not 8 <= first.value <= last.value <= 255:
            raise SeatError("invalid X11 keycode extent")
        count = last.value - first.value + 1
        keys = self._x.XGetKeyboardMapping(self._dpy, first.value, count, C.byref(width))
        try:
            if not keys or not 0 < width.value <= 64:
                raise SeatError("invalid X11 keysym mapping")
            symbols = tuple(keys[:count * width.value])
        finally:
            if keys:
                self._x.XFree(keys)
        modifiers = self._x.XGetModifierMapping(self._dpy)
        if not modifiers:
            raise SeatError("missing X11 modifier mapping")
        try:
            mod = modifiers.contents
            if not 0 < mod.width <= 32 or not mod.keys:
                raise SeatError("invalid X11 modifier mapping")
            return first.value, last.value, width.value, symbols, tuple(mod.keys[:8 * mod.width])
        finally:
            self._x.XFreeModifiermap(modifiers)

    def _repeat(self) -> int:
        state = _Keyboard()
        if not self._x.XGetKeyboardControl(self._dpy, C.byref(state)) or state.repeat not in (0, 1):
            raise SeatError("could not read X11 keyboard repeat")
        return state.repeat

    @_supervised()
    def keymap(self) -> frozenset[int]:
        with self._grab():
            self._verify()
            return self._read_keys()

    @_supervised()
    def keycode(self, keysym: int) -> int:
        with self._grab():
            self._verify()
            code = self._x.XKeysymToKeycode(self._dpy, keysym)
            if not 8 <= code <= 255:
                raise SeatError("keysym has no X11 keycode on this seat")
            self._resolved.add(code)
            return code

    @_supervised()
    def transition(self, keycode: int, down: bool, expected_held: frozenset[int],
                   *, deadline: float | None = None) -> None:
        """Apply a caller-gated key transition against the complete prior keymap."""
        with self._grab():
            self._verify()
            if keycode not in self._resolved or down == (keycode in expected_held):
                raise SeatError("unauthorized or redundant X11 key transition")
            if self._owned.keys() != expected_held or self._read_keys() != expected_held:
                self._invalidate("X11 keymap differs from the expected held keys")
            after = expected_held | {keycode} if down else expected_held - {keycode}
            if deadline is not None and time.monotonic() >= deadline:
                self._invalidate("XTEST transition deadline expired before input")
            if down:
                self._owned[keycode] = None  # Keep uncertain downs owned until verified.
            self._mapping_serial = self._x.XNextRequest(self._dpy)
            try:
                if not self._test.XTestFakeKeyEvent(self._dpy, keycode, down, 0):
                    self._invalidate("XTEST rejected the key transition")
                self._sync()
                if self._read_keys() != after:
                    self._invalidate("X11 keymap did not match the commanded transition")
                self._verify()
                if not down:
                    del self._owned[keycode]
            finally:
                self._mapping_serial = None

    @_supervised(cleanup=True)
    def neutralize(self, owned: frozenset[int]) -> None:
        """Release owned keys in reverse acquisition order, even after focus loss."""
        if any(not 8 <= key <= 255 for key in owned):
            raise SeatError("invalid X11 cleanup keycode")
        with self._grab(check_errors=False):
            held = self._read_keys()
            for key in reversed(self._owned):
                if key not in held or key not in owned:
                    continue
                if not self._test.XTestFakeKeyEvent(self._dpy, key, False, 0):
                    self._invalidate("XTEST rejected an owned key release")
            self._sync()
            remaining = self._read_keys()
            if remaining:
                for key in self._owned.keys() - remaining:
                    del self._owned[key]
                self._invalidate("X11 keymap is not neutral after releasing owned keys")
            self._owned.clear()
