import unittest
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from prepare_fragment_precision import prepare
from prepare_texcoord_varyings import prepare_fragment_inputs


class FragmentPrecisionTests(unittest.TestCase):
    def test_half_destination_rounds_before_storage(self):
        source = prepare_fragment_inputs(
            (ROOT / "third_party/ps3recomp/libs/video/rsx_fp_decompiler.c").read_text()
        )
        result = prepare(source)
        self.assertIn('rsx_round_half(_v)', result)
        self.assertIn('const char* half_round = (has_dest && dst_half)', result)
        self.assertIn('%s%s %s[%u]', result)
        self.assertIn('sat, half_round', result)


if __name__ == "__main__":
    unittest.main()
