import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from prepare_spu_dispatch import specialize_interpreter_tracing


class InterpreterTraceTests(unittest.TestCase):
    def test_unconditional_work_survives_between_trace_hooks(self):
        loop = '''    for (;;) {
        if (_g1>0) {
            record_gate();
        }
        check_guest_state(ctx);
        if (_tr>0) { ring[rc&63]=ctx->pc; rc++; if(rn<64)rn++; }
        steps++;
        { static _Thread_local unsigned samples;
            sample_pc(ctx);
        }
        if (_tr>0 && _cap && steps == _cap) {
            return report_step_cap(ctx);
        }
        service_guest_event(ctx);
        if (spu_step(ctx)) { return ctx->stop_code; }
    }'''
        source = '    uint32_t ring[64]; int rc=0, rn=0;\n' + loop + '\n}\n\nvoid spu_dispatch('
        prepared = specialize_interpreter_tracing(source)
        plain, traced = prepared.split(loop)
        self.assertEqual(traced, '\n}\n\nvoid spu_dispatch(')
        operations = [line.strip() for line in plain.splitlines() if line.startswith('            ')]
        self.assertEqual(operations, [
            'check_guest_state(ctx);',
            'steps++;',
            'service_guest_event(ctx);',
            'if (spu_step(ctx)) { return ctx->stop_code; }',
        ])
