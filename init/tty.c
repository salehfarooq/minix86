
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include <driver/vga.h>
#include <driver/keyboard.h>
#include <init/tty.h>

static uint8_t tty_x = 0;
static uint8_t tty_y = 0;
static uint8_t tty_color = 0;

static enum vga_color tty_fg = VGA_COLOR_WHITE;
static enum vga_color tty_bg = VGA_COLOR_BLUE;

static inline vga_entry_t *tty_screen(void)
{
    return vga_get_screen_buffer();
}

static inline void tty_hw_cursor_update(void)
{
    vga_move_cursor_to(tty_x, tty_y);
}

static inline void tty_set_color_byte(uint8_t color)
{
    tty_color = color;
    tty_fg = (enum vga_color)(color & 0x0F);
    tty_bg = (enum vga_color)((color >> 4) & 0x0F);
}

static inline void tty_apply_fg_bg(void)
{
    tty_color = vga_entry_color(tty_fg, tty_bg);
}

static inline void tty_put_at(char c, uint8_t x, uint8_t y)
{
    tty_screen()[(size_t)y * VGA_WIDTH + x] = vga_entry(c, tty_color);
}


static void tty_scroll_if_needed(void)
{
    if (tty_y < VGA_HEIGHT)
        return;

    vga_entry_t *scr = vga_get_screen_buffer();
    const size_t row_bytes = VGA_WIDTH * sizeof(vga_entry_t);

    for (int y = 1; y < VGA_HEIGHT; ++y)
    {
        memcpy(&scr[(y - 1) * VGA_WIDTH], &scr[y * VGA_WIDTH], row_bytes);
    }


    for (int x = 0; x < VGA_WIDTH; ++x)
    {
        scr[(VGA_HEIGHT - 1) * VGA_WIDTH + x] = vga_entry(' ', tty_color);
    }

    tty_y = VGA_HEIGHT - 1;
}

static void tty_newline(void)
{
    tty_x = 0;
    tty_y++;
    tty_scroll_if_needed();
    tty_hw_cursor_update();
}


void terminal_stdout_init(void)
{
    tty_set_color_byte(TTY_DEFAULT_COLOR);

    vga_entry_t blank = vga_entry(' ', tty_color);
    vga_entry_t *scr = tty_screen();
    for (size_t i = 0; i < (size_t)VGA_WIDTH * VGA_HEIGHT; i++)
    {
        scr[i] = blank;
    }

    tty_x = tty_y = 0;
    tty_hw_cursor_update();
}

void terminal_clear_scr(void)
{
    vga_entry_t blank = vga_entry(' ', tty_color);
    vga_entry_t *scr = tty_screen();
    for (size_t i = 0; i < (size_t)VGA_WIDTH * VGA_HEIGHT; i++)
    {
        scr[i] = blank;
    }
    tty_x = tty_y = 0;
    tty_hw_cursor_update();
}

void terminal_move_cursor(uint8_t x, uint8_t y)
{
    if (x >= VGA_WIDTH)
        x = VGA_WIDTH - 1;
    if (y >= VGA_HEIGHT)
        y = VGA_HEIGHT - 1;
    tty_x = x;
    tty_y = y;
    tty_hw_cursor_update();
}

void terminal_setcolor(uint8_t color)
{
    tty_set_color_byte(color);
}

void terminal_settext_color(enum vga_color color)
{
    tty_fg = color;
    tty_apply_fg_bg();
}

void terminal_setbg_color(enum vga_color color)
{
    tty_bg = color;
    tty_apply_fg_bg();
}

void terminal_reset_color(void)
{
    tty_set_color_byte(TTY_DEFAULT_COLOR);
}


uint8_t terminal_get_colour(void)
{
    return tty_color;
}

void terminal_putc(char c)
{
    switch (c)
    {
    case '\n':
    {
        tty_newline();
        return;
    }
    case '\r':
    {
        tty_x = 0;
        tty_hw_cursor_update();
        return;
    }
    case '\b':
    {
        if (tty_x > 0)
        {
            tty_x--;
            tty_put_at(' ', tty_x, tty_y);
            tty_hw_cursor_update();
        }
        return;
    }
    case '\t':
    {
        const uint8_t TABW = 4;
        uint8_t next = (uint8_t)((tty_x + TABW) & ~(TABW - 1));
        if (next >= VGA_WIDTH)
        {
            tty_newline();
        }
        else
        {
            while (tty_x < next)
            {
                tty_put_at(' ', tty_x, tty_y);
                tty_x++;
            }
            tty_hw_cursor_update();
        }
        return;
    }
    default:
        break;
    }

    tty_put_at(c, tty_x, tty_y);

    if (tty_x + 1 >= VGA_WIDTH)
    {
        tty_x = 0;
        tty_y++;
        tty_scroll_if_needed();
    }
    else
    {
        tty_x++;
    }
    tty_hw_cursor_update();
}

void terminal_write(const char *data, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++)
    {
        terminal_putc(data[i]);
    }
}

void terminal_writestring(const char *data)
{
    while (*data)
    {
        terminal_putc(*data++);
    }
}

void terminal_clear_log(void)
{
    terminal_clear_scr();
}

void terminal_stdin_init(void)
{
    kbd_init();
}

void tty_init(void)
{
    terminal_stdout_init();
}

char terminal_getc(void)
{
    while (1)
    {
        KBD_ENTRY entry = kbd_getlastkey_buf();
        if (entry.ascii != '\0')
        {
            return entry.ascii;
        }
    }
}

void terminal_read(char *buffer, uint32_t size)
{
    if (buffer == NULL || size == 0)
    {
        return;
    }

    uint32_t pos = 0;
    while (pos + 1 < size)
    {
        char c = terminal_getc();
        if (c == '\r')
        {
            c = '\n';
        }

        if (c == '\n')
        {
            terminal_putc('\n');
            break;
        }

        if (c == '\b')
        {
            if (pos > 0)
            {
                pos--;
                terminal_putc('\b');
            }
            continue;
        }

        if ((c >= 32 && c <= 126) || c == '\t')
        {
            buffer[pos++] = c;
            terminal_putc(c);
        }
    }

    buffer[pos] = '\0';
}
