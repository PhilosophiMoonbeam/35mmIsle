#!/usr/bin/env python3
"""Exercise actual SDL PulseAudio hotplug against private software endpoints."""
import argparse
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
import time


FAILED_DEFAULT_MIGRATION = 'failed-default-migration'
CASES = ('default-loss', 'direction-removal', 'replace-default', 'daemon-loss', 'startup-migration',
         FAILED_DEFAULT_MIGRATION)
RESCUE_REFUSAL = 'ACTUAL_PULSE_ADMISSION_REFUSED destination=isle_rescue'


def build_rescue_refusal(root):
    if sys.platform != 'linux':
        raise RuntimeError('failed default migration requires Linux glibc and dynamically loaded libpulse')
    library = root / 'pulse-refuse-rescue.so'
    # SDL obtains the real libpulse function via dlsym on its dlopen handle.
    # Return a delegate solely for that entry point. The original connection
    # and every other backend operation still run against the private daemon.
    source = r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pulse/pulseaudio.h>
#include <string.h>
#include <unistd.h>

static __typeof__(&pa_stream_connect_playback) real_playback;

static int connect_playback(pa_stream *stream, const char *sink, const pa_buffer_attr *buffer,
                            pa_stream_flags_t flags, const pa_cvolume *volume, pa_stream *sync)
{
    if (sink && strcmp(sink, "isle_rescue") == 0) {
        static const char refusal[] = "ACTUAL_PULSE_ADMISSION_REFUSED destination=isle_rescue\n";
        if (write(STDERR_FILENO, refusal, sizeof refusal - 1) != (ssize_t)(sizeof refusal - 1))
            _exit(125);
        return -1;
    }
    return real_playback(stream, sink, buffer, flags, volume, sync);
}

void *dlsym(void *handle, const char *name)
{
    void *(*lookup)(void *, const char *) = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34");
    if (!lookup) {
        static const char error[] = "Pulse refusal fixture requires glibc dlsym@GLIBC_2.34\n";
        (void)write(STDERR_FILENO, error, sizeof error - 1);
        _exit(125);
    }
    void *symbol = lookup(handle, name);
    if (symbol && strcmp(name, "pa_stream_connect_playback") == 0) {
        Dl_info info;
        if (dladdr(symbol, &info)) {
            const char *file = strrchr(info.dli_fname, '/');
            file = file ? file + 1 : info.dli_fname;
            if (strncmp(file, "libpulse.so.", sizeof "libpulse.so." - 1) == 0) {
                real_playback = symbol;
                return connect_playback;
            }
        }
    }
    return symbol;
}
'''
    try:
        subprocess.run(['cc', '-std=c17', '-shared', '-fPIC', '-Wall', '-Wextra', '-Werror',
                        '-x', 'c', '-', '-o', library, '-ldl'],
                       input=source, text=True, check=True, timeout=10)
    except (FileNotFoundError, subprocess.CalledProcessError) as error:
        raise RuntimeError('failed default migration requires a C compiler and libpulse development headers') from error
    return library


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


def run(executable, root, case):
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

    def load_sink(name, description, *options):
        module = ctl('load-module', 'module-null-sink', f'sink_name={name}',
                     f'sink_properties=device.description={description}', *options).stdout.strip()
        ctl('set-default-sink', name)
        return module

    def load_source(name, description):
        return ctl('load-module', 'module-null-source', f'source_name={name}',
                   f'description={description}').stdout.strip()

    def endpoints(kind):
        return {name: index for index, name, *_ in
                (line.split() for line in ctl('list', 'short', kind).stdout.splitlines())}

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
            test_env = env
            if case == 'direction-removal':
                source = load_source('isle_input', 'IsleInput')
                original = load_sink('isle_test', 'IsleFirst')
                load_source('isle_other_input', 'IsleOtherInput')
                ctl('set-default-source', 'isle_other_input')
                if endpoints('sources')['isle_input'] != endpoints('sinks')['isle_test']:
                    raise RuntimeError('fixture needs a shared input/output backend index')
            elif case in ('replace-default', 'daemon-loss'):
                original = load_sink('isle_test', 'IsleFirst')
                load_sink('isle_fallback', 'IsleFallback')
                ctl('set-default-sink', 'isle_test')
                if case == 'daemon-loss':
                    load_source('isle_input', 'IsleInput')
                    ctl('set-default-source', 'isle_input')
            elif case == 'startup-migration':
                load_sink('isle_test', 'IsleFirst', 'rate=44100')
                load_sink('isle_fallback', 'IsleFallback', 'rate=48000')
                ctl('set-default-sink', 'isle_test')
            elif case == FAILED_DEFAULT_MIGRATION:
                original = load_sink('isle_test', 'IsleFirst')
                load_sink('isle_rescue', 'IsleRescue')
                ctl('set-default-sink', 'isle_test')
                test_env = dict(env, LD_PRELOAD=str(build_rescue_refusal(root)))
                test_env.pop('PULSE_SINK', None)
            option = '--startup-migration' if case == 'startup-migration' else f'--pulse-{case}'
            test = subprocess.Popen([executable, option], env=test_env, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=errors, text=True)
            with test.stdin as commands, test.stdout as receipts:
                def expect(marker, *, prefix=False):
                    if not select.select([receipts], [], [], 9)[0]:
                        raise RuntimeError(f'timed out waiting for transport phase {marker}')
                    actual = receipts.readline().strip()
                    if not (actual.startswith(marker) if prefix else actual == marker):
                        status = test.wait(timeout=3) if not actual else test.poll()
                        raise RuntimeError(f'expected transport phase {marker}; got {actual!r}, exit={status}')

                def send(command):
                    print(command, file=commands, flush=True)

                if case == 'direction-removal':
                    expect('REMOVE_SOURCE')
                    ctl('unload-module', source)
                    send('REMOVED')
                    expect('SELECT_SURVIVOR')
                    load_sink('isle_survivor', 'IsleSurvivor')
                    survivor = endpoints('sinks')['isle_survivor']
                    if endpoints('sources')['isle_test.monitor'] != survivor:
                        raise RuntimeError('old sink monitor must share the surviving playback index')
                    send('MIGRATE')
                    expect('MIGRATED')
                    wait_for(lambda: survivor in endpoints('sink-inputs'),
                             'SDL never routed real output to the surviving PulseAudio sink')
                    ctl('unload-module', original)
                    if endpoints('sinks') != {'isle_survivor': survivor}:
                        raise RuntimeError('PulseAudio must keep the intended surviving sink')
                    send('REMOVED')
                    terminal = 'PULSE_DIRECTION_REMOVAL_PASS'
                elif case == 'replace-default':
                    expect('REPLACE_DEFAULT')
                    opening = endpoints('sinks')['isle_test']
                    wait_for(lambda: opening in endpoints('sink-inputs'),
                             'SDL never routed to the original PulseAudio sink')
                    # Stop only this private child so every server-info request
                    # sees the new ID under the original default name.
                    test.send_signal(signal.SIGSTOP)
                    try:
                        def stopped():
                            pid, status = os.waitpid(test.pid, os.WNOHANG | os.WUNTRACED)
                            if pid and not os.WIFSTOPPED(status):
                                raise RuntimeError('SDL transport exited before replacement')
                            return pid != 0

                        wait_for(stopped, 'SDL child did not stop for atomic fixture replacement')
                        ctl('unload-module', original)
                        load_sink('isle_test', 'IsleRestored')
                        replacement = endpoints('sinks')['isle_test']
                        if replacement == opening:
                            raise RuntimeError('expected a fresh backend ID for the same sink name')
                    finally:
                        test.send_signal(signal.SIGCONT)
                    send('REPLACED')
                    expect('ROUTED_REPLACEMENT')
                    wait_for(lambda: replacement in endpoints('sink-inputs'),
                             'SDL never routed actual output to the new same-name sink')
                    send('DRAIN')
                    terminal = 'PULSE_REPLACE_DEFAULT_PASS'
                elif case == FAILED_DEFAULT_MIGRATION:
                    expect('REMOVE_MIGRATION_DEFAULT')
                    sinks = endpoints('sinks')

                    def sink_inputs():
                        return [line.split()[:2] for line in ctl('list', 'short', 'sink-inputs').stdout.splitlines()]

                    inputs = sink_inputs()
                    if len(inputs) != 1 or inputs[0][1] != sinks['isle_test']:
                        raise RuntimeError('SDL must route exactly one real stream to the original Pulse sink')
                    original_input = inputs[0][0]
                    ctl('unload-module', original)
                    send('REMOVED')
                    expect('OLD_PHYSICAL_REMOVED')
                    if endpoints('sinks') != {'isle_rescue': sinks['isle_rescue']}:
                        raise RuntimeError('private Pulse server must retain only the rescue sink')
                    # Pulse may auto-select the rescue on unload, so the test
                    # child must already be intercepting this one destination.
                    ctl('set-default-sink', 'isle_rescue')

                    def rescue_refused():
                        if test.poll() is not None:
                            raise RuntimeError('SDL transport exited before the Pulse refusal was witnessed')
                        return RESCUE_REFUSAL in test_log.read_text(errors='replace').splitlines()

                    wait_for(rescue_refused, 'SDL did not reach the real libpulse rescue playback connection')
                    # Pulse itself can move the already-open stream on removal.
                    # That stream is not evidence of a successful SDL migration.
                    if any(index != original_input for index, _ in sink_inputs()):
                        raise RuntimeError('Pulse admitted a new playback stream despite the rescue refusal')
                    print(RESCUE_REFUSAL)
                    send('RESCUE_REFUSED')
                    terminal = 'PULSE_FAILED_DEFAULT_MIGRATION_PASS'
                elif case == 'daemon-loss':
                    expect('STOP_DAEMON')
                    sinks = endpoints('sinks')
                    if set(sinks) != {'isle_test', 'isle_fallback'}:
                        raise RuntimeError('daemon loss needs both the actual default and an unopened alternative')
                    wait_for(lambda: [line.split()[1] for line in ctl('list', 'short', 'sink-inputs').stdout.splitlines()]
                             == [sinks['isle_test']],
                             'SDL never routed exactly one stream to the original PulseAudio default')
                    pulse.terminate()
                    if pulse.wait(timeout=4) != 0:
                        raise RuntimeError('the private PulseAudio daemon did not exit normally')
                    send('DAEMON_EXITED')
                    terminal = 'PULSE_DAEMON_LOSS_PASS'
                elif case == 'startup-migration':
                    def require_rate(sink, rate):
                        sinks = [line.split() for line in ctl('list', 'short', 'sinks').stdout.splitlines()]
                        inputs = [line.split() for line in ctl('list', 'short', 'sink-inputs').stdout.splitlines()]
                        endpoint = next(row for row in sinks if row[1] == sink)
                        if (endpoint[-2] != rate or len(inputs) != 1 or
                                inputs[0][1] != endpoint[0] or inputs[0][-1] != rate):
                            raise RuntimeError(f'expected one {rate} Pulse stream at {sink}; '
                                               f'actual sinks {sinks}, inputs {inputs}')
                    expect('STARTUP_DEFAULT\tIsleFirst')
                    send('IsleFallback')
                    expect('STARTUP_OPEN\t', prefix=True)
                    require_rate('isle_test', '44100Hz')
                    ctl('set-default-sink', 'isle_fallback')
                    send('MIGRATE')
                    expect('STARTUP_PERIODS\t', prefix=True)
                    require_rate('isle_fallback', '48000Hz')
                    send('DRAIN')
                    terminal = 'STARTUP_MIGRATION_PASS'
                else:
                    expect('EMPTY')
                    module = load_sink('isle_test', 'IsleFirst')
                    send('IsleFirst')
                    expect('REMOVE_DEFAULT')
                    wait_for(lambda: endpoints('sink-inputs'), 'SDL never opened an actual PulseAudio stream')
                    ctl('unload-module', module)
                    if endpoints('sinks'):
                        raise RuntimeError('expected private PulseAudio server to have no playback sinks')
                    send('REMOVED')
                    expect('RESTORE_DEFAULT')
                    load_sink('isle_test', 'IsleRestored')
                    send('IsleRestored')
                    terminal = 'PULSE_DEFAULT_LOSS_PASS'
                expect(terminal)
                if test.wait(timeout=6) != 0:
                    raise RuntimeError('SDL transport did not exit successfully')
                print(terminal)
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
    parser.add_argument('--case', choices=CASES, help='run only the selected private Pulse scenario')
    args = parser.parse_args()
    executable = args.audio_transport_test.resolve(strict=True)
    for case in (args.case,) if args.case else CASES:
        with tempfile.TemporaryDirectory(prefix='pulse-', dir=os.environ.get('ISLE_VERIFICATION_WORKSPACE')) as scratch:
            run(executable, Path(scratch), case)


if __name__ == '__main__':
    main()
