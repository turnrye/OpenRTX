# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20.0)

#
# Zephyr build system imposes to have a fixed folder structure for the target-specific
# files, that is [...]/boards/ARCH/BOARDNAME because it infers the target
# architecture by looking at the name of the parent folder of the board folder.
#
# This does not make sense, because:
# 1) The folder with the target-specific files should be put anywhere, given that
#    the project using Zephyr may have its own conventions.
# 2) Inferring the target architecture only from the folder tree is an idiocy.
#
# So: to make Zephyr play happily in his sandpit without complaints, we create a
# board_root subfolder inside the build one and we copy the board-specific config
# files there from our platform/targets tree creating the necessary folder tree.
#
# NOTE: the board-specific CMakeLists.txt files have to use the ${OPENRTX_ROOT}
# variable as the base path. E.g. ${OPENRTX_ROOT}/platform/drivers/somedriver.c
#
get_filename_component(WEST_TOPDIR $ENV{ZEPHYR_BASE} DIRECTORY)

if (${BOARD} STREQUAL "ttwrplus")
    set(ARCH xtensa)
    set(CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/platform/mcu/ESP32S3/zephyr.conf)

    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/espressif)
elseif (${BOARD} STREQUAL "c62")
    set(ARCH arm)
    set(Zephyr-sdk_DIR $ENV{ZEPHYR_16_SDK_INSTALL_DIR}/cmake/)
    set(CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/platform/mcu/CSK6011B/zephyr.conf)

    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/csk)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/cmsis)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/hal/listenai/csk6_cm33)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/af)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/freertos_shims)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/lsf)
    list(APPEND ZEPHYR_EXTRA_MODULES ${WEST_TOPDIR}/modules/lib/urpc)
endif()

#
# Create the board_root folder and the proper folder tree for the targets
#
set(BOARD_SRC_DIR ${CMAKE_CURRENT_LIST_DIR}/platform/targets/${BOARD})
# configure_file makes every copied file a configure dependency, so editing a
# board file in the source tree refreshes the copy on the next build.
file(GLOB_RECURSE BOARD_FILES
     RELATIVE ${BOARD_SRC_DIR}
     CONFIGURE_DEPENDS
     ${BOARD_SRC_DIR}/*)

foreach (BOARD_FILE IN LISTS BOARD_FILES)
    configure_file(${BOARD_SRC_DIR}/${BOARD_FILE}
                   ${CMAKE_BINARY_DIR}/board_root/boards/${ARCH}/${BOARD}/${BOARD_FILE}
                   COPYONLY)
endforeach()

#
# Set the BOARD_ROOT and OPENRTX_ROOT variables
#
set(BOARD_ROOT ${CMAKE_BINARY_DIR}/board_root)
set(OPENRTX_ROOT ${CMAKE_CURRENT_LIST_DIR})

#
# Finally, set up the project
#
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(openrtx)

execute_process(COMMAND git describe --tags --dirty --always
                WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE GIT_VER_ID
                ERROR_QUIET
                OUTPUT_STRIP_TRAILING_WHITESPACE)

target_compile_definitions(app
  PRIVATE
    _GNU_SOURCE
    CODEC2_MODE_EN_DEFAULT=0
    FREEDV_MODE_EN_DEFAULT=0
    CODEC2_MODE_3200_EN=1
    M_PI=3.14159265358979323846f
    GIT_VERSION="${GIT_VER_ID}"
)

target_include_directories(app
  PRIVATE

    openrtx/include
    platform
    openrtx/src/ui

    subprojects/codec2
    subprojects/codec2/src

    lib/minmea/include
    lib/qdec/include
)

target_sources(app
  PRIVATE

    openrtx/src/main.c
    openrtx/src/core/state.c
    openrtx/src/core/threads.c
    openrtx/src/core/battery.c
    openrtx/src/core/volume.c
    openrtx/src/core/graphics.c
    openrtx/src/core/fonts/lv_font_bin.c
    openrtx/src/core/fontData.c
    openrtx/src/core/input.c
    openrtx/src/core/utils.c
    openrtx/src/core/queue.c
    openrtx/src/core/chan.c
    openrtx/src/core/gps.c
    openrtx/src/core/dsp.cpp
    openrtx/src/core/cps.c
    openrtx/src/core/crc.c
    openrtx/src/core/golay.c
    openrtx/src/core/hamming.c
    openrtx/src/core/dsp_kernels.c
    openrtx/src/core/datetime.c
    openrtx/src/core/openrtx.c
    openrtx/src/core/audio_codec.c
    openrtx/src/core/mic_frame.c
    openrtx/src/core/audio_stream.c
    openrtx/src/core/baseband_capture.c
    openrtx/src/core/audio_path.cpp
    openrtx/src/core/data_conversion.c
    openrtx/src/core/memory_profiling.cpp
    openrtx/src/core/voicePrompts.c
    openrtx/src/core/voicePromptUtils.c
    openrtx/src/core/voicePromptData.S
    openrtx/src/core/nvmem_access.c
    openrtx/src/core/messages.c
    openrtx/src/core/stations.c
    openrtx/src/core/m17_stations.c
    openrtx/src/core/dmr_stations.c
    openrtx/src/core/dstar_stations.c
    openrtx/src/core/dmr_debug.c
    openrtx/src/core/dmr_audio.c
    openrtx/src/core/vocoder.c
    openrtx/src/core/rtttl.c
    openrtx/src/core/tones.c
    openrtx/src/core/data_slicer.c
    openrtx/src/core/settings.c
    openrtx/src/core/vfo.c
    openrtx/src/core/call_session.c
    openrtx/src/rtx/rtx.cpp
    openrtx/src/rtx/TxTimeout.cpp
    openrtx/src/rtx/OpMode_FM.cpp
    openrtx/src/rtx/OpMode_M17.cpp
    openrtx/src/rtx/OpMode_DSTAR.cpp
    openrtx/src/protocols/modem/BasebandInput.cpp
    openrtx/src/protocols/modem/BasebandOutput.cpp
    openrtx/src/protocols/modem/ClockRecovery.cpp
    openrtx/src/protocols/modem/Correlator.cpp
    openrtx/src/protocols/modem/Demodulator.cpp
    openrtx/src/protocols/modem/GardnerTed.cpp
    openrtx/src/protocols/modem/Synchronizer.cpp
    openrtx/src/protocols/modem/SymbolSink.cpp
    openrtx/src/protocols/M17/Callsign.cpp
    openrtx/src/protocols/M17/MetaText.cpp
    openrtx/src/protocols/M17/Modulator.cpp
    openrtx/src/protocols/M17/Demodulator.cpp
    openrtx/src/protocols/M17/FrameEncoder.cpp
    openrtx/src/protocols/M17/FrameDecoder.cpp
    openrtx/src/protocols/M17/LinkSetupFrame.cpp
    openrtx/src/protocols/M17/PacketDeframer.cpp
    openrtx/src/protocols/M17/PacketFramer.cpp
    openrtx/src/protocols/M17/SmsPacket.cpp
    openrtx/src/protocols/M17/MessageSource.cpp
    openrtx/src/protocols/DSTAR/Header.cpp
    openrtx/src/protocols/DSTAR/SlowDataEncoder.cpp
    openrtx/src/protocols/DSTAR/SlowDataDecoder.cpp
    openrtx/src/protocols/DSTAR/HeaderFec.cpp
    openrtx/src/protocols/DSTAR/FrameEncoder.cpp
    openrtx/src/protocols/DSTAR/FrameDecoder.cpp
    openrtx/src/protocols/DSTAR/VoiceFrame.cpp
    openrtx/src/protocols/DSTAR/VoiceGate.cpp
    openrtx/src/protocols/DSTAR/Modulator.cpp
    openrtx/src/protocols/DSTAR/Demodulator.cpp

    openrtx/src/ui/app/ui_shim.cpp
    openrtx/src/ui/base/Object.cpp
    openrtx/src/ui/base/Screen.cpp
    openrtx/src/ui/base/Event.cpp
    openrtx/src/ui/base/UiText.cpp
    openrtx/src/ui/base/UiFormat.cpp
    openrtx/src/ui/views/View.cpp
    openrtx/src/ui/views/SettingsListView.cpp
    openrtx/src/ui/app/Navigator.cpp
    openrtx/src/ui/views/UiMemory.cpp
    openrtx/src/ui/style/Theme.cpp
    openrtx/src/ui/render/DrawCtx.cpp
    openrtx/src/ui/layout/Flex.cpp
    openrtx/src/ui/widgets/Label.cpp
    openrtx/src/ui/widgets/TextRow.cpp
    openrtx/src/ui/widgets/SettingRow.cpp
    openrtx/src/ui/widgets/List.cpp
    openrtx/src/ui/widgets/Scratch.cpp
    openrtx/src/ui/widgets/BatteryIcon.cpp
    openrtx/src/ui/widgets/TopBar.cpp
    openrtx/src/ui/widgets/BarRow.cpp
    openrtx/src/ui/widgets/FreqHero.cpp
    openrtx/src/ui/widgets/Tuner.cpp
    openrtx/src/ui/widgets/Compass.cpp
    openrtx/src/ui/widgets/TextInput.cpp
    openrtx/src/ui/widgets/Suggestions.cpp
    openrtx/src/ui/widgets/TextBlock.cpp
    openrtx/src/ui/app/ViewSlot.cpp
    openrtx/src/ui/views/TunerView.cpp
    openrtx/src/ui/views/VolumeOverlayView.cpp
    openrtx/src/ui/views/VolumeHud.cpp
    openrtx/src/ui/views/LowBatteryScreen.cpp
    openrtx/src/ui/views/TextInputView.cpp
    openrtx/src/ui/views/DstPicker.cpp
    openrtx/src/ui/views/PickerView.cpp
    openrtx/src/ui/widgets/PickerGrid.cpp
    openrtx/src/ui/views/MacroView.cpp
    openrtx/src/ui/widgets/MacroTiles.cpp
    openrtx/src/ui/views/MenuView.cpp
    openrtx/src/ui/views/InfoView.cpp
    openrtx/src/ui/widgets/InfoTable.cpp
    openrtx/src/ui/views/AboutView.cpp
    openrtx/src/ui/views/DisplayView.cpp
    openrtx/src/ui/views/TimeDateView.cpp
    openrtx/src/ui/views/ChecklistView.cpp
    openrtx/src/ui/views/GpsView.cpp
    openrtx/src/ui/widgets/GpsReadout.cpp
    openrtx/src/ui/views/FmView.cpp
    openrtx/src/ui/views/RadioView.cpp
    openrtx/src/ui/views/M17View.cpp
    openrtx/src/ui/views/P25View.cpp
    openrtx/src/ui/views/DmrView.cpp
    openrtx/src/ui/views/IdSettingsView.cpp
    openrtx/src/ui/views/GpsSettingsView.cpp
    openrtx/src/ui/views/DefaultsView.cpp
    openrtx/src/ui/views/CodeplugView.cpp
    openrtx/src/ui/views/ChannelsView.cpp
    openrtx/src/ui/views/ContactsView.cpp
    openrtx/src/ui/views/BanksView.cpp
    openrtx/src/ui/views/MessagesView.cpp
    openrtx/src/ui/views/MessageDetailView.cpp
    openrtx/src/ui/views/MessageComposeView.cpp
    openrtx/src/ui/ui_strings.c

    subprojects/codec2/src/dump.c
    subprojects/codec2/src/lpc.c
    subprojects/codec2/src/nlp.c
    subprojects/codec2/src/phase.c
    subprojects/codec2/src/quantise.c
    subprojects/codec2/src/postfilter.c
    subprojects/codec2/src/codec2.c
    subprojects/codec2/src/codec2_fft.c
    subprojects/codec2/src/lsp.c
    subprojects/codec2/src/sine.c
    subprojects/codec2/src/interp.c
    subprojects/codec2/src/kiss_fft.c
    subprojects/codec2/src/kiss_fftr.c
    subprojects/codec2/src/newamp1.c
    subprojects/codec2/src/codebook.c
    subprojects/codec2/src/codebookd.c
    subprojects/codec2/src/pack.c
    subprojects/codec2/src/codebooknewamp1.c
    subprojects/codec2/src/codebooknewamp1_energy.c

    lib/minmea/minmea.c
)

# The FPUs of the supported targets are mostly single precision only. Without
# -fsingle-precision-constant the double literals are computed by the software
# floating point routines instead of the FPU, -Wdouble-promotion flags the
# remaining implicit float to double conversions.
target_compile_options(app
  PRIVATE
    -fsingle-precision-constant
    -Wdouble-promotion
)
