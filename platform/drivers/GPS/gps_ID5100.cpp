/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "interfaces/delays.h"
#include "peripherals/gpio.h"
#include "hwconfig.h"
#include "nmea_rbuf.h"
#include "gps_ID5100.h"

/*
 * Power-up sequence of the stock head firmware (internal GPS wiring, strap
 * PC14 high): GPSC high (off), GPSC low (on), ~100ms, USART2 at 9600 baud,
 * wait for the module to talk (power cycle after ~1.4s of silence), then
 * PMTK104 (full cold start, first power-up only), PMTK225 (normal power
 * mode), PMTK314 (NMEA output: GLL, RMC, VTG, GGA, GSA, GSV, ZDA), PMTK301
 * (no DGPS). The stock firmware keeps the module off for ~30s at boot; one
 * second is used here. G_RES is left released, as the stock firmware does.
 */

enum {
    BAUD = 9600,
    OFF_TIME_MS = 1000,
    ON_SETTLE_MS = 100,
    SILENCE_MS = 1500,
    CMD_GAP_MS = 100,
    COLD_START_GAP_MS = 500,
};

enum gpsPhase {
    GPS_OFF,
    GPS_POWER_OFF,
    GPS_POWER_ON,
    GPS_WAIT_DATA,
    GPS_CONFIG,
    GPS_RUNNING,
};

static const char coldStart[] = "$PMTK104*37\r\n";
static const char *const config[] = {
    "$PMTK225,0,0,0,0,0*2B\r\n",
    "$PMTK314,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,1,0*29\r\n",
    "$PMTK301,0*2C\r\n",
};

static struct nmeaRbuf nmea;
static volatile bool rxSeen;
static enum gpsPhase phase = GPS_OFF;
static long long phaseTime;
static uint8_t cmdIndex;
static bool coldStartDone;

/**
 * \internal
 * USART2 interrupt: feed received characters to the NMEA ring buffer.
 */
void USART2_IRQHandler()
{
    uint32_t sr = USART2->SR;
    uint8_t c = USART2->DR; // Reading DR after SR clears RXNE and ORE

    if (sr & USART_SR_RXNE) {
        nmeaRbuf_putChar(&nmea, c);
        rxSeen = true;
    }
}

static void sendCommand(const char *cmd)
{
    for (size_t i = 0; cmd[i] != '\0'; i++) {
        while ((USART2->SR & USART_SR_TXE) == 0)
            ;
        USART2->DR = cmd[i];
    }
}

static void setPhase(const enum gpsPhase s)
{
    phase = s;
    phaseTime = getTick();
}

static void powerOff()
{
    NVIC_DisableIRQ(USART2_IRQn);
    gpio_setPin(GPS_PWR);
}

void gpsId5100_init()
{
    gpio_setPin(GPS_PWR);
    gpio_setMode(GPS_PWR, OUTPUT);
    gpio_setMode(GPS_TX, ALTERNATE);
    gpio_setMode(GPS_RX, INPUT);

    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    __DSB();

    uint32_t ppre = (RCC->CFGR & RCC_CFGR_PPRE1) >> RCC_CFGR_PPRE1_Pos;
    uint32_t freq = SystemCoreClock >> APBPrescTable[ppre];
    uint32_t quot = (2 * freq) / BAUD;

    USART2->BRR = (quot / 2) + (quot & 1);
    USART2->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;

    NVIC_SetPriority(USART2_IRQn, 14);
    nmeaRbuf_reset(&nmea);
    phase = GPS_OFF;
}

void gpsId5100_terminate()
{
    gpsId5100_disable(NULL);
    USART2->CR1 = 0;
    RCC->APB1ENR &= ~RCC_APB1ENR_USART2EN;
}

void gpsId5100_enable(void *priv)
{
    (void)priv;

    powerOff();
    setPhase(GPS_POWER_OFF);
}

void gpsId5100_disable(void *priv)
{
    (void)priv;

    powerOff();
    phase = GPS_OFF;
}

/**
 * Advance the power-up and configuration sequence.
 */
static void runSequence()
{
    long long elapsed = getTick() - phaseTime;

    switch (phase) {
        case GPS_POWER_OFF:
            if (elapsed >= OFF_TIME_MS) {
                gpio_clearPin(GPS_PWR);
                setPhase(GPS_POWER_ON);
            }
            break;

        case GPS_POWER_ON:
            if (elapsed >= ON_SETTLE_MS) {
                nmeaRbuf_reset(&nmea);
                rxSeen = false;
                NVIC_ClearPendingIRQ(USART2_IRQn);
                NVIC_EnableIRQ(USART2_IRQn);
                setPhase(GPS_WAIT_DATA);
            }
            break;

        case GPS_WAIT_DATA:
            if (rxSeen) {
                cmdIndex = 0;
                if (coldStartDone == false) {
                    sendCommand(coldStart);
                    coldStartDone = true;
                    phaseTime = getTick() + COLD_START_GAP_MS - CMD_GAP_MS;
                    phase = GPS_CONFIG;
                } else {
                    setPhase(GPS_CONFIG);
                }
            } else if (elapsed >= SILENCE_MS) {
                powerOff();
                setPhase(GPS_POWER_OFF);
            }
            break;

        case GPS_CONFIG:
            if (elapsed >= CMD_GAP_MS) {
                sendCommand(config[cmdIndex]);
                cmdIndex++;

                if (cmdIndex < (sizeof(config) / sizeof(config[0])))
                    setPhase(GPS_CONFIG);
                else
                    setPhase(GPS_RUNNING);
            }
            break;

        default:
            break;
    }
}

int gpsId5100_getNmeaSentence(void *priv, char *buf, const size_t maxLength)
{
    (void)priv;

    if (phase == GPS_OFF)
        return 0;

    runSequence();

    return nmeaRbuf_getSentence(&nmea, buf, maxLength);
}
