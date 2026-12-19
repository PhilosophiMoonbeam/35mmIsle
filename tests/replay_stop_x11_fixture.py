#!/usr/bin/env python3
"""Standalone ROMless painter/input receiver for an owned Xvfb seat.

Start `painter [--no-pid] [--startup-unfocused] [--advertise-close]` or
`peer [--fake-pid PID]` with the seat's DISPLAY and XAUTHORITY. The peer has no
window unless given the spoofed PID hint. The painter can skip startup focus
and independently advertise WM_DELETE_WINDOW. After an XSync barrier the client
emits READY <decimal XID> (0 for no window).
`painter --semantic-choice` repaints its current palette about every 50 ms and
switches from the first to the second only on a real lowercase `a` key press.
`painter --zoom-shutter` also repaints about every 50 ms: real `z` down changes
the first palette to the third, `x` down during that hold changes it to the
second, and `z` up restores the first. Both modes accept only READ and EOF.

Send one newline-terminated ASCII command at a time (128 bytes max):
  REPAINT / CHANGE              redraw the current / switch to the other pattern
  DELAY_REPAINT <ms>            switch after a bounded first-paint delay (1–5000 ms)
  FOCUS / BLUR                  focus the painter / transfer focus to the root
  MAP / UNMAP                   map / unmap without implicitly drawing or focusing
  OVERLAY / UNOCCLUDE           cover / uncover part of the painter with a sibling
  SHAPE / UNSHAPE               set half-width bounding shape / restore the default
  REMAP                         change Escape's server keymap row to a function key
  CLONE                         open and close one actual same-PID X11 connection
  FOREIGN DOWN|UP <keycode>     send one fixture-owned XTEST key transition
  PID <decimal PID>             replace the painter's optional PID hint
  SYNTH <mailbox> <XID> <damage> <type> [ms]
                                send the mailbox owner a synthetic DamageNotify
                                for the painter XID, optionally delayed (1–5000 ms)
  READ / READ_TIME              consume one server event: KEY +code, KEY -code,
                                WM_CLOSE for WM_DELETE_WINDOW, or EMPTY.
                                READ_TIME includes the key event's server time
  WITHDRAW_CLOSE                delete the opted-in window's WM_PROTOCOLS property
  REPEAT                        return REPEAT 0 or REPEAT 1 from the server
  CLOSE                         close the connection, then ACK and exit
Other successful mutations return ACK after XSync. The peer accepts only CLOSE.
EOF also closes the connection and exits, without a reply. ERROR <status> is
terminal; no request text, auth data or image data is printed.
"""

import ctypes as C
import os
import re
import sys
import time
from collections import deque
from contextlib import closing
from select import select


_WIDTH, _HEIGHT = 640, 480
_X, _Y = 80, 60
_PALETTES = (
    (0xD42351, 0x34B27A, 0x426BD9, 0xF4C04C),
    (0x16454C, 0xEF7656, 0x849F28, 0x7E43B6),
)
_ZOOM_PALETTE = (0x401650, 0xCAAA31, 0x245FB5, 0xC03459)
_BASELINE, _CHANGED, _ZOOMED = 0, 1, 2
_KEY_PRESS, _KEY_RELEASE = 2, 3
_KEY_MASK = (1 << 0) | (1 << 1)
_REVERT_TO_PARENT = 2
_CURRENT_TIME = 0
_XA_CARDINAL = 6
_PROP_MODE_REPLACE = 0
_DAMAGE_REPORT_NONEMPTY = 3
_SHAPE_BOUNDING = 0
_SHAPE_SET = 0
_UNSORTED = 0
_XK_ESCAPE = 0xFF1B
_MAX_LINE = 128
_CLIENT_MESSAGE = 33
_MAPPING_NOTIFY = 34
_SEMANTIC_EVENT_LIMIT = 64
_SEMANTIC_REPAINT_INTERVAL = 0.05

_DPY = C.c_void_p
_XID = C.c_ulong
_GC = C.c_void_p
_ERROR_HANDLER = C.CFUNCTYPE(C.c_int, _DPY, C.c_void_p)
_IO_ERROR_HANDLER = C.CFUNCTYPE(C.c_int, _DPY)


class _Failure(RuntimeError):
    pass


class _Color(C.Structure):
    _fields_ = [
        ("pixel", C.c_ulong),
        ("red", C.c_ushort), ("green", C.c_ushort), ("blue", C.c_ushort),
        ("flags", C.c_char), ("pad", C.c_char),
    ]


class _VisualInfo(C.Structure):
    _fields_ = [("visual", C.c_void_p), ("id", C.c_ulong), ("screen", C.c_int),
                ("depth", C.c_int), ("kind", C.c_int),
                ("red", C.c_ulong), ("green", C.c_ulong), ("blue", C.c_ulong),
                ("entries", C.c_int), ("bits_per_rgb", C.c_int)]


class _WindowAttributes(C.Structure):
    _fields_ = [("background", C.c_ulong), ("background_pixel", C.c_ulong),
                ("border", C.c_ulong), ("border_pixel", C.c_ulong),
                ("bit_gravity", C.c_int), ("win_gravity", C.c_int), ("backing_store", C.c_int),
                ("backing_planes", C.c_ulong), ("backing_pixel", C.c_ulong),
                ("save_under", C.c_int), ("event_mask", C.c_long), ("propagate", C.c_long),
                ("override_redirect", C.c_int), ("colormap", C.c_ulong), ("cursor", C.c_ulong)]


class _Rectangle(C.Structure):
    _fields_ = [
        ("x", C.c_short), ("y", C.c_short),
        ("width", C.c_ushort), ("height", C.c_ushort),
    ]


_EVENT_HEADER = [
    ("type", C.c_int), ("serial", C.c_ulong), ("send_event", C.c_int),
    ("display", _DPY),
]


class _KeyEvent(C.Structure):
    _fields_ = _EVENT_HEADER + [
        ("window", _XID), ("root", _XID), ("subwindow", _XID), ("time", C.c_ulong),
        ("x", C.c_int), ("y", C.c_int), ("x_root", C.c_int), ("y_root", C.c_int),
        ("state", C.c_uint), ("keycode", C.c_uint), ("same_screen", C.c_int),
    ]


class _MappingEvent(C.Structure):
    _fields_ = _EVENT_HEADER + [
        ("window", _XID), ("request", C.c_int), ("first_keycode", C.c_int),
        ("count", C.c_int),
    ]


class _DamageEvent(C.Structure):
    _fields_ = _EVENT_HEADER + [
        ("drawable", _XID), ("damage", _XID), ("level", C.c_int), ("more", C.c_int),
        ("timestamp", C.c_ulong), ("area", _Rectangle), ("geometry", _Rectangle),
    ]


class _ClientData(C.Union):
    _fields_ = [("b", C.c_char * 20), ("s", C.c_short * 10), ("l", C.c_long * 5)]


class _ClientMessageEvent(C.Structure):
    _fields_ = _EVENT_HEADER + [
        ("window", _XID), ("message_type", _XID), ("format", C.c_int), ("data", _ClientData),
    ]


class _Event(C.Union):
    _fields_ = [
        ("type", C.c_int), ("key", _KeyEvent), ("damage", _DamageEvent),
        ("mapping", _MappingEvent), ("client", _ClientMessageEvent), ("pad", C.c_long * 24),
    ]


class _KeyboardState(C.Structure):
    _fields_ = [
        ("key_click_percent", C.c_int), ("bell_percent", C.c_int),
        ("bell_pitch", C.c_uint), ("bell_duration", C.c_uint), ("led_mask", C.c_ulong),
        ("global_auto_repeat", C.c_int), ("auto_repeats", C.c_char * 32),
    ]


def _load(soname, signatures):
    try:
        lib = C.CDLL(soname)
    except OSError:
        raise _Failure("LIBRARY") from None
    for name, result, *args in signatures:
        symbol = getattr(lib, name)
        symbol.restype = result
        symbol.argtypes = args
    return lib


def _xlib():
    i, u, l, ul, p = C.c_int, C.c_uint, C.c_long, C.c_ulong, C.c_void_p
    return _load("libX11.so.6", (
        ("XOpenDisplay", _DPY, C.c_char_p),
        ("XCloseDisplay", i, _DPY),
        ("XConnectionNumber", i, _DPY),
        ("XSetErrorHandler", _ERROR_HANDLER, _ERROR_HANDLER),
        ("XSetIOErrorHandler", _IO_ERROR_HANDLER, _IO_ERROR_HANDLER),
        ("XDefaultScreen", i, _DPY),
        ("XDisplayWidth", i, _DPY, i),
        ("XDisplayHeight", i, _DPY, i),
        ("XDefaultDepth", i, _DPY, i),
        ("XRootWindow", _XID, _DPY, i),
        ("XBlackPixel", ul, _DPY, i),
        ("XDefaultColormap", _XID, _DPY, i),
        ("XDefaultVisual", p, _DPY, i),
        ("XMatchVisualInfo", i, _DPY, i, i, i, C.POINTER(_VisualInfo)),
        ("XCreateColormap", _XID, _DPY, _XID, p, i),
        ("XListInstalledColormaps", C.POINTER(_XID), _DPY, _XID, C.POINTER(i)),
        ("XCreateWindow", _XID, _DPY, _XID, i, i, u, u, u, i, u, p, ul, C.POINTER(_WindowAttributes)),
        ("XAllocColor", i, _DPY, _XID, C.POINTER(_Color)),
        ("XCreateSimpleWindow", _XID, _DPY, _XID, i, i, u, u, u, ul, ul),
        ("XCreatePixmap", _XID, _DPY, _XID, u, u, u),
        ("XCreateGC", _GC, _DPY, _XID, ul, p),
        ("XSetGraphicsExposures", i, _DPY, _GC, i),
        ("XFreeGC", i, _DPY, _GC),
        ("XSetForeground", i, _DPY, _GC, ul),
        ("XFillRectangle", i, _DPY, _XID, _GC, i, i, u, u),
        ("XCopyArea", i, _DPY, _XID, _XID, _GC, i, i, u, u, i, i),
        ("XMapWindow", i, _DPY, _XID),
        ("XUnmapWindow", i, _DPY, _XID),
        ("XDestroyWindow", i, _DPY, _XID),
        ("XSetInputFocus", i, _DPY, _XID, i, ul),
        ("XInternAtom", _XID, _DPY, C.c_char_p, i),
        ("XSetWMProtocols", i, _DPY, _XID, C.POINTER(_XID), i),
        ("XDeleteProperty", i, _DPY, _XID, _XID),
        ("XChangeProperty", i, _DPY, _XID, _XID, _XID, i, i, p, i),
        ("XSelectInput", i, _DPY, _XID, l),
        ("XSendEvent", i, _DPY, _XID, i, l, C.POINTER(_Event)),
        ("XPending", i, _DPY),
        ("XNextEvent", i, _DPY, C.POINTER(_Event)),
        ("XLookupString", i, C.POINTER(_KeyEvent), C.POINTER(C.c_char), i, C.POINTER(ul), p),
        ("XRefreshKeyboardMapping", i, C.POINTER(_MappingEvent)),
        ("XGetKeyboardControl", i, _DPY, C.POINTER(_KeyboardState)),
        ("XQueryKeymap", i, _DPY, C.POINTER(C.c_ubyte)),
        ("XkbSetDetectableAutoRepeat", i, _DPY, i, C.POINTER(i)),
        ("XKeysymToKeycode", C.c_ubyte, _DPY, ul),
        ("XGetKeyboardMapping", C.POINTER(ul), _DPY, u, i, C.POINTER(i)),
        ("XChangeKeyboardMapping", i, _DPY, i, i, C.POINTER(ul), i),
        ("XFree", i, p),
        ("XSync", i, _DPY, i),
    ))


def create_synthetic_damage_mailbox(display, root):
    """Create an unmapped window on the receiving connection; it owns the lifetime."""
    i, u, ul = C.c_int, C.c_uint, C.c_ulong
    x = _load("libX11.so.6", (
        ("XCreateSimpleWindow", _XID, _DPY, _XID, i, i, u, u, u, ul, ul),
        ("XSync", i, _DPY, i),
    ))
    window = x.XCreateSimpleWindow(display, root, 0, 0, 1, 1, 0, 0, 0)
    if not window:
        raise _Failure("DAMAGE_MAILBOX")
    x.XSync(display, False)
    return window


@_IO_ERROR_HANDLER
def _connection_lost(_display):
    # Xlib requires this callback not to return. The harness observes actual EOF
    # and a failed wait status; there cannot be an ACK after connection loss.
    os._exit(1)


class _Connection:
    def __init__(self):
        name = os.environ.get("DISPLAY", "")
        if not re.fullmatch(r":[0-9]{1,5}(?:\.0)?", name) or not os.environ.get("XAUTHORITY"):
            raise _Failure("DISPLAY")
        self.x = _xlib()
        self.failed = False
        self.gc = None
        self.error_handler = _ERROR_HANDLER(self._record_error)
        self.x.XSetErrorHandler(self.error_handler)
        self.x.XSetIOErrorHandler(_connection_lost)
        self.dpy = self.x.XOpenDisplay(name.encode("ascii"))
        if not self.dpy:
            raise _Failure("CONNECT")

    def _record_error(self, _display, _event):
        self.failed = True
        return 0

    def sync(self):
        self.x.XSync(self.dpy, False)
        if self.failed:
            raise _Failure("X11")

    def close(self):
        if self.gc:
            self.x.XFreeGC(self.dpy, self.gc)
        self.x.XCloseDisplay(self.dpy)
        if self.failed:
            raise _Failure("X11")


class _Painter:
    def __init__(self, connection, pid, mode="painter", *,
                 startup_unfocused=False, startup_unmapped=False, advertise_close=False):
        self.connection = connection
        self.x, self.dpy = connection.x, connection.dpy
        screen = self.x.XDefaultScreen(self.dpy)
        depth = self.x.XDefaultDepth(self.dpy, screen)
        size = self.x.XDisplayWidth(self.dpy, screen), self.x.XDisplayHeight(self.dpy, screen)
        if size != (800, 600) or depth != 24:
            raise _Failure("SCREEN")
        self.root = self.x.XRootWindow(self.dpy, screen)
        self.black = self.x.XBlackPixel(self.dpy, screen)
        if mode in ("private-truecolor", "directcolor"):
            self.window, colormap = self._private_window(screen, mode == "directcolor")
        else:
            self.window = self._window(_X, _Y, _WIDTH, _HEIGHT)
            colormap = self.x.XDefaultColormap(self.dpy, screen)
        self.overlay = 0
        self.damage_lib = None
        self.shape_lib = None
        self.test_lib = None
        self.pattern = _BASELINE
        self.canvas = self.x.XCreatePixmap(self.dpy, self.window, _WIDTH, _HEIGHT, depth)
        connection.gc = self.gc = self.x.XCreateGC(self.dpy, self.canvas, 0, None)
        if not self.gc:
            raise _Failure("GRAPHICS")
        self.x.XSetGraphicsExposures(self.dpy, self.gc, False)
        palettes = (*_PALETTES, _ZOOM_PALETTE) if mode == "zoom-shutter" else _PALETTES
        self.pixels = tuple(
            tuple(self._pixel(colormap, rgb) for rgb in palette) for palette in palettes
        )
        if pid is not None:
            self.set_pid(pid)
        self.wm_protocols = self.wm_delete_window = 0
        if advertise_close:
            self.wm_protocols = self.x.XInternAtom(self.dpy, b"WM_PROTOCOLS", False)
            self.wm_delete_window = self.x.XInternAtom(self.dpy, b"WM_DELETE_WINDOW", False)
            protocol = _XID(self.wm_delete_window)
            if not (self.wm_protocols and self.wm_delete_window
                    and self.x.XSetWMProtocols(self.dpy, self.window, C.byref(protocol), 1)):
                raise _Failure("WM_PROTOCOLS")
        self.x.XSelectInput(self.dpy, self.window, _KEY_MASK)
        if not startup_unmapped:
            self.x.XMapWindow(self.dpy, self.window)
            if not startup_unfocused:
                self._focus(self.window)
            self.paint()

    def _private_window(self, screen, direct):
        if direct:
            info = _VisualInfo()
            if not self.x.XMatchVisualInfo(self.dpy, screen, 24, 5, C.byref(info)):
                raise _Failure("VISUAL")
            visual = info.visual
        else:
            visual = self.x.XDefaultVisual(self.dpy, screen)
        colormap = self.x.XCreateColormap(self.dpy, self.root, visual, 0)
        attrs = _WindowAttributes(colormap=colormap)
        window = self.x.XCreateWindow(self.dpy, self.root, _X, _Y, _WIDTH, _HEIGHT, 0,
                                     24, 1, visual, (1 << 13) | (1 << 3), C.byref(attrs))
        count = C.c_int()
        installed = self.x.XListInstalledColormaps(self.dpy, window, C.byref(count))
        if not installed:
            raise _Failure("COLORMAP")
        try:
            if not 0 < count.value <= 16 or colormap in installed[:count.value]:
                raise _Failure("COLORMAP")
        finally:
            self.x.XFree(installed)
        return window, colormap

    def _window(self, x, y, width, height):
        return self.x.XCreateSimpleWindow(
            self.dpy, self.root, x, y, width, height, 0, self.black, self.black,
        )

    def _pixel(self, colormap, rgb):
        red, green, blue = (((rgb >> shift) & 0xFF) * 257 for shift in (16, 8, 0))
        color = _Color(red=red, green=green, blue=blue, flags=b"\x07")
        if not self.x.XAllocColor(self.dpy, colormap, C.byref(color)):
            raise _Failure("COLOR")
        return color.pixel

    def _focus(self, window):
        self.x.XSetInputFocus(self.dpy, window, _REVERT_TO_PARENT, _CURRENT_TIME)

    def set_pid(self, pid):
        atom = self.x.XInternAtom(self.dpy, b"_NET_WM_PID", False)
        # XChangeProperty's format 32 consumes native longs, not packed uint32s.
        value = C.c_ulong(pid)
        self.x.XChangeProperty(
            self.dpy, self.window, atom, _XA_CARDINAL, 32, _PROP_MODE_REPLACE, C.byref(value), 1,
        )

    def paint(self):
        # Stage the quadrants, then publish in one real X request: a damage
        # observer must not be able to catch an otherwise valid half-painted frame.
        width, height = _WIDTH // 2, _HEIGHT // 2
        for index, pixel in enumerate(self.pixels[self.pattern]):
            self.x.XSetForeground(self.dpy, self.gc, pixel)
            self.x.XFillRectangle(
                self.dpy, self.canvas, self.gc, (index % 2) * width, (index // 2) * height,
                width, height,
            )
        self.x.XCopyArea(self.dpy, self.canvas, self.window, self.gc, 0, 0, _WIDTH, _HEIGHT, 0, 0)

    def _read(self, *, include_time=False):
        self.connection.sync()
        event = _Event()
        for _ in range(64):
            if not self.x.XPending(self.dpy):
                return "EMPTY"
            self.x.XNextEvent(self.dpy, C.byref(event))
            if event.type in (_KEY_PRESS, _KEY_RELEASE):
                if event.key.send_event or event.key.window != self.window:
                    raise _Failure("KEY_EVENT")
                sign = "+" if event.type == _KEY_PRESS else "-"
                event_time = f" {event.key.time}" if include_time else ""
                return f"KEY {sign}{event.key.keycode}{event_time}"
            if event.type == _CLIENT_MESSAGE and self.wm_protocols:
                client = event.client
                if (client.send_event and client.display == self.dpy and client.window == self.window
                        and client.message_type == self.wm_protocols and client.format == 32):
                    data = client.data.l
                    if (data[0] == self.wm_delete_window and data[1] == _CURRENT_TIME
                            and data[2] == data[3] == data[4] == 0):
                        return "WM_CLOSE"
        raise _Failure("EVENT_LIMIT")

    def _repeat(self):
        state = _KeyboardState()
        if not self.x.XGetKeyboardControl(self.dpy, C.byref(state)):
            raise _Failure("KEYBOARD")
        self.connection.sync()
        if state.global_auto_repeat not in (0, 1):
            raise _Failure("KEYBOARD")
        return f"REPEAT {state.global_auto_repeat}"

    def _synthetic_damage(self, mailbox, window, damage, kind):
        if window != self.window:
            raise _Failure("COMMAND")
        if self.damage_lib is None:
            self.damage_lib = _load("libXdamage.so.1", ((
                "XDamageQueryExtension", C.c_int, _DPY, C.POINTER(C.c_int), C.POINTER(C.c_int),
            ),))
        event_base, error_base = C.c_int(), C.c_int()
        # Querying the extension installs libXdamage's XSendEvent converter.
        if not self.damage_lib.XDamageQueryExtension(self.dpy, C.byref(event_base), C.byref(error_base)):
            raise _Failure("DAMAGE")
        if kind != event_base.value:
            raise _Failure("COMMAND")
        event = _Event()
        event.damage = _DamageEvent(
            type=kind, send_event=True, display=self.dpy, drawable=window, damage=damage,
            level=_DAMAGE_REPORT_NONEMPTY, timestamp=1, area=_Rectangle(0, 0, _WIDTH, _HEIGHT),
            geometry=_Rectangle(_X, _Y, _WIDTH, _HEIGHT),
        )
        # Filtered extension events do not route via core event selections.
        # A zero mask sends directly to the mailbox owner without changing the payload.
        if not self.x.XSendEvent(self.dpy, mailbox, False, 0, C.byref(event)):
            raise _Failure("DAMAGE")

    def _shape(self, shaped):
        if self.shape_lib is None:
            i = C.c_int
            self.shape_lib = _load("libXext.so.6", (
                ("XShapeQueryExtension", i, _DPY, C.POINTER(i), C.POINTER(i)),
                ("XShapeCombineRectangles", None, _DPY, _XID, i, i, i, C.POINTER(_Rectangle), i, i, i),
                ("XShapeCombineMask", None, _DPY, _XID, i, i, i, _XID, i),
            ))
            event_base, error_base = i(), i()
            if not self.shape_lib.XShapeQueryExtension(self.dpy, C.byref(event_base), C.byref(error_base)):
                raise _Failure("SHAPE")
        if shaped:
            rectangle = _Rectangle(0, 0, _WIDTH // 2, _HEIGHT)
            self.shape_lib.XShapeCombineRectangles(
                self.dpy, self.window, _SHAPE_BOUNDING, 0, 0,
                C.byref(rectangle), 1, _SHAPE_SET, _UNSORTED,
            )
        else:
            # A None pixmap removes the client shape, unlike a full-size rectangle.
            self.shape_lib.XShapeCombineMask(
                self.dpy, self.window, _SHAPE_BOUNDING, 0, 0, 0, _SHAPE_SET,
            )

    def _remap(self):
        keycode = self.x.XKeysymToKeycode(self.dpy, _XK_ESCAPE)
        if not keycode:
            raise _Failure("KEYBOARD")
        width = C.c_int()
        symbols = self.x.XGetKeyboardMapping(self.dpy, keycode, 1, C.byref(width))
        if not symbols:
            raise _Failure("KEYBOARD")
        try:
            previous = symbols[0]
            symbols[0] = ord("a")
            if previous == symbols[0]:
                raise _Failure("KEYBOARD")
            self.x.XChangeKeyboardMapping(self.dpy, keycode, width.value, symbols, 1)
            actual_width = C.c_int()
            actual = self.x.XGetKeyboardMapping(self.dpy, keycode, 1, C.byref(actual_width))
            if not actual:
                raise _Failure("KEYBOARD")
            try:
                if actual_width.value < 1 or actual[0] != symbols[0] or actual[0] == previous:
                    raise _Failure("KEYBOARD")
            finally:
                self.x.XFree(actual)
        finally:
            self.x.XFree(symbols)

    def _open_peer(self):
        peer = self.x.XOpenDisplay(os.environ["DISPLAY"].encode("ascii"))
        if not peer:
            raise _Failure("CONNECT")
        self.x.XSync(peer, False)
        return peer

    def _close_peer(self, peer):
        self.x.XCloseDisplay(peer)

    def command(self, parts):
        if parts in ([b"READ"], [b"READ_TIME"]):
            return self._read(include_time=parts == [b"READ_TIME"])
        if parts == [b"REPEAT"]:
            return self._repeat()
        if parts == [b"KEYMAP"]:
            keys = (C.c_ubyte * 32)()
            if not self.x.XQueryKeymap(self.dpy, keys):
                raise _Failure("KEYBOARD")
            return "KEYMAP HELD" if any(keys) else "KEYMAP EMPTY"
        reply = "ACK"
        if parts == [b"REPAINT"]:
            self.paint()
        elif parts == [b"CHANGE"]:
            self.pattern ^= 1
            self.paint()
        elif len(parts) == 2 and parts[0] in (b"DELAY_MAP", b"DELAY_REPAINT"):
            delay = _decimal(parts[1], 5000)
            time.sleep(delay / 1000)
            if parts[0] == b"DELAY_MAP":
                # Observe repeat while still unmapped, before admission can
                # legitimately change it. Mapping does not paint or focus.
                reply = self._repeat()
                self.x.XMapWindow(self.dpy, self.window)
            else:
                self.pattern ^= 1
                self.paint()
        elif parts == [b"FOCUS"]:
            self._focus(self.window)
        elif parts == [b"BLUR"]:
            self._focus(self.root)
        elif parts == [b"MAP"]:
            self.x.XMapWindow(self.dpy, self.window)
        elif parts == [b"UNMAP"]:
            self.x.XUnmapWindow(self.dpy, self.window)
        elif parts == [b"OVERLAY"] and not self.overlay:
            self.overlay = self._window(_X + 16, _Y + 16, 64, 64)
            self.x.XMapWindow(self.dpy, self.overlay)
        elif parts == [b"UNOCCLUDE"] and self.overlay:
            self.x.XDestroyWindow(self.dpy, self.overlay)
            self.overlay = 0
        elif parts == [b"SHAPE"]:
            self._shape(True)
        elif parts == [b"UNSHAPE"]:
            self._shape(False)
        elif parts == [b"REMAP"]:
            self._remap()
        elif parts == [b"WITHDRAW_CLOSE"] and self.wm_protocols:
            # Keep recognizing receipts so a send after withdrawal is observable.
            self.x.XDeleteProperty(self.dpy, self.window, self.wm_protocols)
        elif parts == [b"CLONE"]:
            self._close_peer(self._open_peer())
        elif len(parts) == 3 and parts[0] == b"FOREIGN" and parts[1] in (b"DOWN", b"UP"):
            code = _decimal(parts[2], 255)
            if code < 8:
                raise _Failure("KEYBOARD")
            if self.test_lib is None:
                self.test_lib = _load("libXtst.so.6", (
                    ("XTestFakeKeyEvent", C.c_int, _DPY, C.c_uint, C.c_int, C.c_ulong),
                ))
            if not self.test_lib.XTestFakeKeyEvent(self.dpy, code, parts[1] == b"DOWN", 0):
                raise _Failure("KEYBOARD")
        elif len(parts) == 2 and parts[0] == b"PID":
            self.set_pid(_decimal(parts[1], 0x7FFFFFFF))
        elif len(parts) in (5, 6) and parts[0] == b"SYNTH":
            if len(parts) == 6:
                time.sleep(_decimal(parts[5], 5000) / 1000)
            self._synthetic_damage(
                _decimal(parts[1], 0xFFFFFFFF), _decimal(parts[2], 0xFFFFFFFF),
                _decimal(parts[3], 0xFFFFFFFF), _decimal(parts[4], 127),
            )
        else:
            raise _Failure("COMMAND")
        self.connection.sync()
        return reply


def _decimal(raw, limit):
    if not raw.isascii() or not raw.isdigit() or len(raw) > 10:
        raise _Failure("COMMAND")
    number = int(raw)
    if not 0 < number <= limit:
        raise _Failure("COMMAND")
    return number


def _arguments(args):
    if args[:1] == ["painter"]:
        options = args[1:]
        flags = set(options)
        if len(flags) == len(options) and flags <= {
            "--no-pid", "--startup-unfocused", "--startup-unmapped", "--advertise-close"
        }:
            pid = None if "--no-pid" in flags else os.getpid()
            return ("painter", pid, "--startup-unfocused" in flags,
                    "--startup-unmapped" in flags, "--advertise-close" in flags)
        if len(options) == 1:
            mode = {
                "--semantic-choice": "semantic-choice",
                "--zoom-shutter": "zoom-shutter",
                "--private-truecolor": "private-truecolor",
                "--directcolor": "directcolor",
                "--two-connections": "double",
            }.get(options[0])
            if mode is not None:
                return mode, os.getpid(), False, False, False
    if args == ["peer"]:
        return "peer", None, False, False, False
    if len(args) == 3 and args[:2] == ["peer", "--fake-pid"]:
        return "peer", _decimal(args[2], 0x7FFFFFFF), False, False, False
    raise _Failure("ARGUMENTS")


def _serve(window, painter):
    print(f"READY {window}", flush=True)
    while True:
        line = sys.stdin.buffer.readline(_MAX_LINE + 1)
        if not line:
            return False
        if len(line) > _MAX_LINE or not line.endswith(b"\n") or not line.isascii():
            raise _Failure("COMMAND")
        parts = line.split()
        if parts == [b"CLOSE"]:
            return True
        if painter is None:
            raise _Failure("COMMAND")
        print(painter.command(parts), flush=True)


def _serve_semantic(painter, *, zoom_shutter):
    x, dpy = painter.x, painter.dpy
    if zoom_shutter:
        # A held key must not appear to be physically released by core autorepeat.
        # Detectable repeat is local to this connection and leaves the seat unchanged.
        if not x.XkbSetDetectableAutoRepeat(dpy, True, None):
            raise _Failure("KEYBOARD")
        zoom_key = x.XKeysymToKeycode(dpy, ord("z"))
        shutter_key = x.XKeysymToKeycode(dpy, ord("x"))
        if not zoom_key or not shutter_key or zoom_key == shutter_key:
            raise _Failure("KEYBOARD")
        keys_down = set()
    else:
        text = C.create_string_buffer(1)
    stdin = sys.stdin.fileno()
    readers = (stdin, x.XConnectionNumber(dpy))
    records = deque()
    command = b""
    event = _Event()
    repaint_at = time.monotonic() + _SEMANTIC_REPAINT_INTERVAL
    print(f"READY {painter.window}", flush=True)
    while True:
        # Xlib can have queued events even when its socket is not readable.
        pending = x.XPending(dpy)
        timeout = 0 if pending else max(0, repaint_at - time.monotonic())
        readable, _, _ = select(readers, (), (), timeout)
        for _ in range(min(pending or x.XPending(dpy), _SEMANTIC_EVENT_LIMIT)):
            x.XNextEvent(dpy, C.byref(event))
            if event.type == _MAPPING_NOTIFY and not event.mapping.send_event:
                x.XRefreshKeyboardMapping(C.byref(event.mapping))
            if event.type not in (_KEY_PRESS, _KEY_RELEASE):
                continue
            if event.key.send_event or event.key.window != painter.window:
                continue
            pressed = event.type == _KEY_PRESS
            keycode = event.key.keycode
            if zoom_shutter:
                if pressed:
                    if keycode in keys_down:
                        continue
                    keys_down.add(keycode)
                else:
                    keys_down.discard(keycode)
            if len(records) == _SEMANTIC_EVENT_LIMIT:
                raise _Failure("EVENT_LIMIT")
            sign = "+" if pressed else "-"
            records.append(f"KEY {sign}{keycode}")
            if zoom_shutter:
                if keycode == zoom_key:
                    painter.pattern = _ZOOMED if pressed else _BASELINE
                elif keycode == shutter_key:
                    if pressed and zoom_key in keys_down:
                        painter.pattern = _CHANGED
                else:
                    continue
                # Publish this transition before processing further queued events.
                repaint_at = 0
                break
            if (pressed and painter.pattern == _BASELINE
                    and x.XLookupString(C.byref(event.key), text, len(text), None, None) == 1
                    and text[0] == b"a"):
                painter.pattern = _CHANGED
                repaint_at = 0

        now = time.monotonic()
        if now >= repaint_at:
            painter.paint()
            painter.connection.sync()
            repaint_at = now + _SEMANTIC_REPAINT_INTERVAL

        if stdin not in readable:
            continue
        # Avoid buffered readline: a partial pipe record must not stall drawing.
        chunk = os.read(stdin, _MAX_LINE - len(command))
        if not chunk:
            if command:
                raise _Failure("COMMAND")
            return False
        command += chunk
        while b"\n" in command:
            line, _, command = command.partition(b"\n")
            if not line.isascii() or line.split() != [b"READ"]:
                raise _Failure("COMMAND")
            print(records.popleft() if records else "EMPTY", flush=True)
        if len(command) == _MAX_LINE:
            raise _Failure("COMMAND")


def main():
    try:
        mode, pid, startup_unfocused, startup_unmapped, advertise_close = _arguments(sys.argv[1:])
        with closing(_Connection()) as connection:
            painter = (
                _Painter(connection, pid, mode, startup_unfocused=startup_unfocused,
                         startup_unmapped=startup_unmapped, advertise_close=advertise_close)
                if mode != "peer" or pid is not None else None
            )
            extra = painter._open_peer() if mode == "double" and painter is not None else None
            try:
                connection.sync()
                if mode in ("semantic-choice", "zoom-shutter"):
                    closed_on_request = _serve_semantic(painter, zoom_shutter=mode == "zoom-shutter")
                else:
                    closed_on_request = _serve(
                        painter.window if painter is not None else 0,
                        painter if mode != "peer" else None,
                    )
            finally:
                if extra is not None and painter is not None:
                    painter._close_peer(extra)
        if closed_on_request:
            print("ACK", flush=True)
        return 0
    except _Failure as exc:
        print(f"ERROR {exc}", flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
