#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <interrupts.h>
#include <mm/vmm.h>
#include <mm/pde.h>
#include <mm/pte.h>
#include <mm/kmm.h>
#include <stdio.h>


static inline void write_cr3(uint32_t phys_dir)
{
    asm volatile("mov %0, %%cr3" ::"r"(phys_dir) : "memory");
}
static inline uint32_t read_cr3(void)
{
    uint32_t x;
    asm volatile("mov %%cr3, %0" : "=r"(x));
    return x;
}
static inline void enable_paging(void)
{
    uint32_t cr0;
    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80000000u;
    asm volatile("mov %0, %%cr0" ::"r"(cr0) : "memory");
}
static inline void invlpg(void *addr)
{
    asm volatile("invlpg (%0)" ::"r"(addr) : "memory");
}

static pagedir_t *g_kernel_dir = NULL;
static pagedir_t *g_current_dir = NULL;

pagedir_t *vmm_get_kerneldir(void) { return g_kernel_dir; }
pagedir_t *vmm_get_current_pagedir(void) { return g_current_dir; }

static uint32_t pde_from_flags(uint32_t pte_flags)
{
    uint32_t f = PDE_PRESENT;
    if (pte_flags & PTE_WRITABLE)
        f |= PDE_WRITABLE;
    if (pte_flags & PTE_USER)
        f |= PDE_USER;
    return f;
}

pagedir_t *vmm_create_address_space(void)
{
    void *pd_phys = kmm_frame_alloc();
    if (!pd_phys)
        return NULL;
    pagedir_t *pd = (pagedir_t *)PHYS_TO_VIRT(pd_phys);
    memset(pd, 0, sizeof(*pd));
    return pd;
}

void vmm_create_pt(pagedir_t *pdir, void *virtual_addr, uint32_t flags)
{
    if (!pdir || !virtual_addr)
        return;

    uint32_t di = VMM_DIR_INDEX(virtual_addr);
    pde_t *pde = &pdir->table[di];
    if (PDE_IS_PRESENT(*pde))
        return;

    void *pt_phys = kmm_frame_alloc();
    if (!pt_phys)
        return;

    pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT(pt_phys);
    memset(pt, 0, sizeof(*pt));

    *pde = (((uint32_t)(uintptr_t)pt_phys) & PDE_FRAME_MASK) | pde_from_flags(flags);
}

void vmm_map_page(pagedir_t *pdir, void *virtual_addr, void *physical_addr, uint32_t flags)
{
    if (!pdir || !virtual_addr || !physical_addr)
        return;

    uint32_t di = VMM_DIR_INDEX(virtual_addr);
    uint32_t ti = VMM_TABLE_INDEX(virtual_addr);

    vmm_create_pt(pdir, virtual_addr, flags);
    pde_t pde_val = pdir->table[di];
    if (!PDE_IS_PRESENT(pde_val))
        return;

    pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT((void *)(uintptr_t)PDE_PTABLE_ADDR(pde_val));
    uint32_t phys = ((uint32_t)(uintptr_t)physical_addr) & PTE_FRAME_MASK;
    uint32_t pte_flags = (flags | PTE_PRESENT) & ~PTE_FRAME_MASK;

    pt->table[ti] = phys | pte_flags;
}

void *vmm_get_phys_frame(pagedir_t *pdir, void *virtual_addr)
{
    if (!pdir || !virtual_addr)
        return NULL;

    uint32_t di = VMM_DIR_INDEX(virtual_addr);
    uint32_t ti = VMM_TABLE_INDEX(virtual_addr);

    pde_t pde_val = pdir->table[di];
    if (!PDE_IS_PRESENT(pde_val))
        return NULL;

    pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT((void *)(uintptr_t)PDE_PTABLE_ADDR(pde_val));
    pte_t pte_val = pt->table[ti];
    if (!PTE_IS_PRESENT(pte_val))
        return NULL;

    return (void *)(uintptr_t)PTE_FRAME_ADDR(pte_val);
}

int32_t vmm_page_alloc(pte_t *pte, uint32_t flags)
{
    if (!pte)
        return -1;
    if (PTE_IS_PRESENT(*pte))
        return 0;

    void *frame = kmm_frame_alloc();
    if (!frame)
        return -1;

    /* Always zero newly allocated frames (access via physmap VA). */
    memset(PHYS_TO_VIRT(frame), 0, VMM_PAGE_SIZE);

    uint32_t phys = ((uint32_t)(uintptr_t)frame) & PTE_FRAME_MASK;
    uint32_t pflags = (flags | PTE_PRESENT) & ~PTE_FRAME_MASK;
    *pte = phys | pflags;

    return 0;
}

/* Free the frame referenced by a PTE (if present) and clear it. */
void vmm_page_free(pte_t *pte)
{
    if (!pte || !PTE_IS_PRESENT(*pte))
        return;

    uint32_t phys = PTE_FRAME_ADDR(*pte);
    kmm_frame_free((void *)(uintptr_t)phys);
    *pte = 0;
}

/* Allocate a region [va, va+size) one page at a time (unaligned-safe). */
bool vmm_alloc_region(pagedir_t *pdir, void *virtual_addr, size_t size, uint32_t flags)
{
    if (!pdir || !virtual_addr || size == 0)
        return false;

    uintptr_t start = (uintptr_t)virtual_addr;
    uintptr_t end = start + size;
    if (end < start)
        end = UINT32_MAX; /* clamp on overflow */

    uintptr_t cur = (start / VMM_PAGE_SIZE) * VMM_PAGE_SIZE;
    uintptr_t last = ((end + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE) * VMM_PAGE_SIZE;

    while (cur < last)
    {
        vmm_create_pt(pdir, (void *)cur, flags);

        pde_t pde_val = pdir->table[VMM_DIR_INDEX(cur)];
        if (!PDE_IS_PRESENT(pde_val))
            return false;

        pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT((void *)(uintptr_t)PDE_PTABLE_ADDR(pde_val));
        pte_t *pte = &pt->table[VMM_TABLE_INDEX(cur)];

        if (!PTE_IS_PRESENT(*pte) && (vmm_page_alloc(pte, flags) != 0))
        {
            return false;
        }

        cur += VMM_PAGE_SIZE;
    }
    return true;
}

bool vmm_free_region(pagedir_t *pdir, void *virtual_addr, size_t size)
{
    if (!pdir || !virtual_addr || size == 0)
        return false;

    uintptr_t start = (uintptr_t)virtual_addr;
    uintptr_t end = start + size;
    if (end < start)
        end = UINT32_MAX;

    uintptr_t cur = (start / VMM_PAGE_SIZE) * VMM_PAGE_SIZE;
    uintptr_t last = ((end + VMM_PAGE_SIZE - 1u) / VMM_PAGE_SIZE) * VMM_PAGE_SIZE;

    while (cur < last)
    {
        uint32_t di = VMM_DIR_INDEX(cur);
        uint32_t ti = VMM_TABLE_INDEX(cur);

        pde_t pde_val = pdir->table[di];
        if (!PDE_IS_PRESENT(pde_val))
        {
            cur += VMM_PAGE_SIZE;
            continue;
        }

        pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT((void *)(uintptr_t)PDE_PTABLE_ADDR(pde_val));
        pte_t *pte = &pt->table[ti];

        if (PTE_IS_PRESENT(*pte))
        {
            vmm_page_free(pte);
            invlpg((void *)cur);
        }

        bool empty = true;
        for (uint32_t i = 0; i < VMM_PAGES_PER_TABLE; i++)
        {
            if (PTE_IS_PRESENT(pt->table[i]))
            {
                empty = false;
                break;
            }
        }

        if (empty)
        {
            uint32_t pt_phys = PDE_PTABLE_ADDR(pde_val);
            kmm_frame_free((void *)(uintptr_t)pt_phys);
            pdir->table[di] = 0;
        }

        cur += VMM_PAGE_SIZE;
    }
    return true;
}

bool vmm_switch_pagedir(pagedir_t *new_pagedir)
{
    if (!new_pagedir)
        return false;
    void *pd_phys = VIRT_TO_PHYS(new_pagedir);
    write_cr3((uint32_t)(uintptr_t)pd_phys);
    g_current_dir = new_pagedir;
    return true;
}

pagetable_t *vmm_clone_pagetable(pagetable_t *src)
{
    if (!src)
        return NULL;

    void *dst_pt_phys = kmm_frame_alloc();
    if (!dst_pt_phys)
        return NULL;

    pagetable_t *dst = (pagetable_t *)PHYS_TO_VIRT(dst_pt_phys);
    memset(dst, 0, sizeof(*dst));

    for (uint32_t i = 0; i < VMM_PAGES_PER_TABLE; i++)
    {
        pte_t s = src->table[i];
        if (!PTE_IS_PRESENT(s))
            continue;

        void *new_frame = kmm_frame_alloc();
        if (!new_frame)
            continue;

        void *src_v = PHYS_TO_VIRT((void *)(uintptr_t)PTE_FRAME_ADDR(s));
        void *dst_v = PHYS_TO_VIRT(new_frame);
        memcpy(dst_v, src_v, VMM_PAGE_SIZE);

        uint32_t flags = PTE_FLAGS(s);
        dst->table[i] = (((uint32_t)(uintptr_t)new_frame) & PTE_FRAME_MASK) | (flags & ~PTE_FRAME_MASK) | PTE_PRESENT;
    }
    return dst;
}

pagedir_t *vmm_clone_pagedir(void)
{
    if (!g_current_dir)
        return NULL;

    pagedir_t *new_dir = vmm_create_address_space();
    if (!new_dir)
        return NULL;

    for (uint32_t di = 0; di < VMM_PAGES_PER_DIR; di++)
    {
        pde_t cur = g_current_dir->table[di];
        if (!PDE_IS_PRESENT(cur))
            continue;

        pde_t kern;
        if (g_kernel_dir)
        {
            kern = g_kernel_dir->table[di];
        }
        else
        {
            kern = 0;
        }

        if (cur == kern)
        {
            new_dir->table[di] = cur;
        }
        else
        {
            pagetable_t *src_pt = (pagetable_t *)PHYS_TO_VIRT((void *)(uintptr_t)PDE_PTABLE_ADDR(cur));
            pagetable_t *dst_pt = vmm_clone_pagetable(src_pt);
            if (!dst_pt)
                continue;

            uint32_t flags = PDE_FLAGS(cur) & ~PDE_FRAME_MASK;
            new_dir->table[di] = (((uint32_t)(uintptr_t)VIRT_TO_PHYS(dst_pt)) & PDE_FRAME_MASK) | flags | PDE_PRESENT;
        }
    }
    return new_dir;
}

void _vmm_page_fault_handler(interrupt_context_t *ctx)
{
    uint32_t cr2;
    asm volatile("mov %%cr2, %0" : "=r"(cr2));
    printk("!! PAGE FAULT !! addr=0x%x err=0x%x\n", cr2, ctx->error_code);

    while (1)
    {
        asm volatile("hlt");
    }
}

void vmm_init(void)
{
    register_interrupt_handler(14, _vmm_page_fault_handler);

    void *pd_phys = kmm_frame_alloc();
    if (!pd_phys)
        return;

    pagedir_t *pd = (pagedir_t *)PHYS_TO_VIRT(pd_phys);
    memset(pd, 0, sizeof(*pd));

    void *pt0_phys = kmm_frame_alloc();
    if (!pt0_phys)
        return;
    pagetable_t *pt0 = (pagetable_t *)PHYS_TO_VIRT(pt0_phys);
    memset(pt0, 0, sizeof(*pt0));

    for (uint32_t i = 0; i < 256u; i++)
    {
        uint32_t frame = (i << 12);
        pt0->table[i] = (frame & PTE_FRAME_MASK) | PTE_PRESENT | PTE_WRITABLE;
    }
    pd->table[0] = (((uint32_t)(uintptr_t)pt0_phys) & PDE_FRAME_MASK) | PDE_PRESENT | PDE_WRITABLE;

    uint32_t frames_left = kmm_get_total_frames();
    uint32_t pde_base = VMM_DIR_INDEX(PHYSMAP_BASE);

    for (uint32_t d = 0; frames_left && (pde_base + d) < VMM_PAGES_PER_DIR; d++)
    {
        void *pt_phys = kmm_frame_alloc();
        if (!pt_phys)
            break;

        pagetable_t *pt = (pagetable_t *)PHYS_TO_VIRT(pt_phys);
        memset(pt, 0, sizeof(*pt));

        pd->table[pde_base + d] = (((uint32_t)(uintptr_t)pt_phys) & PDE_FRAME_MASK) | PDE_PRESENT | PDE_WRITABLE;

        uint32_t entries;
        if (frames_left >= VMM_PAGES_PER_TABLE)
        {
            entries = VMM_PAGES_PER_TABLE;
        }
        else
        {
            entries = frames_left;
        }
        uint32_t base_frame = d * VMM_PAGES_PER_TABLE;

        for (uint32_t i = 0; i < entries; i++)
        {
            uint32_t phys = ((base_frame + i) << 12);
            pt->table[i] = (phys & PTE_FRAME_MASK) | PTE_PRESENT | PTE_WRITABLE;
        }
        frames_left -= entries;
    }

    g_kernel_dir = (pagedir_t *)PHYS_TO_VIRT(pd_phys);
    g_current_dir = g_kernel_dir;
    write_cr3((uint32_t)(uintptr_t)pd_phys);
    enable_paging();
}
