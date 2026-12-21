"""Generate ppu_loader_fast_compat.cpp with zero-overhead normal-run fast paths.

Keeps third_party/ps3recomp and dirty scripts/prepare_runtime.py untouched.
Every diagnostic mode (PPU_RWATCH, PPU_HOTMAP, PPU_FORCE_READ_ADDR, YDKJ_RWATCH,
PPU_RVAL, PPU_RVAL64, PT, PPU_WVAL, PPU_WWATCH, PPU_SPINBT, PPU_HOTREAD,
g_barrier_sync_watch, PORT_ALLOC_TRACE, PPU_CSCHECK, PS3_ICALL_GATE, etc.)
remains 100% intact on the slow path.
"""
import argparse
from pathlib import Path

from compat_source import write_if_changed

DIAG_HELPERS = r'''
/* Build459: startup-cached diagnostic gates. Default to 1 before static init
 * completes so any pre-main constructor caller safely takes the slow path. */
static uint8_t s_vm_read_diag_any  = 1;
static uint8_t s_vm_write_diag_any = 1;
static uint8_t s_icall_diag_any    = 1;

static struct VmDiagFastInit {
    VmDiagFastInit() {
        bool rd = getenv("PPU_RWATCH") != nullptr ||
                  getenv("PPU_HOTMAP") != nullptr ||
                  getenv("PPU_FORCE_READ_ADDR") != nullptr ||
                  getenv("YDKJ_RWATCH") != nullptr ||
                  getenv("PPU_RVAL") != nullptr ||
                  getenv("PPU_RVAL64") != nullptr ||
                  getenv("PT") != nullptr ||
                  getenv("PPU_WVAL") != nullptr ||
                  getenv("PPU_SPINBT") != nullptr ||
                  getenv("PPU_HOTREAD") != nullptr;
#ifdef VM_SAMPLE_READS
        rd = true;
#endif
        s_vm_read_diag_any = rd ? 1 : 0;

        bool wr = getenv("PPU_WVAL") != nullptr ||
                  getenv("PPU_WWATCH") != nullptr ||
                  getenv("PT") != nullptr;
        s_vm_write_diag_any = wr ? 1 : 0;

        bool ic = getenv("PORT_ALLOC_TRACE") != nullptr ||
                  getenv("PPU_CSCHECK") != nullptr ||
                  getenv("PS3_ICALL_GATE") != nullptr ||
                  getenv("BCTRL_RING") != nullptr ||
                  getenv("PS3_BREADCRUMB") != nullptr ||
                  getenv("PPU_TOCWATCH") != nullptr ||
                  getenv("PS3_CALLTRACE") != nullptr ||
                  getenv("PS3_PRX_CALLTRACE") != nullptr ||
                  getenv("SPURS_TRACE") != nullptr ||
                  getenv("FLOW_FORCE_RTCFG") != nullptr;
        s_icall_diag_any = ic ? 1 : 0;
    }
} s_vm_diag_fast_init;
'''

READ_FAST_WRAPPERS = r'''
static uint8_t  vm_read8_slow (uint64_t a);
static uint16_t vm_read16_slow(uint64_t a);
static uint32_t vm_read32_slow(uint64_t a);
static uint64_t vm_read64_slow(uint64_t a);

uint8_t vm_read8(uint64_t a) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_read_diag_any && ea >= 0x10000u && !vm_oob(ea, 1), 1))
        return vm_base[ea];
    return vm_read8_slow(a);
}

uint16_t vm_read16(uint64_t a) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_read_diag_any && !vm_oob(ea, 2), 1)) {
        uint16_t v;
        memcpy(&v, vm_base + ea, 2);
        return __builtin_bswap16(v);
    }
    return vm_read16_slow(a);
}

uint32_t vm_read32(uint64_t a) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_read_diag_any && ea >= 0x10000u &&
                         !spu_raw_is_reg(ea) &&
                         ea != (VM_HLE_INJECT_BASE + 0x2008u) &&
                         !vm_oob(ea, 4), 1)) {
        uint32_t v;
        memcpy(&v, vm_base + ea, 4);
        return __builtin_bswap32(v);
    }
    return vm_read32_slow(a);
}

uint64_t vm_read64(uint64_t a) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_read_diag_any && ea >= 0x10000u && !vm_oob(ea, 8), 1)) {
        uint64_t v;
        memcpy(&v, vm_base + ea, 8);
        return __builtin_bswap64(v);
    }
    return vm_read64_slow(a);
}
'''

WRITE_FAST_WRAPPERS = r'''
static void vm_write8_slow (uint64_t a, uint8_t  v);
static void vm_write16_slow(uint64_t a, uint16_t v);
static void vm_write32_slow(uint64_t a, uint32_t v);
static void vm_write64_slow(uint64_t a, uint64_t v);

void vm_write8(uint64_t a, uint8_t v) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_write_diag_any && !g_barrier_sync_watch &&
                         ea >= 0x1000u && !g_null_sweep_hi && !vm_oob(ea, 1), 1)) {
        VM_WRITE_COH(ea, &v, 1);
        return;
    }
    vm_write8_slow(a, v);
}

void vm_write16(uint64_t a, uint16_t v) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_write_diag_any && !g_barrier_sync_watch &&
                         ea >= 0x1000u && !g_null_sweep_hi && !vm_oob(ea, 2), 1)) {
        uint16_t sv = __builtin_bswap16(v);
        VM_WRITE_COH(ea, &sv, 2);
        return;
    }
    vm_write16_slow(a, v);
}

void vm_write32(uint64_t a, uint32_t v) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_write_diag_any && !g_barrier_sync_watch &&
                         !port_gpu_ppu_write_active &&
                         ea != (uint32_t)port_task_pointer_address &&
                         ea >= 0x1000u && !g_null_sweep_hi &&
                         !spu_raw_is_reg(ea) && !vm_oob(ea, 4), 1)) {
        uint32_t sv = __builtin_bswap32(v);
        VM_WRITE_COH(ea, &sv, 4);
        return;
    }
    vm_write32_slow(a, v);
}

void vm_write64(uint64_t a, uint64_t v) {
    uint32_t ea = (uint32_t)a;
    if (__builtin_expect(!s_vm_write_diag_any && !g_barrier_sync_watch &&
                         !port_gpu_ppu_write_active &&
                         ea != (uint32_t)port_task_pointer_address &&
                         ea + 4u != (uint32_t)port_task_pointer_address &&
                         ea >= 0x1000u && !g_null_sweep_hi && !vm_oob(ea, 8), 1)) {
        uint64_t sv = __builtin_bswap64(v);
        VM_WRITE_COH(ea, &sv, 8);
        return;
    }
    vm_write64_slow(a, v);
}
'''

ICALL_FAST_HEAD = r'''extern "C" void ps3_indirect_call(ppu_context* ctx)
{
    if (__builtin_expect(!s_icall_diag_any, 1)) {
        ps3_indirect_call_impl(ctx);
        return;
    }
'''

ICALL_IMPL_FAST_HEAD = r'''static void ps3_indirect_call_impl(ppu_context* ctx)
{
    g_active_ctx = ctx;
    uint32_t addr = (uint32_t)ctx->ctr;
    if (__builtin_expect(!s_icall_diag_any && addr != 0, 1)) goto port_icall_dispatch;
'''


def _replace_once(text: str, old: str, new: str, label: str) -> str:
    cnt = text.count(old)
    if cnt != 1:
        raise ValueError(f'Anchor "{label}" matched {cnt} times (expected 1)')
    return text.replace(old, new, 1)


def transform(text: str) -> str:
    # 1. Rename original read bodies to static *_slow helpers first.
    text = _replace_once(text, 'uint8_t  vm_read8 (uint64_t a) {', 'static uint8_t  vm_read8_slow (uint64_t a) {', 'vm_read8 signature')
    text = _replace_once(text, 'uint16_t vm_read16(uint64_t a) {', 'static uint16_t vm_read16_slow(uint64_t a) {', 'vm_read16 signature')
    text = _replace_once(text, 'uint32_t vm_read32(uint64_t a) {', 'static uint32_t vm_read32_slow(uint64_t a) {', 'vm_read32 signature')
    text = _replace_once(text, 'uint64_t vm_read64(uint64_t a) {', 'static uint64_t vm_read64_slow(uint64_t a) {', 'vm_read64 signature')

    # 2. Insert startup-cached diagnostic flags and fast wrappers before vm_read8_slow.
    text = _replace_once(
        text,
        'static uint8_t  vm_read8_slow (uint64_t a) {',
        DIAG_HELPERS + READ_FAST_WRAPPERS + '\nstatic uint8_t  vm_read8_slow (uint64_t a) {',
        'vm_read8_slow anchor',
    )

    # 3. Rename original write bodies to static *_slow helpers first.
    text = _replace_once(text, 'void vm_write8 (uint64_t a, uint8_t  v) {', 'static void vm_write8_slow (uint64_t a, uint8_t  v) {', 'vm_write8 signature')
    text = _replace_once(text, 'void vm_write16(uint64_t a, uint16_t v) {', 'static void vm_write16_slow(uint64_t a, uint16_t v) {', 'vm_write16 signature')
    text = _replace_once(text, 'void vm_write32(uint64_t a, uint32_t v) {', 'static void vm_write32_slow(uint64_t a, uint32_t v) {', 'vm_write32 signature')
    text = _replace_once(text, 'void vm_write64(uint64_t a, uint64_t v) {', 'static void vm_write64_slow(uint64_t a, uint64_t v) {', 'vm_write64 signature')

    # 4. Insert fast write wrappers before vm_write8_slow.
    text = _replace_once(
        text,
        'static void vm_write8_slow (uint64_t a, uint8_t  v) {',
        WRITE_FAST_WRAPPERS + '\nstatic void vm_write8_slow (uint64_t a, uint8_t  v) {',
        'vm_write8_slow anchor',
    )

    # 5. Fast-path ps3_indirect_call and skip diagnostic checks inside ps3_indirect_call_impl.
    text = _replace_once(
        text,
        'extern "C" void ps3_indirect_call(ppu_context* ctx)\n{\n',
        ICALL_FAST_HEAD,
        'ps3_indirect_call head',
    )
    text = _replace_once(
        text,
        'static void ps3_indirect_call_impl(ppu_context* ctx)\n{\n    g_active_ctx = ctx;\n',
        ICALL_IMPL_FAST_HEAD,
        'ps3_indirect_call_impl head',
    )
    text = _replace_once(
        text,
        '    uint32_t addr = (uint32_t)ctx->ctr;\n    /* PS3_CALLTRACE=N:',
        '    /* PS3_CALLTRACE=N:',
        'remove duplicate addr decl',
    )
    text = _replace_once(
        text,
        '    ppu_fn fn = ppu_lookup(addr);',
        'port_icall_dispatch:\n    ppu_fn fn = ppu_lookup(addr);',
        'ps3_indirect_call_impl dispatch label',
    )
    return text


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--in', dest='src', type=Path, required=True)
    p.add_argument('--out', dest='dst', type=Path, required=True)
    a = p.parse_args()
    src_text = a.src.read_text(encoding='utf-8')
    out_text = transform(src_text)
    write_if_changed(a.dst, out_text)
    print(f'Prepared {a.dst} ({len(out_text)} bytes)')


if __name__ == '__main__':
    main()
