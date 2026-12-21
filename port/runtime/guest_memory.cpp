// Windows demand paging for the flat guest address space.
#include "host.h"
#include "service_memory.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C"
{
    uint8_t *vm_base = nullptr;
    extern uint32_t ppu_vm_size;
    extern uint32_t ppu_hle_inject_base;
}

namespace
{
// Textures can overlap and different cache entries can describe the same bytes.
// Remember a write after Windows clears its bit, so every such entry sees it.
constexpr uint64_t address_limit = UINT64_C(1) << 32;
constexpr size_t page_size = 4096;
constexpr size_t query_pages = 1024;
constexpr size_t pass_block_pages = query_pages;
constexpr size_t pass_block_bytes = pass_block_pages * page_size; /* 4 MiB */
constexpr size_t pass_block_count = static_cast<size_t>(address_limit / pass_block_bytes);
uint64_t page_writes[address_limit / page_size];
uint64_t latest_write = 1;
DWORD watched_page_size;
uint32_t pass_block_epoch[pass_block_count];
uint32_t current_pass_epoch = 0;
unsigned pass_depth = 0;

bool drain_write_watch_range(uint64_t start_page_byte, uint64_t end_page_byte)
{
    static void *written[query_pages];
    for (uint64_t page = start_page_byte; page < end_page_byte;)
    {
        const size_t length = static_cast<size_t>(
            std::min<uint64_t>(end_page_byte - page, query_pages * page_size));
        ULONG_PTR count = query_pages;
        DWORD granularity = 0;
        // Read and reset atomically, with room for every page in this range.
        if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, vm_base + page, length, written, &count,
                          &granularity) != 0 || granularity != page_size)
        {
            watched_page_size = 0;
            std::fprintf(stderr, "[write-watch] write tracking unavailable; falling back\n");
            return false;
        }
        if (count)
        {
            if (++latest_write == 0)
            {
                watched_page_size = 0;
                return false;
            }
            for (ULONG_PTR i = 0; i < count; ++i)
            {
                const size_t offset = static_cast<size_t>(static_cast<uint8_t *>(written[i]) - vm_base);
                const size_t pg = offset / page_size;
                page_writes[pg] = latest_write;
            }
        }
        page += length;
    }
    return true;
}

bool drain_write_watch(uint32_t ea, size_t bytes)
{
    if (watched_page_size != page_size || !bytes || bytes > address_limit - ea)
        return false;

    const uint64_t end = uint64_t(ea) + bytes;
    const uint64_t page_mask = uint64_t(page_size) - 1;
    const uint64_t page_start = ea & ~page_mask;
    const uint64_t page_end = (end + page_mask) & ~page_mask;

    if (pass_depth > 0)
    {
        const size_t first_block = static_cast<size_t>(page_start / pass_block_bytes);
        const size_t last_block = static_cast<size_t>((page_end - 1) / pass_block_bytes);
        for (size_t b = first_block; b <= last_block; ++b)
        {
            if (pass_block_epoch[b] == current_pass_epoch)
                continue;
            const uint64_t b_start = uint64_t(b) * pass_block_bytes;
            if (!drain_write_watch_range(b_start, b_start + pass_block_bytes))
                return false;
            pass_block_epoch[b] = current_pass_epoch;
        }
        return true;
    }

    return drain_write_watch_range(page_start, page_end);
}
}

extern "C" void port_write_watch_begin_pass(void)
{
    if (pass_depth == 0)
    {
        if (++current_pass_epoch == 0)
        {
            std::memset(pass_block_epoch, 0, sizeof(pass_block_epoch));
            current_pass_epoch = 1;
        }
    }
    ++pass_depth;
}

extern "C" void port_write_watch_end_pass(void)
{
    if (pass_depth > 0)
        --pass_depth;
}

// Unified 4 KiB page version for vertex/index caches sharing the same write-watch
// state as textures. Any overlap with textures or other cached buffers is preserved.
extern "C" uint64_t port_guest_range_version(uint32_t ea, size_t bytes)
{
    if (!drain_write_watch(ea, bytes))
        return 0;

    const uint64_t end = uint64_t(ea) + bytes;
    uint64_t version = 1;
    const size_t first_page = ea / page_size;
    const size_t last_page = static_cast<size_t>((end - 1) / page_size);
    for (size_t p = first_page; p <= last_page; ++p)
        version = (std::max)(version, page_writes[p]);
    return version;
}

// The D3D12 submission thread is the only reader/resetter of these write bits.
// PPU, SPU and RSX writers continue to write directly to the flat mapping.
// Delegate all texture sizes to the unified 4 KiB page tracker so textures
// smaller than 64 KiB also avoid repeated full memcmp scans.
extern "C" uint64_t port_texture_source_version(uint32_t ea, size_t bytes)
{
    return port_guest_range_version(ea, bytes);
}

static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
    {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + kGuestVmSize)
        {
            void *page = (void *)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

bool port_allocate_guest_vm(void)
{
    AddVectoredExceptionHandler(1, vm_commit_veh);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const char *setting = std::getenv("PORT_TEXTURE_WRITE_WATCH");
    if ((!setting || std::strcmp(setting, "0") != 0) && info.dwPageSize &&
        page_size % info.dwPageSize == 0)
    {
        vm_base = static_cast<uint8_t *>(VirtualAlloc(nullptr, kGuestVmSize,
            MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE));
        if (vm_base)
            watched_page_size = info.dwPageSize;
    }
    if (!vm_base)
        vm_base = static_cast<uint8_t *>(VirtualAlloc(nullptr, kGuestVmSize, MEM_RESERVE, PAGE_READWRITE));
    ppu_vm_size = 0; /* the whole space is backed; no OOB guard needed */

    if (!vm_base)
        return false;

    // Drivers can be the first writers, including DMA from a worker thread.
    if (!VirtualAlloc(vm_base + PORT_SERVICE_BASE, PORT_SERVICE_SIZE, MEM_COMMIT, PAGE_READWRITE))
    {
        VirtualFree(vm_base, 0, MEM_RELEASE);
        vm_base = nullptr;
        return false;
    }
    ppu_hle_inject_base = PORT_SERVICE_BASE;
    return true;
}
