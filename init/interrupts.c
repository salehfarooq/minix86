#include <stdint.h>
#include <interrupts.h>
#include <driver/pic.h>
#include <init/idt.h>

static interrupt_service_t isr_table[256] = {0};

void register_interrupt_handler(uint8_t vector, interrupt_service_t handler) {
    isr_table[vector] = handler;
}

void unregister_interrupt_handler(uint8_t vector) {
    isr_table[vector] = 0;
}

interrupt_service_t get_interrupt_handler(uint8_t vector) {
    return isr_table[vector];
}

void interrupt_dispatch(interrupt_context_t *ctx) {
    uint8_t vector = (uint8_t)ctx->interrupt_number;
    interrupt_service_t handler = isr_table[vector];
    if (handler)
    {
        handler(ctx);
    }
    if (vector >= 32 && vector <= 47)
    {
        pic_send_eoi(vector);
    }
}

void setup_x86_interrupts(void) {
    pic_init(0x20, 0x28);  
    idt_init();
    __asm__ __volatile__("sti");
}
