#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include <driver/keyboard.h>
#include <utils.h>
#include <interrupts.h>

#define KBD_RING_BUF_SIZE 32

static volatile bool caps_on   = false;
static volatile bool num_on    = false;
static volatile bool scroll_on = false;

static volatile bool shift_on  = false;
static volatile bool ctrl_on   = false;
static volatile bool alt_on    = false;

static volatile uint8_t saw_e0 = 0;

static KBD_ENTRY buffer[KBD_RING_BUF_SIZE];
static uint32_t  head = 0;
static uint32_t  tail = 0;

static bool      buffer_full(void);
static bool      buffer_empty(void);
static void      buffer_push(KBD_KEYCODE key);
static KBD_ENTRY buffer_pop(void);
static void      kbd_interrupt_handler(interrupt_context_t* ctx);

static const KBD_KEYCODE _kbd_scancode_set[] = {
    KEY_UNKNOWN, KEY_ESCAPE,                                    // 0x00 - 0x01
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_5,                          // 0x02 - 0x06
    KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,                          // 0x07 - 0x0b
    KEY_MINUS, KEY_EQUAL, KEY_BACKSPACE, KEY_TAB,                // 0x0c - 0x0f
    KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T,                          // 0x10 - 0x14
    KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P,                          // 0x15 - 0x19
    KEY_LEFTBRACKET, KEY_RIGHTBRACKET, KEY_RETURN, KEY_LCTRL,   // 0x1a - 0x1d
    KEY_A, KEY_S, KEY_D, KEY_F, KEY_G,                          // 0x1e - 0x22
    KEY_H, KEY_J, KEY_K, KEY_L, KEY_SEMICOLON,                  // 0x23 - 0x27
    KEY_QUOTE, KEY_GRAVE, KEY_LSHIFT, KEY_BACKSLASH,            // 0x28 - 0x2b
    KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M,            // 0x2c - 0x32
    KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_RSHIFT,                  // 0x33 - 0x36
    KEY_KP_ASTERISK, KEY_RALT, KEY_SPACE, KEY_CAPSLOCK,         // 0x37 - 0x3a
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5,                     // 0x3b - 0x3f
    KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,                    // 0x40 - 0x44
    KEY_KP_NUMLOCK, KEY_SCROLLLOCK, KEY_HOME,                    // 0x45 - 0x47
    KEY_KP_8, KEY_PAGEUP,                                       // 0x48 - 0x49
    KEY_KP_2, KEY_KP_3, KEY_KP_0, KEY_KP_DECIMAL,               // 0x50 - 0x53
    KEY_UNKNOWN, KEY_UNKNOWN, KEY_UNKNOWN,                       // 0x54 - 0x56
    KEY_F11, KEY_F12                                            // 0x57 - 0x58
};

#define KBD_SCANCODE_BREAK 0x80

static inline void wait_input_clear(void) {
    while (inb(KBD_CTRL_STATUS_REG) & KBD_CTRL_INBUF){}
}
static inline void wait_output_full(void) {
    while (!(inb(KBD_CTRL_STATUS_REG) & KBD_CTRL_OUTBUF)) {}
}

bool kbd_get_numlock(void) {
    return num_on;
}

bool kbd_get_capslock(void) {
    return caps_on;
}

bool kbd_get_scrolllock(void) {
    return scroll_on;
}

bool kbd_get_shift(void) {
    return shift_on;
}

bool kbd_get_ctrl(void) {
    return ctrl_on;
}

bool kbd_get_alt(void) {
    return alt_on;
}

void kbd_init(void)
{
    head = tail = 0;

    caps_on = num_on = scroll_on = false;
    shift_on = ctrl_on = alt_on = false;
    saw_e0 = 0;

    wait_input_clear();
    outb(KBD_CTRL_CMD_READ, KBD_CTRL_CMD_REG);
    wait_output_full();
    uint8_t cmd = inb(KBD_ENC_INPUT_BUF);
    cmd |= 0x01;

    wait_input_clear();
    outb(KBD_CTRL_CMD_WRITE, KBD_CTRL_CMD_REG);
    wait_input_clear();
    outb(cmd, KBD_ENC_CMD_REG);

    wait_input_clear();
    outb(KBD_ENC_CMD_ENABLE, KBD_ENC_CMD_REG);
    if (inb(KBD_CTRL_STATUS_REG) & KBD_CTRL_OUTBUF) {
        (void)inb(KBD_ENC_INPUT_BUF);
    }

    register_interrupt_handler(IRQ1_KEYBOARD, kbd_interrupt_handler);
}


static void kbd_interrupt_handler(interrupt_context_t* ctx)
{
    (void)ctx;

    uint8_t sc = inb(KBD_ENC_INPUT_BUF);

    if (sc == 0xE0) {
        saw_e0 = 1;
        return;
    }

    bool is_break   = (sc & KBD_SCANCODE_BREAK) != 0;
    uint8_t make_sc = sc & 0x7F;

    KBD_KEYCODE kc = KEY_UNKNOWN;
    if (make_sc < (sizeof(_kbd_scancode_set)/sizeof(_kbd_scancode_set[0]))) {
        kc = _kbd_scancode_set[make_sc];
    }

    if (saw_e0) {
        saw_e0 = 0;
    }

    switch (kc) {
        case KEY_LSHIFT: case KEY_RSHIFT:
            shift_on = !is_break;
            break;
        case KEY_LCTRL: case KEY_RCTRL:
            ctrl_on = !is_break;
            break;
        case KEY_LALT: case KEY_RALT:
            alt_on = !is_break;
            break;
        case KEY_CAPSLOCK:
            if (!is_break) caps_on = !caps_on;      /* toggle on make */
            break;
        case KEY_KP_NUMLOCK:
            if (!is_break) num_on = !num_on;        /* toggle on make */
            break;
        case KEY_SCROLLLOCK:
            if (!is_break) scroll_on = !scroll_on;  /* toggle on make */
            break;
        default:
            break;
    }


    if (!is_break && kc != KEY_UNKNOWN) {
        buffer_push(kc);
    }

    /* Do not send EOI here; interrupt_dispatch() does it based on vector. */
}

/* -------------------------
   Buffered read API
   ------------------------- */
KBD_ENTRY kbd_getlastkey_buf(void)
{
	while (head == tail) {}
    return buffer_pop();
}

/* -------------------------
   Ring buffer helpers
   ------------------------- */
static bool buffer_full(void) {
    return ((head + 1) % KBD_RING_BUF_SIZE) == tail;
}
static bool buffer_empty(void) {
    return head == tail;
}
static void buffer_push(KBD_KEYCODE key) {
    if (buffer_full()) return;
    buffer[head].keycode = key;
    buffer[head].ascii   = kbd_keycode_to_ascii(key);
    head = (head + 1) % KBD_RING_BUF_SIZE;
}
static KBD_ENTRY buffer_pop(void) {
    if (buffer_empty()) {
        KBD_ENTRY none = { .keycode = KEY_UNKNOWN, .ascii = '\0' };
        return none;
    }
    KBD_ENTRY k = buffer[tail];
    tail = (tail + 1) % KBD_RING_BUF_SIZE;
    return k;
}

char kbd_keycode_to_ascii(KBD_KEYCODE key)
{
    if (key >= 'a' && key <= 'z') {
        bool make_upper = (caps_on ^ shift_on);
        char base = (char)key;
        return make_upper ? (char)(base - 'a' + 'A') : base;
    }

    if (key == KEY_SPACE)     return ' ';
    if (key == KEY_RETURN)    return '\n';
    if (key == KEY_BACKSPACE) return '\b';
    if (key == KEY_TAB)       return '\t';

    switch (key) {
        case KEY_1:
            return shift_on ? '!' : '1';
        case KEY_2:
            return shift_on ? '@' : '2';
        case KEY_3:
            return shift_on ? '#' : '3';
        case KEY_4:
            return shift_on ? '$' : '4';
        case KEY_5:
            return shift_on ? '%' : '5';
        case KEY_6:
            return shift_on ? '^' : '6';
        case KEY_7:
            return shift_on ? '&' : '7';
        case KEY_8:
            return shift_on ? '*' : '8';
        case KEY_9:
            return shift_on ? '(' : '9';
        case KEY_0:
            return shift_on ? ')' : '0';
        case KEY_MINUS:
            return shift_on ? '_' : '-';
        case KEY_EQUAL:
            return shift_on ? '+' : '=';
        case KEY_LEFTBRACKET:
            return shift_on ? '{' : '[';
        case KEY_RIGHTBRACKET:
            return shift_on ? '}' : ']';
        case KEY_SEMICOLON:
            return shift_on ? ':' : ';';
        case KEY_QUOTE:
            return shift_on ? '\"' : '\'';
        case KEY_COMMA:
            return shift_on ? '<' : ',';
        case KEY_DOT:
            return shift_on ? '>' : '.';
        case KEY_SLASH:
            return shift_on ? '?' : '/';
        case KEY_BACKSLASH:
            return shift_on ? '|' : '\\';
        case KEY_GRAVE:
            return shift_on ? '~' : '`';
        default:
            break;
    }

    switch (key) {
        case KEY_KP_PLUS:
            return '+';
        case KEY_KP_MINUS:
            return '-';
        case KEY_KP_ASTERISK:
            return '*';
        case KEY_KP_DIVIDE:
            return '/';
        case KEY_KP_ENTER:
            return '\n';
        case KEY_KP_DECIMAL:
            return num_on ? '.' : 0;
        case KEY_KP_0:
            return num_on ? '0' : 0;
        case KEY_KP_1:
            return num_on ? '1' : 0;
        case KEY_KP_2:
            return num_on ? '2' : 0;
        case KEY_KP_3:
            return num_on ? '3' : 0;
        case KEY_KP_4:
            return num_on ? '4' : 0;
        case KEY_KP_5:
            return num_on ? '5' : 0;
        case KEY_KP_6:
            return num_on ? '6' : 0;
        case KEY_KP_7:
            return num_on ? '7' : 0;
        case KEY_KP_8:
            return num_on ? '8' : 0;
        case KEY_KP_9:
            return num_on ? '9' : 0;
        default: break;
    }

    return 0;
}
