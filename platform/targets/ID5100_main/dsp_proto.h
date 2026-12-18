/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copied unchanged below this comment from the id5100-dsp firmware
 * (Forgejo turnrye/id5100-dsp, lib/link/include/link/proto.h at 7bd5479
 * on codec2-dsp, protocol 0.9: DMR's TX slots, the speaker and DAC
 * meters), the other end of the link: update it from there, never by hand.
 */
/**
 * @file proto.h
 * @brief Opcodes and payload layouts of the id5100-dsp host link.
 *
 * Stock framing (frame.h). Multi-byte fields are little-endian. 0x00 is the
 * stock hello and 0xC1 the stock update request; 0x60-0x6F go MAIN to DSP
 * and 0x70-0x7F DSP to MAIN, a range the stock firmware does not use, and
 * 0x90-0x97 belong to the FSK feature (both ways).
 * docs/protocol.md has the details.
 */
#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#define PROTO_MAJOR 0
#define PROTO_MINOR 9

/* Hello reply: 8-byte magic, 8-byte version, then these 4 bytes. */
#define HELLO_MAGIC "ORTX-DSP"
#define HELLO_LEN 20

/* MAIN to DSP. */
#define OP_HELLO 0x00      /**< [0x01]; reply OP_HELLO (stock shape) */
#define OP_SET_MODE 0x60   /**< [mode] */
#define OP_SET_PARAM 0x61  /**< [param][value le16] */
#define OP_TX_SYMBOLS 0x62 /**< [seq][count][dibits], TXS_* below (m17) */
#define OP_ECHO 0x63       /**< [bytes]; reply OP_ECHO_REPLY */
#define OP_GET_STATUS 0x64 /**< []; reply OP_STATUS */
#define OP_TX_FRAME 0x65   /**< (0.8) [flags][txdelay][len][AX.25], TXF_* */
#define OP_FLAGS 0x01      /**< stock flags C8..CC (0.6: C9.3, C9.0, CA.4) */
#define OP_LEVEL 0x14      /**< stock [tap][gain] codes (0.6: the gain) */
#define OP_PCM_IN 0x17     /**< stock: [id][seq be16][80 x s16 le] (0.6) */
#define OP_SELFTEST 0x66   /**< [flags] (0.5): M17 self-test, SLT_* below */
#define OP_UPDATE 0xC1     /**< [34][84] (stock, 0.4): to Image A, below */
#define OP_PHY_TX 0x67     /**< (0.6) [mode][seq][flags][count][symbols] */

/* DSP to MAIN. */
#define OP_STATUS 0x70         /**< status_t layout below */
#define OP_RX_SYMBOLS 0x71     /**< [band][seq][kind][quality][int8...] */
#define OP_RX_FRAME 0x72       /**< (0.8) [band][flags][level][len][AX.25] */
#define OP_ECHO_REPLY 0x73     /**< same bytes as OP_ECHO */
#define OP_CAPTURE 0x74        /**< [seq le16][src][nch][samples le16...] */
#define OP_LOG 0x75            /**< text (debug UART once it is framed) */
#define OP_SELFTEST_REPLY 0x76 /**< SLT_* layout below (0.5) */
#define OP_PHY_RX 0x77         /**< (0.6) PHR_* layout below */
#define OP_TX_DONE 0x78        /**< (0.8) AFSK TX ended: TXD_* below */
#define OP_PHY_TX_BURST 0x7A   /**< (0.9) a DMR burst placed: TXB_* below */
#define OP_NAK 0x7F            /**< [op][reason] */
#define OP_PCM_OUT 0x18 /**< stock: [flags][id][seq be16][80 x s16 le] (0.6) */

/* Modes (OP_SET_MODE). */
#define MODE_IDLE 0     /**< codecs off */
#define MODE_TONE 1     /**< sine on the TX DAC and/or speaker */
#define MODE_LOOPBACK 2 /**< route one input to one output */
#define MODE_CAPTURE 3  /**< stream raw samples */
#define MODE_M17 4      /**< M17 physical layer: OP_RX_SYMBOLS, OP_TX_SYMBOLS */
#define MODE_DMR 5      /**< (0.6) DMR 4FSK: OP_PHY_RX, OP_PHY_TX */
#define MODE_P25 6      /**< (0.6) P25 Phase 1 C4FM: OP_PHY_RX, OP_PHY_TX */
#define MODE_DSTAR 7    /**< (0.6) D-STAR GMSK: OP_PHY_RX, OP_PHY_TX */
#define MODE_AUTO 8     /**< (0.6) find M17, DMR, P25, D-STAR per band */
#define MODE_COUNT 9
#define MODE_FSK_TX 12  /**< FSK: play the symbol table on the TX DAC */
#define MODE_FSK_RX 13  /**< FSK: narrowband discriminator, OP_FSK_RX */
#define MODE_AFSK 14    /**< (0.8) AFSK1200 packet: OP_RX_FRAME, OP_TX_FRAME */

/* Parameters (OP_SET_PARAM). */
#define PARAM_TONE_HZ 0    /**< tone frequency, Hz */
#define PARAM_TONE_LEVEL 1 /**< tone level, Q15 */
#define PARAM_TONE_SINK 2  /**< bit 0 TX DAC, bit 1 speaker */
#define PARAM_LOOP_PATH 3  /**< LOOP_* */
#define PARAM_CAP_SRC 4    /**< CAP_SRC_* bits */
#define PARAM_CAP_RATE 5   /**< CAP_RATE_* (discriminator sources) */
#define PARAM_CAP_DEST 6   /**< 0 host link, 1 debug UART */
#define PARAM_STATUS_MS 7  /**< periodic status, 0 = off */
#define PARAM_M17_BANDS 8  /**< bit 0 band A, bit 1 band B demodulated */
#define PARAM_M17_TX_HZ 9  /**< TX shaping rate, 0 = the measured one */
#define PARAM_M17_LEVEL 10 /**< TX DAC level of a +3 symbol, Q15, to 32767 */
#define PARAM_M17_POL 11   /**< M17 polarity, POL_* bits (0.3) */
#define PARAM_MIC 12       /**< MIC_* bits: 0x18 frames from the mic (0.6) */
#define PARAM_PCM_START 13 /**< 0x17 frames that start the player (0.6) */

/* 14-19 unused; 20-39 the digital modes (0.6) */
#define PARAM_PHY_POL_AUTO \
    20                           /**< bit 0 band A, bit 1 band B: polarity
                                    from the syncwords; POL_* the start
                                    (a band whose PARAM_M17_POL RX bit
                                    changes starts from it again) */
#define PARAM_PHY_LEVEL_DMR \
    21                           /**< TX level of an outer symbol, Q15; 0 =
                                    M17_LEVEL scaled by 1944 / 2400 */
#define PARAM_PHY_LEVEL_P25 22   /**< the same, 0 = M17_LEVEL * 1800 / 2400 */
#define PARAM_PHY_LEVEL_DSTAR 23 /**< the same, 0 = M17_LEVEL * 1200 / 2400 */
#define PARAM_PHY_AUTO_MODES 24  /**< MODE_AUTO looks for: AUTO_* bits */
#define PARAM_PHY_AUTO_STREAM \
    25                           /**< (0.7) MODE_AUTO streams symbols of:
                                    AUTOS_* bits; heard messages always */
#define PARAM_FIRST_PHY 20
#define PARAM_COUNT 26

#define AUTO_M17 0x01 /**< PARAM_PHY_AUTO_MODES bits */
#define AUTO_DMR 0x02
#define AUTO_P25 0x04
#define AUTO_DSTAR 0x08
#define AUTO_AFSK 0x10    /**< (0.8) AFSK1200 frames beside the others */

#define AUTOS_A 0x01      /**< PARAM_PHY_AUTO_STREAM: band A always */
#define AUTOS_B 0x02      /**< band B always */
#define AUTOS_FOLLOW 0x04 /**< the band heard first, until it listens again */

#define MIC_ON 0x01       /**< send the SC-1445 TX ADC as 0x18 frames */
#define MIC_RIGHT 0x02    /**< its right slot, not the left */

#define LOOP_DISC_A_TO_SPK 0 /**< band A discriminator to the speaker DAC */
#define LOOP_MIC_TO_TX 1     /**< SC-1445 TX ADC to its TX DAC */

#define CAP_SRC_DISC_A 0x01  /**< band A discriminator (PCM3008 left) */
#define CAP_SRC_DISC_B 0x02  /**< band B discriminator (PCM3008 right) */
#define CAP_SRC_I2S2_L 0x04  /**< SC-1445 left slot (mic, expected) */
#define CAP_SRC_I2S2_R 0x08  /**< SC-1445 right slot */

#define POL_RX_A 0x01        /**< band A discriminator inverted */
#define POL_RX_B 0x02        /**< band B discriminator inverted */
#define POL_TX 0x04          /**< TX symbols inverted */

#define CAP_RATE_24K 0       /**< decimated by 2 */
#define CAP_RATE_48K 1       /**< raw PCM3008 rate */

/* NAK reasons. */
#define NAK_UNKNOWN_OP 1
#define NAK_BAD_LENGTH 2
#define NAK_BAD_VALUE 3
#define NAK_NOT_READY 4 /**< e.g. no SC-1445 clock */

/* OP_STATUS payload offsets. */
#define ST_PROTO 0        /**< major, minor */
#define ST_MODE 2         /**< mode */
#define ST_FLAGS 3        /**< STF_* */
#define ST_I2S2_HZ 4      /**< le16 measured SC-1445 frame rate */
#define ST_MCBSP_FRAMES 6 /**< le32 PCM3008 frames since boot */
#define ST_I2S2_FRAMES 10 /**< le32 SC-1445 frames since boot */
#define ST_RX_OVERRUNS \
    14 /**< le16 input overruns (0.8: since the mode was last set or
          restarted, self-test runs left out, at most 65535; before 0.8
          since boot, wrapping) */
#define ST_TX_UNDERRUNS 16 /**< le16 output underruns, the same basis */
#define ST_LINK_ERRORS 18  /**< le16 bad frames received */
#define ST_CAP_DROPS 20    /**< le16 capture frames not sent */
#define ST_LEN_0_2 22      /**< status length before protocol 0.3 */
#define ST_LINK_DROPS 22   /**< le16 bytes lost to a full receive ring */
#define ST_RXS_DROPS 24    /**< le16 OP_RX_SYMBOLS not sent, link full */
#define ST_TXS_GAPS 26     /**< le16 OP_TX_SYMBOLS sequence gaps */
#define ST_M17_LOCKS 28    /**< le16 per band, A then B: locks started */
#define ST_M17_VERIFIED 32 /**< le16 per band: locks past probation */
#define ST_M17_POL 36      /**< le16 PARAM_M17_POL in force */
#define ST_M17_DROPS 38    /**< le16 per band: held frames a new lock dropped */
#define ST_LEN_0_3 42      /**< status length of protocol 0.3 */
#define ST_FLASH_CRC 42    /**< le32 CRC-32 of flash 0x10000-0x3FFFB (0.4) */
#define ST_LEN_0_5 46      /**< status length of protocols 0.4 and 0.5 */
#define ST_PCM_STATE 46    /**< le16 PCMS_* bits (0.6) */
#define ST_PCM_FILL 48     /**< le16 0x17 frames queued */
#define ST_PCM_FRAMES 50   /**< le32 0x17 frames queued since boot */
#define ST_PCM_DROPS 54    /**< le16 0x17 frames dropped: off, ring full */
#define ST_PCM_UNDERRUNS 56 /**< le16 the ring ran dry while playing */
#define ST_PCM_GAPS 58      /**< le16 0x17 sequence gaps */
#define ST_MIC_FRAMES 60    /**< le32 0x18 frames sent */
#define ST_MIC_DROPS 64     /**< le16 0x18 frames the link had no room for */
#define ST_LEN_0_6V 66      /**< status length with the voice fields */

#define PCMS_ON 0x01        /**< C9.3: the player is on */
#define PCMS_PLAYING 0x02   /**< it plays from its ring */
#define PCMS_ROOM 0x04      /**< DSP_DEMP high: more 0x17 frames welcome */
#define PCMS_CHAN_B 0x08    /**< C9.0: the right DAC channel */
#define PCMS_MIC 0x10       /**< 0x18 frames flow */

/*
 * 0.7: from ST_SECTIONS on, sections [id][len][len bytes], in this order.
 * A MAIN finds a section by its id and reads within its len, so a section
 * may grow at its end without moving what follows it for an older MAIN.
 * The voice fields above stay where 0.6 had them.
 */
#define ST_SECTIONS 66
#define ST_SEC_ID 0     /**< u8 STS_* */
#define ST_SEC_LEN 1    /**< u8 bytes after the header */
#define ST_SEC_HDR 2
#define STS_PHY 2       /**< the digital modes (dsp/phy.h) */
#define STS_VOC 3       /**< the vocoder (docs/vocoder.md) */
#define STS_FSK 4       /**< FSK, modes 12-13 (OP_FSK_STATE has more) */
#define STS_LOOP 5      /**< the main loop's longest passes, read and cleared */
#define STS_AFSK 6      /**< (0.8) AFSK1200 packet, mode 14 and MODE_AUTO */
#define STS_DIAG 7      /**< (0.8) which output underran, the MAIN's reading */
#define STS_SPK 8       /**< (0.9) the speaker player: level and sources */
#define STS_DAC 9       /**< (0.9) what went to the PCM3008 DAC, per channel */

#define ST_PHY_SEC 66   /**< STS_PHY, ST_PHY_LEN */
#define ST_PHY_LEN 20
#define ST_PHY_MODE 68  /**< u8 per band: mode running, MODE_* or 0 */
#define ST_PHY_HEARD 70 /**< u8 per band: last mode MODE_AUTO heard */
#define ST_PHY_KIND 72  /**< u8 per band: last syncword found, PHK_* */
#define ST_PHY_POL 74   /**< u8: POL_RX_A/B in use (found or set) */
#define ST_PHY_POL_FOUND 75  /**< u8: POL_RX_A/B bits found from syncwords */
#define ST_PHY_LOCKS 76      /**< le16 per band: locks whose chunks went out */
#define ST_PHY_DETECTS 80    /**< le16 per band: MODE_AUTO detections */
#define ST_PHY_DROPS 84      /**< le16 OP_PHY_RX not sent, link full */
#define ST_PHY_TX_MODE 86    /**< u8 TX profile, MODE_* or 0 */
#define ST_PHY_FLIPS 87      /**< u8 polarity changes found, both bands */

#define ST_VOC_SEC 88        /**< STS_VOC, ST_VOC_LEN */
#define ST_VOC_LEN 26
#define ST_VOC_OVERLAY 90    /**< u8 VOC_OVL_* */
#define ST_VOC_CODEC 91      /**< u8 VOC_CODEC_* in force */
#define ST_VOC_FLAGS 92      /**< u8 VOC_CF_* in force */
#define ST_VOC_CHAN 93       /**< u8 1: decoded speech on the right channel */
#define ST_VOC_ENCODED 94    /**< le32 frames encoded since the CFG */
#define ST_VOC_DECODED 98    /**< le32 frames decoded since the CFG */
#define ST_VOC_ENC_MAX 102   /**< le32 most cycles of an encode since then */
#define ST_VOC_DEC_MAX 106   /**< le32 and of a decode */
#define ST_VOC_TX_FRAMES 110 /**< le16 frames framed into D-STAR TX */
#define ST_VOC_TX_DROPS 112  /**< le16 of those the TX queue had no room for */
#define ST_VOC_SLOW 114      /**< u8 slow-data fields queued (OP_VOC_SLOW) */
#define ST_VOC_SPK_DROPS 115 /**< u8 decoded frames the player dropped, wraps */

#define ST_FSK_SEC 116       /**< STS_FSK, ST_FSK_LEN */
#define ST_FSK_LEN 12
#define ST_FSK_STATE 118     /**< u8 FSK_IDLE, FSK_PLAYING */
#define ST_FSK_REASON 119    /**< u8 FSK_END_* of the last play */
#define ST_FSK_PLAYED 120    /**< le32 symbols played, repeats included */
#define ST_FSK_LOADED 124    /**< le16 symbol table length */
#define ST_FSK_UNDERRUNS 126 /**< le16 TX DAC underruns in the last play */
#define ST_FSK_RX_DROPS 128  /**< le16 OP_FSK_RX not sent */

#define ST_LOOP_SEC 130      /**< STS_LOOP, ST_LOOP_LEN */
#define ST_LOOP_LEN 10
#define ST_LOOP_PASS 132     /**< le16 longest main-loop pass, PCM3008 frames */
#define ST_LOOP_LINK 134     /**< le16 longest of its host-link commands */
#define ST_LOOP_AUDIO 136  /**< le16 longest audio service (codec, app_poll) */
#define ST_LOOP_VOC 138    /**< le16 longest vocoder step (voc_poll) */
#define ST_LOOP_UART 140   /**< le16 longest debug-UART part */
#define ST_LEN_0_7 142     /**< status length of protocol 0.7 */

#define ST_AFSK_SEC 142    /**< STS_AFSK, ST_AFSK_LEN (0.8) */
#define ST_AFSK_LEN 22
#define ST_AFSK_BANDS 144  /**< u8 bit 0 band A, bit 1 band B: demodulating */
#define ST_AFSK_TX 145     /**< u8 AFT_* TX state */
#define ST_AFSK_OK 146     /**< le16 per band: frames out (good FCS) */
#define ST_AFSK_BAD 150    /**< le16 per band: frames with a bad FCS */
#define ST_AFSK_LEVEL 154  /**< u8 per band: last good frame's level, RXL */
#define ST_AFSK_TWIST 156  /**< s8 per band: its space minus mark, 0.5 dB */
#define ST_AFSK_DCD \
    158                    /**< u8 bit 0 band A, bit 1 band B: HDLC flags
                                  or a frame in the last 100 ms */
#define ST_AFSK_TX_END 159 /**< u8 TXE_* of the last transmission */
#define ST_AFSK_SENT 160   /**< le16 frames sent since the mode started */
#define ST_AFSK_DROPS 162  /**< le16 OP_RX_FRAME messages not sent */
#define ST_AFSK_QUEUED 164 /**< u8 TX frames queued, the one sending too */
#define ST_AFSK_SPARE 165  /**< u8 0 */
#define ST_LEN_0_8A 166    /**< status length before STS_DIAG */

#define ST_DIAG_SEC 166    /**< STS_DIAG, ST_DIAG_LEN (0.8) */
#define ST_DIAG_LEN 12
#define ST_DIAG_SPK_UNDER 168 /**< le16 speaker (PCM3008) underruns */
#define ST_DIAG_TX_UNDER 170  /**< le16 TX DAC (SC-1445) underruns */
#define ST_DIAG_DISC_OVER 172 /**< le16 discriminator input overruns */
#define ST_DIAG_I2S_OVER \
    174                       /**< le16 SC-1445 input overruns; these four
                                   on ST_RX_OVERRUNS' basis, which sum them */
#define ST_DIAG_LINK_HIGH 176 /**< le16 most bytes queued for the MAIN */
#define ST_DIAG_LINK_WAIT \
    178 /**< le16 longest the MAIN left queued frames untaken, PCM3008
           frames; this and LINK_HIGH are read and cleared */
#define ST_LEN_0_8 180 /**< status length of protocol 0.8 */

#define ST_SPK_SEC 180 /**< STS_SPK, ST_SPK_LEN (0.9) */
#define ST_SPK_LEN 18
#define ST_SPK_MS \
    182 /**< le32 the speaker player's 8 kHz output over the last ~1 s
           (8192 samples, fades and silence too): mean of (x >> 6)^2;
           full-scale sine 131072, -20 dBFS 1311, silence 0 */
#define ST_SPK_PEAK 186    /**< le16 its largest |x| */
#define ST_SPK_WINDOWS 188 /**< le16 windows closed: +1 a second */
#define ST_SPK_VOC 190     /**< le32 frames from the DSP's vocoder route */
#define ST_SPK_MAIN 194    /**< le32 frames from the MAIN (0x17) */
#define ST_SPK_STARTS 198  /**< le16 times the player started */
#define ST_LEN_0_9A 200    /**< status length before STS_DAC */

#define ST_DAC_SEC \
    200 /**< STS_DAC, ST_DAC_LEN (0.9): a section of its own,
                          so a MAIN that keeps 200 bytes drops it whole */
#define ST_DAC_LEN 8
#define ST_DAC_L \
    202 /**< le32 what went to the PCM3008 DAC, left (channel 0, band A's
           side): mean of (x >> 6)^2 over the last ~1 s, every 6th frame;
           the player's output plus what the mode plays, as sent */
#define ST_DAC_R 206 /**< le32 the same, right (band B's side) */
#define ST_LEN 210

#define STF_CODECS_ON 0x01  /**< PCM3008 running */
#define STF_I2S2_CLOCK 0x02 /**< SC-1445 frames seen */
#define STF_WOKE 0x04       /**< first status after a DSP_PD wake */
#define STF_FLASH_CRC 0x08  /**< ST_FLASH_CRC holds the finished CRC (0.4) */
#define STF_FLASH_ERR 0x10  /**< the boot flash could not be read (0.4) */

/*
 * FSK (modes 12-13): found with OP_FSK_INFO, not the protocol version. The
 * MAIN loads a level table and a symbol table, then OP_FSK_GO plays it on
 * the TX DAC; mode 13 streams one band's discriminator, decimated.
 */
#define OP_FSK_INFO 0x90   /**< []; reply OP_FSK_STATE, any mode */
#define OP_FSK_LEVELS 0x91 /**< [n][int16 le x n], n = 1..FSK_MAX_LEVELS */
#define OP_FSK_LOAD 0x92   /**< [offset le16][count le16][4-bit symbols] */
#define OP_FSK_GO 0x93     /**< [flags][count le16][repeat le16] */
#define OP_FSK_STATE 0x94  /**< DSP to MAIN: FS_* layout below */
#define OP_FSK_RX 0x95     /**< DSP to MAIN: [band][seq le16][n][int16 x n] */
#define OP_FSK_LEVELS_AT 0x96 /**< [first][n][int16 le x n] (feature 2) */
#define OP_FSK_LOAD8 0x97 /**< [offset le16][count le16][8-bit symbols] (2) */

/* Parameters (OP_SET_PARAM), apart from the PARAM_COUNT block. */
#define PARAM_FSK_FIRST 60
#define PARAM_FSK_TX_HZ 60       /**< TX DAC rate, 0 = the measured one */
#define PARAM_FSK_PERIOD 61      /**< symbol period, 1/48000 s, 1..65535 */
#define PARAM_FSK_PERIOD_FRAC 62 /**< symbol period, fraction, Q16 */
#define PARAM_FSK_RAMP 63        /**< transition, 1/48000 s, 0 = step */
#define PARAM_FSK_TAU_MS 64      /**< AC-coupling pre-compensation, 0 = off */
#define PARAM_FSK_RX_BAND 65     /**< mode 13: 0 band A, 1 band B */
#define PARAM_FSK_RX_DECIM 66    /**< mode 13: decimation from 24 kHz */
#define PARAM_FSK_RX_INVERT 67   /**< mode 13: 1 negates the samples */
#define PARAM_FSK_MAX_MS 68      /**< longest play, ms, low 16 bits */
#define PARAM_FSK_MAX_MS_HI 69   /**< its high 16 bits (feature 2) */
#define PARAM_FSK_COUNT 10       /**< 60..69 */

/*
 * AFSK1200 packet (0.8): Bell 202 (mark 1200 Hz = 1, space 2200 Hz),
 * NRZI, HDLC with bit stuffing and the AX.25 FCS (CRC-16/X.25) on the
 * DSP; the MAIN deals in AX.25 frames without their FCS. MODE_AFSK runs
 * both bands' receivers and the TX; MODE_AUTO with AUTO_AFSK runs the
 * receivers beside the PHY detector and takes OP_TX_FRAME while the PHY
 * shaper is idle. docs/protocol.md "AFSK1200 packet (0.8)".
 */
#define PARAM_AFSK_FIRST 70
#define PARAM_AFSK_BANDS 70   /**< bit 0 band A, bit 1 band B; default 3 */
#define PARAM_AFSK_DEEMPH 71  /**< RX: 1 de-emphasis (default), 0 flat */
#define PARAM_AFSK_LEVEL \
    72                        /**< TX: Q15 peak of the stronger tone; 0 =
                                   M17_LEVEL x 3000 / 2400 (default) */
#define PARAM_AFSK_PREEMPH 73 /**< TX: 1 pre-emphasis (default), 0 flat */
#define PARAM_AFSK_TXDELAY \
    74                        /**< TX: flags before a frame, 10 ms, when
                                   OP_TX_FRAME's is 0; default 30 */
#define PARAM_AFSK_TXTAIL 75  /**< TX: flags after the last, 10 ms; dflt 2 */
#define PARAM_AFSK_COUNT 10   /**< 70..79; 76-79 unused (NAK 3) */
#define PARAM_AFSK_USED 6

/*
 * DMR's TX schedule (0.9), for OP_PHY_TX's PHT_SLOT bursts. Setting them
 * does not restart the mode (the received slots are kept).
 */
#define PARAM_DMR_TX_FIRST 80
#define PARAM_DMR_TX_SLOT \
    80 /**< 0 free-running (direct mode, default); 0x10 | band << 1 |
            (timeslot - 1): on that band's received timeslot (repeater) */
#define PARAM_DMR_TX_OFFSET \
    81 /**< int16: 48 kHz frames from the received slot's end to the
            burst's first DAC sample; default -50 (bench-calibrated) */
#define PARAM_DMR_TX_HOLD \
    82 /**< 100 ms: a transmission starts aligned on slots received this
            long ago at most (default 10); a call goes on from them */
#define PARAM_DMR_TX_COUNT 10 /**< 80..89; 83-89 unused (NAK 3) */
#define PARAM_DMR_TX_USED 3

#define AFSK_MAX_FRAME 330 /**< AX.25 bytes without the FCS, either way */

/* OP_TX_FRAME, MAIN to DSP: [flags][txdelay][len][len bytes]. A frame of
 * more than TXF_MAX bytes comes in parts: TXF_MORE on all but the last,
 * TXF_CONT on all but the first (whose txdelay counts). Frames queue
 * (AFSK_TX_SLOTS) and go back to back in one transmission; the first
 * after an idle TX DAC gets txdelay x 10 ms of flags (0: the parameter),
 * the last PARAM_AFSK_TXTAIL; OP_TX_DONE once that has left the DAC.
 * Flow control: DSP_REMP in MODE_AFSK. NAK 2 len, NAK 3 a TXF_CONT with
 * nothing open or past AFSK_MAX_FRAME, NAK 4 no room, wrong mode, no TX
 * rate, or the PHY shaper busy (MODE_AUTO). */
#define TXF_FLAGS 0
#define TXF_TXDELAY 1  /**< 10 ms units, 0 = PARAM_AFSK_TXDELAY */
#define TXF_LEN 2      /**< bytes that follow, 1..TXF_MAX */
#define TXF_DATA 3
#define TXF_MAX 249    /**< LINK_MAX_PAYLOAD - TXF_DATA */
#define TXF_MORE 0x01  /**< the frame goes on in the next OP_TX_FRAME */
#define TXF_CONT 0x02  /**< this goes on with the open frame */
#define TXF_ABORT 0x80 /**< alone (len 0): drop the queue, stop now */
#define AFSK_TX_SLOTS 2

/* OP_RX_FRAME, DSP to MAIN: one good frame (FCS checked and removed), in
 * parts of up to RXF_MAX bytes back to back if longer. */
#define RXF_BAND 0    /**< 0 band A, 1 band B */
#define RXF_FLAGS 1   /**< RXF_MORE, RXF_CONT */
#define RXF_LEVEL 2   /**< RXL: the frame's tone level */
#define RXF_LEN 3     /**< bytes that follow */
#define RXF_DATA 4
#define RXF_MAX 248   /**< LINK_MAX_PAYLOAD - RXF_DATA */
#define RXF_MORE 0x01 /**< the frame goes on in the next OP_RX_FRAME */
#define RXF_CONT 0x02 /**< this goes on with the band's previous one */
#define RXF_AUTO 0x04 /**< heard in MODE_AUTO */
/* RXL: mean tone amplitude at the discriminator, 0.5 dB steps: 255 a
 * full-scale (32767) sine, 255 - 2 x dB below it, 0 for 127.5 dB or less. */

/* OP_TX_DONE, DSP to MAIN: the transmission's last sample has left the TX
 * DAC (unkey now). */
#define TXD_REASON 0 /**< TXE_* */
#define TXD_FRAMES 1 /**< u8 frames sent in it */
#define TXD_UNDER 2  /**< le16 TX DAC underruns during it */
#define TXD_LEN 4
#define TXE_NONE 0   /**< no transmission has ended yet */
#define TXE_DONE 1   /**< every queued frame and the tail sent */
#define TXE_ABORT 2  /**< TXF_ABORT */
#define TXE_MODE 3   /**< the mode changed under it */
#define TXE_NORATE 4 /**< the TX DAC rate vanished or changed */

#define AFT_IDLE 0   /**< ST_AFSK_TX: nothing to send */
#define AFT_DELAY 1  /**< txdelay flags */
#define AFT_DATA 2   /**< a frame (and flags between frames) */
#define AFT_TAIL 3   /**< tail flags */
#define AFT_DRAIN 4  /**< all rendered, the DAC emptying */

#define FSK_FEATURE 2
#define FSK_MAX_SYMBOLS 16384U /**< symbol table, 4 bits each: 8 KB */
#define FSK_MAX_LEVELS 16      /**< OP_FSK_LEVELS */
#define FSK_MAX_LEVELS2 128    /**< OP_FSK_LEVELS_AT, OP_FSK_LOAD8 (2) */

#define FSL_N 0                /**< OP_FSK_LEVELS: level count */
#define FSL_LEVELS 1           /**< int16 le each, -32767..32767 */
#define FSD_OFFSET 0           /**< OP_FSK_LOAD: le16 first symbol index */
#define FSD_COUNT 2     /**< le16 symbols; offset 0 count 0 clears the table */
#define FSD_DATA 4      /**< ceil(count / 2) bytes, first symbol in bits 7-4 */
#define FSD8_MAX 240    /**< OP_FSK_LOAD8: most symbols, one per byte */
#define FSA_FIRST 0     /**< OP_FSK_LEVELS_AT: first level written */
#define FSA_N 1         /**< levels, 1..FSA_MAX, first + n <= 128 */
#define FSA_LEVELS 2    /**< int16 le each, -32767..32767 */
#define FSA_MAX 120
#define FSG_FLAGS 0     /**< OP_FSK_GO: FSG_STOP */
#define FSG_COUNT 1     /**< le16 symbols 0..count-1 of the table */
#define FSG_REPEAT 3    /**< le16 times in a row, 0 taken as 1 */
#define FSG_LEN 5
#define FSG_STOP 0x01   /**< abort the play: ramp down, then silence */

#define FS_FEATURE 0    /**< FSK_FEATURE */
#define FS_STATE 1      /**< FSK_IDLE, FSK_PLAYING */
#define FS_REASON 2     /**< FSK_END_*: why the last play ended */
#define FS_NLEVELS 3    /**< levels loaded */
#define FS_PLAYED 4     /**< le32 symbols played, repeats included */
#define FS_LOADED 8     /**< le16 symbol table length */
#define FS_CRC 10       /**< le16 CRC-16/CCITT-FALSE of the packed table */
#define FS_TX_HZ 12     /**< le16 TX DAC rate in use, 0 = none */
#define FS_CAPACITY 14  /**< le16 FSK_MAX_SYMBOLS */
#define FS_RX_RATE 16   /**< le16 mode 13 output rate, S/s, 0 otherwise */
#define FS_RX_DROPS 18  /**< le16 OP_FSK_RX not sent */
#define FS_CLAMPS 20    /**< le16 samples the tau pre-compensation clamped */
#define FS_UNDERRUNS 22 /**< le16 TX DAC underruns in the last play */
#define FS_LEN 24

#define FSK_IDLE 0
#define FSK_PLAYING 1
#define FSK_END_NONE 0    /**< no play has ended yet */
#define FSK_END_DONE 1    /**< every symbol played */
#define FSK_END_STOPPED 2 /**< OP_FSK_GO with FSG_STOP */
#define FSK_END_MAXTIME 3 /**< PARAM_FSK_MAX_MS reached */
#define FSK_END_MODE 4    /**< the mode changed under it */
#define FSK_END_NORATE 5  /**< the TX DAC rate vanished or changed */

#define FSR_BAND 0        /**< OP_FSK_RX: 0 band A, 1 band B */
#define FSR_SEQ 1         /**< le16, +1 per frame, wraps */
#define FSR_N 3           /**< samples */
#define FSR_SAMPLES 4     /**< int16 le each */
#define FSR_MAX 96        /**< most samples in one frame */

/* OP_UPDATE (0.4): the stock request. Image A erases 0x10000-0x3FFFF, then
 * takes 0A CF <8 bytes> FF frames written from FLASH_IMAGE_B up, one 02 CE
 * reply each; the last 4 bytes of the area are the marker. */
#define UPDATE_KEY0 0x34
#define UPDATE_KEY1 0x84
#define FLASH_IMAGE_B 0x10000UL    /**< Image B; Image A writes from here */
#define FLASH_MARKER 0x3FFFCUL     /**< "ICOM": Image A boots Image B */
#define FLASH_UPDATE_END 0x40000UL /**< end of the area Image A erases */

/*
 * OP_SELFTEST (0.5): [flags] (M17_SELFTEST_* in dsp/m17_selftest.h: bit 0
 * inverted, bit 1 the flat filter; SELFTEST_SARAM: the firmware's
 * demodulator instance in SARAM), or no payload for inverted. The DSP
 * runs its recorded M17 capture through a demodulator of its own, apart
 * from the two the mode uses, and replies OP_SELFTEST_REPLY. The host
 * computes the core (up to SLT_CORE_LEN) bit for bit; the rest is the
 * target's own state. The run takes the main loop for some tens of ms,
 * so a few input overruns may follow it.
 */
#define SELFTEST_SARAM 0x04 /**< flag: the demodulator placed in SARAM */
#define SLT_FLAGS 0         /**< le16 flags run */
#define SLT_N 2             /**< le16 samples run */
#define SLT_IN_HASH 4       /**< le32 FNV-1a of the table as read */
#define SLT_FRAMES 8        /**< le16 x 7: frames by RXK_NONE..RXK_LOST */
#define SLT_NEW_LOCKS 22    /**< le16 frames with RXK_NEW_LOCK */
#define SLT_LOCKED 24       /**< le16 samples taken while locked */
#define SLT_ACQUIRED 26     /**< le16 locks started */
#define SLT_VERIFIED 28     /**< le16 locks past probation */
#define SLT_PEAKS 30        /**< le16 correlation peaks over the gate */
#define SLT_SCORED 32       /**< le16 peaks fitted to a syncword */
#define SLT_DROPPED 34      /**< le16 held frames dropped */
#define SLT_FIRST_FRAME 36  /**< le16 sample of the first frame, 0xFFFF none */
#define SLT_QSUM 38         /**< le32 quality summed */
#define SLT_MF 42           /**< le16 x 8 matched-filter outputs, sample 100+ */
#define SLT_CP 58     /**< 8 checkpoints of SLT_CP_LEN, every 512 samples */
#define SLT_CP_LEN 18
#define SLT_CP_MF 0   /**< le32 hash of the segment's matched-filter outputs */
#define SLT_CP_CORR 4 /**< le32 hash of both correlators, per sample */
#define SLT_CP_NEXT 8 /**< le32 timing, Q16 */
#define SLT_CP_CENTRE 12     /**< le16 tracked centre */
#define SLT_CP_HALF 14       /**< le16 tracked half distance, centre to outer */
#define SLT_CP_STATE 16      /**< le16 0 unlocked, 1 probation, 2 locked */
#define SLT_CORE_LEN 202
#define SLT_ST0 202          /**< le16 x 4: ST0_55, ST1_55, ST2_55, ST3_55 */
#define SLT_ELAPSED 210      /**< le32 PCM3008 frames the run took */
#define SLT_MODE 214         /**< le16 mode */
#define SLT_BANDS 216        /**< le16 PARAM_M17_BANDS */
#define SLT_POL 218          /**< le16 PARAM_M17_POL */
#define SLT_MODE_ENTRIES 220 /**< le16 modes entered or restarted since boot */
#define SLT_LIVE \
    222 /**< le16 x 4 per band, A then B: the mode's demodulator's
                        peaks, scored, acquired, verified */
#define SLT_OVERRUNS 238 /**< le16 input overruns before the run */
#define SLT_LEN 240

/*
 * OP_SELFTEST with bit 7 of the flags (0.6): the PHY self-test of a mode,
 * PST_* in the flags (dsp/phy_selftest.h): a signal the DSP synthesises
 * from its own symbols through its TX shaper, a fixed-point RC ladder and
 * noise, run through a phy_rx (or the MODE_AUTO detector); OP_SELFTEST_REPLY
 * carries PSR_*. The core (PSR_CORE_LEN) is bit for bit the host's.
 */
#define SELFTEST_PHY 0x80
/*
 * SELFTEST_PHY with mode 11 (0.7): the load test. For two seconds the DSP
 * decodes a frame every 20 ms into the speaker player (AMBE's null frame,
 * or with LTF_IMBE voiced IMBE frames; zeros before 0.8; with LTF_AMBE2
 * AMBE+2 speech frames) beside whatever
 * the mode runs (both bands in mode 7 for a D-STAR call's load, mode 6 for
 * P25's), all in the normal main loop,
 * then replies with LT_*: the input overruns and output underruns it
 * caused and the longest stalls. NAK 4 without that codec, during an FSK
 * play or while one runs.
 */
#define SELFTEST_LOAD 0x0B
/*
 * SELFTEST_PHY with mode 14 (0.8): the AFSK self-test. The DSP sends
 * AST_FRAMES frames of its own (16 to 128 bytes) through its modulator
 * (flat, space at -12 dBFS), at 24 kHz, a twist and noise as the flags
 * say, then through a receiver of its own (de-emphasis on); the
 * core (AST_CORE_LEN) is bit for bit the host's (make afsk-selftest).
 * Holds the main loop; mode 14 and MODE_AUTO restart after it. NAK 4
 * during an FSK play.
 */
#define SELFTEST_AFSK 0x0E
#define ASTF_TWIST 0x10    /**< space 6 dB below mark */
#define ASTF_NOISE 0x20    /**< white noise, about 16 dB below the tones */
#define ASTF_SLOW 0x40     /**< mark 6 dB below space instead */
#define AST_FRAMES 8
#define AST_FLAGS 0        /**< le16 flags run */
#define AST_N 2            /**< le32 samples run (24 kHz) */
#define AST_SENT 6         /**< le16 frames sent */
#define AST_OK 8           /**< le16 frames decoded, FCS good */
#define AST_MATCH 10       /**< le16 of those equal to one sent */
#define AST_BAD 12         /**< le16 frames with a bad FCS */
#define AST_HASH 14        /**< le32 FNV-1a of the decoded frames' bytes */
#define AST_LEVEL 18       /**< u8 last frame's RXL, u8 its twist (s8) */
#define AST_IN_HASH 20     /**< le32 FNV-1a of the samples synthesised */
#define AST_CORE_LEN 24
#define AST_ELAPSED 24     /**< le32 PCM3008 frames: synthesis and receive */
#define AST_ELAPSED_SYN 28 /**< le32 PCM3008 frames: synthesis alone */
#define AST_ST0 32         /**< le16 x 4: ST0_55..ST3_55 */
#define AST_MODE 40        /**< le16 the mode running */
#define AST_OVERRUNS 42    /**< le16 input overruns before the run */
#define AST_LEN 44
#define LTF_IMBE 0x10
#define LTF_AMBE2 0x20  /**< AMBE+2's speech vectors in turn (0xAB) */
#define LTF_C2 0x40     /**< Codec 2's speech vectors in turn (0xCB) */
#define LT_FLAGS 0      /**< le16 flags run */
#define LT_FRAMES 2     /**< le32 PCM3008 frames it ran */
#define LT_OVERRUNS 6   /**< le16 input overruns during it */
#define LT_UNDERRUNS 8  /**< le16 output underruns during it */
#define LT_PCM_UNDER 10 /**< le16 the player's own underruns */
#define LT_QUEUED 12    /**< le16 frames queued for the decoder */
#define LT_REFUSED 14   /**< le16 frames its queue refused */
#define LT_DECODED 16   /**< le16 frames decoded */
#define LT_DEC_MAX 18   /**< le32 most cycles of one decode (both halves) */
#define LT_PASS 22      /**< le16 longest main-loop pass, PCM3008 frames */
#define LT_LINK 24      /**< le16 longest host-link commands part */
#define LT_AUDIO 26     /**< le16 longest audio service */
#define LT_VOC 28       /**< le16 longest vocoder step */
#define LT_MODE 30      /**< le16 the mode running */
#define LT_LEN_0_8 32   /**< reply length of protocol 0.8 */
#define LT_SPK_MS \
    32 /**< (0.9) le32 what the speaker player put out over the run: mean
          of (x >> 7)^2 at 8 kHz; LTF_C2's speech vectors decoded on the
          host give 296 (-20.5 dBFS), silence 0 */
#define LT_SPK_PEAK 36     /**< le16 its largest |x| */
#define LT_SPK_VOC 38      /**< le16 player frames from the vocoder route */
#define LT_SPK_MAIN 40     /**< le16 player frames from the MAIN (0x17) */
#define LT_LEN 42
#define PSR_FLAGS 0        /**< le16 flags run */
#define PSR_N 2            /**< le16 samples run */
#define PSR_IN_HASH 4      /**< le32 FNV-1a of the samples synthesised */
#define PSR_SYMS 8         /**< le16 symbols sent (known) */
#define PSR_OUT 10         /**< le16 symbols out (messages' nsym summed) */
#define PSR_ERRORS 12      /**< le16 hard symbol errors against the sent */
#define PSR_COMPARED 14    /**< le16 symbols compared */
#define PSR_MSGS 16        /**< le16 messages out */
#define PSR_SYNCS 18       /**< le16 syncwords found while locked */
#define PSR_ACQUIRED 20    /**< le16 locks started */
#define PSR_ACCEPTED 22    /**< le16 locks that went out */
#define PSR_PEAKS 24       /**< le16 correlation peaks */
#define PSR_FITTED 26      /**< le16 of those fitted */
#define PSR_FLIPS 28       /**< le16 polarity changes */
#define PSR_INVERTED 30    /**< le16 polarity at the end */
#define PSR_QSUM 32        /**< le32 quality summed over messages */
#define PSR_OUT_HASH 36    /**< le32 FNV-1a of the soft symbols out */
#define PSR_DETECT 40      /**< le16 MODE_AUTO: mode heard, 0 none */
#define PSR_DETECT_AT 42   /**< le16 sample it was heard at */
#define PSR_DETECT_KIND 44 /**< le16 its PHK_* and PHF_INVERTED */
#define PSR_FIRST 46       /**< le16 sample of the first message, 0xFFFF */
#define PSR_KINDS 48       /**< le16 x 8: syncwords by PHK_* 0..7 */
#define PSR_CORE_LEN 64
#define PSR_ELAPSED 64     /**< le32 PCM3008 frames: synthesis and receive */
#define PSR_ELAPSED_SYN 68 /**< le32 PCM3008 frames: synthesis alone */
#define PSR_ST0 72         /**< le16 x 4: ST0_55..ST3_55 */
#define PSR_MODE 80        /**< le16 the mode running */
#define PSR_OVERRUNS 82    /**< le16 input overruns before the run */
#define PSR_LEN 84

/*
 * OP_PHY_RX (0.6): a run of soft symbols of a band, MODE_DMR, MODE_P25,
 * MODE_DSTAR (and MODE_AUTO for those). Symbols fill chunks of the
 * profile's length (DMR 144 = one slot, CACH first; P25 144; D-STAR 96 =
 * one frame; M17 192); a syncword found out of place closes the chunk and
 * the next starts where the frame puts it. A message with PHF_DETECT and
 * no symbols reports a mode heard (MODE_AUTO).
 */
#define PHR_MODE 0    /**< MODE_* of the profile */
#define PHR_BAND 1    /**< 0 band A, 1 band B */
#define PHR_SEQ 2     /**< +1 per OP_PHY_RX message of the band, wraps */
#define PHR_FLAGS 3   /**< PHF_* and the PHK_* syncword in the low nibble */
#define PHR_START 4   /**< chunk index of the first symbol */
#define PHR_SYNC_AT 5 /**< chunk index after the syncword found, 0xFF none */
#define PHR_QUALITY 6 /**< mean distance from the nearest level */
#define PHR_INFO 7    /**< DMR: bit 0 slot parity since the lock */
#define PHR_NSYM 8    /**< symbols */
#define PHR_SYMBOLS 9 /**< int8, outer at +-RX_SOFT_OUTER */
#define PHR_MAX_SYMBOLS 192

#define PHF_KIND 0x0F     /**< syncword found in these symbols, PHK_* */
#define PHF_DETECT 0x10   /**< MODE_AUTO heard this mode, no symbols */
#define PHF_INVERTED 0x20 /**< the band's polarity is inverted */
#define PHF_END 0x40      /**< the lock ended after these symbols */
#define PHF_BREAK 0x80    /**< first message of a lock: the stream broke */

/* PHK_*: syncword kinds, per mode; 0 none. */
#define PHK_NONE 0
#define PHK_M17_LSF 1 /**< M17: as RXK_* */
#define PHK_M17_STREAM 2
#define PHK_M17_PACKET 3
#define PHK_M17_BERT 4
#define PHK_M17_EOT 5
#define PHK_DMR_BS_VOICE 1 /**< DMR, ETSI TS 102 361-1 table 9.2 */
#define PHK_DMR_BS_DATA 2
#define PHK_DMR_MS_VOICE 3
#define PHK_DMR_MS_DATA 4
#define PHK_P25_FS 1      /**< P25 frame sync, TIA-102.BAAA */
#define PHK_DSTAR_FRAME 1 /**< D-STAR bit sync and frame sync: a header */
#define PHK_DSTAR_DATA 2  /**< D-STAR data sync, superframe start */
#define PHK_DSTAR_END 3   /**< D-STAR end pattern */

/*
 * OP_PHY_TX (0.6), MAIN to DSP: symbols for the TX shaper of MODE_M17,
 * MODE_DMR, MODE_P25, MODE_DSTAR (MODE_AUTO: the mode byte picks the
 * profile while the shaper is idle). Four levels: two bits a symbol, 01
 * +3, 00 +1, 10 -1, 11 -3; two levels (D-STAR): one bit, 1 the negative
 * level; most significant first. PHT_CARRIER: count symbols of no
 * deviation, no bits. The queue, flow control (DSP_REMP) and refusals are
 * OP_TX_SYMBOLS's.
 */
#define PHT_MODE 0
#define PHT_SEQ 1
#define PHT_FLAGS 2
#define PHT_COUNT 3
#define PHT_BITS 4
#define PHT_CARRIER 0x01
/**
 * (0.9) PHT_SLOT, DMR: these symbols start a burst, at the next slot of
 * the TX schedule (PARAM_DMR_TX_*): the DSP puts carrier up to it, so the
 * MAIN sends no carrier between bursts. Each such frame gets an
 * OP_PHY_TX_BURST when its first sample goes into the DAC's queue.
 */
#define PHT_SLOT 0x02

/*
 * OP_PHY_TX_BURST (0.9), DSP to MAIN: where a PHT_SLOT burst goes out, sent
 * as its first sample goes into the DAC's queue, for the MAIN to key the PA
 * around it. in: DAC frames from this message's sending to the burst's
 * start on air (its first symbol's centre less half a symbol, the shaper's
 * delay after its first sample); len: its 132 symbols' DAC frames (27.5
 * ms). The counters run since the mode started.
 */
#define TXB_SEQ 0        /**< u8 the PHT_SLOT frame's seq */
#define TXB_FLAGS 1      /**< u8 TXB_ALIGNED, TXB_LATE, TXB_LAPSED, TXB_FIRST */
#define TXB_IN 2         /**< le16 DAC frames to its start on air */
#define TXB_LEN 4        /**< le16 its frames on air, 132 symbols */
#define TXB_PLACED 6     /**< le16 bursts placed */
#define TXB_LATE_N 8     /**< le16 of those, late */
#define TXB_DRIFT 10     /**< le16 frames the aligned schedule moved, summed */
#define TXB_AGE 12       /**< le16 anchor's age, ms (0xFFFF none or older) */
#define TXB_LEN_ALL 14
#define TXB_ALIGNED 0x01 /**< on a received timeslot's timing */
#define TXB_LATE 0x02    /**< its slot had passed: a frame later */
#define TXB_LAPSED 0x04  /**< aligned wanted, no anchor: free-running */
#define TXB_FIRST 0x08   /**< the first burst of a transmission */

/* OP_RX_SYMBOLS payload offsets: one message per received frame. */
#define RXS_BAND 0         /**< 0 band A, 1 band B */
#define RXS_SEQ 1          /**< +1 per message of the band, wraps */
#define RXS_KIND 2         /**< RXK_* */
#define RXS_QUALITY 3      /**< mean distance from the nearest level */
#define RXS_SYMBOLS 4      /**< int8 soft symbols, outer at +-RX_SOFT_OUTER */
#define RX_SOFT_OUTER 96   /**< soft value of a +3 symbol */
#define RX_M17_SYMBOLS 184 /**< M17 payload symbols; none with EOT, LOST */

/* OP_RX_SYMBOLS kind: the frame's syncword in the low nibble, flags above. */
#define RXK_NONE 0          /**< no syncword where one was due, lock held */
#define RXK_LSF 1           /**< M17 link setup frame */
#define RXK_STREAM 2        /**< M17 stream frame */
#define RXK_PACKET 3        /**< M17 packet frame */
#define RXK_BERT 4          /**< M17 BERT frame */
#define RXK_EOT 5           /**< M17 end of transmission, lock released */
#define RXK_LOST 6          /**< lock lost to missed syncwords, no symbols */
#define RXK_MASK 0x0F
#define RXK_GUESS_SHIFT 4   /**< RXK_NONE: nearer of STREAM, PACKET (0.3) */
#define RXK_GUESS_MASK 0x70 /**< the bits of that guess */
#define RXK_NEW_LOCK 0x80   /**< first frame of a lock: reset the decoder */

/* OP_TX_SYMBOLS payload offsets. */
#define TXS_SEQ 0          /**< +1 per message, wraps */
#define TXS_COUNT 1        /**< symbols, 1..255 */
#define TXS_DIBITS 2       /**< ceil(count / 4) bytes, first in bits 7-6 */
#define TX_M17_SYMBOLS 192 /**< one M17 frame, 48 bytes */

/*
 * Vocoder (docs/vocoder.md): opcodes 0x80-0x8F, in any mode, beside it. A
 * firmware without them answers OP_VOC_STATUS_REQ with NAK_UNKNOWN_OP.
 * MAIN to DSP:
 */
#define OP_VOC_CFG \
    0x80                       /**< [codec][flags]: VOC_CODEC_*, VOC_CF_*;
                                    resets the codec; reply OP_VOC_STATUS */
#define OP_VOC_ENC \
    0x81                       /**< [seq][half][80 x s16 le]: 10 ms of 8 kHz
                                    speech; after half 1, OP_VOC_BITS */
#define OP_VOC_DEC \
    0x82                       /**< [seq][frame]: 9 bytes, 6 with
                                    VOC_CF_RAW; reply OP_VOC_PCM x 2 */
#define OP_VOC_STATUS_REQ 0x83 /**< []; reply OP_VOC_STATUS */
#define OP_VOC_SELFTEST \
    0x84                       /**< [frames] or none (25); reply
                                    OP_VOC_SELFTEST_REPLY, VSLT_* below.
                                    [frames][codec] with codec 3 or 4: that
                                    codec's test, OP_VOC_SELFTEST2, VS2_* */
#define OP_VOC_LOAD \
    0x85                       /**< []: read the overlay from flash again;
                                    OP_VOC_STATUS once loaded */
#define OP_VOC_SLOW \
    0x87                       /**< (0.7) [flags][3 x k bytes]: D-STAR slow
                                    data for VOC_CF_TX, VSL_* below */
#define OP_VOC_FLASH \
    0x86                       /**< [cmd][addr le24][bytes]: the overlay's
                                    half of the boot flash only, VFL_* below */
/* DSP to MAIN: */
#define OP_VOC_STATUS 0x88         /**< VST_* below */
#define OP_VOC_BITS 0x89           /**< [seq][n][n bytes][info] */
#define OP_VOC_PCM 0x8A            /**< [seq][half][info][80 x s16 le] */
#define OP_VOC_SELFTEST_REPLY 0x8B /**< VSLT_* below */
#define OP_VOC_FLASH_REPLY 0x8C /**< [cmd][addr le24][result][SR][crc le32] */
#define OP_VOC_SELFTEST2 0x8D   /**< a codec's own self-test, VS2_* below */

#define VOC_CODEC_OFF 0
#define VOC_CODEC_AMBE 1 /**< D-STAR AMBE 3600x2400: the Icom overlay */
#define VOC_CODEC_IMBE 2 /**< P25 IMBE 4400: imbe_embedded, 11-byte frames */
#define VOC_CODEC_AMBE2 \
    3 /**< DMR AMBE+2 3600x2450: lib/ambe2 on imbe_embedded, 9-byte frames
           (72 bits on air, DSD's DMR order), 7 with VOC_CF_RAW (49 bits) */
#define VOC_CODEC_C2 \
    4 /**< M17's Codec 2 3200: lib/codec2 (LGPL), an overlay loaded from
           flash 0x50000 into the Icom overlay's window; 8-byte frames */
#define VOC_CF_RAW 0x01    /**< AMBE: 48-bit frames, 6 bytes, without the FEC */
#define VOC_CF_SPEAKER \
    0x02                   /**< (0.7) decoded speech to the 0x17 player, no
                               OP_VOC_PCM (as vocoder-voice f26123b) */
#define VOC_CF_MIC \
    0x04                   /**< (0.7) encode the mic, OP_VOC_BITS as a stream
                               the way the CFG came */
#define VOC_CF_CHAN_B 0x08 /**< (0.7) with VOC_CF_SPEAKER: the right channel */
#define VOC_CF_TX \
    0x10                   /**< (0.7) AMBE with FEC: each encoded frame goes
                               into the D-STAR TX queue, framed, slow data
                               from OP_VOC_SLOW */

#define VOC_OVL_WAIT 0     /**< not read yet (the boot flash CRC runs first) */
#define VOC_OVL_LOADING 1  /**< being copied to RAM */
#define VOC_OVL_READY 2    /**< loaded, checked, callable */
#define VOC_OVL_NONE 3     /**< flash 0x40000 is erased: no overlay */
#define VOC_OVL_BAD 4      /**< not an overlay, or its header CRC fails */
#define VOC_OVL_LIBRARY 5  /**< another library, or other addresses */
#define VOC_OVL_CRC 6      /**< the body's CRC fails */
#define VOC_OVL_FLASH 7    /**< the flash could not be read */
#define VOC_OVL_PATCH 8    /**< a patch site is not a CALL */
#define VOC_OVL_OUT \
    9 /**< loaded before, but Codec 2 (codec 4) holds its RAM now: the CFG of
           codec 1 or OP_VOC_LOAD reads it again (about 0.1 s) */

/* The Codec 2 overlay (codec 4, docs/vocoder.md "Codec 2"): its blob at
 * flash C2B_FLASH (link/c2blob.h), loaded into the Icom overlay's window
 * by a CFG of codec 4. VST_C2 holds one of these. */
#define VOC_C2_WAIT 0  /**< not read yet (the boot flash CRC runs first) */
#define VOC_C2_READY 1 /**< loaded into the window, checked, callable */
#define VOC_C2_IDLE 2  /**< in flash and valid, not loaded (or evicted) */
#define VOC_C2_NONE 3  /**< flash 0x50000 is erased: no blob (missing) */
#define VOC_C2_BAD 4   /**< not a blob, or its header CRC fails */
#define VOC_C2_ABI \
    5 /**< a blob of another C2OVL_ABI or window: stale, flash the one built
           with this firmware */
#define VOC_C2_CRC 6   /**< the body's CRC failed while loading */
#define VOC_C2_FLASH 7 /**< the flash could not be read */
#define VOC_C2_TABLE \
    8 /**< loaded, but its entry table is wrong or its states outgrow the
           union */

#define VST_IFACE 0       /**< interface version, 1 */
#define VST_OVERLAY 1     /**< VOC_OVL_* */
#define VST_CODEC 2       /**< VOC_CODEC_* in force */
#define VST_FLAGS 3       /**< VOC_CF_* in force */
#define VST_SRC 4         /**< le16 Icom version of the overlay, 0x0111 */
#define VST_LIB 6         /**< le32 its library ID (VOC_LIB_ID) */
#define VST_ENCODED 10    /**< le32 frames encoded since the CFG */
#define VST_DECODED 14    /**< le32 frames decoded since the CFG */
#define VST_ENC_CYCLES 18 /**< le32 CPU cycles of the last frame's encode */
#define VST_DEC_CYCLES 22 /**< le32 and decode (0: no timer) */
#define VST_ENC_MAX 26    /**< le32 the most since the CFG */
#define VST_DEC_MAX 30    /**< le32 */
#define VST_ORDER 34      /**< le16 OP_VOC_ENC halves out of order */
#define VST_C2 36         /**< (codec 4) u8 VOC_C2_*: the Codec 2 overlay */
#define VST_C2_ABI 37     /**< u8 its blob's C2OVL_ABI (0 none) */
#define VST_C2_CRC 38     /**< le32 its blob's body CRC-32 (0 none) */
#define VST_LEN 42        /**< 36 before codec 4 */

/* OP_VOC_SLOW (0.7): each 3 bytes are one frame's slow data, scrambled by
 * the MAIN, sent in order; with none queued the DSP sends the idle filler
 * (0x66 x 3 scrambled: 16 29 F5). Frame 0 of each superframe carries the
 * data sync, which the DSP puts there itself. */
#define VSL_RESTART 0x01 /**< the next frame is frame 0 of a superframe */
#define VSL_FIELDS 32    /**< fields the DSP holds */
#define VSL_FILLER0 0x16
#define VSL_FILLER1 0x29
#define VSL_FILLER2 0xF5

/* OP_VOC_BITS / OP_VOC_PCM info: the library's return value, low byte. */

/* OP_VOC_FLASH commands: an erase or a write must lie in 0x40000-0x4FFFF
 * (the Icom overlay's block) or 0x50000-0x5FFFF (the Codec 2 overlay's,
 * C2B_FLASH), a CRC in 0x40000-0x7FFFF; anything else is NAK 3 and touches
 * nothing. */
#define VFL_ERASE 1   /**< erase the 64 KB block at addr (blocks ~1 s) */
#define VFL_WRITE 2   /**< program 1..128 bytes at addr, inside a page */
#define VFL_CRC 3     /**< CRC-32 of [addr le24 .. + le24 bytes] */
#define VFL_OK 0
#define VFL_PROTECT 1 /**< status register's block protection is on */
#define VFL_TIMEOUT 2 /**< busy for too long */
#define VFL_SPI 3     /**< controller timeout */

/*
 * OP_VOC_SELFTEST: with the overlay, decodes the D-STAR null frame and
 * mbelib-fx's 500 Hz frames (link/voc.h), and encodes a 500 Hz tone made
 * on the DSP then decodes it again; on any unit, the same tone through
 * IMBE, whose hashes the host computes (make imbe-ref). The codec in force
 * is reset after. Holds the main loop for the run.
 */
#define VSLT_FLAGS 0           /**< le16 VSLTF_* */
#define VSLT_FRAMES 2          /**< le16 frames per test */
#define VSLT_NULL_ENERGY 4     /**< le32 decoded null frames, sum (x/16)^2 */
#define VSLT_NULL_PEAK 8       /**< le16 their largest |x| */
#define VSLT_NULL_ST 10        /**< le16 x 9: the library's FEC status words */
#define VSLT_VEC_TONE 28       /**< le16 permille of 500 Hz, vectors decoded */
#define VSLT_VEC_ENERGY 30     /**< le32 their energy, (x/16)^2, frames 4 on */
#define VSLT_LOOP_TONE 34      /**< le16 permille of 500 Hz, encoded+decoded */
#define VSLT_LOOP_IN 36        /**< le32 input energy, frames 4 on */
#define VSLT_LOOP_OUT 40       /**< le32 output energy, frames 4 on */
#define VSLT_LOOP_FEC 44       /**< le16 encoded frames our FEC model matches */
#define VSLT_LOOP_HASH 46      /**< le32 FNV-1a of the encoded frames */
#define VSLT_ENC_CYCLES 50     /**< le32 mean cycles per 20 ms frame */
#define VSLT_DEC_CYCLES 54     /**< le32 */
#define VSLT_ENC_MAX 58        /**< le32 */
#define VSLT_DEC_MAX 62        /**< le32 */
#define VSLT_TICKS 66          /**< le32 PCM3008 frames the run took */
#define VSLT_TIMER 70          /**< le32 timer cycles the run took */
#define VSLT_ST0 74            /**< le16 x 4 ST0_55..ST3_55 after the run */
#define VSLT_FIRST 82          /**< 4 x 9 bytes: the first encoded frames */
#define VSLT_IMBE_ENC_HASH 118 /**< le32 FNV-1a of the IMBE frames */
#define VSLT_IMBE_DEC_HASH 122 /**< le32 FNV-1a of the decoded PCM, le16 */
#define VSLT_IMBE_TONE 126     /**< le16 permille of 500 Hz, frames 4 on */
#define VSLT_IMBE_ENC_CYCLES 128     /**< le32 mean cycles per 20 ms frame */
#define VSLT_IMBE_DEC_CYCLES 132     /**< le32 */
#define VSLT_IMBE_ENC_MAX 136        /**< le32 */
#define VSLT_IMBE_DEC_MAX 140        /**< le32 */
#define VSLT_IMBE_FIRST 144          /**< 11 bytes: the first IMBE frame */
#define VSLT_IMBE_REF_ENC_HASH 155   /**< le32 the same with the reference C */
#define VSLT_IMBE_REF_DEC_HASH 159   /**< le32 (imbe_c55_fast = 0), not the */
#define VSLT_IMBE_REF_ENC_CYCLES 163 /**< le32 intrinsic kernels */
#define VSLT_IMBE_PROF 167  /**< le32 x 7: mean encode cycles per stage */
#define VSLT_LEN 195
#define VSLTF_READY 0x01    /**< the overlay was loaded: the AMBE tests ran */
#define VSLTF_NULL_OK 0x02  /**< null frames decoded to near silence */
#define VSLTF_VEC_OK 0x04   /**< vectors decoded to the tone (> 50 %) */
#define VSLTF_LOOP_OK 0x08  /**< the loop kept the tone (> 50 %) */
#define VSLTF_FEC_OK 0x10   /**< every encoded frame matched our model */
#define VSLTF_TIMER 0x20    /**< cycles from timer 0 (else PCM3008 frames) */
#define VSLTF_IMBE_RAN 0x40 /**< the IMBE test ran */
#define VSLTF_IMBE_TONE_OK 0x80 /**< IMBE kept the tone (> 50 %) */
#define VSLTF_IMBE_FALLBACK \
    0x100 /**< kernels differed from the C: C from now on */

/*
 * OP_VOC_SELFTEST2: one codec's self-test, the same layout for each (AMBE+2,
 * codec 3; Codec 2, codec 4). From fresh states: the codec's speech vectors
 * decoded, then a 500 Hz tone at -12 dBFS encoded and decoded, `frames`
 * frames. Hashes are FNV-1a, of the frames' bytes and of the PCM (s16 le).
 * Codec 4 (Codec 2) differs: VS2_VEC_HASH runs over each vector's decoded PCM
 * and then the frame the encoder makes of that PCM (the encoder on speech),
 * VS2_ENC_CYCLES/MAX cover those encodes and the tone's; it has no FEC
 * (VS2_VEC_FEC 0, VS2F_FEC_OK set); a pure tone is not speech to Codec 2
 * (upstream's c2dec gives no 500 Hz back either), so VS2_TONE is the decoded
 * tone's level, permille of the input's RMS, and VS2F_TONE_OK means 100-3000;
 * VS2_FIRST is 8 bytes and a 0. Without its overlay only VS2F_RAN is clear.
 */
#define VS2_CODEC 0       /**< u8 VOC_CODEC_* tested */
#define VS2_FLAGS 1       /**< u8 VS2F_* */
#define VS2_FRAMES 2      /**< le16 tone frames */
#define VS2_VEC_HASH 4    /**< le32 the vectors' decoded PCM */
#define VS2_VEC_FEC 8     /**< le16 FEC errors over the vectors */
#define VS2_ENC_HASH 10   /**< le32 the tone's encoded frames */
#define VS2_DEC_HASH 14   /**< le32 their decoded PCM */
#define VS2_TONE 18       /**< le16 permille of 500 Hz, frames 4 on */
#define VS2_ENC_CYCLES 20 /**< le32 mean cycles per 20 ms frame */
#define VS2_ENC_MAX 24    /**< le32 */
#define VS2_DEC_CYCLES 28 /**< le32 the tone's decodes */
#define VS2_DEC_MAX 32    /**< le32 */
#define VS2_VEC_CYCLES 36 /**< le32 the vectors' decodes (speech) */
#define VS2_VEC_MAX 40    /**< le32 */
#define VS2_FIRST 44      /**< 9 bytes: the first encoded frame */
#define VS2_LEN 53
#define VS2F_RAN 0x01     /**< the codec is in this firmware: it ran */
#define VS2F_VEC_OK 0x02  /**< the vectors' hash is the host's */
#define VS2F_TONE_OK 0x04 /**< the tone came back (> 50 %) */
#define VS2F_FEC_OK 0x08  /**< no FEC errors in the vectors */
#define VS2F_TIMER 0x10   /**< cycles from timer 0 */
#define VS2F_REF_OK 0x20  /**< 25 frames: both tone hashes are the host's */

#endif
