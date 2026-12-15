/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * ID-5100 LCD driver test firmware (Cortex-M3 / lm3s6965evb).
 *
 * Implements the five board primitives the driver calls, logging the
 * command/data stream to QEMU stdout over ARM semihosting (SYS_WRITE0).
 * main() runs id5100_lcd_init(), then renders a known test pattern via
 * id5100_lcd_render(), then exits via semihosting SYS_EXIT.
 *
 * Log grammar (one token per line):
 *   RST <0|1>     set_reset(asserted)
 *   DELAY <ms>    delay_ms
 *   C <hh>        command byte
 *   D <hh>        data byte (incl. every byte of write_buf)
 */
#include "../../../drivers/display/id5100_lcd.h"

/* ---- ARM semihosting ---------------------------------------------------- */
static inline int semihost(int op, void *arg)
{
    register int r0 __asm__("r0") = op;
    register void *r1 __asm__("r1") = arg;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}
#define SYS_WRITE0 0x04
#define SYS_EXIT 0x18

static void sh_write0(const char *s)
{
    semihost(SYS_WRITE0, (void *)s);
}

static void sh_exit(void)
{
    /* Angel reason block: ADP_Stopped_ApplicationExit, exit code 0. */
    uint32_t block[2] = { 0x20026u, 0u };
    semihost(SYS_EXIT, block);
}

/* ---- tiny formatting (no libc) ------------------------------------------ */
static char *put_hex2(char *p, uint8_t v)
{
    static const char hx[] = "0123456789ABCDEF";
    *p++ = hx[(v >> 4) & 0xF];
    *p++ = hx[v & 0xF];
    return p;
}

static char *put_u32(char *p, uint32_t v)
{
    char tmp[10];
    int n = 0;
    if (v == 0)
        tmp[n++] = '0';
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

/* ---- board primitives (logging implementations) ------------------------- */
void id5100_lcd_write_cmd(uint8_t cmd)
{
    char b[8];
    char *p = b;
    *p++ = 'C';
    *p++ = ' ';
    p = put_hex2(p, cmd);
    *p++ = '\n';
    *p = 0;
    sh_write0(b);
}

void id5100_lcd_write_data(uint8_t data)
{
    char b[8];
    char *p = b;
    *p++ = 'D';
    *p++ = ' ';
    p = put_hex2(p, data);
    *p++ = '\n';
    *p = 0;
    sh_write0(b);
}

void id5100_lcd_write_buf(const uint8_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++)
        id5100_lcd_write_data(buf[i]);
}

void id5100_lcd_set_reset(int asserted)
{
    char b[8];
    char *p = b;
    *p++ = 'R';
    *p++ = 'S';
    *p++ = 'T';
    *p++ = ' ';
    *p++ = asserted ? '1' : '0';
    *p++ = '\n';
    *p = 0;
    sh_write0(b);
}

void id5100_lcd_delay_ms(uint32_t ms)
{
    char b[16];
    char *p = b;
    *p++ = 'D';
    *p++ = 'E';
    *p++ = 'L';
    *p++ = 'A';
    *p++ = 'Y';
    *p++ = ' ';
    p = put_u32(p, ms);
    *p++ = '\n';
    *p = 0;
    sh_write0(b);
}

/* ---- test pattern -------------------------------------------------------
 * 320x128: 1px border all around, plus both full diagonals (an X).
 * Diagonals use integer math; the host decoder draws the identical pattern.
 * fb is page-mode: fb[page*320 + x], bit (y & 7) = row within the page.
 */
static uint8_t fb[ID5100_LCD_FB_SIZE];

static void set_px(int x, int y)
{
    if (x < 0 || x >= ID5100_LCD_WIDTH || y < 0 || y >= ID5100_LCD_HEIGHT)
        return;
    int page = y >> 3;
    fb[page * ID5100_LCD_WIDTH + x] |= (uint8_t)(1u << (y & 7));
}

static void build_pattern(void)
{
    const int W = ID5100_LCD_WIDTH, H = ID5100_LCD_HEIGHT;
    for (int i = 0; i < ID5100_LCD_FB_SIZE; i++)
        fb[i] = 0;

    /* border */
    for (int x = 0; x < W; x++) {
        set_px(x, 0);
        set_px(x, H - 1);
    }
    for (int y = 0; y < H; y++) {
        set_px(0, y);
        set_px(W - 1, y);
    }

    /* X: both diagonals, parameterised by x (integer division) */
    for (int x = 0; x < W; x++) {
        int y = (x * (H - 1)) / (W - 1);
        set_px(x, y);
        set_px(x, (H - 1) - y);
    }
}

int main(void)
{
    id5100_lcd_init();
    build_pattern();
    id5100_lcd_render(fb);
    sh_exit();
    return 0;
}
