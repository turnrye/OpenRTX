/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_H
#define RTX_H

#include "core/datatypes.h"
#include <stdint.h>
#include "core/cps.h"
#include <pthread.h>
#include <sys/types.h>
#include "hwconfig.h"

/**
 * TX powers the radio offers, in mW and rising, for the UI and a remote
 * controller to choose from: the elements of a list. A target with other
 * ones than these lists them in its hwconfig.h.
 */
#ifndef CONFIG_TX_POWER_STEPS_MW
#define CONFIG_TX_POWER_STEPS_MW 1000, 2500, 5000
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DMR_TA_TEXT_SIZE
/** Bytes of a DMR talker alias, with the NUL. */
#define DMR_TA_TEXT_SIZE 55
#endif

typedef struct {
    uint8_t opMode;         /**< Operating mode (FM, DMR, ...) */

    uint8_t bandwidth  : 2; /**< Channel bandwidth              */
    uint8_t txDisable  : 1; /**< Hard channel TX lockout        */
    uint8_t pttDisable : 1; /**< PTT/voice TX gate              */
    uint8_t scan       : 1; /**< Scan enabled                   */
    uint8_t opStatus   : 2; /**< Operating status (OFF, ...)    */
    uint8_t            : 1; /**< Padding to 8 bits              */

    freq_t rxFrequency;     /**< RX frequency, in Hz           */
    freq_t txFrequency;     /**< TX frequency, in Hz           */

    uint32_t txPower;       /**< TX power, in mW               */
    uint8_t sqlLevel;       /**< Squelch opening level         */

    uint16_t rxToneEn : 1;  /**< RX CTC/DCS tone enable        */
    uint16_t rxTone   : 15; /**< RX CTC/DCS tone               */

    uint16_t txToneEn : 1;  /**< TX CTC/DCS tone enable        */
    uint16_t txTone   : 15; /**< TX CTC/DCS tone               */

    bool toneEn;

    uint8_t m17_can : 4;          /**< M17 Channel Access Number     */
    bool canRxEn;                 /**< M17 Check CAN on RX           */

    char source_address[10];      /**< M17 call source address    */
    char destination_address[10]; /**< M17 call routing address   */
    bool invertRxPhase;           /**< M17 RX phase inversion     */
    bool lsfOk;                   /**  M17 LSF is valid           */
    char M17_dst[10];             /**  M17 LSF destination        */
    char M17_src[10];             /**  M17 LSF source             */
    char M17_link[10];            /**  M17 LSF traffic originator */
    char M17_refl[10];            /**  M17 LSF reflector module   */
    char M17_meta_text[53];       /**< M17 Meta Text              */
#ifdef CONFIG_M17_REFLECTOR
    uint8_t reflLink;             /**< An enum reflLinkState      */
    char reflModule;              /**< M17 reflector module       */
    char reflHost[40];            /**< M17 reflector, empty: none */
#endif

    uint32_t dmrRxSrcId;        /**< DMR last heard source ID   */
    uint32_t dmrRxDstId;        /**< DMR last heard destination */

    uint8_t dmrRxColorCode : 4; /**< DMR color code of last LC  */
    uint8_t dmrRxGroupCall : 1; /**< Last LC is a group call    */
    uint8_t dmrLcValid     : 1; /**< DMR link control is valid  */
    uint8_t                : 2;

#ifdef CONFIG_DMR
    char dmrRxAlias[DMR_TA_TEXT_SIZE]; /**< Last heard alias, UTF-8 */
#endif

    uint32_t P25_SrcId;         /**< P25 received call source ID    */
    uint32_t P25_DstId;         /**< P25 received call destination  */
    uint16_t p25RxNac;          /**< P25 received call NAC          */
    uint8_t p25RxEncrypted : 1; /**< P25 received call encrypted */
    uint8_t p25RxGroupCall : 1; /**< P25 received call to a group */
    uint8_t p25RxEmergency : 1; /**< P25 received emergency call */
    uint8_t                : 5;
    uint8_t p25RxAlgId;         /**< P25 received call ALGID        */

#ifdef CONFIG_DSTAR
    char dstarRxMy[9];     /**< D-STAR received MY             */
    char dstarRxSuffix[5]; /**< D-STAR received MY suffix      */
    char dstarRxUr[9];     /**< D-STAR received UR             */
    char dstarRxRpt1[9];   /**< D-STAR received RPT1           */
    char dstarRxRpt2[9];   /**< D-STAR received RPT2           */
    char dstarRxText[21];  /**< D-STAR received text message   */
#endif
} rtxStatus_t;

/**
 * State of the link to an M17 reflector, on a target that has one in place of
 * the radio.
 */
enum reflLinkState {
    REFL_LINK_OFF = 0,    /**< No reflector is configured          */
    REFL_LINK_CONNECTING, /**< Waiting for the reflector to answer */
    REFL_LINK_UP,         /**< Linked to the module                */
    REFL_LINK_REFUSED,    /**< The reflector refused the link      */
};

/**
 * \enum bandwidth Enumeration type defining the current rtx bandwidth.
 */
enum bandwidth {
    BW_12_5 = 0, /**< 12.5kHz bandwidth */
    BW_25 = 1    /**< 25kHz bandwidth   */
};

/**
 * \enum opmode Enumeration type defining the current rtx operating mode.
 */
enum opmode {
    OPMODE_NONE = 0,  /**< No opMode selected */
    OPMODE_FM = 1,    /**< Analog FM          */
    OPMODE_DMR = 2,   /**< DMR                */
    OPMODE_M17 = 3,   /**< M17                */
    OPMODE_P25 = 4,   /**< P25                */
    OPMODE_DSTAR = 5, /**< D-STAR             */
};

/**
 * \enum opstatus Enumeration type defining the current rtx operating status.
 */
enum opstatus {
    OFF = 0, /**< OFF          */
    RX = 1,  /**< Receiving    */
    TX = 2   /**< Transmitting */
};

/**
 * \enum pktStatus Enumeration type describing the status of a data packet.
 */
enum pktStatus {
    PKT_STATUS_IDLE,      /**< No operation in progress */
    PKT_STATUS_SUBMITTED, /**< Acquired by the rtx subsystem; descriptor
                           *   fields must not be modified by the
                           *   application layer until status transitions
                           *   to DONE or ERROR. */
    PKT_STATUS_DONE,      /**< RX/TX done */
    PKT_STATUS_ERROR,     /**< RX/TX error */
};

/**
 * Data packet descriptor
 */
struct pktDesc {
    enum pktStatus status;
    void *buffer;
    size_t size;
    ssize_t res;
};

/**
 * Initialise rtx stage.
 * @param m: pointer to the mutex protecting the shared configuration data
 * structure.
 */
void rtx_init(pthread_mutex_t *m);

/**
 * Shut down rtx stage
 */
void rtx_terminate();

/**
 * Post a new RTX configuration on the internal message queue. Data structure
 * \b must be protected by the same mutex whose pointer has been passed as a
 * parameter to rtx_init(). This driver only copies its content into the internal
 * data structure, eventual garbage collection has to be performed by caller.
 * @param cfg: pointer to a structure containing the new RTX configuration.
 */
void rtx_configure(const rtxStatus_t *cfg);

/**
 * Obtain a read-only pointer to the RTX driver's internal status data
 * structure. The pointer is valid for the lifetime of the process.
 * Callers must not write through it.  No copy is made; suitable for
 * use on threads with small stacks (e.g. the embedded RTX thread).
 * @return pointer to the RTX driver's internal status data structure.
 */
const rtxStatus_t *rtx_getStatus();

/**
 * High-level code is in charge of calling this function periodically, since it
 * contains all the RTX management functionalities.
 */
void rtx_task();

/**
 * Get current RSSI in dBm.
 * @return RSSI value in dBm.
 */
rssi_t rtx_getRssi();

/**
 * Get current status of the RX squelch. This function is thread-safe and can
 * be called also from threads other than the one running the RTX task.
 * @return true if RX squelch is open.
 */
bool rtx_rxSquelchOpen();

#ifdef CONFIG_DUAL_RX
/**
 * Get the RSSI of the receiver of the tuner not selected, on a radio with
 * two receivers. Where the rtx does not drive that receiver it reads the
 * lowest RSSI.
 *
 * @return RSSI value in dBm.
 */
rssi_t rtx_getRssiAlt();

/**
 * Get whether the squelch of the tuner not selected is open.
 *
 * @return true if open.
 */
bool rtx_rxSquelchOpenAlt();
#endif

/**
 * Submit a packet reception request.
 *
 * @param packet: pointer to packet descriptor.
 * @return zero on success a negative error code otherwise.
 */
int rtx_addPacketRx(struct pktDesc *packet);

/**
 * Submit a packet transmission request.
 *
 * @param packet: pointer to packet descriptor.
 * @return zero on success a negative error code otherwise.
 */
int rtx_addPacketTx(struct pktDesc *packet);

#ifdef __cplusplus
}
#endif

#endif /* RTX_H */
