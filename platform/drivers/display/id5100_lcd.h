/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * ID-5100 head LCD driver — reference implementation.
 *
 * Target: the ID-5100 CONTROLLER head (ST STM32F101VF). The panel is an 8-bit
 * 8080-bus grayscale STN dot-matrix, 320x128, driven over the STM32 FSMC.
 * Everything here is reverse-engineered from the stock head firmware — see
 * ../../analysis/firmware-maps/stm32-lcd-init.md.
 *
 * This module is BOARD-PRIMITIVE-ABSTRACTED so it compiles standalone and drops
 * into OpenRTX: it calls the five extern primitives below, which the F101
 * platform implements (FSMC writes, a GPIO pin, a delay). Mapping to OpenRTX's
 * display_t: id5100_lcd_init -> display_init, id5100_lcd_render -> display_render,
 * id5100_lcd_set_contrast -> display_setContrast.
 */
#ifndef ID5100_LCD_H
#define ID5100_LCD_H

#include <stdint.h>
#include <stddef.h>

#define ID5100_LCD_WIDTH 320
#define ID5100_LCD_HEIGHT 128
#define ID5100_LCD_PAGES 16               /* HEIGHT / 8 */
#define ID5100_LCD_FB_SIZE \
    (ID5100_LCD_WIDTH * ID5100_LCD_PAGES) /* 5120 bytes, 1bpp page-mode */

/* ---- board primitives (provided by the F101 platform) ------------------- */
/* On the head: cmd port = *(volatile uint8_t*)0x6000FFFF (FSMC A16=0),        */
/*              data port = *(volatile uint8_t*)0x60010000 (A16=1, = LCDCD/RS).*/
void id5100_lcd_write_cmd(uint8_t cmd);
void id5100_lcd_write_data(uint8_t data);
void id5100_lcd_write_buf(const uint8_t *buf, size_t n);
/* reset = PA7, active low: asserted!=0 -> drive the RST line low.            */
void id5100_lcd_set_reset(int asserted);
void id5100_lcd_delay_ms(uint32_t ms);

/* ---- driver API --------------------------------------------------------- */
void id5100_lcd_init(void); /* reset + stock init + display ON */
void id5100_lcd_render(
    const uint8_t *fb);     /* blit a full 320x128 1bpp page-mode framebuffer */
/* blit one page: 8 rows x 320 columns, one byte per column (bit0 = top row) */
void id5100_lcd_render_page(uint8_t page, const uint8_t *cols);
void id5100_lcd_set_contrast(uint8_t level); /* cmd 0x81 */
void id5100_lcd_display_on(int on);          /* 0xAF / 0xAE */

/*
 * Framebuffer format (matches the stock panel layout): 16 pages top-to-bottom,
 * each page is 8 vertical pixels x 320 columns, one byte per column (bit0 = top
 * row of the page). fb[page*320 + x], page = y/8, bit = y%8. OpenRTX's own fb
 * packing may differ; repack in the display_render shim if so.
 */

#endif /* ID5100_LCD_H */
