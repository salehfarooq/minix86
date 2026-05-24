#include <stdint.h>
#include <utils.h>
#include <driver/vga.h>

static volatile vga_entry_t* const vga_text =
    (volatile vga_entry_t*)(uintptr_t)VGA_ADDRESS;

uint8_t vga_entry_color(enum vga_color fg_color, enum vga_color bg_color) {
    return (uint8_t)(((uint8_t)bg_color << 4) | ((uint8_t)fg_color & 0x0F));
}

vga_entry_t vga_entry(unsigned char ch, uint8_t color_byte) {
    return (vga_entry_t)(((vga_entry_t)color_byte << 8) | (vga_entry_t)ch);
}

static inline uint16_t clamp_coord(uint16_t value, uint16_t limit) {
    return (value >= limit) ? (uint16_t)(limit - 1) : value;
}

void vga_move_cursor_to(uint8_t col, uint8_t row) {
    uint16_t cursor_col   = clamp_coord(col, VGA_WIDTH);
    uint16_t cursor_row   = clamp_coord(row, VGA_HEIGHT);
    uint16_t cursor_index = (uint16_t)(cursor_row * VGA_WIDTH + cursor_col);

    outb(VGA_HARDWARE_CURSOR_CMD_SETHIGH, VGA_CRTC_INDEX_PORT);
    outb(HIGH_BYTE(cursor_index),         VGA_CRTC_DATA_PORT);

    outb(VGA_HARDWARE_CURSOR_CMD_SETLOW,  VGA_CRTC_INDEX_PORT);
    outb(LOW_BYTE(cursor_index),          VGA_CRTC_DATA_PORT);
}

void vga_putentry_at(vga_entry_t entry, uint8_t col, uint8_t row) {
    if (col >= VGA_WIDTH || row >= VGA_HEIGHT) return;
    uint16_t cell_index = (uint16_t)(row * VGA_WIDTH + col);
    vga_text[cell_index] = entry;
}

vga_entry_t* vga_get_screen_buffer(void) {
    return (vga_entry_t*)(uintptr_t)VGA_ADDRESS;
}
