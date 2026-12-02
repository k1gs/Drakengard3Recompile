/* The FIFO owner sleeps between drains. Arm the address before checking the
 * label a second time so a store between the first read and the wait can wake
 * the owner. Only the ordinary ACQUIRE comparison advances the packet. */
static u32 port_read_semaphore_label(u32 address, u32 expected)
{
    u32 observed = vm_read32(address);
    if (observed != expected) {
        if (!cellGcm_fifo_kick_event()) return observed;
        InterlockedExchange(&port_semaphore_wait_address, (LONG)address);
        observed = vm_read32(address);
    }
    if (observed == expected && port_semaphore_wait_address)
        InterlockedExchange(&port_semaphore_wait_address, 0);
    return observed;
}

static void port_signal_semaphore_store(u32 ea, u32 size)
{
    const u64 end = (u64)ea + size;
    const u32 base = GCM_LABEL_GUEST_BASE;
    /* OFFSET is masked to 16 bits; even an unaligned last label is four bytes. */
    if (!size || end <= base || (u64)ea >= (u64)base + 0x10003u) return;

    /* The producer has already written the bytes. Pair this full barrier with
     * the owner's exchange and re-read, including stores from another core. */
    const u32 waiting = (u32)InterlockedCompareExchange(&port_semaphore_wait_address, 0, 0);
    if (waiting && end > waiting && (u64)ea < (u64)waiting + sizeof(u32))
        SetEvent(s_gcm_kick_ev);
}
