"""Private Linux PREINIT handoff from an independently owned custody worker.

The inherited, unnamed socketpair is the capability under the trusted same-UID
model. The worker identity comes from the controller's own launch, not the wire
or creation-time socket credentials. No output or input authority is granted here.
"""

from __future__ import annotations

from contextlib import ExitStack, contextmanager
from dataclasses import dataclass, field
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import re
import select
import socket
import stat
import struct
import time

from replay_stop_seat import ProcessIdentity, SeatError


ORIGIN_MAGIC = b"ISLORIG1"
ORIGIN_VERSION = 1
ORIGIN = struct.Struct("!8s8Q32s32s")
ACK_MAGIC = b"ISLOACK1"
ORIGIN_ACK = struct.Struct("!8sQ")

_ROLES = ("loader", "application", "auditor")
_SEALS, _F_GET_SEALS = 15, 1034  # Linux UAPI
_OPEN = os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK
_MAP_BYTES, _MAP_ROWS = 4 * 1024 * 1024, 8192
_MANIFEST_BYTES = 4 * 1024 * 1024
_CHECK_SECONDS = 1.0
_WATCH = select.POLLIN | select.POLLRDHUP
_CHANNEL_LOST = select.POLLRDHUP | select.POLLHUP | select.POLLERR | select.POLLNVAL
_ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
_PROGRAM_HEADER = struct.Struct("<II6Q")
_PAGE = os.sysconf("SC_PAGE_SIZE")
_SHA256 = re.compile(r"[0-9a-f]{64}")


def _require(condition: bool, message: str) -> None:
    if not condition:
        raise SeatError(message)


def _remaining(deadline: float) -> float:
    left = deadline - time.monotonic()
    _require(math.isfinite(left) and left > 0, "sealed origin verification deadline exceeded")
    return left


@contextmanager
def _open(path: str | Path, *, dir_fd: int | None = None, directory: bool = False):
    fd = os.open(path, _OPEN | (os.O_DIRECTORY if directory else 0), dir_fd=dir_fd)
    try:
        yield fd
    finally:
        os.close(fd)


def _read_bounded(fd: int, limit: int, deadline: float) -> bytearray:
    result = bytearray()
    while True:
        _remaining(deadline)
        block = os.read(fd, min(64 * 1024, limit + 1 - len(result)))
        if not block:
            return result
        result.extend(block)
        _require(len(result) <= limit, "sealed origin file exceeds its byte limit")


@dataclass(frozen=True)
class _ImageGrant:
    path: str
    sha256: bytes
    size: int


@dataclass(frozen=True)
class OriginGrant:
    manifest_sha256: bytes
    loader: _ImageGrant
    application: _ImageGrant
    auditor: _ImageGrant


def prepare_grant(manifest_path: Path, expected_manifest_sha256: str) -> OriginGrant:
    """Pin the externally specified manifest digest and its ordered image grants."""
    _require(isinstance(expected_manifest_sha256, str) and bool(_SHA256.fullmatch(expected_manifest_sha256)),
             "invalid expected origin manifest SHA-256")
    expected = bytes.fromhex(expected_manifest_sha256)
    deadline = time.monotonic() + 3.0
    try:
        with _open(manifest_path) as fd:
            _require(stat.S_ISREG(os.fstat(fd).st_mode), "origin manifest is not a regular file")
            raw = _read_bounded(fd, _MANIFEST_BYTES, deadline)
        _require(hashlib.sha256(raw).digest() == expected, "origin manifest digest differs from its grant")
        manifest = json.loads(raw.decode("utf-8"))
    except (OSError, ValueError, RecursionError) as error:
        raise SeatError("cannot read the pinned origin manifest") from error
    _require(isinstance(manifest, dict)
             and set(manifest) == {"schema_version", "images", "environment", "cwd"}
             and type(manifest["schema_version"]) is int and manifest["schema_version"] == 1,
             "unsupported origin manifest schema")
    entries = manifest["images"]
    _require(isinstance(entries, list) and 3 <= len(entries) <= 256, "invalid origin manifest image count")
    originals = set()
    pins = {}
    for entry in entries:
        _require(isinstance(entry, dict)
                 and set(entry) == {"role", "path", "expected_sha256", "size", "aliases"},
                 "invalid origin manifest image fields")
        role, path, digest, size = (entry[key] for key in ("role", "path", "expected_sha256", "size"))
        _require(role in (*_ROLES, "provider") and isinstance(path, str) and "\0" not in path
                 and Path(path).is_absolute() and path not in originals
                 and isinstance(digest, str) and bool(_SHA256.fullmatch(digest))
                 and type(size) is int and 0 < size < 1 << 63,
                 "invalid origin manifest image grant")
        originals.add(path)
        if role in _ROLES:
            _require(role not in pins, "duplicate sealed origin manifest role")
            pins[role] = _ImageGrant(path, bytes.fromhex(digest), size)
    _require(len(pins) == len(_ROLES), "missing sealed origin manifest role")
    _remaining(deadline)
    return OriginGrant(expected, *(pins[role] for role in _ROLES))


@dataclass(frozen=True)
class _SealedImage:
    key: tuple[int, int, int]
    elf: dict


def _elf_loads(fd: int, size: int, role: str, deadline: float) -> dict:
    """Read the bounded ELF64 program-header table from the hashed, sealed FD."""
    _remaining(deadline)
    raw = os.pread(fd, _ELF_HEADER.size, 0)
    _require(len(raw) == _ELF_HEADER.size, "short sealed origin ELF header")
    ident, kind, machine, version, entry, offset, _, _, ehsize, phsize, count, *_ = _ELF_HEADER.unpack(raw)
    _require(ident[:7] == b"\x7fELF\x02\x01\x01" and machine == 62 and version == 1
             and (kind == 3 or kind == 2 and role == "application")
             and ehsize == _ELF_HEADER.size and phsize == _PROGRAM_HEADER.size
             and 0 < count <= 256 and ehsize <= offset <= size - phsize * count,
             "invalid sealed origin ELF program-header table")
    raw = os.pread(fd, phsize * count, offset)
    _require(len(raw) == phsize * count, "short sealed origin ELF program-header table")
    loads = []
    for ptype, flags, offset, vaddr, _, filesz, memsz, align in _PROGRAM_HEADER.iter_unpack(raw):
        if ptype != 1:  # PT_LOAD
            continue
        _require(filesz <= memsz and offset + filesz <= size and vaddr + memsz < 1 << 64
                 and offset % _PAGE == vaddr % _PAGE and flags & 3 != 3
                 and (align <= 1 or align & (align - 1) == 0 and offset % align == vaddr % align),
                 "invalid sealed origin PT_LOAD extent or permissions")
        loads.append(dict(type="LOAD", offset=offset, vaddr=vaddr, filesz=filesz, memsz=memsz,
                          flags="".join(name for bit, name in ((4, "R"), (2, "W"), (1, "E")) if flags & bit)))
    _require(any("E" in load["flags"] and load["filesz"] and (role == "auditor"
                 or load["vaddr"] <= entry < load["vaddr"] + load["filesz"]) for load in loads),
             "sealed origin ELF lacks an executable file-backed PT_LOAD witness")
    return {"type": "DYN" if kind == 3 else "EXEC", "segments": loads}


def _read_image(fd: int, pin: _ImageGrant, role: str, deadline: float) -> _SealedImage:
    _remaining(deadline)
    info = os.fstat(fd)
    _require(stat.S_ISREG(info.st_mode) and fcntl.fcntl(fd, _F_GET_SEALS) == _SEALS,
             f"origin {role} descriptor is not an exactly sealed regular file")
    # Check size after verifying immutability, not an earlier mutable snapshot.
    _require(os.fstat(fd).st_size == pin.size, f"sealed origin {role} size differs from its grant")
    digest = hashlib.sha256()
    offset = 0
    while offset < pin.size:
        _remaining(deadline)
        block = os.pread(fd, min(1024 * 1024, pin.size - offset), offset)
        _require(bool(block), f"short sealed origin {role} image")
        digest.update(block)
        offset += len(block)
    _require(digest.digest() == pin.sha256, f"sealed origin {role} digest differs from its grant")
    key = os.major(info.st_dev), os.minor(info.st_dev), info.st_ino
    return _SealedImage(key, _elf_loads(fd, pin.size, role, deadline))


def _check_process(proc: int, identity: ProcessIdentity, parent: int, deadline: float, *,
                   tracer: int, preinit: bool = False) -> None:
    _remaining(deadline)
    identity.check()
    exe = os.stat("exe", dir_fd=proc)
    _require((exe.st_dev, exe.st_ino) == (identity.exe_dev, identity.exe_ino),
             "sealed origin process executable changed")
    with _open("status", dir_fd=proc) as fd:
        status = _read_bounded(fd, 64 * 1024, deadline)
    fields = {}
    for line in bytes(status).splitlines():
        key, _, value = line.partition(b":")
        if key in (b"Pid", b"Tgid", b"PPid", b"TracerPid", b"Uid", b"Threads"):
            fields[key] = value.split()
    _require(fields.get(b"Pid") == fields.get(b"Tgid") == [str(identity.pid).encode()]
             and fields.get(b"PPid") == [str(parent).encode()]
             and fields.get(b"Uid", [])[:2] == [str(os.getuid()).encode(), str(os.geteuid()).encode()]
             and fields.get(b"TracerPid") == [str(tracer).encode()],
             "sealed origin process parent, task group, tracer or UID changed")
    if preinit:
        _require(fields.get(b"Threads") == [b"1"], "sealed origin PREINIT target is not a single task")
        with _open("task", dir_fd=proc, directory=True) as tasks, os.scandir(tasks) as entries:
            root = next(entries, None)
            _require(root is not None and root.name == str(identity.pid) and next(entries, None) is None,
                     "sealed origin PREINIT target has unexpected tasks")
    _remaining(deadline)


@dataclass(frozen=True)
class _BoundedMappings:
    rows: list
    deadline: float

    def __iter__(self):
        # complete_image revisits the rows once per PT_LOAD. Check the budget
        # inside those scans as well as around the whole check.
        for row in self.rows:
            _remaining(self.deadline)
            yield row


def _read_maps(target_proc: int, deadline: float, expected: bytes | None = None) -> _BoundedMappings:
    from runtime_custody import parse_maps

    with _open("maps", dir_fd=target_proc) as fd:
        raw = _read_bounded(fd, _MAP_BYTES, deadline)
    _require(raw.endswith(b"\n") and 0 < raw.count(b"\n") <= _MAP_ROWS,
             "sealed origin maps exceed their row limit or are incomplete")
    if expected is not None:
        _require(hashlib.sha256(raw).digest() == expected, "sealed origin PREINIT maps digest changed")
    mappings = parse_maps(raw.decode("utf-8", errors="surrogateescape"))
    _remaining(deadline)
    return _BoundedMappings(mappings, deadline)


def _biases(image: _SealedImage, mappings: _BoundedMappings) -> set[int]:
    from runtime_custody import row_biases

    result = set()
    for row in mappings:
        if row.key == image.key:
            candidates = row_biases(image, row)
            _require(bool(candidates), "sealed origin map row lacks a PT_LOAD witness")
            result.update(candidates)
    return result


def _complete(image: _SealedImage, bias: int, mappings: _BoundedMappings) -> bool:
    from runtime_custody import complete_image

    _remaining(mappings.deadline)
    result = complete_image(image, bias, mappings)
    _remaining(mappings.deadline)
    return result


def _watch(channel: socket.socket):
    poll = select.poll()
    poll.register(channel, _WATCH)
    return poll


def _quiet(poll) -> None:
    _require(not poll.poll(0), "sealed origin channel closed or has unexpected traffic")


@dataclass
class BoundOrigin:
    """Live binding; the controller keeps ownership of the private channel."""

    _target: ProcessIdentity
    _worker: ProcessIdentity
    _channel: socket.socket = field(repr=False)
    _loader: _SealedImage = field(repr=False)
    _application: _SealedImage = field(repr=False)
    _loader_bias: int
    _application_bias: int
    _invalid: bool = field(default=False, init=False)

    @property
    def target(self) -> ProcessIdentity:
        return self._target

    def check(self) -> None:
        """Recheck exact live images and custody; any observed loss is terminal."""
        _require(not self._invalid, "sealed origin binding has been withdrawn")
        deadline = time.monotonic() + _CHECK_SECONDS
        try:
            poll = _watch(self._channel)
            _quiet(poll)
            with (_open(f"/proc/{self._worker.pid}", directory=True) as worker_proc,
                  _open(f"/proc/{self.target.pid}", directory=True) as target_proc):
                self._check_processes(worker_proc, target_proc, deadline)
                mappings = _read_maps(target_proc, deadline)
                _require(_complete(self._loader, self._loader_bias, mappings)
                         and _complete(self._application, self._application_bias, mappings),
                         "sealed origin loader or application mapping changed")
                self._check_processes(worker_proc, target_proc, deadline)
            _quiet(poll)
            _remaining(deadline)
        except SeatError:
            self._invalid = True
            raise
        except (OSError, ValueError) as error:
            self._invalid = True
            raise SeatError("cannot revalidate live sealed origin") from error

    def _check_processes(self, worker_proc: int, target_proc: int, deadline: float) -> None:
        _check_process(worker_proc, self._worker, os.getpid(), deadline, tracer=0)
        _check_process(target_proc, self.target, self._worker.pid, deadline, tracer=self._worker.pid)


def accept_origin(channel: socket.socket, worker: ProcessIdentity,
                  grant: OriginGrant, deadline: float) -> BoundOrigin:
    """Independently validate one worker PREINIT packet before releasing it."""
    _remaining(deadline)
    try:
        _require(channel.family == socket.AF_UNIX
                 and channel.getsockopt(socket.SOL_SOCKET, socket.SO_TYPE) == socket.SOCK_SEQPACKET
                 and not channel.getsockname() and not channel.getpeername(),
                 "origin requires a private unnamed AF_UNIX SOCK_SEQPACKET pair")
        poll = _watch(channel)
        with _open(f"/proc/{worker.pid}", directory=True) as worker_proc:
            _check_process(worker_proc, worker, os.getpid(), deadline, tracer=0)
            ready = poll.poll(math.ceil(min(_remaining(deadline), 2147483.0) * 1000))
            _remaining(deadline)
            _require(bool(ready) and not (ready[0][1] & _CHANNEL_LOST),
                     "sealed origin channel closed or did not provide PREINIT")
            # Zero ancillary space discards any passed rights in the kernel and
            # signals truncation rather than installing FDs in the controller.
            raw, ancillary, flags, _ = channel.recvmsg(ORIGIN.size, 0, socket.MSG_DONTWAIT)
            _require(len(raw) == ORIGIN.size and not ancillary
                     and not (flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC)),
                     "invalid sealed origin PREINIT packet length or ancillary data")
            magic, version, serial, pid, start, loader_fd, app_fd, auditor_fd, bias, manifest, maps = ORIGIN.unpack(raw)
            _require(magic == ORIGIN_MAGIC and version == ORIGIN_VERSION and serial > 0
                     and 0 < pid < 1 << 31 and start > 0, "invalid sealed origin PREINIT packet")
            _require(manifest == grant.manifest_sha256, "origin worker manifest differs from its grant")
            selectors = (loader_fd, app_fd, auditor_fd)
            _require(len(set(selectors)) == len(_ROLES) and all(200 <= fd < 1 << 31 for fd in selectors),
                     "invalid sealed origin worker FD selectors")
            target = ProcessIdentity.capture(pid)
            _require(target.start_time == start, "sealed origin target start time differs from PREINIT")
            with (_open(f"/proc/{pid}", directory=True) as target_proc, ExitStack() as opened_images):
                _check_process(target_proc, target, worker.pid, deadline, tracer=worker.pid, preinit=True)
                with _open("fd", dir_fd=worker_proc, directory=True) as worker_fds:
                    # Numeric values select the known worker's entries only.
                    # Keep those actual inodes pinned through the PREINIT commit.
                    loader, application, auditor = (
                        _read_image(opened_images.enter_context(_open(str(selector), dir_fd=worker_fds)),
                                    pin, role, deadline)
                        for selector, pin, role in
                        zip(selectors, (grant.loader, grant.application, grant.auditor), _ROLES)
                    )
                _require(len({loader.key, application.key, auditor.key}) == len(_ROLES),
                         "sealed origin worker images are not distinct")
                _require(loader.key == (os.major(target.exe_dev), os.minor(target.exe_dev), target.exe_ino),
                         "sealed origin target executable is not the sealed loader")
                mappings = _read_maps(target_proc, deadline, maps)
                _require(bias in _biases(application, mappings) and _complete(application, bias, mappings),
                         "sealed origin application lacks its declared complete load bias")
                loader_bias = None
                for candidate in _biases(loader, mappings):
                    if _complete(loader, candidate, mappings):
                        _require(loader_bias is None, "sealed origin loader load bias is ambiguous")
                        loader_bias = candidate
                if loader_bias is None:
                    raise SeatError("sealed origin loader lacks a complete load bias")
                _require(any(_complete(auditor, candidate, mappings) for candidate in _biases(auditor, mappings)),
                         "sealed origin auditor lacks a complete load bias")
                _check_process(worker_proc, worker, os.getpid(), deadline, tracer=0)
                _check_process(target_proc, target, worker.pid, deadline, tracer=worker.pid, preinit=True)
                bound = BoundOrigin(target, worker, channel, loader, application, loader_bias, bias)
                _quiet(poll)
                _remaining(deadline)
                _require(channel.send(ORIGIN_ACK.pack(ACK_MAGIC, serial), socket.MSG_DONTWAIT | socket.MSG_NOSIGNAL)
                         == ORIGIN_ACK.size, "short sealed origin acknowledgement")
                return bound
    except (OSError, ValueError) as error:
        raise SeatError("cannot establish live sealed origin") from error
