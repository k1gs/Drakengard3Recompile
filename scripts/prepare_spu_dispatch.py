"""Make unresolved SPU dispatch and interpreter gaps fail with a local LS capture."""
import re
from textwrap import indent

from compat_source import resolve_local_includes


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Pinned SPU dispatch source changed: ' + old[:80])
    return text.replace(old, new)


def specialize_interpreter_tracing(text):
    """Select tracing once per interpreter entry. Both loops execute the same SDK step."""
    ring = '    uint32_t ring[64]; int rc=0, rn=0;\n'
    begin = text.index(ring) + len(ring)
    end = text.index('\n}\n\nvoid spu_dispatch(', begin)
    loop = text[begin:end]
    # Remove only these complete, optional SDK trace statements. Any other
    # instruction accounting, host service or rejoin check stays in both loops.
    plain = loop
    block_end = '\n        }\n'
    for opening in ('if (_g1>0) {', '{ static _Thread_local unsigned samples;',
                    'if (_tr>0 && _cap && steps == _cap) {'):
        start = plain.index('\n        ' + opening + '\n') + 1
        stop = plain.index(block_end, start) + len(block_end)
        plain = plain[:start] + plain[stop:]
    plain = replace_once(plain, '        if (_tr>0) { ring[rc&63]=ctx->pc; rc++; if(rn<64)rn++; }\n', '')
    plain = re.sub(r'^        /\* SPU_STEPCAP=N:.*?\*/\n', '', plain, count=1, flags=re.M | re.S)
    select = '    if (_tr <= 0 && _g1 <= 0 && !profile_enabled) {\n'
    return text[:begin] + select + indent(plain, '    ') + '\n    }\n' + loop + text[end:]


def specialize_interpreter_operands(text):
    """Decode operands in the SDK case that consumes them."""
    groups = {
        'SIGNED7': 'shli shlhi roti rotmi rotmai rothi shlqbii shlqbyi rotqbii rotqbyi rotqmbyi rotqmbii',
        'UNSIGNED7': 'cbd chd cwd cdd',
        'UNSIGNED8': 'cflts cfltu csflt cuflt',
        'SIGNED10': ('ai sfi ahi sfhi mpyi andi ori xori andbi andhi orhi orbi xorhi xorbi '
                     'ceqi cgti clgti ceqbi cgtbi clgtbi ceqhi cgthi clgthi heqi hgti hlgti'),
        'QUAD_OFFSET': 'lqd stqd',
        'SIGNED16': 'il',
        'UNSIGNED16': 'ilh ilhu iohl fsmbi',
        'UNSIGNED18': 'ila',
        'STOP_CODE': 'stop',
        'IMMEDIATE_NONE': 'stopd',
        'ABSOLUTE_QUAD': 'lqa stqa',
        'RELATIVE_QUAD': 'lqr stqr',
        'ABSOLUTE_BRANCH': 'bra brasl',
        'RELATIVE_BRANCH': 'br brsl brz brnz brhz brhnz',
    }
    formats = {op: fmt for fmt, ops in groups.items() for op in ops.split()}
    checks = {}

    def operands(match):
        cases, body = match.groups()
        names = re.findall(r'case SPU_(\w+):', cases)
        if re.search(r'\bI\b', body):
            immediate = {
                op: formats[op] for op in names
                if op in formats and not formats[op].endswith(('BRANCH', 'QUAD'))
            }
            if not immediate:
                raise ValueError('Missing SPU immediate format: ' + cases)
            checks.update(immediate)
            variants = set(immediate.values())
            if variants == {'STOP_CODE', 'IMMEDIATE_NONE'}:
                expr = '(op == SPU_stop ? port_decode_immediate(PORT_STOP_CODE, insn) : 0)'
            elif len(variants) == 1:
                expr = f'port_decode_immediate(PORT_{variants.pop()}, insn)'
            else:
                raise ValueError('Mixed SPU immediate formats: ' + cases)
            body = re.sub(r'\bI\b', expr, body)
        if 'd.tgt' in body:
            targets = {
                op: formats[op] for op in names
                if op in formats and formats[op].endswith(('BRANCH', 'QUAD'))
            }
            if not targets:
                raise ValueError('Missing SPU target format: ' + cases)
            checks.update(targets)
            absolute = [op for op, fmt in targets.items() if fmt.startswith('ABSOLUTE')]
            base = 'pc'
            if len(absolute) == len(targets):
                base = '0'
            elif len(absolute) == 1:
                base = f'(op == SPU_{absolute[0]} ? 0 : pc)'
            elif absolute:
                raise ValueError('Mixed SPU absolute and relative targets: ' + cases)
            mask = '0x3fff0u' if all(fmt.endswith('QUAD') for fmt in targets.values()) else '0x3ffffu'
            body = body.replace('d.tgt', f'port_decode_target(insn, {base}, {mask})')
        return cases + body

    step_start = 'static inline int spu_step(spu_context* ctx)'
    step_end = 'uint32_t g_spu_interp_last_pc = 0;'
    start, end = text.index(step_start), text.index(step_end)
    step = text[start:end]
    step = replace_once(step, '    spu_ins d; spu_decode1(insn, pc, &d);',
                        '    const spu_op op = (spu_op)port_opcodes[insn >> 21];')
    step = re.sub(r'((?:case SPU_\w+:\s*)+)(.*?)(?=case SPU_|\Z)', operands, step, flags=re.S)
    if checks != formats:
        raise ValueError('SPU interpreter operand cases changed: ' + ', '.join(sorted(formats.keys() - checks.keys())))
    step = step.replace('d.op', 'op').replace('d.ch', 'port_register_index(insn, 7)')
    if re.search(r'\bd\.|\bI\b', step):
        raise ValueError('Unhandled SPU interpreter operand')
    table = 'static const enum PortOperandFormat port_step_formats[SPU_OP_COUNT] = {\n'
    table += ''.join(f'    [SPU_{op}] = PORT_{fmt},\n' for op, fmt in sorted(checks.items()))
    table += '};\n#include "checks/spu_instruction_decode.inc"\n\n'
    text = text[:start] + step + table + text[end:]
    for field, shift in (('rt', 0), ('ra', 7), ('rb', 14), ('rc', 21)):
        text = text.replace(f'ctx->gpr[d.{field}]', f'ctx->gpr[port_register_index(insn, {shift})]')
    return replace_once(text, '#define I   (d.imm)\n', '')


def prepare(sdk, output):
    for name in ('spu_channels', 'spu_interp', 'spu_dispatch_mt'):
        source = sdk / 'runtime/spu' / (name + '.c')
        text = source.read_text(encoding='utf-8')
        if name == 'spu_channels':
            # Registry entries are append-only. Ignore an empty address before
            # looking through unrelated images in the same hash bucket. Entries
            # that may have been evicted still go through the full registry.
            text = '#include "runtime/spu_registry_bitmap.h"\n' + text
            hook = 'static uint32_t s_hash_head[SPU_FN_HASH_SIZE];'
            text = replace_once(text, hook, hook + '\n_Atomic uint32_t port_registered_pc[PORT_SPU_REGISTRY_WORDS];')
            hook = '    uint32_t i = s_registry_count;'
            text = replace_once(text, hook, '''    if (!(addr & 3u) && addr < 0x40000u)
        atomic_fetch_or_explicit(&port_registered_pc[addr >> 7], 1u << ((addr >> 2) & 31u), memory_order_relaxed);
''' + hook)
            # Notify queue waiters only after successful atomic publication and
            # after releasing the lock-line lock. Keep the SDK event-flag hook.
            for indent in ('            ', '        '):
                anchor='\n'+indent+'spu_taskset_line_committed(ea & ~127u);'
                text=replace_once(text,anchor,
                    anchor+'\n'+indent+'port_queue_line_committed(ea & ~127u);')
            text='void port_queue_line_committed(uint32_t);\n'+text
            anchor='    if (channel_is_mfc(channel)) {\n        /* Atomic line ops'
            text = replace_once(text, anchor,
                '    if (channel_is_mfc(channel)) {\n'
                '        if(channel==MFC_Cmd) port_task_dma_context(ctx);\n        /* Atomic line ops')
            text = 'void port_task_dma_context(spu_context*);\n' + text
            text = replace_once(text,
                '    uint32_t lsa = (uint32_t)(ls - ctx->ls);',
                '    port_task_dma_trace(ctx,ea,ls,size);\n'
                '    uint32_t lsa = (uint32_t)(ls - ctx->ls);')
            text = 'void port_task_dma_trace(spu_context*,uint32_t,const uint8_t*,uint32_t);\n' + text
            text = replace_once(text,
                '        memcpy(ls, mem, MFC_ATOMIC_LINE);              /* line -> local store */',
                '        memcpy(ls, mem, MFC_ATOMIC_LINE);              /* line -> local store */\n'
                '        port_task_dma_trace(ctx,ea,ls,MFC_ATOMIC_LINE);')
            text = replace_once(text, '    ctx->pc &= SPU_LS_MASK;',
                '    ctx->pc &= SPU_LS_MASK;\n'
                '    /* Image 55 text starts at 0x3000; zero is missing policy memory. */\n'
                '    if(ctx->image_id==55 && !ctx->pc) port_spu_branch_missing(ctx);')
            text = replace_once(text, 'static uint64_t spu_host_ns(void)\n{', r'''/* Differential fixtures control time on their own thread only. Normal
 * execution never installs this callback and keeps the actual host clock. */
static _Thread_local uint64_t (*port_test_clock)(void);
void port_spu_set_test_clock(uint64_t (*clock_fn)(void)) { port_test_clock=clock_fn; }
static uint64_t spu_host_ns(void)
{
    if(port_test_clock) return port_test_clock();''')
            text = replace_once(text,
                '    return (spu_lifted_fn)spu_lookup(lsa, ctx ? ctx->image_id : 0);',
                '    spu_lifted_fn dsp=(spu_lifted_fn)port_msdsp_lookup(ctx,lsa);\n'
                '    if(dsp) return dsp;\n'
                '    return (spu_lifted_fn)spu_lookup(lsa, ctx ? ctx->image_id : 0);')
            text = replace_once(text, '    spu_fn fn = NULL;\n    int code_owner = 0;',
                '    spu_fn fn = port_msdsp_lookup(ctx,ctx->pc);\n'
                '    if(fn) { fn(ctx); return; }\n    int code_owner = 0;')
            text = replace_once(text,
                '            memcpy(mem, ls, MFC_ATOMIC_LINE);          /* commit local store */',
                '            memcpy(mem, ls, MFC_ATOMIC_LINE);          /* commit local store */\n'
                '            port_lf_atomic_trace(ctx, ea, ls);')
            text = 'void port_lf_atomic_trace(spu_context*,uint32_t,const uint8_t*);\n' + text
            text = replace_once(text, 'void spu_halt(spu_context* ctx)\n{',
                'void spu_halt(spu_context* ctx)\n{\n'
                '    if (ctx->status == SPU_STATUS_STOPPED_BY_HALT) port_spu_branch_missing(ctx);')
            text = replace_once(text,
                's_iu = e ? 1 : 0;', 's_iu = e ? atoi(e) : 1;')
            text = text.replace('-- ending the job\\n', '-- unresolved dispatch\\n')
            text = replace_once(text, '              spu_interp_run(ctx, p);',
                '              /* Return to the host caller before interpreting its continuation. */\n'
                '              spu_interp_run_until(ctx, p, ctx->gpr[0]._u32[0] & 0x3FFFCu);')
            old = '        spu_halt(ctx);\n        return;\n    }\n    /* WWS job-code overlay match:'
            text = replace_once(text, old, old.replace('spu_halt(ctx);', 'port_spu_branch_missing(ctx);'))
            old = '    ctx->status = SPU_STATUS_STOPPED_BY_HALT;\n}\n\n/* ===========================================================================\n * Execution trace'
            text = replace_once(text, old, old.replace('ctx->status = SPU_STATUS_STOPPED_BY_HALT;', 'port_spu_branch_missing(ctx);'))
        elif name == 'spu_dispatch_mt':
            text = replace_once(text, '    uint32_t pc = ctx->pc & SPU_LS_MASK;', r'''    uint32_t pc = ctx->pc & SPU_LS_MASK;
    if(ctx->image_id==55) {
        static _Thread_local unsigned n;
        static _Thread_local uint32_t recent[32][3];
        static _Thread_local int trace=-1;
        if(trace<0) trace=getenv("PORT_TASK_RESULT_TRACE")!=NULL;
        if(trace) {
            recent[n&31][0]=pc;recent[n&31][1]=ctx->gpr[0]._u32[0];recent[n&31][2]=ctx->gpr[1]._u32[0];n++;
            if(!pc) {
                fprintf(stderr,"[task-null-branch] recent target/lr/sp:");
                unsigned count=n<32?n:32;
                for(unsigned i=n-count;i<n;i++) fprintf(stderr," %05X/%05X/%05X",recent[i&31][0],recent[i&31][1],recent[i&31][2]);
                fprintf(stderr,"\n");
            }
        }
        if(!pc) port_spu_branch_missing(ctx);
    }''')
            text = replace_once(text, '    if (!special) {',
                '    if (!special) {\n'
                '        spu_dispatch_fn dsp=port_msdsp_lookup(ctx,pc);\n'
                '        if(dsp) { ctx->pc=pc; __attribute__((musttail)) return dsp(ctx); }')
        else:
            text = '#ifdef PORT_SPU_SSE41_SHUFFLE\n#include <windows.h>\n#endif\n' + text
            hook = 'static int spu_step(spu_context* ctx)'
            # There is one caller. Inlining lets the interpreter keep its local
            # store and register state across consecutive guest instructions.
            text = replace_once(text, hook, '''#include "runtime/spu_opcode_table.inc"
#include "runtime/spu_registry_bitmap.h"
#include "runtime/spu_byte_ops.h"

#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline))
#endif
static inline int spu_step(spu_context* ctx)''')
            lookup = '|| spu_lifted_lookup(ctx, ctx->pc)'
            text = replace_once(text, lookup,
                                '|| (port_pc_may_be_registered(ctx->pc) && spu_lifted_lookup(ctx, ctx->pc))')
            for original, optimized in (
                ('spu_rotqby(A,B)', 'port_spu_rotate_bytes(A,B._u32[0])'),
                ('spu_rotqbyi(A,I)', 'port_spu_rotate_bytes(A,I)'),
                ('spu_rotqbybi(A,B)', 'port_spu_rotate_bytes(A,B._u32[0] >> 3)'),
                ('spu_cwd(A,I)', 'port_spu_word_insert_control(A._u32[0],I)'),
            ):
                text = replace_once(text, original, optimized)
            text = specialize_interpreter_operands(text)
            text = replace_once(text, '    uint32_t ring[64]; int rc=0, rn=0;',
                                '    port_begin_decode();\n'
                                '    static _Thread_local int profile_enabled = -1;\n'
                                '    if (profile_enabled < 0)\n'
                                '        profile_enabled = getenv("PORT_SPU_PROFILE") != NULL;\n'
                                '    uint32_t ring[64]; int rc=0, rn=0;')
            text = replace_once(text, 'DSTC = spu_shufb(A,B,T);',
                                'DSTC = port_spu_shuffle(A, B, T);')
            # Capture the actual inputs of the observed decoder before stepping.
            # The local fixture can then compare native execution with this interpreter.
            text = replace_once(text, '    uint64_t steps = 0;', r'''    uint64_t steps = 0;
    { static _Thread_local int captured, capture_enabled=-1;
      if(capture_enabled<0) capture_enabled=getenv("PORT_SPU_ENTRY_CAPTURE")!=NULL;
      if(!captured && capture_enabled && ctx->image_id==41 && start_lsa==0x21D20u) {
          captured=1;
          FILE* f=fopen("audio-entry-21D20.bin","wb");
          if(f) {
              uint32_t header[4]={0x41554431u,(uint32_t)ctx->image_id,start_lsa,0};
              fwrite(header,sizeof(header),1,f);fwrite(ctx->gpr,sizeof(ctx->gpr),1,f);
              fwrite(ctx->ls,1,0x40000,f);fclose(f);
              fprintf(stderr,"[spu-entry] captured real decoder inputs image=41 pc=21D20\n");
          }
      }
    }''')
            text = replace_once(text, '        steps++;', r'''        steps++;
        { static _Thread_local unsigned samples;
          if(profile_enabled && !(steps&65535u) && samples<16) {
              fprintf(stderr,"[spu-perf] image=%d entry=%05X pc=%05X steps=%llu\n",ctx->image_id,start_lsa,ctx->pc,(unsigned long long)steps);
              if(!samples) {
                  char path[128];snprintf(path,sizeof(path),"interp-%p-image%d-entry%05X.bin",(void*)ctx,ctx->image_id,start_lsa);
                  FILE* f=fopen(path,"wb");if(f){fwrite(ctx->ls,1,0x40000,f);fclose(f);}
              }
              samples++;
          }
        }''')
            old = 'ctx->pc = pc; ctx->stop_code = 0x1000; ctx->status = SPU_STATUS_STOPPED_BY_HALT; return 1;'
            text = replace_once(text, old, old.replace('return 1;', 'port_spu_branch_missing(ctx); return 1;'))
            old = '        ctx->pc = pc; ctx->status = SPU_STATUS_STOPPED_BY_HALT; return 1;'
            text = replace_once(text, old, '        ctx->pc = pc; port_spu_branch_missing(ctx); return 1;')
            text = specialize_interpreter_tracing(text)
        if name == 'spu_channels':
            hook = '    spu_lifted_fn dsp=(spu_lifted_fn)port_msdsp_lookup(ctx,lsa);'
            text = replace_once(text, hook, '    if (!port_pc_may_be_registered(lsa)) return NULL;\n' + hook)
        text = resolve_local_includes(text, source, sdk)
        text = ('#include "spu_context.h"\nvoid port_spu_branch_missing(spu_context*);\n'
                'typedef void (*port_msdsp_fn)(spu_context*);\n'
                'extern port_msdsp_fn port_msdsp_lookup(const spu_context*,uint32_t);\n' + text)
        target = output / (name + '_compat.c')
        if not target.exists() or target.read_text(encoding='utf-8') != text:
            target.write_text(text, encoding='utf-8')
