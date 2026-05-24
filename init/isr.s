/*******************************************************************************
 *
 * @file 	isr.h
 * @author
 * @brief
 *
 * The stubs for the first 32 CPU exceptions and interrupts + irqs are declared
 *  here.
 *
 * These are the standard CPU exceptions and interrupts that are defined by the
 *  x86 architecture. These ISRs will be linked externally via the assembly
 *  implementations.
 *
 * Note that interrupts 0-31 are reserved for CPU exceptions and interrupts,
 *  and are not used for user-defined interrupts.
 *  Beyond that, you can define your own interrupts in the range 32-255.
 *
 * **Exception classification:**
 * - Faults: These exceptions can be handled by the operating system, allowing
 *  		 it to recover. Ret address of the instruction that caused the
 * 			 fault is pushed onto the stack, instead of the next one.
 * - Traps:  A trap is an exception that is reported immediately following
 * 			 the execution of the trapping instruction. Ret address of the next
 * 			 instruction is pushed.
 * - Aborts: An abort is an exception that does not always report the precise
 * 			 location of the instruction that caused the abort. It is used for
 * 			 unrecoverable errors, such as hardware failures. No return address
 * 			 is pushed onto the stack.
 *
*******************************************************************************/

    .text

KERNEL_CODE_SEGMENT = 0x08
KERNEL_DATA_SEGMENT = 0x10

    .extern    interrupt_dispatch

    .globl isr0,isr1,isr2,isr3,isr4,isr5,isr6,isr7,isr8,isr9,isr10,isr11
    .globl isr12,isr13,isr14,isr15,isr16,isr17,isr18,isr19,isr20,isr21
    .globl isr22,isr23,isr24,isr25,isr26,isr27,isr28,isr29,isr30,isr31
    .globl isr32,isr33,isr34,isr35,isr36,isr37,isr38,isr39,isr40,isr41
    .globl isr42,isr43,isr44,isr45,isr46,isr47,isr128

/* Interrupt handlers entry points will look something like this:
    .globl isr0
isr0:
    pushl $0 # push dummy error code
    pushl $0 # push interrupt number
    jmp isr_common_handler # jump instead of a call


     */


/* We then call the macros to put in place handlers for all exceptions. Note
    that the definitions for all 256 entries will be provided on the per
    need basis. */

// -- ADD THE ASSEMBLY ENTRY POINTS HERE FOR THE 32 EXCEPTIONS -- //
        .macro ISR_NO_ERROR vec
isr\vec:
    pushl $0
    pushl $\vec
    jmp isr_common_handler
        .endm

        .macro ISR_WITH_ERROR vec
isr\vec:
    pushl $\vec
    jmp isr_common_handler
        .endm

ISR_NO_ERROR   0
ISR_NO_ERROR   1
ISR_NO_ERROR   2
ISR_NO_ERROR   3
ISR_NO_ERROR   4
ISR_NO_ERROR   5
ISR_NO_ERROR   6
ISR_NO_ERROR   7
ISR_WITH_ERROR 8
ISR_NO_ERROR   9
ISR_WITH_ERROR 10
ISR_WITH_ERROR 11
ISR_WITH_ERROR 12
ISR_WITH_ERROR 13
ISR_WITH_ERROR 14
ISR_NO_ERROR   15
ISR_NO_ERROR   16
ISR_WITH_ERROR 17
ISR_NO_ERROR   18
ISR_NO_ERROR   19
ISR_NO_ERROR   20
ISR_NO_ERROR   21
ISR_NO_ERROR   22
ISR_NO_ERROR   23
ISR_NO_ERROR   24
ISR_NO_ERROR   25
ISR_NO_ERROR   26
ISR_NO_ERROR   27
ISR_NO_ERROR   28
ISR_NO_ERROR   29
ISR_NO_ERROR   30
ISR_NO_ERROR   31
ISR_NO_ERROR   32
ISR_NO_ERROR   33
ISR_NO_ERROR   34
ISR_NO_ERROR   35
ISR_NO_ERROR   36
ISR_NO_ERROR   37
ISR_NO_ERROR   38
ISR_NO_ERROR   39
ISR_NO_ERROR   40
ISR_NO_ERROR   41
ISR_NO_ERROR   42
ISR_NO_ERROR   43
ISR_NO_ERROR   44
ISR_NO_ERROR   45
ISR_NO_ERROR   46
ISR_NO_ERROR   47
ISR_NO_ERROR   128
// reserved interrupts from 22 to 31


// The following are the IRQ definitions for the PIC generated interrupts.
// master pic IRQs are from 0 to 7, and slave pic IRQs are from 8 to 15.




/**
 * @brief Common ISR handler that saves the state, calls the C handler,
 *          and restores the state. This function is called by all ISRs to
 *          handle the interrupt. It saves the registers, sets up the segment
 *          registers, calls the C handler (interrupt_dispatch), and restores
 *          the state before returning.
 */

.type isr_common_handler, @function
isr_common_handler:

    pushal
    push %ds
    push %es
    push %fs
    push %gs

    mov $KERNEL_DATA_SEGMENT, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs

    mov %esp, %eax
    push %eax
    call interrupt_dispatch
    add $4, %esp

    pop %gs
    pop %fs
    pop %es
    pop %ds
    popal

    add $8, %esp

    iret
