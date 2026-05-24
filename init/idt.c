#include <stdint.h>
#include <interrupts.h>
#include <driver/pic.h>
#include <init/idt.h>

#define IDT_SIZE               256
#define KERNEL_CODE_SELECTOR   0x08
#define IDT_GATE_INT32         0x8E

static idt_entry_t idt[IDT_SIZE];
static idt_ptr_t   idt_descriptor;

extern void isr0(void);  extern void isr1(void);  extern void isr2(void);  extern void isr3(void);  extern void isr4(void);  extern void isr5(void);
extern void isr6(void);  extern void isr7(void);  extern void isr8(void);  extern void isr9(void);  extern void isr10(void);  extern void isr11(void);
extern void isr12(void); extern void isr13(void); extern void isr14(void); extern void isr15(void); extern void isr16(void); extern void isr17(void);
extern void isr18(void); extern void isr19(void); extern void isr20(void); extern void isr21(void); extern void isr22(void); extern void isr23(void);
extern void isr24(void); extern void isr25(void); extern void isr26(void); extern void isr27(void); extern void isr28(void); extern void isr29(void);
extern void isr30(void); extern void isr31(void); extern void isr32(void); extern void isr33(void); extern void isr34(void); extern void isr35(void);
extern void isr36(void); extern void isr37(void); extern void isr38(void); extern void isr39(void); extern void isr40(void); extern void isr41(void);
extern void isr42(void); extern void isr43(void); extern void isr44(void); extern void isr45(void); extern void isr46(void); extern void isr47(void);
extern void isr128(void);

static inline void idt_set_gate(idt_entry_t* gate, uint32_t offset,
                                uint16_t selector, uint8_t attrs) {
    gate->offset_low  = (uint16_t)(offset & 0xFFFF);
    gate->selector    = selector;
    gate->zero        = 0;
    gate->gate_type_attr = attrs;
    gate->offset_high = (uint16_t)(offset >> 16);
}

void idt_init(void) {
    for (int i = 0; i < IDT_SIZE; i++) idt_set_gate(&idt[i], 0, 0, 0);

    void* isrs[] = {
        isr0,isr1,isr2,isr3,isr4,isr5,isr6,isr7,isr8,isr9,isr10,isr11,
        isr12,isr13,isr14,isr15,isr16,isr17,isr18,isr19,isr20,isr21,
        isr22,isr23,isr24,isr25,isr26,isr27,isr28,isr29,isr30,isr31,
        isr32,isr33,isr34,isr35,isr36,isr37,isr38,isr39,isr40,isr41,
        isr42,isr43,isr44,isr45,isr46,isr47
    };
    for (int vector = 0; vector < 48; vector++) {
        idt_set_gate(&idt[vector], (uint32_t)isrs[vector], KERNEL_CODE_SELECTOR, IDT_GATE_INT32);
    }
    idt_set_gate(&idt[0x80], (uint32_t)isr128, KERNEL_CODE_SELECTOR, IDT_GATE_INT32);
    idt_descriptor.limit = (uint16_t)(sizeof(idt) - 1);
    idt_descriptor.base  = (uint32_t)&idt[0];

    extern void load_idt(uint32_t);
    load_idt((uint32_t)&idt_descriptor);
}
