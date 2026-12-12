/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * OpenRTX display_t driver for the Icom ID-5100 controller head.
 *
 * Thin OpenRTX glue around the board-abstracted id5100_lcd core
 * (platform/drivers/display/id5100_lcd.c):
 *
 *   - It supplies the five board primitives id5100_lcd calls, mapped to the
 *     head's STM32F101 FSMC LCD bus and PA7 reset, and brings up the FSMC.
 *   - It repacks OpenRTX's 1bpp BW framebuffer (row-major, 8 horizontal pixels
 *     per byte) into the panel's page-mode layout (8 vertical pixels per byte)
 *     and hands it to id5100_lcd_render().
 *
 * The backlight lives in platform/drivers/backlight/backlight_ID5100.c.
 *
 * Still to confirm on real hardware: pixel polarity, assumed OpenRTX BLACK
 * (fb bit = 1) -> panel pixel on.
 */

#include <stddef.h>
#include "interfaces/display.h"
#include "interfaces/delays.h"
#include "hwconfig.h"
#include "peripherals/gpio.h"
#include "id5100_lcd.h"

/* ---- F101 FSMC / GPIO board primitives ---------------------------------- *
 * cmd  port: FSMC bank1 NE1 with A16 low  (RS = 0) -> 0x6000FFFF
 * data port: FSMC bank1 NE1 with A16 high (RS = 1) -> 0x60010000
 * reset:     PA7, active low.
 * Addresses from the stock firmware (see hwconfig.h).
 */
#define LCD_CMD_PORT (*(volatile uint8_t *)LCD_FSMC_CMD_ADDR)
#define LCD_DATA_PORT (*(volatile uint8_t *)LCD_FSMC_DATA_ADDR)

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
        gpio_clearPin(LCD_RST); /* active low: assert -> drive PA7 low */
    else
        gpio_setPin(LCD_RST);
}

void id5100_lcd_delay_ms(uint32_t ms)
{
    delayMs(ms);
}

/* ---- FSMC bring-up ------------------------------------------------------ *
 * Bank 1 NE1 as in the stock firmware (FSMC_NORSRAMInit call at 0x08031420):
 * NOR memory type, 8-bit bus, no address/data multiplexing, write enabled,
 * asynchronous access mode B, address setup 10 HCLK, data setup 10 HCLK.
 * At 19.6608MHz one HCLK is ~51ns, so a write strobe is ~0.5us wide.
 * The data, control and A16 pins are put in AF push-pull mode by the board
 * pin setup (HEAD_GPIOx_CRx in pinmap.h); they are set here again so the
 * display can be brought up on its own.
 */
static void display_fsmc_init(void)
{
    RCC->AHBENR |= RCC_AHBENR_FSMCEN;
    __DSB();

    gpio_setMode(LCD_D0, ALTERNATE);
    gpio_setMode(LCD_D1, ALTERNATE);
    gpio_setMode(LCD_D2, ALTERNATE);
    gpio_setMode(LCD_D3, ALTERNATE);
    gpio_setMode(LCD_D4, ALTERNATE);
    gpio_setMode(LCD_D5, ALTERNATE);
    gpio_setMode(LCD_D6, ALTERNATE);
    gpio_setMode(LCD_D7, ALTERNATE);
    gpio_setMode(LCD_RD, ALTERNATE);
    gpio_setMode(LCD_WR, ALTERNATE);
    gpio_setMode(LCD_CS, ALTERNATE);
    gpio_setMode(LCD_RS, ALTERNATE);

    gpio_setPin(LCD_RST);
    gpio_setMode(LCD_RST, OUTPUT);

    /* BCR1 = 0x1049, BTR1 = 0x10000A0A, BWTR1 unused (EXTMOD = 0) */
    FSMC_Bank1->BTCR[1] = FSMC_BTRx_ACCMOD_0 | (10 << FSMC_BTRx_DATAST_Pos)
                        | (10 << FSMC_BTRx_ADDSET_Pos);
    FSMC_Bank1E->BWTR[0] = 0x0FFFFFFF;
    FSMC_Bank1->BTCR[0] = FSMC_BCRx_WREN | FSMC_BCRx_FACCEN | FSMC_BCRx_MTYP_1
                        | FSMC_BCRx_MBKEN;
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
    uint8_t endPage = (endRow + 7) / 8;
    if (endPage > ID5100_LCD_PAGES)
        endPage = ID5100_LCD_PAGES;

    for (uint8_t page = startPage; page < endPage; page++) {
        for (uint16_t x = 0; x < ID5100_LCD_WIDTH; x++) {
            uint8_t col = 0;
            for (uint8_t b = 0; b < 8; b++) {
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
