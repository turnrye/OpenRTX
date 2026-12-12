/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * ID-5100 head LCD driver — reference implementation. See id5100_lcd.h.
 * Init sequence is the verbatim stock bring-up extracted from the head firmware
 * (analysis/firmware-maps/stm32-lcd-init.md). Controller silicon is an 8-bit
 * 8080 grayscale STN part (unidentified) — the init is replayed as-is.
 */
#include "id5100_lcd.h"

/* One init step: a command, n data bytes, then an optional post-delay (ms). */
typedef struct { uint8_t cmd; uint8_t n; uint8_t data[9]; uint16_t delay_ms; } lcd_step_t;

/* Verbatim from the stock FUN_0803121c init (0x25 power-ramp steps carry delays). */
static const lcd_step_t INIT[] = {
    {0xAB, 0, {0},                                   0},
    {0xAE, 0, {0},                                   0},   /* display off during init */
    {0xEA, 1, {0x00},                                0},
    {0xA2, 1, {0x06},                                0},
    {0x81, 2, {0x87, 0x00},                          0},   /* contrast */
    {0x25, 1, {0x20},                               20},   /* power ramp */
    {0x25, 1, {0x26},                               80},
    {0x25, 1, {0x36},                               40},
    {0x25, 1, {0x3E},                               20},
    {0x25, 1, {0x3F},                               20},
    {0x4E, 8, {0x22,0x22,0x02,0x00,0x00,0x33,0x33,0x33}, 0},
    {0x39, 2, {0x1F, 0x00},                          0},
    {0x5F, 2, {0x33, 0x33},                          0},
    {0xEC, 3, {0x1E, 0x28, 0x32},                    0},
    {0x69, 0, {0},                                   0},
    {0xED, 2, {0x04, 0x02},                          0},
    {0xA6, 0, {0},                                   0},
    {0xA4, 0, {0},                                   0},
    {0xC4, 1, {0x00},                                0},
    {0x8A, 1, {0x00},                                0},
    {0x84, 0, {0},                                   0},
    {0xA1, 0, {0},                                   0},
    {0xE4, 0, {0},                                   0},
    {0x6D, 2, {0x1F, 0x00},                          0},
    {0xE7, 1, {0x19},                                0},
};

static void send_step(const lcd_step_t *s)
{
    id5100_lcd_write_cmd(s->cmd);
    for (uint8_t i = 0; i < s->n; i++) id5100_lcd_write_data(s->data[i]);
    if (s->delay_ms) id5100_lcd_delay_ms(s->delay_ms);
}

void id5100_lcd_display_on(int on) { id5100_lcd_write_cmd(on ? 0xAF : 0xAE); }

void id5100_lcd_set_contrast(uint8_t level)
{
    id5100_lcd_write_cmd(0x81);
    id5100_lcd_write_data(level);
    id5100_lcd_write_data(0x00);
}

void id5100_lcd_init(void)
{
    /* Hardware reset: PA7 low (assert) -> delay -> high (release) -> delay. */
    id5100_lcd_set_reset(1);
    id5100_lcd_delay_ms(10);
    id5100_lcd_set_reset(0);
    id5100_lcd_delay_ms(20);

    for (size_t i = 0; i < sizeof(INIT) / sizeof(INIT[0]); i++) send_step(&INIT[i]);

    /* Clear RAM, then display on (the stock firmware blanks before 0xAF). */
    static const uint8_t zero[ID5100_LCD_WIDTH] = {0};
    for (uint8_t page = 0; page < ID5100_LCD_PAGES; page++) {
        id5100_lcd_write_cmd(0xB1); id5100_lcd_write_data(page);   /* set page */
        id5100_lcd_write_cmd(0x13); id5100_lcd_write_data(0x00); id5100_lcd_write_data(0x00); /* column 0 */
        id5100_lcd_write_cmd(0x1D); id5100_lcd_write_buf(zero, ID5100_LCD_WIDTH); /* RAM write */
    }
    id5100_lcd_display_on(1);
    id5100_lcd_delay_ms(100);
}

void id5100_lcd_render(const uint8_t *fb)
{
    for (uint8_t page = 0; page < ID5100_LCD_PAGES; page++) {
        id5100_lcd_write_cmd(0xB1); id5100_lcd_write_data(page);
        id5100_lcd_write_cmd(0x13); id5100_lcd_write_data(0x00); id5100_lcd_write_data(0x00);
        id5100_lcd_write_cmd(0x1D);
        id5100_lcd_write_buf(&fb[(size_t)page * ID5100_LCD_WIDTH], ID5100_LCD_WIDTH);
    }
}
