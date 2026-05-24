// init/syscall.c
#include <stdint.h>
#include <stddef.h>

#include <interrupts.h>
#include <init/syscall.h>
#include <init/tty.h>

typedef uint32_t (*sys_dispatch_fn)(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e);


static uint32_t sys_write(uint32_t buf_ptr, uint32_t n, uint32_t _c, uint32_t _d, uint32_t _e);
static uint32_t sys_read(uint32_t buf_ptr, uint32_t n, uint32_t _c, uint32_t _d, uint32_t _e);


static sys_dispatch_fn g_syscalls[3] =
{
    [SYSCALL_READ]  = sys_read,
    [SYSCALL_WRITE] = sys_write,
    [SYSCALL_FORK]  = NULL,
};


static inline uint32_t cstrnlen(const char* s, uint32_t maxn) {
    if (!s) return 0;
    uint32_t i = 0;
    while (i < maxn && s[i] != '\0')
    {
        i++;
    }
    return i;
}

static void syscall_isr(interrupt_context_t* ctx) {
    uint32_t nr = ctx->eax;
    uint32_t a  = ctx->ebx;
    uint32_t b  = ctx->ecx;
    uint32_t c  = ctx->edx;
    uint32_t d  = ctx->esi;
    uint32_t e  = ctx->edi;

    uint32_t ret = (uint32_t)-1;

    if (nr < (uint32_t)(sizeof(g_syscalls)/sizeof(g_syscalls[0])) &&
        g_syscalls[nr]) {
        ret = g_syscalls[nr](a, b, c, d, e);
    }
    ctx->eax = ret;
}
int32_t write(const char* buf, size_t n) {
    if (!buf || n == 0) return 0;
    terminal_write(buf, n);
    return n;
}

int32_t read(char* buf, size_t n) {
    if (!buf || n == 0) return 0;
    terminal_read(buf, n);
    return cstrnlen(buf, n ? (n - 1) : 0);
}

void syscall_init(void) {
    register_interrupt_handler(0x80, syscall_isr);
}

static uint32_t sys_write(uint32_t buf_ptr, uint32_t n, uint32_t _c, uint32_t _d, uint32_t _e)
{
    (void)_c; (void)_d; (void)_e;
    const char* buf = (const char*)buf_ptr;
    return write(buf, n);
}

static uint32_t sys_read(uint32_t buf_ptr, uint32_t n, uint32_t _c, uint32_t _d, uint32_t _e)
{
    (void)_c; (void)_d; (void)_e;
    char* buf = (char*)buf_ptr;
    return read(buf, n);
}
