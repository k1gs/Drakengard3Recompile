import os
from pathlib import Path
import subprocess
import unittest


EXE = Path(__file__).resolve().parents[1] / 'build' / 'game' / 'DrakengardRecompile.exe'


@unittest.skipUnless(os.name == 'nt' and EXE.is_file(), 'requires the native Windows build')
class GamepadFlagTests(unittest.TestCase):
    def run_gamepad_check(self, value, trace):
        env = os.environ.copy()
        for key in ('PAD_FILE', 'PAD_SCRIPT', 'PAD_STICK', 'PAD_SWEEP'):
            env.pop(key, None)
        env['PORT_AUDIO_DECODER_NATIVE'] = '0'
        env['PORT_PAD_TRACE'] = trace
        for key in ('PAD_AUTOPRESS', 'YDKJ_INJECT_PAD', 'PAD_NO_KEYBOARD',
                    'PORT_KEYBOARD_ONLY', 'PORT_SKIP_MOVIES', 'PAD_ALWAYS_CHANGE'):
            env[key] = value
        result = subprocess.run(
            [EXE, '--check-gamepad'], env=env, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, errors='replace', timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        return result.stdout

    def test_idle_pad_with_disabled_input_flags(self):
        # Pass real empty strings through the child environment. Removing a
        # variable in the test process would miss the manual-launch regression.
        for value in ('', '0'):
            with self.subTest(value=value):
                self.assertNotIn('[pad-trace]', self.run_gamepad_check(value, trace=value))

    def test_trace_observes_down_and_cross_at_both_ends(self):
        output = self.run_gamepad_check('0', trace='1')
        for source in ('SDL', 'guest'):
            for buttons, down_pressure in [('0040', 255), ('4000', 0)]:
                with self.subTest(source=source, buttons=buttons):
                    expected = f'source={source} port=0 buttons={buttons} down_pressure={down_pressure}'
                    self.assertIn(expected, output)
