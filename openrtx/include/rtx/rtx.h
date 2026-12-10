/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_H
#define RTX_H

#include "core/datatypes.h"
#include "core/datetime.h"
#include "core/call_session.h"
#include <stdint.h>
#include "core/cps.h"
#include "core/settings.h"
#include <pthread.h>
#include <sys/types.h>
#include "hwconfig.h"
#ifdef CONFIG_DMR
#include "protocols/DMR/TalkerAlias.h"
#endif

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

/**
 * What an operating mode needs from the receive path. The radio driver maps
 * it to its IF filter and detector, or refuses the mode. Zero in a field
 * leaves the driver's default.
 */
struct rxPath {
    uint16_t ifBandwidth; /**< IF bandwidth to receive with, in Hz       */
    uint16_t deviation;   /**< Peak deviation of the sampled baseband, in
                           *   Hz; 0 when the mode does not sample it   */
};

/**
 * A directed call to us, a private call to our ID, as the operating mode
 * heard it. A new configuration does not overwrite it.
 */
struct callRx {
    char peer[CALL_PEER_LEN]; /**< Its caller, in the format of the mode */
    uint16_t seq;             /**< Bumped on each new call                */
    uint8_t active;           /**< The call is being received             */
};

typedef struct {
    uint8_t opMode;         /**< Operating mode (FM, DMR, ...) */

    uint8_t bandwidth  : 2; /**< Channel bandwidth              */
    uint8_t txDisable  : 1; /**< Hard channel TX lockout        */
    uint8_t pttDisable : 1; /**< PTT/voice TX gate              */
    uint8_t scan       : 1; /**< Scan enabled                   */
    uint8_t opStatus   : 2; /**< Operating status (OFF, ...)    */
    uint8_t            : 1; /**< Padding to 8 bits              */

    struct rxPath rxPath;   /**< Set by rtx from the opMode    */

    freq_t rxFrequency;     /**< RX frequency, in Hz           */
    freq_t txFrequency;     /**< TX frequency, in Hz           */

    uint32_t txPower;       /**< TX power, in mW               */
    uint8_t sqlLevel;       /**< Squelch opening level         */
    uint16_t txTimeout;     /**< Transmit timeout, in s, 0=off */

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

    uint32_t dmrId;               /**< DMR radio ID               */
    uint32_t dmrTalkgroup;        /**< DMR TX destination ID      */

    uint8_t dmrColorCode   : 4;   /**< DMR color code             */
    uint8_t dmrTimeslot    : 1;   /**< DMR timeslot, 0=TS1 1=TS2  */
    uint8_t dmrRxPromisc   : 1;   /**< Accept any TG on RX        */
    uint8_t dmrPrivateCall : 1;   /**< TX private, not group call */
    uint8_t dmrTalkerAlias : 1;   /**< TX the callsign as alias   */

    uint32_t dmrRxSrcId;          /**< DMR last heard source ID   */
    uint32_t dmrRxDstId;          /**< DMR last heard destination */

    uint8_t dmrRxColorCode : 4;   /**< DMR color code of last LC  */
    uint8_t dmrRxGroupCall : 1;   /**< Last LC is a group call    */
    uint8_t dmrLcValid     : 1;   /**< DMR link control is valid  */
    uint8_t                : 2;

#ifdef CONFIG_DMR
    uint8_t dmrRxPosError   : 3; /**< Last heard position accuracy   */
    uint8_t dmrRxGpsValid   : 1; /**< Last heard position is valid   */
    uint8_t dmrRxAliasDone  : 1; /**< Last heard alias is complete   */
    uint8_t dmrDataPosValid : 1; /**< A position report came         */
    uint8_t _reserved       : 2;

    char dmrRxAlias[DMR_TA_TEXT_SIZE]; /**< Last heard alias, UTF-8 */
    int32_t dmrRxLatitude;      /**< Last heard latitude, microdegrees    */
    int32_t dmrRxLongitude;     /**< Last heard longitude, microdegrees   */
    int32_t dmrDataLatitude;    /**< Last reported latitude, microdegrees */
    int32_t dmrDataLongitude;   /**< Last reported longitude, microdegrees */
    uint32_t dmrDataSrcId;      /**< Station that reported it             */

    uint32_t dmrSvcRxSrcId;     /**< Last alert or alarm, its sender      */
    uint32_t dmrSvcRxDstId;     /**< Last alert or alarm, its target      */
    uint32_t dmrSvcTxDstId;     /**< Last service sent, its target        */
    uint8_t dmrSvcRxSeq;        /**< Bumped per alert or alarm, 0=none    */
    uint8_t dmrSvcRxKind   : 2; /**< Last heard, enum dmrService          */
    uint8_t dmrSvcTxKind   : 2; /**< Last sent, enum dmrService           */
    uint8_t dmrSvcTxResult : 3; /**< enum dmrServiceResult                */
    uint8_t                : 1;
#endif

    uint32_t P25_SrcId;         /**< P25 received call source ID    */
    uint32_t P25_DstId;         /**< P25 received call destination  */
    uint32_t p25SrcId;          /**< P25 own ID                     */
    uint32_t p25DstId;          /**< P25 talkgroup                  */
    uint16_t p25Nac;            /**< P25 network access code        */
    uint16_t p25RxNac;          /**< P25 received call NAC          */
    uint8_t p25DstCheck    : 1; /**< P25 play only calls to us   */
    uint8_t p25RxEncrypted : 1; /**< P25 received call encrypted */
    uint8_t p25RxGroupCall : 1; /**< P25 received call to a group */
    uint8_t p25RxEmergency : 1; /**< P25 received emergency call */
    uint8_t p25Emergency   : 1; /**< P25 send emergency calls    */
    uint8_t p25Trunking    : 2; /**< P25 trunking, enum p25Trunk */
    uint8_t                : 1;
    uint8_t p25Mod         : 2; /**< P25 RX, enum p25Modulation  */
    uint8_t                : 6;
    uint8_t p25RxAlgId;         /**< P25 received call ALGID        */

#ifdef CONFIG_P25
    /**
     * What the P25 control channel received tells, kept by the OpMode for
     * the UI and the CAT to read.
     */
    struct {
        datetime_t time;        /**< Network time, UTC, if timeValid   */
        uint32_t wacn;          /**< WACN of the system                */
        uint32_t blocks;        /**< Signalling blocks received        */
        uint32_t grants;        /**< Voice grants and updates seen     */
        uint32_t grantTarget;   /**< Last grant, talkgroup or unit     */
        uint32_t grantSource;   /**< Last grant, source, 0 if unknown  */
        freq_t grantFrequency;  /**< Last grant, frequency, 0 unknown  */
        int32_t freqOffset;     /**< Receive frequency offset, in Hz   */
        uint16_t follows;       /**< Voice channels tuned to           */
        uint16_t acquired;      /**< ... where the call came up        */
        uint16_t timeouts;      /**< ... where it never did            */
        uint16_t terminated;    /**< Calls ended by a call termination */
        uint16_t lost;          /**< Calls ended by a silent channel   */
        uint16_t overs;         /**< Calls left between overs          */
        uint16_t preempted;     /**< Calls the selected group took     */
        uint16_t encrypted;     /**< Encrypted calls skipped or left   */
        uint16_t sysId;         /**< System ID                         */
        uint16_t nac;           /**< NAC of the control channel        */
        uint8_t rfss;           /**< RFSS ID                           */
        uint8_t site;           /**< Site ID                           */
        uint8_t idens;          /**< Channel identifiers known         */
        uint8_t alternates;     /**< Secondary control channels known  */
        uint8_t timeSeq;        /**< Bumped with each network time     */
        uint8_t siteValid  : 1; /**< The site identity is known        */
        uint8_t grantGroup : 1; /**< Last grant is a group call        */
        uint8_t grantCrypt : 1; /**< Last grant is encrypted           */
        uint8_t timeValid  : 1; /**< The network time is known         */
        uint8_t follow     : 2; /**< Control, voice wait, voice        */
        uint8_t            : 2;
    } p25Trunk;
#endif

#ifdef CONFIG_DSTAR
    char dstarSuffix[5];         /**< D-STAR own callsign suffix     */
    char dstarUr[9];             /**< D-STAR UR to send              */
    char dstarRpt1[9];           /**< D-STAR RPT1 to send            */
    char dstarRpt2[9];           /**< D-STAR RPT2 to send            */
    char dstarMessage[21];       /**< D-STAR text message to send    */
    char dstarRxMy[9];           /**< D-STAR received MY             */
    char dstarRxSuffix[5];       /**< D-STAR received MY suffix      */
    char dstarRxUr[9];           /**< D-STAR received UR             */
    char dstarRxRpt1[9];         /**< D-STAR received RPT1           */
    char dstarRxRpt2[9];         /**< D-STAR received RPT2           */
    char dstarRxText[21];        /**< D-STAR received text message   */
    uint8_t dstarRxFlags[3];     /**< D-STAR received header flags   */
    uint8_t dstarRxFastData : 1; /**< D-STAR frames carry fast data */
    uint8_t                 : 7;
#endif

#ifdef CONFIG_TETRA
    uint32_t tetraIssi;           /**< TETRA own individual identity    */
    uint32_t tetraDstId;          /**< TETRA group or unit we call      */
    uint16_t tetraMcc;            /**< TETRA own country code           */
    uint16_t tetraMnc;            /**< TETRA own network code           */
    uint8_t tetraDirect      : 1; /**< TETRA direct mode, not trunked  */
    uint8_t tetraPrivateCall : 1; /**< TETRA call a unit, not a group  */
    uint8_t tetraRxAll       : 1; /**< TETRA play every call           */
    uint8_t                  : 5;

    /** TETRA groups heard besides the one we call, zero where not used */
    uint32_t tetraScan[TETRA_SCAN_MAX];

    uint32_t tetraRxSrcId;        /**< TETRA talker of the call heard   */
    uint32_t tetraRxDstId;        /**< TETRA called party of that call  */
    uint32_t tetraRxPosSrcId;     /**< TETRA unit that sent a position  */
    int32_t tetraRxLatitude;      /**< Its latitude, microdegrees       */
    int32_t tetraRxLongitude;     /**< Its longitude, microdegrees      */
    uint16_t tetraRxMcc;          /**< TETRA country code of the cell   */
    uint16_t tetraRxMnc;          /**< TETRA network code of the cell   */
    uint16_t tetraRxArea;         /**< TETRA location area of the cell  */
    int16_t tetraRxOffset;        /**< TETRA carrier offset heard, Hz   */
    uint8_t tetraRxPosSeq;        /**< Bumped per position, 0 = none    */
    uint8_t tetraRxColour;        /**< TETRA colour code of the cell    */
    uint8_t tetraRxSync      : 1; /**< TETRA frame structure followed  */
    uint8_t tetraRxCell      : 1; /**< TETRA cell fields are valid     */
    uint8_t tetraRxCall      : 1; /**< TETRA call fields are valid     */
    uint8_t tetraRxGroup     : 1; /**< TETRA call heard is to a group  */
    uint8_t tetraRxEncrypted : 1; /**< TETRA call heard is encrypted   */
    uint8_t tetraRxTraffic   : 1; /**< TETRA traffic received          */
    uint8_t tetraRxEmergency : 1; /**< TETRA call heard is an emergency */
    uint8_t                  : 1;
#endif

    struct {
        uint8_t seq;      /**< Bumped for each GNSS metadata received   */
        uint8_t valid;    /**< Bit 0 coordinates, 1 altitude, 2 velocity */
        int32_t latitude; /**< Millionths of a degree, positive north   */
        int32_t longitude;
        int16_t altitude; /**< Metres                                   */
        uint16_t speed;   /**< km/h                                     */
        uint16_t bearing; /**< Degrees                                  */
    } M17_gnss;           /**< Last M17 GNSS metadata, from M17_src     */

    char callPeer[CALL_PEER_LEN]; /**< Peer of the private call session */
    uint8_t callActive : 1;       /**< A private call session is up     */
    uint8_t            : 7;       /**< Padding to 8 bits                */
    struct callRx callRx;         /**< Last directed call to us heard   */
} rtxStatus_t;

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
    OPMODE_TETRA = 6, /**< TETRA              */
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

/**
 * Get the PTT: the radio's own, or one a remote controller holds, unless the
 * transmit timeout withdrew it. This function can be called from any thread.
 * @return true if the radio is asked to transmit.
 */
bool rtx_pttActive();

/**
 * Get whether the transmit timeout withdrew the PTT: from the moment a
 * transmission runs into it until the PTT is released. This function can be
 * called from any thread.
 * @return true while the PTT is withdrawn.
 */
bool rtx_txTimedOut();

/**
 * Get how long the transmission in progress may still last before the
 * transmit timeout ends it. Call it from the rtx thread.
 *
 * @return milliseconds left, 0 when not transmitting or with no timeout.
 */
uint32_t rtx_txTimeLeft();

/**
 * Hold the PTT on behalf of a remote controller, such as CAT, until a time
 * limit. Holding again while a hold is running does not extend it. This
 * function can be called from any thread.
 * @param until: time in milliseconds, from getTick(), when the hold ends.
 * @return 0 on success, -EPERM where the radio's own PTT may not transmit
 * either (TX disabled, RX-only channel).
 */
int rtx_holdPtt(const long long until);

/**
 * Release the PTT held by a remote controller. This function can be called
 * from any thread.
 */
void rtx_releasePtt();

/**
 * Turn the monitor on or off: while it is on, the operating mode plays any
 * signal it can decode, whatever its addressing, as a monitor switch does.
 * Only P25 has a monitor squelch for now. This function can be called from
 * any thread.
 * @param on: true to monitor.
 */
void rtx_setMonitor(const bool on);

/**
 * Get whether the monitor is on. This function can be called from any thread.
 * @return true while monitoring.
 */
bool rtx_monitorActive();

#ifdef __cplusplus
}
#endif

#endif /* RTX_H */
