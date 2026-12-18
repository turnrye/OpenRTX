/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copied unchanged below this comment from the id5100-dsp firmware
 * (Forgejo turnrye/id5100-dsp, lib/link/include/link/proto.h at ffd77e8),
 * the other end of the link: update it from there, never by hand.
 */
/**
 * @file proto.h
 * @brief Opcodes and payload layouts of the id5100-dsp host link.
 *
 * Stock framing (frame.h). Multi-byte fields are little-endian. 0x00 is the
 * stock hello and 0xC1 the stock update request; 0x60-0x6F go MAIN to DSP
 * and 0x70-0x7F DSP to MAIN, a range the stock firmware does not use.
 * docs/protocol.md has the details.
 */
#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#define PROTO_MAJOR 0
#define PROTO_MINOR 6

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
#define OP_TX_FRAME 0x65   /**< reserved: [kind][bytes] (AX.25 etc.) */
#define OP_FLAGS 0x01      /**< stock flags C8..CC (0.6: C9.3, C9.0, CA.4) */
#define OP_LEVEL 0x14      /**< stock [tap][gain] codes (0.6: the gain) */
#define OP_PCM_IN 0x17     /**< stock: [id][seq be16][80 x s16 le] (0.6) */
#define OP_SELFTEST 0x66   /**< [flags] (0.5): M17 self-test, SLT_* below */
#define OP_UPDATE 0xC1     /**< [34][84] (stock, 0.4): to Image A, below */

/* DSP to MAIN. */
#define OP_STATUS 0x70         /**< status_t layout below */
#define OP_RX_SYMBOLS 0x71     /**< [band][seq][kind][quality][int8...] */
#define OP_RX_FRAME 0x72       /**< reserved: [band][kind][bytes] */
#define OP_ECHO_REPLY 0x73     /**< same bytes as OP_ECHO */
#define OP_CAPTURE 0x74        /**< [seq le16][src][nch][samples le16...] */
#define OP_LOG 0x75            /**< text (debug UART once it is framed) */
#define OP_SELFTEST_REPLY 0x76 /**< SLT_* layout below (0.5) */
#define OP_NAK 0x7F            /**< [op][reason] */
#define OP_PCM_OUT 0x18 /**< stock: [flags][id][seq be16][80 x s16 le] (0.6) */

/* Modes (OP_SET_MODE). */
#define MODE_IDLE 0     /**< codecs off */
#define MODE_TONE 1     /**< sine on the TX DAC and/or speaker */
#define MODE_LOOPBACK 2 /**< route one input to one output */
#define MODE_CAPTURE 3  /**< stream raw samples */
#define MODE_M17 4      /**< M17 physical layer: OP_RX_SYMBOLS, OP_TX_SYMBOLS */
#define MODE_COUNT 5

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
#define PARAM_COUNT 14

#define MIC_ON 0x01          /**< send the SC-1445 TX ADC as 0x18 frames */
#define MIC_RIGHT 0x02       /**< its right slot, not the left */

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
#define ST_PROTO 0         /**< major, minor */
#define ST_MODE 2          /**< mode */
#define ST_FLAGS 3         /**< STF_* */
#define ST_I2S2_HZ 4       /**< le16 measured SC-1445 frame rate */
#define ST_MCBSP_FRAMES 6  /**< le32 PCM3008 frames since boot */
#define ST_I2S2_FRAMES 10  /**< le32 SC-1445 frames since boot */
#define ST_RX_OVERRUNS 14  /**< le16 */
#define ST_TX_UNDERRUNS 16 /**< le16 */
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
#define ST_LEN 66

#define PCMS_ON 0x01        /**< C9.3: the player is on */
#define PCMS_PLAYING 0x02   /**< it plays from its ring */
#define PCMS_ROOM 0x04      /**< DSP_DEMP high: more 0x17 frames welcome */
#define PCMS_CHAN_B 0x08    /**< C9.0: the right DAC channel */
#define PCMS_MIC 0x10       /**< 0x18 frames flow */

#define STF_CODECS_ON 0x01  /**< PCM3008 running */
#define STF_I2S2_CLOCK 0x02 /**< SC-1445 frames seen */
#define STF_WOKE 0x04       /**< first status after a DSP_PD wake */
#define STF_FLASH_CRC 0x08  /**< ST_FLASH_CRC holds the finished CRC (0.4) */
#define STF_FLASH_ERR 0x10  /**< the boot flash could not be read (0.4) */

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

#endif
