
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <mm/kmm.h>
#include <mm/vmm.h>

static uint8_t *g_bitmap = NULL;
static uint32_t g_bitmap_bytes = 0;
static uint32_t g_total_frames = 0;
static uint32_t g_used_frames = 0;

extern char kernel_start;
extern char kernel_end;

static uint32_t va_to_phys(uint32_t va)
{
    if (va >= PHYSMAP_BASE)
        return va - PHYSMAP_BASE;
    return va;
}

uint32_t kmm_get_total_frames(void)
{
    return g_total_frames;
}
uint32_t kmm_get_used_frames(void)
{
    return g_used_frames;
}

void kmm_setup_memory_region(uint32_t base, uint32_t size, bool is_reserved)
{
    if (g_bitmap == NULL || g_total_frames == 0 || size == 0)
        return;

    const uint32_t page = 4096;
    const uint32_t bits = 8;

    uint32_t b = (base / page) * page;
    uint32_t end = base + size;
    uint32_t e = ((end + page - 1) / page) * page;
    if (e <= b)
        return;

    uint32_t first = b / page;
    uint32_t last = e / page;
    if (last > g_total_frames)
        last = g_total_frames;

    if (first == 0)
    {
        if (is_reserved && (g_bitmap[0] & 1) == 0)
        {
            g_bitmap[0] |= 1;
            g_used_frames++;
        }
        first = 1;
    }

    for (uint32_t f = first; f < last; f++)
    {
        uint32_t byte_index = f / bits;
        uint32_t bit_index = f % bits;
        uint8_t mask = (uint8_t)(1 << bit_index);

        uint8_t byte = g_bitmap[byte_index];
        bool is_set = (byte & mask) != 0;

        if (is_reserved)
        {
            if (!is_set)
            {
                g_bitmap[byte_index] = (uint8_t)(byte | mask);
                g_used_frames++;
            }
        }
        else
        {
            if (is_set)
            {
                g_bitmap[byte_index] = (uint8_t)(byte & (uint8_t)~mask);
                g_used_frames--;
            }
        }
    }
}

void kmm_init(void)
{
    g_bitmap = NULL;
    g_bitmap_bytes = 0;
    g_total_frames = 0;
    g_used_frames = 0;

    const uint32_t *cntp = (const uint32_t *)(uintptr_t)MEM_MAP_ENTRY_COUNT_LOC;
    const e820_entry_t *e820 = (const e820_entry_t *)(uintptr_t)MEM_MAP_LOC;
    const e801_memsize_t *e801 = (const e801_memsize_t *)(uintptr_t)MEM_SIZE_LOC;

    uint32_t count = *cntp;

    uint64_t max_end_pg = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        const e820_entry_t *ent = &e820[i];
        uint64_t base64 = ((uint64_t)ent->baseHigh << 32) | (uint64_t)ent->baseLow;
        uint64_t len64 = ((uint64_t)ent->lengthHigh << 32) | (uint64_t)ent->lengthLow;
        uint64_t end64 = base64 + len64;
        uint64_t end_pg = end64 & ~0xFFF;
        if (end_pg > max_end_pg)
            max_end_pg = end_pg;
    }

    if (max_end_pg == 0 && e801 != NULL)
    {
        uint64_t above_1m = (uint64_t)e801->memLow * 1024 + (uint64_t)e801->memHigh * 64 * 1024;
        uint64_t total = (1024 * 1024) + above_1m;
        max_end_pg = total & ~0xFFF;
    }
    if (max_end_pg > 0xFFFFFFFF)
    {
        max_end_pg = 0xFFFFFFFF;
    }

    g_total_frames = (uint32_t)(max_end_pg >> 12);

    const uint32_t page = 4096;

    uint32_t k_end_va = (uint32_t)(uintptr_t)&kernel_end;
    uint32_t bmp_base_va = ((k_end_va + (page - 1)) / page) * page;

    g_bitmap_bytes = (g_total_frames + 7) / 8;
    g_bitmap = (uint8_t *)(uintptr_t)bmp_base_va;

    if (g_bitmap_bytes)
    {
        memset(g_bitmap, 0xFF, g_bitmap_bytes);
    }
    g_used_frames = g_total_frames;

    for (uint32_t i = 0; i < count; i++)
    {
        const e820_entry_t *ent = &e820[i];
        if (ent->type != 1)
            continue;

        uint64_t base64 = ((uint64_t)ent->baseHigh << 32) | (uint64_t)ent->baseLow;
        uint64_t len64 = ((uint64_t)ent->lengthHigh << 32) | (uint64_t)ent->lengthLow;
        uint64_t end64 = base64 + len64;

        uint64_t b_pg64 = (base64 + 0xFFF) & ~0xFFF;
        uint64_t e_pg64 = end64 & ~0xFFF;

        if (e_pg64 <= b_pg64 || b_pg64 > 0xFFFFFFFF)
            continue;

        uint32_t b32 = (uint32_t)b_pg64;
        uint32_t e32 = (e_pg64 > 0xFFFFFFFF) ? 0xFFFFF000 : (uint32_t)e_pg64;

        if (e32 > b32)
        {
            kmm_setup_memory_region(b32, e32 - b32, false);
        }
    }

    kmm_setup_memory_region(0x00000000, 0x00100000, true);

    uint32_t k_start_va = (uint32_t)(uintptr_t)&kernel_start;
    uint32_t k_end_va2 = (uint32_t)(uintptr_t)&kernel_end;
    uint32_t k_start_ph = va_to_phys(k_start_va);
    uint32_t k_end_ph = va_to_phys(k_end_va2);
    if (k_end_ph > k_start_ph)
    {
        kmm_setup_memory_region(k_start_ph, k_end_ph - k_start_ph, true);
    }

    if (g_bitmap_bytes)
    {
        uint32_t bmp_size = ((g_bitmap_bytes + page - 1u) / page) * page;
        uint32_t bmp_base_ph = va_to_phys(bmp_base_va);
        kmm_setup_memory_region(bmp_base_ph, bmp_size, true);
    }
}

void *kmm_frame_alloc(void)
{
    if (g_bitmap == NULL || g_total_frames <= 1)
        return NULL;

    for (uint32_t f = 1; f < g_total_frames; f++)
    {
        uint32_t byte_index = f / 8;
        uint32_t bit_index = f % 8;
        uint8_t mask = (uint8_t)(1 << bit_index);

        if ((g_bitmap[byte_index] & mask) == 0)
        {
            g_bitmap[byte_index] |= mask;
            g_used_frames++;
            return (void *)(uintptr_t)(f << 12);
        }
    }
    return NULL;
}

void kmm_frame_free(void *phys_addr)
{
    if (phys_addr == NULL || g_bitmap == NULL || g_total_frames == 0u)
        return;

    uint32_t phys = (uint32_t)(uintptr_t)phys_addr;
    if ((phys & 0xFFF) != 0)
        return;

    uint32_t f = phys >> 12;
    if (f == 0 || f >= g_total_frames)
        return;

    uint32_t byte_index = f / 8;
    uint32_t bit_index = f % 8;
    uint8_t mask = (uint8_t)(1 << bit_index);

    if (g_bitmap[byte_index] & mask)
    {
        g_bitmap[byte_index] &= (uint8_t)~mask;
        g_used_frames--;
    }
}