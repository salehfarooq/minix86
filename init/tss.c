#include <init/tss.h>
#include <string.h>

static tss_t g_tss;

void tss_flush(uint16_t selector) {
    asm volatile("ltr %0" :: "r"(selector));
}

void tss_update_esp0(uint32_t esp0) {
    g_tss.esp0 = esp0;
}

tss_t* tss_get_global(void) {
    return &g_tss;
}
