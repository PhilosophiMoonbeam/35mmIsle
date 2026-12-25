"""Behavioral tests for the Linux verification workspace CLI."""

import os
from pathlib import Path
import select
import shutil
import signal
import subprocess
import sys
import unittest

WRAPPER = Path(__file__).resolve().parents[1] / 'tools' / 'verification_workspace.py'


def command(code, seconds=None):
    options = [] if seconds is None else ['--managed-cleanup', str(seconds)]
    return [sys.executable, str(WRAPPER), *options, '--', sys.executable, '-c', code]


class VerificationWorkspaceTests(unittest.TestCase):
    def owned_workspace(self, text):
        root = Path(text.strip())
        self.assertEqual(root.parent, Path('/var/tmp'))
        self.assertTrue(root.name.startswith('35mmisle-run-'))
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        return root

    def test_retirement_signal_reaches_owner_not_cleanup_worker(self):
        code = '''
import os
from pathlib import Path
import signal
import subprocess
import sys

signal.signal(signal.SIGTERM, lambda *_: Path('retire').touch())
with subprocess.Popen([sys.executable, '-c', """
import os
from pathlib import Path
import time

while not Path('retire').exists():
    time.sleep(.02)
time.sleep(3.25)
os.close(os.open(os.environ['ISLE_VERIFICATION_CLEANUP_RECEIPT'], os.O_CREAT | os.O_EXCL, 0o400))
"""]) as worker:
    print(Path.cwd(), flush=True)
    sys.exit(worker.wait())
'''
        with subprocess.Popen(command(code, seconds=8), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as wrapper:
            assert wrapper.stdout is not None
            try:
                self.assertTrue(select.select([wrapper.stdout], [], [], 4)[0], 'owner did not start')
                root = self.owned_workspace(wrapper.stdout.readline())
                wrapper.terminate()
                _, stderr = wrapper.communicate(timeout=12)
            finally:
                if wrapper.poll() is None:
                    wrapper.terminate()
                    wrapper.communicate(timeout=12)
        self.assertEqual(wrapper.returncode, 128 + signal.SIGTERM, stderr)
        self.assertFalse(root.exists(), stderr)

    def test_missing_or_invalid_receipt_retains_recovery_state(self):
        cases = {
            'missing': 'pass',
            'wrong mode': 'receipt.touch(mode=0o600)',
            'symbolic link': 'receipt.symlink_to("unremoved")',
            'hard link': 'Path("unremoved").chmod(0o400); os.link("unremoved", receipt)',
            'nonempty': 'receipt.write_bytes(b"not an empty receipt"); receipt.chmod(0o400)',
        }
        for kind, step in cases.items():
            with self.subTest(kind=kind):
                code = f'''
import os
from pathlib import Path
Path('unremoved').touch()
print(Path.cwd(), flush=True)
receipt = Path(os.environ['ISLE_VERIFICATION_CLEANUP_RECEIPT'])
{step}
'''
                result = subprocess.run(command(code, seconds=1), capture_output=True, text=True, timeout=5)
                root = self.owned_workspace(result.stdout)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertTrue((root / 'unremoved').is_file(), result.stderr)

    def test_unmanaged_command_needs_no_receipt(self):
        result = subprocess.run(
            command('import os; from pathlib import Path; print(Path.cwd()); '
                    'assert "ISLE_VERIFICATION_CLEANUP_RECEIPT" not in os.environ'),
            env={**os.environ, 'ISLE_VERIFICATION_CLEANUP_RECEIPT': '/not-the-owner-receipt'},
            capture_output=True, text=True, timeout=5,
        )
        root = self.owned_workspace(result.stdout)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(root.exists())


if __name__ == '__main__':
    unittest.main()
