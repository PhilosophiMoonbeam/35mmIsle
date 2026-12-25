#!/usr/bin/env python3
"""Run one local Linux verification command in disposable disk-backed scratch."""

import argparse
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time


def signal_group(process, number):
    try:
        os.killpg(process.pid, number)
        return True
    except ProcessLookupError:
        return False


CLEANUP_RECEIPT = '.verification-cleanup-complete'
CLEANUP_ENV = 'ISLE_VERIFICATION_CLEANUP_RECEIPT'


def retire_group(process, first_signal, managed_cleanup):
    for number in (first_signal, signal.SIGKILL):
        if number == first_signal and managed_cleanup is not None and process.poll() is None:
            # Let the owner retire external resources without interrupting its cleanup children.
            process.send_signal(number)
            grace = managed_cleanup
        else:
            if not signal_group(process, number):
                return
            grace = 3
        deadline = time.monotonic() + grace
        while time.monotonic() < deadline:
            process.poll()
            if not signal_group(process, 0):
                return
            time.sleep(0.05)
    raise RuntimeError('verification process group did not retire')


def remove_workspace(workspace, identity, require_receipt):
    try:
        current = workspace.lstat()
    except FileNotFoundError:
        return
    if (current.st_dev, current.st_ino) != (identity.st_dev, identity.st_ino):
        raise RuntimeError('verification workspace identity changed')
    if require_receipt:
        try:
            receipt = (workspace / CLEANUP_RECEIPT).lstat()
        except FileNotFoundError as error:
            raise RuntimeError('managed cleanup did not publish a receipt') from error
        if (receipt.st_mode, receipt.st_uid, receipt.st_nlink, receipt.st_size) != (
            stat.S_IFREG | 0o400, os.geteuid(), 1, 0,
        ):
            raise RuntimeError('invalid managed cleanup receipt')
    shutil.rmtree(workspace)


def run(command, managed_cleanup=None):
    root = Path('/var/tmp').resolve(strict=True)
    filesystem = subprocess.check_output(
        ['findmnt', '--noheadings', '--output', 'FSTYPE', '--target', str(root)],
        text=True,
    ).strip()
    if not filesystem or filesystem in {'tmpfs', 'ramfs', 'devtmpfs'}:
        raise RuntimeError(f'{root} must be on disk-backed storage')

    received = None

    def remember_signal(number, _frame):
        nonlocal received
        if received is None:
            received = number

    handled = (signal.SIGHUP, signal.SIGINT, signal.SIGTERM)
    previous = {number: signal.signal(number, remember_signal) for number in handled}
    workspace = None
    identity = None
    process = None
    try:
        workspace = Path(tempfile.mkdtemp(prefix='35mmisle-run-', dir=root))
        identity = workspace.lstat()
        environment = {
            **os.environ,
            'TMPDIR': str(workspace),
            'ISLE_REPO_ROOT': str(Path(__file__).resolve().parents[1]),
            'ISLE_VERIFICATION_WORKSPACE': str(workspace),
        }
        environment.pop(CLEANUP_ENV, None)
        if managed_cleanup is not None:
            environment[CLEANUP_ENV] = str(workspace / CLEANUP_RECEIPT)
        if received is None:
            process = subprocess.Popen(
                command, cwd=workspace, env=environment, start_new_session=True,
            )
            while process.poll() is None and received is None:
                time.sleep(0.05)
    finally:
        try:
            if process is not None:
                retire_group(process, received or signal.SIGTERM, managed_cleanup)
            if identity is not None:
                remove_workspace(workspace, identity, managed_cleanup is not None and process is not None)
        except (OSError, RuntimeError):
            print(f'Inspect retained verification workspace {workspace}', file=sys.stderr)
            raise
        finally:
            for number, handler in previous.items():
                signal.signal(number, handler)

    if received is not None:
        return 128 + received
    assert process is not None
    return process.returncode if process.returncode >= 0 else 128 - process.returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        '--managed-cleanup', type=int, metavar='SECONDS',
        help='allow the command up to 1–300 seconds to acknowledge external cleanup before removing scratch',
    )
    parser.add_argument('command', nargs=argparse.REMAINDER, help='verification command and arguments')
    args = parser.parse_args()
    if args.managed_cleanup is not None and not 1 <= args.managed_cleanup <= 300:
        parser.error('--managed-cleanup must be between 1 and 300 seconds')
    command = args.command
    if command and command[0] == '--':
        command = command[1:]
    if not command:
        parser.error('a verification command is required')
    try:
        return run(command, args.managed_cleanup)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f'verification workspace: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
