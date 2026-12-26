#!/usr/bin/env python3
"""Drive the actual SDL PulseAudio backend against a private software endpoint."""
import argparse
import os
from pathlib import Path
import select
import subprocess
import tempfile
import time


def wait_for(query, reason):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if query():
            return
        time.sleep(0.04)
    raise RuntimeError(reason)


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=4)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=4)


def run(executable, root):
    socket = root / 'native'
    client = root / 'client.conf'
    client.write_text('autospawn = no\nenable-shm = no\n', encoding='utf-8')
    server = f'unix:{socket}'
    env = dict(os.environ, HOME=str(root), XDG_RUNTIME_DIR=str(root),
               PULSE_RUNTIME_PATH=str(root), PULSE_SERVER=server, PULSE_CLIENTCONFIG=str(client),
               SDL_AUDIO_DRIVER='pulseaudio', SDL_AUDIODRIVER='pulseaudio', LC_ALL='C')

    def ctl(*args, check=True):
        return subprocess.run(['pactl', f'--server={server}', *args], env=env, check=check,
                              timeout=3, text=True, capture_output=True)

    def load(description):
        module = ctl('load-module', 'module-null-sink', 'sink_name=isle_test',
                     f'sink_properties=device.description={description}').stdout.strip()
        ctl('set-default-sink', 'isle_test')
        return module

    daemon_log = root / 'daemon.log'
    test_log = root / 'test.log'
    with daemon_log.open('wb') as log, test_log.open('wb') as errors:
        pulse = subprocess.Popen(['pulseaudio', '-n', '--daemonize=no', '--use-pid-file=no',
                                  '--exit-idle-time=-1', '--disable-shm=yes', '--realtime=no',
                                  '--high-priority=no', '--log-target=stderr',
                                  f'--load=module-native-protocol-unix socket={socket} auth-anonymous=yes'],
                                 env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        test = None
        try:
            wait_for(lambda: socket.exists() and ctl('info', check=False).returncode == 0,
                     'private PulseAudio server did not start')
            test = subprocess.Popen([executable, '--pulse-default-loss'], env=env, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=errors, text=True)
            with test.stdin as commands, test.stdout as receipts:
                def expect(marker):
                    if not select.select([receipts], [], [], 9)[0]:
                        raise RuntimeError(f'timed out waiting for transport phase {marker}')
                    actual = receipts.readline().strip()
                    if actual != marker:
                        status = test.wait(timeout=3) if not actual else test.poll()
                        raise RuntimeError(f'expected transport phase {marker}; got {actual!r}, exit={status}')

                def send(command):
                    print(command, file=commands, flush=True)

                expect('EMPTY')
                module = load('IsleFirst')
                send('IsleFirst')
                expect('REMOVE_DEFAULT')
                wait_for(lambda: ctl('list', 'short', 'sink-inputs').stdout.strip(),
                         'SDL never opened an actual PulseAudio stream')
                ctl('unload-module', module)
                if ctl('list', 'short', 'sinks').stdout.strip():
                    raise RuntimeError('expected private PulseAudio server to have no playback sinks')
                send('REMOVED')
                expect('RESTORE_DEFAULT')
                load('IsleRestored')
                send('IsleRestored')
                expect('PULSE_DEFAULT_LOSS_PASS')
                if test.wait(timeout=6) != 0:
                    raise RuntimeError('SDL transport did not exit successfully')
                print('PULSE_DEFAULT_LOSS_PASS')
        except Exception:
            for path in (daemon_log, test_log):
                with path.open('rb') as log:
                    log.seek(max(path.stat().st_size - 4000, 0))
                    print(log.read().decode(errors='replace'), end='')
            raise
        finally:
            if test is not None:
                stop(test)
            stop(pulse)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('audio_transport_test', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='pulse-', dir=os.environ.get('ISLE_VERIFICATION_WORKSPACE')) as scratch:
        run(args.audio_transport_test.resolve(strict=True), Path(scratch))


if __name__ == '__main__':
    main()
