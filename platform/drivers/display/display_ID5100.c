/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpenRTX display_t driver for the Icom ID-5100 controller head.
 *
 * WIP target scaffold. This file is the thin OpenRTX glue around the validated,
 * board-abstracted id5100_lcd core (platform/drivers/display/id5100_lcd.c):
 *
 *   - It supplies the five board primitives id5100_lcd calls, mapped to the
 *     head's STM32F101 FSMC LCD bus and PA7 reset (see the F101 port example in
 *     the icom-id5100 research repo, prototype/display/id5100_lcd_f101_port.c).
 *   - It repacks OpenRTX's 1bpp BW framebuffer (row-major, 8 horizontal pixels
 *     per byte) into the panel's page-mode layout (8 vertical pixels per byte)
 *     and hands it to id5100_lcd_render().
 *
 * The id5100_lcd core uses no STM32 headers, so this translation unit compiles
 * for the F101 (Cortex-M3) without a full miosix F1 board being in place yet.
 *
 * Still TBD on real hardware (tracked in the target README):
 *   - FSMC/GPIO bring-up (RCC clocks, alt-func mux) — see display_fsmc_init()
 *     below, currently a documented stub pending the STM32F1xx MCU support.
 *   - Backlight control (display_setBacklightLevel) — pin not yet mapped.
 *   - Pixel polarity: assumed OpenRTX BLACK (fb bit = 1) -> panel pixel on.
 */

#include <stddef.h>
#include "interfaces/display.h"
#include "interfaces/delays.h"
#include "hwconfig.h"
#include "id5100_lcd.h"

/* ---- F101 FSMC / GPIO board primitives ---------------------------------- *
 * cmd  port: FSMC bank1 NE1 with A16 low  (RS = 0) -> 0x6000FFFF
 * data port: FSMC bank1 NE1 with A16 high (RS = 1) -> 0x60010000
 * reset:     PA7, active low.
 * These are raw-register accesses (no STM32F1xx CMSIS headers required) so this
 * module builds standalone; the addresses come from the RE (stm32-lcd-init.md).
 */
#define LCD_CMD_PORT  (*(volatile uint8_t  *)LCD_FSMC_CMD_ADDR)
#define LCD_DATA_PORT (*(volatile uint8_t  *)LCD_FSMC_DATA_ADDR)
#define GPIOA_BSRR    (*(volatile uint32_t *)0x40010810u)   /* set   */
#define GPIOA_BRR     (*(volatile uint32_t *)0x40010814u)   /* reset */
#define LCD_RST_PIN   (1u << 7)                             /* PA7 */

void id5100_lcd_write_cmd(uint8_t cmd)
{
    LCD_CMD_PORT = cmd;
}

void id5100_lcd_write_data(uint8_t data)
{
    LCD_DATA_PORT = data;
}

void id5100_lcd_write_buf(const uint8_t *buf, size_t n)
{
    while (n--)
        LCD_DATA_PORT = *buf++;
}

void id5100_lcd_set_reset(int asserted)
{
    if (asserted)
        GPIOA_BRR = LCD_RST_PIN;    /* active low: assert -> drive PA7 low */
    else
        GPIOA_BSRR = LCD_RST_PIN;
}

void id5100_lcd_delay_ms(uint32_t ms)
{
    delayMs(ms);
}

/* ---- FSMC bring-up (STUB — needs STM32F1xx MCU support) ------------------ *
 * On the head this must: enable the FSMC and GPIO A-E clocks on RCC, mux the
 * FSMC address/data/control lines and PA7 as outputs, and program FSMC bank1
 * NE1 for an 8-bit NOR/SRAM window (AddrSetup=10, DataSetup=10, access mode B)
 * at 0x60000000. That register programming lives in the STM32F1xx MCU driver
 * set, which does not exist yet (see target README). Until then this is a
 * no-op so the display module compiles and links into a host/unit context.
 */
static void display_fsmc_init(void)
{
    /* TODO(id5100-head): RCC FSMC+GPIO clocks, AF mux, FSMC_NORSRAMInit. */
}

/* ---- OpenRTX display interface ------------------------------------------ */

void display_init()
{
    display_fsmc_init();
    id5100_lcd_init();
#ifdef CONFIG_DEFAULT_CONTRAST
    id5100_lcd_set_contrast(CONFIG_DEFAULT_CONTRAST);
#endif
}

void display_terminate()
{
    id5100_lcd_display_on(0);
}

/*
 * Repack OpenRTX's BW framebuffer into the panel's page-mode buffer and blit.
 *
 * OpenRTX BW fb: linear bit index = x + y*WIDTH; byte = index/8, bit = index%8
 *                (8 consecutive-x pixels per byte; bit value 1 = BLACK = on).
 * Panel fb:      page-mode, out[page*WIDTH + x], bit (y & 7) = row in the page.
 *
 * WIDTH (320) is a multiple of 8, so a row never straddles a source byte: the
 * source bit for pixel (x,y) is bit (x & 7) of byte (x + y*WIDTH)/8.
 */
static uint8_t panel_fb[ID5100_LCD_FB_SIZE];

void display_renderRows(uint8_t startRow, uint8_t endRow, void *fb)
{
    const uint8_t *src = (const uint8_t *)fb;

    /* Rebuild the affected pages from the source rows, then blit all pages.
     * (The panel is written whole-page; startRow/endRow bound the repack.) */
    uint8_t startPage = startRow / 8;
    uint8_t endPage   = (endRow + 7) / 8;
    if (endPage > ID5100_LCD_PAGES)
        endPage = ID5100_LCD_PAGES;

    for (uint8_t page = startPage; page < endPage; page++)
    {
        for (uint16_t x = 0; x < ID5100_LCD_WIDTH; x++)
        {
            uint8_t col = 0;
            for (uint8_t b = 0; b < 8; b++)
            {
                uint16_t y = (uint16_t)(page * 8 + b);
                uint32_t idx = (uint32_t)x + (uint32_t)y * ID5100_LCD_WIDTH;
                if (src[idx >> 3] & (1u << (idx & 7)))
                    col |= (uint8_t)(1u << b);
            }
            panel_fb[(size_t)page * ID5100_LCD_WIDTH + x] = col;
        }
    }

    id5100_lcd_render(panel_fb);
}

void display_render(void *fb)
{
    display_renderRows(0, CONFIG_SCREEN_HEIGHT, fb);
}

void display_setContrast(uint8_t contrast)
{
    id5100_lcd_set_contrast(contrast);
}

void display_setBacklightLevel(uint8_t level)
{
    /* TODO(id5100-head): backlight pin not yet mapped (see target README). */
    (void)level;
}
