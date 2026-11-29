import os
from pathlib import Path
import subprocess
import unittest


EXE = Path(__file__).resolve().parents[1] / 'build' / 'game' / 'DrakengardRecompile.exe'


@unittest.skipUnless(os.name == 'nt' and EXE.is_file(), 'requires the native Windows build')
class GamepadFlagTests(unittest.TestCase):
    def test_idle_pad_with_disabled_input_flags(self):
        # Pass real empty strings through the child environment. Removing a
        # variable in the test process would miss the manual-launch regression.
        env = os.environ.copy()
        for key in ('PAD_FILE', 'PAD_SCRIPT', 'PAD_STICK', 'PAD_SWEEP'):
            env.pop(key, None)
        env['PORT_AUDIO_DECODER_NATIVE'] = '0'
        for value in ('', '0'):
            with self.subTest(value=value):
                for key in ('PAD_AUTOPRESS', 'YDKJ_INJECT_PAD', 'PAD_NO_KEYBOARD',
                            'PORT_KEYBOARD_ONLY', 'PORT_SKIP_MOVIES', 'PAD_ALWAYS_CHANGE'):
                    env[key] = value
                result = subprocess.run(
                    [EXE, '--check-gamepad'], env=env, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, text=True, errors='replace', timeout=30,
                )
                self.assertEqual(result.returncode, 0, result.stdout)
