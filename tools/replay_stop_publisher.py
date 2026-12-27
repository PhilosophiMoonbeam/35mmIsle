"""Publish ROMless RGB captures and apply signed, bounded author requests."""

from __future__ import annotations

from contextlib import ExitStack
from dataclasses import dataclass
import hashlib
import math
import os
import select
import socket
import struct
import time

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

from replay_stop_operator import Operator
from replay_stop_seat import ProcessIdentity, SeatError
from replay_stop_watchdog import GuardPhase, guarded_call


DOMAIN = b'35mmisle.replay-stop.author.v1\0'
WIRE = struct.Struct('!32s32sQQ32sBBH')
REPLY = struct.Struct('!BQQ32sI')
GET, PULSE, HOLD, RELEASE, FINISH = range(1, 6)
_PEERCRED = struct.Struct('=iII')
_EMPTY = bytes(32)
_FRAME_SIZE = 640 * 480 * 3
_SIGNATURE_SIZE = 64
_MAX_REQUESTS = _MAX_COMMANDS = 1024
_MAX_DURATION_MS = 2000
_MAX_SHUTTER_MS = 500
_MAX_SECONDS = 600.0
_IDLE_SECONDS = 300.0


class PublisherError(RuntimeError):
    pass


@dataclass(frozen=True)
class AuthorBinding:
    peer: ProcessIdentity
    nonce: bytes
    digest: bytes
    public_key: bytes


def _authenticate(sock, binding):
    if any(type(field) is not bytes or len(field) != 32
           for field in (binding.nonce, binding.digest, binding.public_key)):
        raise PublisherError('invalid author binding')
    if sock.family != socket.AF_UNIX or sock.type != socket.SOCK_STREAM:
        raise PublisherError('author requires a connected Unix stream')
    try:
        sock.getpeername()
        credentials = sock.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, _PEERCRED.size)
    except OSError as error:
        raise PublisherError('cannot establish connected author credentials') from error
    pid, uid, gid = _PEERCRED.unpack(credentials)
    if (pid != binding.peer.pid or pid == os.getpid()
            or (uid, gid) != (os.geteuid(), os.getegid())):
        raise PublisherError('author peer credentials do not match')
    try:
        binding.peer.check()
    except SeatError as error:
        raise PublisherError('author process identity does not match') from error
    return Ed25519PublicKey.from_public_bytes(binding.public_key)


@dataclass(slots=True)
class _Held:
    index: int
    release_at: float
    shutter_available: bool


def serve(sock: socket.socket, binding: AuthorBinding, operator: Operator,
          keys: dict[int, str], timeout: float = 30.0, *,
          zoom_shutter: tuple[int, int] | None = None) -> None:
    """Own the connected socket and a new Operator; only FINISH succeeds.

    RELEASE carries only a key index. Non-GET replies have zero capture
    metadata and no pixels. A GET supersedes every earlier capture and one
    down consumes it. The optional Z/X indices permit just one X PULSE per
    Z HOLD, using a GET collected during that hold. The outer worker watchdog
    must be active.
    """
    with sock, ExitStack() as lease_watch, ExitStack() as owner:
        if type(timeout) not in (int, float) or not 0 < timeout <= _MAX_SECONDS:
            raise PublisherError('publisher timeout must be in (0, 600] seconds')
        if not 0 < len(keys) <= 248 or any(
            type(index) is not int or not 1 <= index <= 255 or type(key) is not str
            or not 0 < len(key) <= 64 for index, key in keys.items()
        ) or len(set(keys.values())) != len(keys):
            raise PublisherError('invalid publisher key map')
        deadline = time.monotonic() + timeout
        keys = dict(keys)
        zoom = shutter = None
        if zoom_shutter is not None:
            if (type(zoom_shutter) is not tuple or len(zoom_shutter) != 2
                    or any(type(index) is not int for index in zoom_shutter)
                    or keys.get(zoom_shutter[0]) != 'z' or keys.get(zoom_shutter[1]) != 'x'):
                raise PublisherError('invalid zoom/shutter key indices')
            zoom, shutter = zoom_shutter

        shutter_inflight = False

        def close():
            with guarded_call(cleanup=True, phase=GuardPhase.PUBLISHER_CLOSE):
                operator.__exit__(None, None, None)
            # Neither a failed close nor an unresolved shutter child may
            # complete the armed zoom lease successfully.
            if not shutter_inflight:
                lease_watch.close()

        with guarded_call(deadline=deadline, phase=GuardPhase.PUBLISHER_ADMISSION):
            public_key = _authenticate(sock, binding)
            operator.__enter__()
            owner.callback(close)

        sock.setblocking(False)
        packet = memoryview(bytearray(WIRE.size + _SIGNATURE_SIZE))
        body, signature = packet[:WIRE.size], packet[WIRE.size:]
        poll = select.poll()
        held: _Held | None = None
        idle_at = time.monotonic() + _IDLE_SECONDS
        latest = None
        command = 0

        def release(index):
            nonlocal command, held, idle_at, latest
            command += 1
            operator.keyup(command, keys[index])
            lease_watch.close()
            held = None
            latest = None
            idle_at = time.monotonic() + _IDLE_SECONDS

        def service():
            nonlocal idle_at, latest
            if held is not None and time.monotonic() >= held.release_at:
                release(held.index)
            if time.monotonic() >= idle_at:
                with guarded_call(phase=GuardPhase.IDLE_CHECK):
                    idle = operator.poll_idle()
                if idle:
                    latest = None
                idle_at = float('inf') if idle else time.monotonic() + 0.01

        def remaining():
            left = deadline - time.monotonic()
            if left <= 0:
                raise PublisherError('publisher deadline exceeded')
            return left

        def wait(events):
            due = idle_at if held is None else min(idle_at, held.release_at)
            left = min(remaining(), due - time.monotonic())
            poll.modify(sock, events)
            return poll.poll(max(0, math.ceil(left * 1000)))

        def receive():
            rest = packet
            while rest:
                service()
                remaining()
                try:
                    count = sock.recv_into(rest)
                except BlockingIOError:
                    wait(select.POLLIN)
                    continue
                if not count:
                    raise PublisherError('author disconnected before FINISH')
                rest = rest[count:]

        def send(data, *, shutter_reply=False):
            rest = memoryview(data)
            while rest:
                service()
                if shutter_reply and held is None:
                    raise PublisherError('zoom expired before the shutter reply')
                remaining()
                try:
                    count = sock.send(rest)
                except BlockingIOError:
                    wait(select.POLLOUT)
                    continue
                if not count:
                    raise PublisherError('author reply was truncated')
                rest = rest[count:]

        def pulse_shutter(zoom_hold, index, capture, duration):
            nonlocal command, idle_at, latest, shutter_inflight
            # Both shutter transitions and the outer keyup need command IDs.
            if command + 3 > _MAX_COMMANDS:
                raise PublisherError('operator command budget exhausted')
            start = time.monotonic()
            lease = start + duration / 1000
            if lease >= zoom_hold.release_at:
                raise PublisherError('shutter lease does not fit before zoom release')
            release_at = lease - min(0.05, (lease - start) / 4)
            key = keys[index]
            latest = None
            zoom_hold.shutter_available = False
            failure = None
            poll.modify(sock, select.POLLRDHUP)
            # No service() or request reads while X is owned: only this
            # child releases X; the outer lease remains responsible for Z.
            with guarded_call(deadline=lease, fail_closed=True, nested=True, phase=GuardPhase.SHUTTER_LEASE):
                if poll.poll(0):
                    failure = 'author disconnected during shutter pulse'
                elif time.monotonic() >= release_at:
                    failure = 'shutter lease expired before keydown'
                else:
                    shutter_inflight = True
                    command += 1
                    operator.keydown(command, capture, key, deadline=release_at)
                    try:
                        left = release_at - time.monotonic()
                        if left <= 0:
                            failure = 'shutter lease expired during keydown'
                        elif poll.poll(math.ceil(left * 1000)):
                            failure = 'author disconnected during shutter pulse'
                    finally:
                        command += 1
                        operator.keyup(command, key)
                        if time.monotonic() >= lease:
                            raise PublisherError('shutter lease expired before verified keyup')
                    if failure is None and poll.poll(0):
                        failure = 'author disconnected during shutter pulse'
            shutter_inflight = False
            if failure is not None:
                # X is verified up; propagate only after closing the child so
                # the owner can still release Z under its armed deadline.
                raise PublisherError(failure)
            idle_at = time.monotonic() + _IDLE_SECONDS

        poll.register(sock, select.POLLIN)
        for seq in range(1, _MAX_REQUESTS + 1):
            receive()
            service()
            with guarded_call(deadline=deadline, phase=GuardPhase.PUBLISHER_REQUEST):
                try:
                    public_key.verify(bytes(signature), DOMAIN + bytes(body))
                except InvalidSignature:
                    raise PublisherError('invalid author signature') from None
                try:
                    binding.peer.check()
                except SeatError as error:
                    raise PublisherError('author process identity does not match') from error
            service()
            remaining()
            nonce, binding_digest, request, capture, digest, op, index, duration = WIRE.unpack(body)
            if (nonce, binding_digest, request) != (binding.nonce, binding.digest, seq):
                raise PublisherError('author request binding or sequence mismatch')
            empty_capture = (capture, digest) == (0, _EMPTY)
            pixels = b''
            reply_capture, reply_digest = 0, _EMPTY
            shutter_reply = False
            if op in (GET, FINISH):
                if not empty_capture or index or duration:
                    raise PublisherError('invalid capture or finish request fields')
                if op == FINISH:
                    owner.close()
                    # No Operator methods after closing, including on blocked writes.
                    idle_at = float('inf')
                    held = None
                else:
                    limit = deadline if held is None else held.release_at
                    with guarded_call(deadline=limit, phase=GuardPhase.CAPTURE):
                        operator.arm()
                        # Arming and journaling are part of the absolute lease.
                        capture_timeout = min(2.5, limit - time.monotonic() - 0.05)
                        if capture_timeout <= 0:
                            raise PublisherError('capture deadline exceeded')
                        reply_capture, pixels = operator.collect(capture_timeout)
                        if len(pixels) != _FRAME_SIZE:
                            raise PublisherError('invalid RGB frame size')
                        reply_digest = hashlib.sha256(pixels).digest()
                    if time.monotonic() >= limit:
                        raise PublisherError('capture deadline exceeded')
                    latest = reply_capture, reply_digest
                    idle_at = time.monotonic() + _IDLE_SECONDS
            elif op == RELEASE:
                if not empty_capture or duration or held is None or index != held.index:
                    raise PublisherError('invalid release request')
                release(index)
            elif op in (PULSE, HOLD):
                if (not capture or latest != (capture, digest) or index not in keys
                        or not 0 < duration <= _MAX_DURATION_MS):
                    raise PublisherError('invalid down request or stale capture')
                if index == shutter:
                    if (op != PULSE or held is None or not held.shutter_available
                            or duration > _MAX_SHUTTER_MS):
                        raise PublisherError('invalid zoom/shutter request')
                    pulse_shutter(held, index, capture, duration)
                    shutter_reply = True
                else:
                    if held is not None:
                        raise PublisherError('invalid down request or stale capture')
                    # Keep an internal command ID in reserve for the matching keyup.
                    if command + 2 > _MAX_COMMANDS:
                        raise PublisherError('operator command budget exhausted')
                    latest = None
                    command += 1
                    start = time.monotonic()
                    lease = min(deadline, start + duration / 1000)
                    # Reserve part of the lease for a durable, physically observed
                    # keyup. An unresponsive seat is retired at the hard limit.
                    release_at = lease - min(0.25, (lease - start) / 4)
                    lease_watch.enter_context(guarded_call(deadline=lease, fail_closed=True, phase=GuardPhase.KEY_LEASE))
                    operator.keydown(command, capture, keys[index], deadline=release_at)
                    held = _Held(index, release_at, op == HOLD and index == zoom)
                    idle_at = time.monotonic() + _IDLE_SECONDS
                    if time.monotonic() >= release_at:
                        raise PublisherError('lease expired during keydown')
                    if op == PULSE:
                        while held is not None:
                            service()
                            # Don't consume another request before the pulse is neutral.
                            if held is not None and wait(select.POLLRDHUP):
                                raise PublisherError('author disconnected during pulse')
            else:
                raise PublisherError('unknown author operation')
            send(REPLY.pack(op, seq, reply_capture, reply_digest, len(pixels)),
                 shutter_reply=shutter_reply)
            if pixels:
                send(pixels)
                del pixels
            if op == FINISH:
                return
        raise PublisherError('author request budget exhausted before FINISH')
