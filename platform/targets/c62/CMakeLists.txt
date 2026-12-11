# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

#
# CMake configuration file for the Retevis C62 OpenRTX target
#
cmake_minimum_required(VERSION 3.20.0)

zephyr_compile_definitions(PSRAM_CHIP_SIZE=4) # 4 MiB PSRAM

target_sources(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/mcu/CSK6011B/drivers/delays.c
    ${OPENRTX_ROOT}/platform/mcu/CSK6011B/drivers/lsf_dsp.c
    ${OPENRTX_ROOT}/platform/mcu/CSK6011B/drivers/lsf_controller.c

    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_bk4819.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr_bus.c

    ${OPENRTX_ROOT}/platform/drivers/baseband/BK4819.c

    ${OPENRTX_ROOT}/platform/drivers/NVM/flash_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/eeep.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/nvmem_C62.c
    ${OPENRTX_ROOT}/platform/targets/c62/calib_C62.c
    ${OPENRTX_ROOT}/platform/drivers/stubs/cps_io_stub.c

    ${OPENRTX_ROOT}/platform/drivers/display/display_c62.c
    ${OPENRTX_ROOT}/platform/drivers/baseband/radio_C62.cpp
    ${OPENRTX_ROOT}/platform/drivers/keyboard/keyboard_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/audio_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/csk6_codec.c

    ${OPENRTX_ROOT}/platform/targets/c62/platform.c
    ${OPENRTX_ROOT}/platform/targets/c62/hwconfig.c
)

# LSF client and audio framework, which talk to the DSP
zephyr_library_link_libraries(lsf_client af)
zephyr_include_directories(${ZEPHYR_LSF_MODULE_DIR}/lsf_client/include)
zephyr_include_directories(${ZEPHYR_AF_MODULE_DIR})

# ListenAI's audio service requires the flash driver not to stall the DSP:
# https://github.com/OpenRTX/lsf-zephyr-sdk/blob/2ac605527dcde3e90c814bb4175546cc7fbd36da/src/services/CMakeLists.txt#L13-L15
if(CONFIG_CSK6_FLASH_STALL_SECOND_CORE)
    message(FATAL_ERROR "DSP audio needs CONFIG_CSK6_FLASH_STALL_SECOND_CORE=n")
endif()

target_include_directories(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/targets/c62
)

#
# The CSK6 HAL defines a global platform_init(), its SPI flash setup, which
# its flash driver calls at boot:
# https://github.com/OpenRTX/listenai-modules-csk6_cm33/blob/9444f3dc2abec4d49e5daa6112a798ee43999222/src/platform-castor.c#L140
# OpenRTX's own platform_init() would clash with it at link time. Rename the
# OpenRTX one in the OpenRTX sources only, which never include the HAL's
# spiflash.h: the vendored HAL stays as it is.
#
target_compile_definitions(app PRIVATE platform_init=openrtx_platform_init)

target_compile_definitions(app PRIVATE PLATFORM_C62)

#
# DMR on the software baseband: data, signalling and the station list, and
# voice when the user installed a vocoder image (see CONFIG_DMR_CODEC_IMAGE
# in hwconfig.h). -DC62_DMR=OFF leaves DMR out.
#
option(C62_DMR "DMR data and signalling on the software baseband" ON)
if(C62_DMR)
    target_compile_definitions(app PRIVATE CONFIG_DMR)
    target_sources(app
      PRIVATE
        ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_DMR.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/LinkControl.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Csbk.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/CsbkControl.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/CsbkService.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/ChannelAccess.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/TalkerAlias.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/LcRotation.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/VoiceFrame.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/CallControl.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Receiver.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/RepeaterSlot.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/VoiceSequence.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DataHeader.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DataPacket.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/IpDatagram.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/TextMessage.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Location.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Mnis.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DataControl.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/MessageSource.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Bits.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Fec.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Trellis.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/BurstFields.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/BlockCoding.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/BurstDecoder.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Demodulator.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/Modulator.cpp
        ${OPENRTX_ROOT}/platform/drivers/baseband/dmr_soft.cpp
        ${OPENRTX_ROOT}/platform/drivers/baseband/dmr_codec.c
        ${OPENRTX_ROOT}/platform/drivers/baseband/dmr_codec_image.c
    )
endif()

#
# P25 on the software baseband, with the IMBE vocoder built from the
# imbe_vocoder subproject (fetch it with meson subprojects download
# imbe_vocoder, as codec2). -DC62_P25=OFF leaves P25 out.
#
option(C62_P25 "P25 on the software baseband" ON)
if(C62_P25)
    set(C62_IMBE ${OPENRTX_ROOT}/subprojects/imbe_vocoder)
    set(C62_IMBE_SRC
        ${C62_IMBE}/src/aux_sub.cc
        ${C62_IMBE}/src/basicop2.cc
        ${C62_IMBE}/src/ch_decode.cc
        ${C62_IMBE}/src/ch_encode.cc
        ${C62_IMBE}/src/dc_rmv.cc
        ${C62_IMBE}/src/decode.cc
        ${C62_IMBE}/src/dsp_sub.cc
        ${C62_IMBE}/src/encode.cc
        ${C62_IMBE}/src/imbe2_api.cc
        ${C62_IMBE}/src/imbe_vocoder.cc
        ${C62_IMBE}/src/math_sub.cc
        ${C62_IMBE}/src/pe_lpf.cc
        ${C62_IMBE}/src/pitch_est.cc
        ${C62_IMBE}/src/pitch_ref.cc
        ${C62_IMBE}/src/qnt_sub.cc
        ${C62_IMBE}/src/rand_gen.cc
        ${C62_IMBE}/src/sa_decode.cc
        ${C62_IMBE}/src/sa_encode.cc
        ${C62_IMBE}/src/sa_enh.cc
        ${C62_IMBE}/src/tbls.cc
        ${C62_IMBE}/src/uv_synt.cc
        ${C62_IMBE}/src/v_synt.cc
        ${C62_IMBE}/src/v_uv_det.cc
    )
    # As in its meson.build: no warnings, and no printf on a radio. The
    # sources are added to the app target, which the root CMakeLists.txt
    # makes: their properties go to its directory
    set_source_files_properties(${C62_IMBE_SRC} TARGET_DIRECTORY app
        PROPERTIES COMPILE_OPTIONS "-w;-include;${C62_IMBE}/no_printf.h")

    target_compile_definitions(app PRIVATE CONFIG_P25)
    target_include_directories(app PRIVATE ${C62_IMBE}/inc)
    target_sources(app
      PRIVATE
        ${C62_IMBE_SRC}
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/AMBEFEC.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/RS241213.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/ReedSolomon.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Utils.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25LowSpeedData.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Data.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25_Audio.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/Hamming.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/Golay24128.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/ImbeConcealment.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/PduHeader.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/DataTrellis.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/PacketFramer.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/PacketDeframer.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/SmsPacket.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/MessageSource.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/InboundStatus.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/Tsbk.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/ChannelPlan.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/TrunkTracker.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/LinkControl.cpp
        ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_P25.cpp
        ${OPENRTX_ROOT}/openrtx/src/rtx/P25Squelch.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/Modulator.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/Demodulator.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/Vocoder.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/Nid.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/Trellis.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/P25/modem/DataUnit.cpp
    )
endif()

#
# TETRA receive, through the wide receive path of the BK4819, with libtetra
# and the OpenACELP speech decoder built from their subprojects (fetch them
# with meson subprojects download libtetra openacelp, as codec2). Receive
# only: neither the transmitting station, nor the modulator, nor the speech
# encoder is built. The encryption sources of libtetra are never built. The
# calibration of the receive path is a model until a C62 is measured, see
# docs/tetra.md. -DC62_TETRA=ON builds it in.
#
option(C62_TETRA "TETRA receive" OFF)
if(C62_TETRA)
    set(C62_LIBTETRA ${OPENRTX_ROOT}/subprojects/libtetra)
    set(C62_OPENACELP ${OPENRTX_ROOT}/subprojects/openacelp)
    # As in their packagefiles/*/meson.build, without the encryption, the
    # direct mode slot builders and the speech encoder
    set(C62_LIBTETRA_SRC
        ${C62_LIBTETRA}/src/common.c
        ${C62_LIBTETRA}/src/dmo_rx.c
        ${C62_LIBTETRA}/src/l1/burst.c
        ${C62_LIBTETRA}/src/l1/l1.c
        ${C62_LIBTETRA}/src/l2/coding.c
        ${C62_LIBTETRA}/src/l2/conv.c
        ${C62_LIBTETRA}/src/l2/dmo_mac.c
        ${C62_LIBTETRA}/src/l2/lmac.c
        ${C62_LIBTETRA}/src/l2/speech.c
        ${C62_LIBTETRA}/src/l2/tmo_mac.c
        ${C62_LIBTETRA}/src/l2/tmo_ul_mac.c
        ${C62_LIBTETRA}/src/l3/dmo_cc.c
        ${C62_LIBTETRA}/src/l3/lip.c
        ${C62_LIBTETRA}/src/l3/sds.c
        ${C62_LIBTETRA}/src/l3/tmo_l3.c
        ${C62_LIBTETRA}/src/l3/tmo_mle.c
        ${C62_LIBTETRA}/src/tmo_rx.c
        ${C62_LIBTETRA}/src/util/bits.c
    )
    set(C62_OPENACELP_SRC
        ${C62_OPENACELP}/src/oa_bits.c
        ${C62_OPENACELP}/src/oa_dec.c
        ${C62_OPENACELP}/src/oa_dsp.c
        ${C62_OPENACELP}/src/oa_tables_tetra.c
    )
    # The sources are added to the app target, which the root CMakeLists.txt
    # makes: their properties go to its directory
    set_source_files_properties(${C62_LIBTETRA_SRC} TARGET_DIRECTORY app
        PROPERTIES COMPILE_OPTIONS "-w;-std=gnu17;-I${C62_LIBTETRA}/src")
    set_source_files_properties(${C62_OPENACELP_SRC} TARGET_DIRECTORY app
        PROPERTIES COMPILE_OPTIONS "-w;-std=gnu17;-I${C62_OPENACELP}/src")

    target_compile_definitions(app PRIVATE CONFIG_TETRA)
    target_include_directories(app
      PRIVATE
        ${C62_LIBTETRA}/include
        ${C62_OPENACELP}/include
    )
    target_sources(app
      PRIVATE
        ${C62_LIBTETRA_SRC}
        ${C62_OPENACELP_SRC}
        ${OPENRTX_ROOT}/openrtx/src/core/tetra_stations.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/modem/DiffPhaseFrontEnd.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/modem/MlseDetector.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/modem/DqpskDemodulator.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/Receiver.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/Speech.cpp
        ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/MessageSource.c
        ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/SdsHistory.c
        ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_TETRA.cpp
        ${OPENRTX_ROOT}/openrtx/src/ui/views/TetraView.cpp
        ${OPENRTX_ROOT}/platform/drivers/baseband/dqpsk_cal_BK4819.c
        ${OPENRTX_ROOT}/platform/drivers/baseband/dqpsk_cal_BK4819_model.c
    )
endif()

#
# DSP firmware, flashed separately at 0x100000 (dsp_firmware partition). The
# firmware does not boot without it, and it must match the audio code, so the
# build pins one image by hash: by default it is downloaded from OpenRTX's
# lsf-zephyr-sdk, or C62_DSP_FIRMWARE (CMake or environment variable) gives a
# local copy for offline builds. Either way it ends up next to zephyr.bin.
#
set(C62_DSP_FIRMWARE_URL
    "https://raw.githubusercontent.com/OpenRTX/lsf-zephyr-sdk/2ac605527dcde3e90c814bb4175546cc7fbd36da/resources/dsp_firmware.bin")
set(C62_DSP_FIRMWARE_SHA256
    "9579b617f048c646465118f6d0b9e1b765b4d7d811ff9c8649c5754fe45a8903")
set(C62_DSP_FIRMWARE_OUT ${CMAKE_BINARY_DIR}/zephyr/dsp_firmware.bin)

if(NOT DEFINED C62_DSP_FIRMWARE AND DEFINED ENV{C62_DSP_FIRMWARE})
    set(C62_DSP_FIRMWARE $ENV{C62_DSP_FIRMWARE})
endif()

# A relative path is from the OpenRTX root. Both branches check the hash
# themselves: with EXPECTED_HASH, a failed file(DOWNLOAD) stops with CMake's
# own error before the hint below.
if(C62_DSP_FIRMWARE)
    get_filename_component(c62_dsp_local "${C62_DSP_FIRMWARE}" ABSOLUTE
                           BASE_DIR "${OPENRTX_ROOT}")
    if(EXISTS "${c62_dsp_local}")
        file(SHA256 "${c62_dsp_local}" c62_dsp_local_sha256)
    endif()
    if(NOT "${c62_dsp_local_sha256}" STREQUAL "${C62_DSP_FIRMWARE_SHA256}")
        message(FATAL_ERROR "C62_DSP_FIRMWARE ${c62_dsp_local} is missing or "
                            "is not the pinned DSP firmware (sha256 "
                            "${C62_DSP_FIRMWARE_SHA256}).")
    endif()
    configure_file("${c62_dsp_local}" "${C62_DSP_FIRMWARE_OUT}" COPYONLY)
else()
    # Skipped when the file is already there with the expected hash
    if(EXISTS "${C62_DSP_FIRMWARE_OUT}")
        file(SHA256 "${C62_DSP_FIRMWARE_OUT}" c62_dsp_sha256)
    endif()
    if(NOT "${c62_dsp_sha256}" STREQUAL "${C62_DSP_FIRMWARE_SHA256}")
        file(DOWNLOAD "${C62_DSP_FIRMWARE_URL}" "${C62_DSP_FIRMWARE_OUT}"
             TLS_VERIFY ON
             STATUS c62_dsp_status)
        list(GET c62_dsp_status 1 c62_dsp_message)
        if(EXISTS "${C62_DSP_FIRMWARE_OUT}")
            file(SHA256 "${C62_DSP_FIRMWARE_OUT}" c62_dsp_sha256)
        endif()
        if(NOT "${c62_dsp_sha256}" STREQUAL "${C62_DSP_FIRMWARE_SHA256}")
            file(REMOVE "${C62_DSP_FIRMWARE_OUT}")
            message(FATAL_ERROR "Could not get the C62 DSP firmware from "
                                "${C62_DSP_FIRMWARE_URL} (${c62_dsp_message}). "
                                "Set C62_DSP_FIRMWARE to a local copy with "
                                "sha256 ${C62_DSP_FIRMWARE_SHA256}.")
        endif()
    endif()
endif()

message(STATUS "C62 DSP firmware: ${C62_DSP_FIRMWARE_OUT}, flash at 0x100000")
