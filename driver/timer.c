#include <stdint.h>

#include <driver/timer.h>
#include <interrupts.h>
#include <utils.h>

static volatile uint32_t system_ticks = 0;
static volatile uint32_t timer_frequency = 100;

static void timer_interrupt_handler(interrupt_context_t *ctx)
{
    (void)ctx;
    system_ticks++;
}

void init_system_timer(uint32_t frequency)
{
    if (frequency == 0)
    {
        return;
    }

    uint32_t divisor = 1193182 / frequency;
    if (divisor == 0)
    {
        divisor = 1;
    }
    if (divisor > 65535)
    {
        divisor = 65535;
    }

    outb((uint8_t)(PIT_SELECT_CHANNEL0 | PIT_ACCESS_MODE_LO_HI | PIT_MODE_SQUARE_WAVE), PIT_COMMAND_PORT);
    outb((uint8_t)(divisor & 0xFF), PIT_CHANNEL0_DATA_PORT);
    outb((uint8_t)((divisor >> 8) & 0xFF), PIT_CHANNEL0_DATA_PORT);

    timer_frequency = frequency;
    system_ticks = 0;

    register_interrupt_handler(IRQ0_TIMER, timer_interrupt_handler);
}

uint32_t get_system_tick_count(void)
{
    return system_ticks;
}

void sleep(uint32_t ms)
{
    if (ms == 0)
    {
        return;
    }

    uint32_t ticks_to_wait = (ms * timer_frequency + 999) / 1000;
    if (ticks_to_wait == 0)
    {
        ticks_to_wait = 1;
    }

    uint32_t start = system_ticks;
    while ((system_ticks - start) < ticks_to_wait)
    {
        asm volatile("hlt");
    }
}
