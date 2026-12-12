/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Seiko S-35390A real-time clock (ID-5100 main unit IC302) on a bit-banged
 * I2C bus: RTC_SCL = P35, RTC_SDA = P36, as the stock MAIN firmware.
 *
 * The chip has no register address: the command is in the slave address
 * (0110 ccc r), and every data byte travels LSB first, so bytes read with an
 * ordinary MSB-first I2C master come out bit-reversed. Time data are BCD:
 * year, month, day, weekday (0-6), hour, minute, second. The clock holds
 * UTC, as OpenRTX expects (the UI applies the time zone).
 */
extern "C" {
#include "peripherals/rtc.h"
}
#include "Id5100Bus.hpp"
#include <pthread.h>

using namespace id5100;

namespace
{

constexpr uint8_t CMD_STATUS1 = 0;
constexpr uint8_t CMD_TIME    = 2;

// Status register 1 as read MSB first: first bit sent is bit 7
constexpr uint8_t ST1_POC   = 0x01;    // power-on detected
constexpr uint8_t ST1_BLD   = 0x02;    // supply dropped below the detect level
constexpr uint8_t ST1_24H   = 0x40;    // 24 hour mode
constexpr uint8_t ST1_RESET = 0x80;    // write 1: reset the chip

BitI2c          bus(3, 5, 6);
pthread_mutex_t busMutex = PTHREAD_MUTEX_INITIALIZER;

uint8_t bitrev(uint8_t b)
{
    b = static_cast<uint8_t>((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = static_cast<uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = static_cast<uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

uint8_t toBcd(int v)
{
    return static_cast<uint8_t>(((v / 10) << 4) | (v % 10));
}

int fromBcd(uint8_t b)
{
    return ((b >> 4) * 10) + (b & 0x0F);
}

/** Read n raw (MSB-first) bytes of a command. */
bool readCmd(uint8_t cmd, uint8_t *buf, int n)
{
    bus.start();
    if(!bus.write(static_cast<uint8_t>(0x60 | (cmd << 1) | 1)))
    {
        bus.stop();
        return false;
    }

    for(int i = 0; i < n; i++)
        buf[i] = bus.read(i + 1 < n);

    bus.stop();
    return true;
}

/** Write n raw (MSB-first) bytes of a command. */
bool writeCmd(uint8_t cmd, const uint8_t *buf, int n)
{
    bus.start();
    bool ok = bus.write(static_cast<uint8_t>(0x60 | (cmd << 1)));
    for(int i = 0; ok && i < n; i++)
        ok = bus.write(buf[i]);

    bus.stop();
    return ok;
}

}  // namespace

void rtc_init()
{
    pthread_mutex_lock(&busMutex);
    bus.init();

    // After a power loss (POC/BLD) reset the chip and select 24 h mode;
    // otherwise only make sure it is in 24 h mode.
    uint8_t st = 0;
    if(readCmd(CMD_STATUS1, &st, 1))
    {
        if(st & (ST1_POC | ST1_BLD))
        {
            uint8_t v = ST1_RESET | ST1_24H;
            writeCmd(CMD_STATUS1, &v, 1);
        }
        else if((st & ST1_24H) == 0)
        {
            uint8_t v = ST1_24H;
            writeCmd(CMD_STATUS1, &v, 1);
        }
    }

    pthread_mutex_unlock(&busMutex);
}

void rtc_terminate()
{
}

void rtc_setTime(datetime_t t)
{
    uint8_t b[7] = {
        toBcd(t.year % 100), toBcd(t.month), toBcd(t.date),
        toBcd((t.day >= 1 && t.day <= 7) ? t.day - 1 : 0),
        toBcd(t.hour), toBcd(t.minute), toBcd(t.second)
    };
    for(auto &v : b)
        v = bitrev(v);

    pthread_mutex_lock(&busMutex);
    writeCmd(CMD_TIME, b, 7);
    pthread_mutex_unlock(&busMutex);
}

void rtc_setHour(uint8_t hours, uint8_t minutes, uint8_t seconds)
{
    datetime_t t = rtc_getTime();
    t.hour   = static_cast<int8_t>(hours);
    t.minute = static_cast<int8_t>(minutes);
    t.second = static_cast<int8_t>(seconds);
    rtc_setTime(t);
}

void rtc_setDate(uint8_t date, uint8_t month, uint8_t year)
{
    datetime_t t = rtc_getTime();
    t.date  = static_cast<int8_t>(date);
    t.month = static_cast<int8_t>(month);
    t.year  = year;
    rtc_setTime(t);
}

datetime_t rtc_getTime()
{
    datetime_t t = {0, 0, 0, 1, 1, 1, 0};
    uint8_t    b[7];

    pthread_mutex_lock(&busMutex);
    bool ok = readCmd(CMD_TIME, b, 7);
    pthread_mutex_unlock(&busMutex);
    if(!ok)
        return t;

    for(auto &v : b)
        v = bitrev(v);

    t.year   = static_cast<uint8_t>(fromBcd(b[0]));
    t.month  = static_cast<int8_t>(fromBcd(b[1] & 0x1F));
    t.date   = static_cast<int8_t>(fromBcd(b[2] & 0x3F));
    t.day    = static_cast<int8_t>(fromBcd(b[3] & 0x07) + 1);
    t.hour   = static_cast<int8_t>(fromBcd(b[4] & 0x3F));   // bit 6: PM flag
    t.minute = static_cast<int8_t>(fromBcd(b[5] & 0x7F));
    t.second = static_cast<int8_t>(fromBcd(b[6] & 0x7F));
    return t;
}

void rtc_dstSet()
{
}

void rtc_dstClear()
{
}
