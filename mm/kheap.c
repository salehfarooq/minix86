// mm/kheap.c - buddy allocator for kernel heap

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>

#include <mm/kheap.h>
#include <mm/vmm.h>
#include <mm/pte.h>

static size_t order_size(uint32_t order)
{
    return (size_t)1 << order;
}


static bool in_range(uintptr_t p, uintptr_t base, size_t size)
{
    return (p >= base) && (p < base + size);
}

heap_t kernel_heap;

heap_t *get_kernel_heap(void)
{
    return &kernel_heap;
}

void kheap_init(heap_t *heap, void *start, size_t size, size_t max_size, bool is_supervisor, bool is_readonly)
{
    if (!heap || !start || size == 0)
        return;
    if (max_size && max_size < size)
        size = max_size;

    heap->start = (uintptr_t)start;
    heap->end = heap->start + size;
    heap->max_size = (uint32_t)max_size;
    heap->is_supervisor = is_supervisor;
    heap->is_readonly = is_readonly;

    static kheap_state_t g_state;
    kheap_state_t *st = &g_state;
    memset(st, 0, sizeof(*st));

    const uintptr_t min_size = (uintptr_t)1 << KHEAP_MIN_ORDER;
    uintptr_t req_base = (uintptr_t)start;
    uintptr_t base = (req_base + min_size - 1) & ~(min_size - 1);
    uintptr_t end = (uintptr_t)start + size;

    size_t managed = 0;
    if (end > base)
    {
        uintptr_t span = end - base;
        managed = (size_t)(span & ~(min_size - 1));
    }
    if (managed < min_size)
    {
        memset(heap, 0, sizeof(*heap));
        return;
    }

    (void)is_supervisor;
    (void)is_readonly;
    (void)vmm_alloc_region(vmm_get_kerneldir(), (void *)base, managed, PTE_PRESENT | PTE_WRITABLE);

    st->base = base;
    st->size = managed;
    st->min_order = (uint8_t)KHEAP_MIN_ORDER;

    uint32_t max_possible = 31;
    while (max_possible && (((uint32_t)managed & (1 << max_possible)) == 0))
    {
        max_possible--;
    }
    if (max_possible >= KHEAP_MAX_ORDERS)
        max_possible = KHEAP_MAX_ORDERS - 1;
    if (max_possible < KHEAP_MIN_ORDER)
        max_possible = KHEAP_MIN_ORDER;

    st->max_order = (uint8_t)max_possible;
    st->order_count = (uint8_t)(st->max_order - st->min_order + 1);

    for (uint32_t i = 0; i < KHEAP_MAX_ORDERS; i++)
        st->free_lists[i] = NULL;

    uintptr_t cur = base;
    size_t rem = managed;

    while (rem)
    {
        uint32_t ord = st->max_order;
        size_t block = (size_t)1 << ord;

        while (ord > st->min_order && (((cur & (block - 1)) != 0) || block > rem))
        {
            ord--;
            block >>= 1;
        }

        free_block_hdr *hdr = (free_block_hdr *)(void *)cur;
        hdr->next = st->free_lists[ord];
        st->free_lists[ord] = hdr;

        cur += block;
        rem -= block;
    }

    heap->state = (void *)st;
    heap->start = st->base;
    heap->end = st->base + st->size - 1;
    heap->max_size = (uint32_t)st->size;

    if (is_supervisor)
    {
        heap->is_supervisor = 1;
    }
    else
    {
        heap->is_supervisor = 0;
    }

    if (is_readonly)
    {
        heap->is_readonly = 1;
    }
    else
    {
        heap->is_readonly = 0;
    }
}

void *kmalloc(heap_t *heap, size_t size)
{
    if (!heap || !heap->state || size == 0)
        return NULL;

    kheap_state_t *st = (kheap_state_t *)heap->state;

    size_t need = size + sizeof(kheap_hdr_t);
    size_t minb = (size_t)1 << st->min_order;
    if (need < minb)
        need = minb;

    uint32_t need_order = st->min_order;
    size_t s = (size_t)1 << need_order;
    while (s < need && need_order < st->max_order)
    {
        need_order++;
        s <<= 1;
    }

    uint32_t src_ord = need_order;
    uintptr_t block = 0;

    while (src_ord <= st->max_order)
    {
        free_block_hdr *h = st->free_lists[src_ord];
        if (h)
        {
            st->free_lists[src_ord] = h->next;
            block = (uintptr_t)(void *)h;
            break;
        }
        src_ord++;
    }
    if (!block)
        return NULL;

    while (src_ord > need_order)
    {
        src_ord--;
        size_t half = (size_t)1u << src_ord;
        uintptr_t rhs = block + half;

        free_block_hdr *nh = (free_block_hdr *)(void *)rhs;
        nh->next = st->free_lists[src_ord];
        st->free_lists[src_ord] = nh;
    }

    kheap_hdr_t *hdr = (kheap_hdr_t *)(void *)block;
    hdr->magic = KHEAP_MAGIC_ALLOC;
    hdr->order = need_order;

    return (void *)(block + sizeof(kheap_hdr_t));
}


void kfree(heap_t *heap, void *ptr)
{
    if (!heap || !heap->state || !ptr)
        return;

    kheap_state_t *st = (kheap_state_t *)heap->state;

    uintptr_t block = (uintptr_t)ptr - sizeof(kheap_hdr_t);

    if (!in_range(block, st->base, st->size))
        return;

    kheap_hdr_t *hdr = (kheap_hdr_t *)(void *)block;
    if (hdr->magic != KHEAP_MAGIC_ALLOC)
        return;

    uint32_t order = hdr->order;
    if (order < st->min_order || order > st->max_order)
        return;

    hdr->magic = KHEAP_MAGIC_FREE;

    uintptr_t cur_block = block;

    while (order < st->max_order)
    {
        uintptr_t size_bytes = (uintptr_t)1 << order;
        uintptr_t rel = cur_block - st->base;
        uintptr_t bud = st->base + (rel ^ size_bytes);

        if (!(bud >= st->base && bud < st->base + st->size))
            break;

        free_block_hdr *prev = NULL;
        free_block_hdr *cur = st->free_lists[order];
        bool removed = false;

        while (cur)
        {
            if ((uintptr_t)(void *)cur == bud)
            {
                if (prev)
                    prev->next = cur->next;
                else
                    st->free_lists[order] = cur->next;
                removed = true;
                break;
            }
            prev = cur;
            cur = cur->next;
        }

        if (!removed)
            break;

        if (bud < cur_block)
            cur_block = bud;
        order++;
    }

    free_block_hdr *h = (free_block_hdr *)(void *)cur_block;
    h->next = st->free_lists[order];
    st->free_lists[order] = h;
}

void *krealloc(heap_t *heap, void *ptr, size_t new_size)
{
    if (!heap || !heap->state)
        return NULL;

    if (!ptr)
        return kmalloc(heap, new_size);
    if (new_size == 0)
    {
        kfree(heap, ptr);
        return NULL;
    }

    kheap_state_t *st = (kheap_state_t *)heap->state;

    uintptr_t block = (uintptr_t)ptr - sizeof(kheap_hdr_t);
    if (!in_range(block, st->base, st->size))
        return NULL;

    kheap_hdr_t *hdr = (kheap_hdr_t *)(void *)block;
    if (hdr->magic != KHEAP_MAGIC_ALLOC)
    {
        return kmalloc(heap, new_size);
    }

    size_t cur_block_bytes = order_size(hdr->order);
    size_t cur_payload = (cur_block_bytes > sizeof(kheap_hdr_t)) ? (cur_block_bytes - sizeof(kheap_hdr_t)) : 0;
    if (order_size(hdr->order) > sizeof(kheap_hdr_t))
    {
        cur_payload = order_size(hdr->order) - sizeof(kheap_hdr_t);
    }
    else
    {
        cur_payload = 0;
    }


    if (new_size <= cur_payload)
    {
        return ptr;
    }

    void *np = kmalloc(heap, new_size);
    if (!np)
        return NULL;

    size_t to_copy = cur_payload;
    if (to_copy > new_size)
        to_copy = new_size;
    if (to_copy)
        memcpy(np, ptr, to_copy);

    kfree(heap, ptr);
    return np;
}


void free(void *ptr)
{
    kfree(get_kernel_heap(), ptr);
}

void *malloc(size_t size)
{
    return kmalloc(get_kernel_heap(), size);
}

void *realloc(void *ptr, size_t size)
{
    return krealloc(get_kernel_heap(), ptr, size);
}

void kheap_stats(heap_t *heap)
{
    if (!heap || !heap->state)
    {
        return;
    }
}
