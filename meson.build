##
## OpenRTX - Modular Open Source Radio Firmware
##
project('OpenRTX', ['c', 'cpp'],
  version : '0.5.0',
  default_options : ['warning_level=3', 'b_staticpic=false'])

##
## Optional defines, common to all souces (e.g. to enable debugging)
##

openrtx_def = {}

##
## Firmware configuration parameters
##

#openrtx_def += {}


##
## ----------------- Platform-independent source files -------------------------
##

##
## OpenRTX core sources
##

openrtx_src = ['openrtx/src/core/state.c',
               'openrtx/src/core/threads.c',
               'openrtx/src/core/battery.c',
               'openrtx/src/core/volume.c',
               'openrtx/src/core/graphics.c',
               'openrtx/src/core/fonts/lv_font_bin.c',
               'openrtx/src/core/fontData.c',
               'openrtx/src/core/input.c',
               'openrtx/src/core/utils.c',
               'openrtx/src/core/heard.c',
               'openrtx/src/core/dstar_route.c',
               'openrtx/src/core/queue.c',
               'openrtx/src/core/chan.c',
               'openrtx/src/core/gps.c',
               'openrtx/src/core/dsp.cpp',
               'openrtx/src/core/cps.c',
               'openrtx/src/core/crc.c',
               'openrtx/src/core/datetime.c',
               'openrtx/src/core/openrtx.c',
               'openrtx/src/core/audio_codec.c',
               'openrtx/src/core/audio_stream.c',
               'openrtx/src/core/audio_path.cpp',
               'openrtx/src/core/data_conversion.c',
               'openrtx/src/core/memory_profiling.cpp',
               'openrtx/src/core/voicePrompts.c',
               'openrtx/src/core/voicePromptUtils.c',
               'openrtx/src/core/voicePromptData.S',
               'openrtx/src/core/rtttl.c',
               'openrtx/src/core/tones.c',
               'openrtx/src/core/call_session.c',
               'openrtx/src/core/nvmem_access.c',
               'openrtx/src/core/messages.c',
               'openrtx/src/core/data_slicer.c',
               'openrtx/src/core/rtxlink/FrameCodec.cpp',
               'openrtx/src/core/rtxlink/Link.cpp',
               'openrtx/src/core/vfo.c',
               'openrtx/src/core/settings.c',
               'openrtx/src/core/aprs_settings.c',
               'openrtx/src/rtx/rtx.cpp',
               'openrtx/src/rtx/TxTimeout.cpp',
               'openrtx/src/rtx/OpMode_FM.cpp',
               'openrtx/src/rtx/OpMode_M17.cpp',
               'openrtx/src/protocols/M17/DSP.cpp',
               'openrtx/src/protocols/M17/Golay.cpp',
               'openrtx/src/protocols/M17/MetaText.cpp',
               'openrtx/src/protocols/M17/Callsign.cpp',
               'openrtx/src/protocols/M17/Modulator.cpp',
               'openrtx/src/protocols/M17/Demodulator.cpp',
               'openrtx/src/protocols/M17/FrameEncoder.cpp',
               'openrtx/src/protocols/M17/FrameDecoder.cpp',
               'openrtx/src/protocols/M17/LinkSetupFrame.cpp',
               'openrtx/src/protocols/M17/PacketDeframer.cpp',
               'openrtx/src/protocols/M17/PacketFramer.cpp',
               'openrtx/src/protocols/M17/SmsPacket.cpp',
               'openrtx/src/protocols/M17/MessageSource.cpp',
               'openrtx/src/protocols/M17/IpFrame.cpp',
               'openrtx/src/protocols/M17/IpPacket.cpp',
               'openrtx/src/protocols/M17/JitterBuffer.cpp',
               'openrtx/src/protocols/M17/ReflectorClient.cpp']

# APRS: AX.25 addresses, the APRS formats and the digipeater's rules
aprs_src = ['openrtx/src/protocols/APRS/packet.c',
            'openrtx/src/protocols/APRS/symbols.c',
            'openrtx/src/protocols/APRS/digipeater.c']

# The APRS station: its settings, messages with acks and retries, the
# stations heard and the traffic log, the beacon (core/messages' source)
aprs_app_src = ['openrtx/src/core/aprs_station.c',
                'openrtx/src/core/aprs_msg.c',
                'openrtx/src/core/aprs_traffic.c',
                'openrtx/src/core/stations.c',
                'openrtx/src/core/beacon.c',
                'openrtx/src/core/aprs_beacon.c',
                'openrtx/src/core/aprs_qsy.c',
                'openrtx/src/protocols/M17/AprsPacket.c']

# The APRS operating mode and its channel access
aprs_rtx_src = ['openrtx/src/rtx/OpMode_APRS.cpp',
                'openrtx/src/core/csma.c']

# The AFSK1200 modem in software, for radios that demodulate the baseband;
# a radio whose coprocessor sends whole frames (interfaces/framemodem.h,
# CONFIG_FRAME_MODEM) needs none of it
aprs_modem_src = ['openrtx/src/protocols/APRS/Slicer.cpp',
                  'openrtx/src/protocols/APRS/FrameDecoder.cpp',
                  'openrtx/src/protocols/APRS/Demodulator.cpp',
                  'openrtx/src/protocols/APRS/FrameEncoder.cpp',
                  'openrtx/src/protocols/APRS/Modulator.cpp']

# M17 on a modem outside the MCU (interfaces/m17modem.h), for the targets
# defining CONFIG_M17_REMOTE_MODEM in place of the analog modem
m17_remote_src = ['openrtx/src/protocols/M17/RemoteDemodulator.cpp',
                  'openrtx/src/protocols/M17/RemoteModulator.cpp']

# The shared modem engine (protocols/modem): the physical layer the digital
# modes run on, for the targets building one of them
modem_src = ['openrtx/src/core/dsp_kernels.c',
             'openrtx/src/core/baseband_capture.c',
             'openrtx/src/protocols/modem/BasebandInput.cpp',
             'openrtx/src/protocols/modem/BasebandOutput.cpp',
             'openrtx/src/protocols/modem/ClockRecovery.cpp',
             'openrtx/src/protocols/modem/Correlator.cpp',
             'openrtx/src/protocols/modem/Demodulator.cpp',
             'openrtx/src/protocols/modem/GardnerTed.cpp',
             'openrtx/src/protocols/modem/Synchronizer.cpp',
             'openrtx/src/protocols/modem/SymbolSink.cpp']

# Block and convolutional codes of the digital modes, shared by them
fec_src = ['openrtx/src/core/golay.c',
           'openrtx/src/core/hamming.c']

# The vocoder interface (core/vocoder.h): one codec thread for the digital
# voice modes, whatever codec the mode and the target provide
vocoder_src = ['openrtx/src/core/vocoder.c',
               'openrtx/src/core/mic_frame.c']

##
## DMR (ETSI TS 102 361) sources: layers 2 and 3, and the operating mode
## on the burst-level baseband of interfaces/dmr.h, which a target provides
##
dmr_src = ['openrtx/src/core/dmr_debug.c',
           'openrtx/src/core/dmr_audio.c',
           'openrtx/src/rtx/OpMode_DMR.cpp',
           'openrtx/src/protocols/DMR/LinkControl.c',
           'openrtx/src/protocols/DMR/Csbk.c',
           'openrtx/src/protocols/DMR/CsbkControl.c',
           'openrtx/src/protocols/DMR/CsbkService.c',
           'openrtx/src/protocols/DMR/ChannelAccess.c',
           'openrtx/src/protocols/DMR/TalkerAlias.c',
           'openrtx/src/protocols/DMR/LcRotation.c',
           'openrtx/src/protocols/DMR/VoiceFrame.c',
           'openrtx/src/protocols/DMR/CallControl.c',
           'openrtx/src/protocols/DMR/Receiver.c',
           'openrtx/src/protocols/DMR/RepeaterSlot.c',
           'openrtx/src/protocols/DMR/VoiceSequence.c',
           'openrtx/src/protocols/DMR/DataHeader.c',
           'openrtx/src/protocols/DMR/DataPacket.c',
           'openrtx/src/protocols/DMR/IpDatagram.c',
           'openrtx/src/protocols/DMR/TextMessage.c',
           'openrtx/src/protocols/DMR/Location.c',
           'openrtx/src/protocols/DMR/Mnis.c',
           'openrtx/src/protocols/DMR/DataControl.c',
           'openrtx/src/protocols/DMR/MessageSource.c']

# The DMR baseband on a radio's symbol modem (interfaces/symbolmodem.h), its
# voice on the vocoder interface's AMBE+2 provider
dmr_symbols_src = ['platform/drivers/baseband/dmr_symbols.cpp',
                   'openrtx/src/core/dmr_codec_vocoder.c']

# The DMR layer 1 in software: the 4FSK modem, burst coding and FEC, under
# the TDMA timing of a software baseband (interfaces/dmr.h)
dmr_soft_src = ['openrtx/src/protocols/DMR/Bits.cpp',
                'openrtx/src/protocols/DMR/BlockCoding.cpp',
                'openrtx/src/protocols/DMR/BurstDecoder.cpp',
                'openrtx/src/protocols/DMR/BurstFields.cpp',
                'openrtx/src/protocols/DMR/Demodulator.cpp',
                'openrtx/src/protocols/DMR/Fec.cpp',
                'openrtx/src/protocols/DMR/Modulator.cpp',
                'openrtx/src/protocols/DMR/Trellis.cpp']

##
## P25 (TIA-102 Phase 1) sources
##

# Link control, low speed data and FEC (Golay, Hamming, Reed-Solomon)
p25_src_com = ['openrtx/src/protocols/P25/AMBEFEC.cpp',
               'openrtx/src/protocols/P25/RS241213.cpp',
               'openrtx/src/protocols/P25/ReedSolomon.cpp',
               'openrtx/src/protocols/P25/P25Utils.cpp',
               'openrtx/src/protocols/P25/P25LowSpeedData.cpp',
               'openrtx/src/protocols/P25/P25Data.cpp',
               'openrtx/src/protocols/P25/P25_Audio.cpp',
               'openrtx/src/protocols/P25/Hamming.cpp',
               'openrtx/src/protocols/P25/Golay24128.cpp',
               'openrtx/src/protocols/P25/ImbeConcealment.cpp',
               'openrtx/src/protocols/P25/PduHeader.cpp',
               'openrtx/src/protocols/P25/DataTrellis.cpp',
               'openrtx/src/protocols/P25/PacketFramer.cpp',
               'openrtx/src/protocols/P25/PacketDeframer.cpp',
               'openrtx/src/protocols/P25/SmsPacket.cpp',
               'openrtx/src/protocols/P25/MessageSource.cpp',
               'openrtx/src/protocols/P25/InboundStatus.cpp',
               'openrtx/src/protocols/P25/Tsbk.cpp',
               'openrtx/src/protocols/P25/ChannelPlan.cpp',
               'openrtx/src/protocols/P25/TrunkTracker.cpp',
               'openrtx/src/protocols/P25/LinkControl.cpp']

# Operating mode
p25_src = ['openrtx/src/rtx/OpMode_P25.cpp',
           'openrtx/src/rtx/P25Squelch.cpp']

# C4FM modem
p25_modem_src = ['openrtx/src/protocols/P25/modem/Modulator.cpp',
                 'openrtx/src/protocols/P25/modem/Demodulator.cpp',
                 'openrtx/src/protocols/P25/modem/Nid.cpp',
                 'openrtx/src/protocols/P25/modem/Trellis.cpp',
                 'openrtx/src/protocols/P25/modem/DataUnit.cpp']

# IMBE vocoder provider, on the imbe_vocoder subproject: VOCODER_IMBE
p25_imbe_src = ['openrtx/src/protocols/P25/modem/Vocoder.cpp']
p25_imbe_def = {'CONFIG_VOCODER_IMBE': 'p25_vocoder_imbe'}

##
## D-STAR protocol sources, layers 1 to 3
##
dstar_src = ['openrtx/src/protocols/DSTAR/Header.cpp',
             'openrtx/src/protocols/DSTAR/SlowDataEncoder.cpp',
             'openrtx/src/protocols/DSTAR/SlowDataDecoder.cpp',
             'openrtx/src/protocols/DSTAR/HeaderFec.cpp',
             'openrtx/src/protocols/DSTAR/FrameEncoder.cpp',
             'openrtx/src/protocols/DSTAR/FrameDecoder.cpp',
             'openrtx/src/protocols/DSTAR/VoiceFrame.cpp',
             'openrtx/src/protocols/DSTAR/VoiceGate.cpp']

# GMSK modem, on the shared modem engine
dstar_modem_src = ['openrtx/src/protocols/DSTAR/Modulator.cpp',
                   'openrtx/src/protocols/DSTAR/Demodulator.cpp']

# Operating mode, on the targets with D-STAR
dstar_rtx_src = ['openrtx/src/rtx/OpMode_DSTAR.cpp']

# Voice receive, on the targets with D-STAR and the processor for the AMBE
# decoder of the mbelib_fx subproject
dstar_voice_src = ['openrtx/src/core/vocoder_dstar.c']
dstar_voice_def = {'CONFIG_DSTAR_VOICE': '',
                   'CONFIG_VOCODER_AMBE_DSTAR': 'dstar_vocoder_ambe'}

# Voice transmit, on top of voice receive: the AMBE encoder
dstar_voice_tx_def = {'CONFIG_DSTAR_VOICE_TX': ''}

openrtx_inc = ['openrtx/include', 'platform', 'openrtx/src/ui']

##
## OpenRTX UI sources
##
## The widget toolkit UI, shared by every target. ui_strings.c holds the
## currentLanguage table the voice prompts read too.
##

ui_src = ['openrtx/src/ui/app/ui_shim.cpp',
          'openrtx/src/ui/base/Object.cpp',
          'openrtx/src/ui/base/Screen.cpp',
          'openrtx/src/ui/base/Event.cpp',
          'openrtx/src/ui/base/Gesture.cpp',
          'openrtx/src/ui/base/UiText.cpp',
          'openrtx/src/ui/base/UiFormat.cpp',
          'openrtx/src/ui/views/View.cpp',
          'openrtx/src/ui/views/SettingsListView.cpp',
          'openrtx/src/ui/app/Navigator.cpp',
          'openrtx/src/ui/views/UiMemory.cpp',
          'openrtx/src/ui/style/Theme.cpp',
          'openrtx/src/ui/render/DrawCtx.cpp',
          'openrtx/src/ui/layout/Flex.cpp',
          'openrtx/src/ui/widgets/Label.cpp',
          'openrtx/src/ui/widgets/TextRow.cpp',
          'openrtx/src/ui/widgets/SettingRow.cpp',
          'openrtx/src/ui/widgets/List.cpp',
          'openrtx/src/ui/widgets/Scratch.cpp',
          'openrtx/src/ui/widgets/BatteryIcon.cpp',
          'openrtx/src/ui/widgets/TopBar.cpp',
          'openrtx/src/ui/widgets/BarRow.cpp',
          'openrtx/src/ui/widgets/FreqHero.cpp',
          'openrtx/src/ui/widgets/Tuner.cpp',
          'openrtx/src/ui/widgets/Compass.cpp',
          'openrtx/src/ui/widgets/TextInput.cpp',
          'openrtx/src/ui/widgets/TextBlock.cpp',
          'openrtx/src/ui/app/ViewSlot.cpp',
          'openrtx/src/ui/views/TunerView.cpp',
          'openrtx/src/ui/views/VolumeOverlayView.cpp',
          'openrtx/src/ui/views/VolumeHud.cpp',
          'openrtx/src/ui/views/LowBatteryScreen.cpp',
          'openrtx/src/ui/views/TextInputView.cpp',
          'openrtx/src/ui/views/PickerView.cpp',
          'openrtx/src/ui/widgets/PickerGrid.cpp',
          'openrtx/src/ui/views/MacroView.cpp',
          'openrtx/src/ui/widgets/MacroTiles.cpp',
          'openrtx/src/ui/views/MenuView.cpp',
          'openrtx/src/ui/views/InfoView.cpp',
          'openrtx/src/ui/widgets/InfoTable.cpp',
          'openrtx/src/ui/views/AboutView.cpp',
          'openrtx/src/ui/views/DisplayView.cpp',
          'openrtx/src/ui/views/TimeDateView.cpp',
          'openrtx/src/ui/views/ChecklistView.cpp',
          'openrtx/src/ui/views/GpsView.cpp',
          'openrtx/src/ui/widgets/GpsReadout.cpp',
          'openrtx/src/ui/views/FmView.cpp',
          'openrtx/src/ui/views/RadioView.cpp',
          'openrtx/src/ui/views/M17View.cpp',
          'openrtx/src/ui/views/IdSettingsView.cpp',
          'openrtx/src/ui/views/DmrView.cpp',
          'openrtx/src/ui/views/P25View.cpp',
          'openrtx/src/ui/views/DstarView.cpp',
          'openrtx/src/ui/views/HeardView.cpp',
          'openrtx/src/ui/views/AprsView.cpp',
          'openrtx/src/ui/views/AprsSettingsView.cpp',
          'openrtx/src/ui/views/StationsView.cpp',
          'openrtx/src/ui/views/StationDetailView.cpp',
          'openrtx/src/ui/views/TxTarget.cpp',
          'openrtx/src/ui/views/GpsSettingsView.cpp',
          'openrtx/src/ui/views/DefaultsView.cpp',
          'openrtx/src/ui/views/LoaderView.cpp',
          'openrtx/src/ui/views/CodeplugView.cpp',
          'openrtx/src/ui/views/ChannelsView.cpp',
          'openrtx/src/ui/views/ContactsView.cpp',
          'openrtx/src/ui/views/BanksView.cpp',
          'openrtx/src/ui/views/MessagesView.cpp',
          'openrtx/src/ui/views/MessageDetailView.cpp',
          'openrtx/src/ui/views/MessageComposeView.cpp',
          'openrtx/src/ui/ui_strings.c']

##
## Selection of main entrypoint
##
if get_option('test') != ''
  main_src     = 'tests/platform/'+get_option('test')+'.c'
  openrtx_def += {'RUNNING_TESTSUITE' : ''}
else
  main_src     = 'openrtx/src/main.c'
endif

##
## External libraries
##

# minmea, a lightweight GPS NMEA 0183 parser library
openrtx_src += ['lib/minmea/minmea.c']
openrtx_inc += ['lib/minmea/include']

# QDEC, a very simple, header only, quadrature decoding library
openrtx_inc += ['lib/qdec/include']

# CODEC2, open source speech codec, compile from source on embedded
# Always download the subproject — the Zephyr/CMake build needs the source
# files at subprojects/codec2/src/*.c regardless of which library is used
# for linking. For native builds, prefer system libraries (pkg-config or
# find_library) so homebrew, Nix, and distro packages work. For cross
# builds (embedded), use the subproject build.
codec2_proj = subproject('codec2')
if not meson.is_cross_build()
  # Try pkg-config first (homebrew, Nix, and other pkg-config-based installs)
  codec2_dep = dependency('codec2', method: 'pkg-config', required: false)
  if not codec2_dep.found()
    # Fall back to compiler's built-in library search (libcodec2-dev on Debian/Ubuntu)
    cpp        = meson.get_compiler('cpp')
    codec2_dep = cpp.find_library('codec2', required: false)
  endif
  if not codec2_dep.found()
    codec2_dep = codec2_proj.get_variable('codec2_dep')
  endif
else
  codec2_dep = codec2_proj.get_variable('codec2_dep')
endif

# IMBE vocoder for P25, fetched and built as a subproject like codec2
imbe_vocoder_proj = subproject('imbe_vocoder')
imbe_vocoder_dep  = imbe_vocoder_proj.get_variable('imbe_vocoder_dep')

# mbelib-fx, the AMBE 3600x2400 vocoder of D-STAR voice, a subproject like
# codec2, built by the overlay in subprojects/packagefiles/mbelib_fx. Meson
# applies the overlay only when it fetches the subproject: a directory
# fetched with an older overlay must be fetched again.
mbelib_fx_proj = subproject('mbelib_fx')
mbelib_fx_dep  = mbelib_fx_proj.get_variable('mbelib_fx_dep')
if mbelib_fx_proj.get_variable('mbelib_fx_overlay', 1) < 2
    error('subprojects/mbelib_fx was fetched with an older overlay and '
          + 'does not build the AMBE encoder. Run '
          + '"meson subprojects update --reset mbelib_fx" (or delete '
          + 'subprojects/mbelib_fx), then reconfigure.')
endif

# Catch2, C++ testing framework (only for native/linux builds)
if not meson.is_cross_build()
  catch2_dep = dependency('catch2-with-main', fallback: ['catch2', 'catch2_with_main_dep'])
else
  catch2_dep = disabler()
endif

# XPowersLib, library for x-powers power management series
xpowerslib_proj = subproject('XPowersLib')

##
## core/peer: OpenRTX on several processors of one radio, carried by
## rtxlink. Built only by the targets and tests running it; a target takes
## the radio role with CONFIG_PEER_RADIO or a UI's with CONFIG_PEER_UI.
## nanopb encodes its messages.
##
nanopb_proj = subproject('nanopb')
peer_core_src = ['openrtx/src/core/peer/peer.pb.c',
                 'openrtx/src/core/peer/Groups.cpp',
                 'openrtx/src/core/peer/Outbox.cpp',
                 'openrtx/src/core/peer/Node.cpp',
                 'openrtx/src/core/peer/RadioNode.cpp',
                 'openrtx/src/core/peer/UiNode.cpp',
                 'openrtx/src/core/peer/Packets.cpp',
                 'openrtx/src/core/peer/cps_records.c',
                 'openrtx/src/core/peer/call_info.c']
peer_core_src += nanopb_proj.get_variable('nanopb_src')
peer_src = peer_core_src + ['openrtx/src/core/peer/peer.cpp']
# A UI also runs its rtx stage and its storage through the radio
peer_ui_src = ['openrtx/src/core/peer/rtx_peer.cpp',
               'openrtx/src/core/peer/peer_storage.c']
peer_inc = ['openrtx/src/core/peer', nanopb_proj.get_variable('nanopb_inc')]
peer_def = nanopb_proj.get_variable('nanopb_def')
peer_args = []
foreach k, v : peer_def
  peer_args += '-D@0@'.format(k)
endforeach

##
## RTOS
##
subdir('lib/miosix-kernel')

##
## Current git commit or tag, unless a fixed one is given for test builds
##
git_version = get_option('test_version')
if git_version == ''
  r = run_command('git', 'describe', '--tags', '--dirty', '--always',
                  check : false)
  git_version = r.stdout().strip()
endif
openrtx_def += {'GIT_VERSION': '"'+git_version+'"'}

##
## --------------------- Family-dependent source files -------------------------
##

##
## TYT MDx family
##

mdx_src = ['platform/drivers/NVM/W25Qx.c',
           'platform/drivers/NVM/nvmem_settings_MDx.c',
           'platform/drivers/NVM/nvmem_MDx.c',
           'platform/drivers/NVM/eeep.c',
           'platform/drivers/audio/audio_MDx.cpp',
           'platform/drivers/baseband/HR_Cx000.cpp',
           'platform/drivers/baseband/HR_C6000.cpp',
           'platform/drivers/tones/toneGenerator_MDx.cpp',
           'platform/drivers/SPI/spi_custom.c',
           'platform/drivers/SPI/spi_bitbang.c']

##
## GDx family: Radioddity GD-77 and Baofeng DM-1801
##

gdx_src = ['platform/targets/GDx/platform.c',
           'platform/targets/GDx/hwconfig.c',
           'platform/drivers/NVM/W25Qx.c',
           'platform/drivers/NVM/AT24Cx_GDx.c',
           'platform/drivers/NVM/nvmem_GDx.c',
           'platform/drivers/CPS/cps_io_native_GDx.c',
           'platform/drivers/ADC/ADC0_GDx.c',
           'platform/drivers/backlight/backlight_GDx.c',
           'platform/drivers/baseband/radio_GDx.cpp',
           'platform/drivers/baseband/HR_Cx000.cpp',
           'platform/drivers/baseband/HR_C6000.cpp',
           'platform/drivers/baseband/AT1846S_GDx.cpp',
           'platform/drivers/baseband/HR_C6000_GDx.cpp',
           'platform/drivers/display/UC1701_GDx.c',
           'platform/drivers/keyboard/keyboard_GDx.c',
           'platform/drivers/audio/audio_GDx.c',
           'platform/drivers/SPI/spi_custom.c',
           'platform/drivers/SPI/spi_bitbang.c',
           'platform/drivers/SPI/spi_mk22.c']

gdx_inc = ['platform/targets/GDx']

##
## --------------------- MCU-dependent source files ----------------------------
##

##
## STM32F405
##

stm32f405_src = ['platform/mcu/STM32F4xx/boot/startup.cpp',
                 'platform/mcu/STM32F4xx/boot/bsp.cpp',
                 'platform/mcu/STM32F4xx/boot/libc_integration.cpp',
                 'platform/mcu/STM32F4xx/drivers/usb/usb_bsp.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usb_core.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usb_dcd.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usb_dcd_int.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usbd_desc.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usbd_core.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usbd_ioreq.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usbd_req.c',
                 'platform/mcu/STM32F4xx/drivers/usb/usbd_usr.c',
                 'platform/mcu/STM32F4xx/drivers/usb_vcom.c',
                 'platform/mcu/STM32F4xx/drivers/delays.cpp',
                 'platform/mcu/STM32F4xx/drivers/rtc.c',
                 'platform/mcu/STM32F4xx/drivers/USART3.cpp',
                 'platform/mcu/STM32F4xx/drivers/flash.c',
                 'platform/mcu/STM32F4xx/drivers/rng.c',
                 'platform/mcu/STM32F4xx/drivers/rcc.c',
                 'platform/mcu/STM32F4xx/drivers/i2c_stm32.c',
                 'platform/drivers/ADC/adc_stm32f4.c',
                 'platform/drivers/SPI/spi_stm32f4.c',
                 'platform/drivers/GPIO/gpio_stm32.c',
                 'platform/drivers/NVM/flash_stm32f4.c',
                 'platform/drivers/audio/stm32_dac.cpp',
                 'platform/drivers/audio/stm32_adc.cpp',
                 'platform/drivers/audio/stm32_pwm.cpp',
                 'platform/drivers/keyboard/cap1206.c',
                 'platform/mcu/CMSIS/Device/ST/STM32F4xx/Source/system_stm32f4xx.c']

stm32f405_inc = ['platform/mcu/CMSIS/Include',
                 'platform/mcu/CMSIS/Device/ST/STM32F4xx/Include',
                 'platform/mcu/STM32F4xx',
                 'platform/mcu/STM32F4xx/drivers',
                 'platform/mcu/STM32F4xx/drivers/usb']

stm32f405_def = {'STM32F405xx': '', 'HSE_VALUE':'8000000'}

stm32f405_src += miosix_cm4f_src
stm32f405_inc += miosix_cm4f_inc
stm32f405_def += miosix_cm4f_def

##
## MK22FN512
##

mk22fn512_src = ['platform/mcu/MK22FN512xxx12/boot/startup.cpp',
                 'platform/mcu/MK22FN512xxx12/boot/bsp.cpp',
                 'platform/mcu/MK22FN512xxx12/boot/libc_integration.cpp',
                 'platform/mcu/MK22FN512xxx12/drivers/delays.cpp',
                 'platform/mcu/MK22FN512xxx12/drivers/I2C0.c',
                 'platform/mcu/MK22FN512xxx12/drivers/rng.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_device_cdc_acm.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_device_ch9.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_device_dci.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_device_descriptor.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_device_khci.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb/usb_osa_bm.c',
                 'platform/mcu/MK22FN512xxx12/drivers/usb_vcom.c',
                 'platform/drivers/SPI/spi_mk22.c',
                 'platform/drivers/GPIO/gpio_mk22.c',
                 'platform/mcu/CMSIS/Device/NXP/MK22FN512xxx12/Source/system_MK22F51212.c']

mk22fn512_inc = ['platform/mcu/CMSIS/Include',
                 'platform/mcu/CMSIS/Device/NXP/MK22FN512xxx12/Include',
                 'platform/mcu/MK22FN512xxx12',
                 'platform/mcu/MK22FN512xxx12/drivers']

mk22fn512_def = {'MK22FN512xx': ''}

mk22fn512_src += miosix_cm4f_src
mk22fn512_inc += miosix_cm4f_inc
mk22fn512_def += miosix_cm4f_def

##
## STM32H743
##

stm32h743_src = ['platform/mcu/STM32H7xx/boot/startup.cpp',
                 'platform/mcu/STM32H7xx/boot/bsp.cpp',
                 'platform/mcu/STM32H7xx/boot/libc_integration.cpp',
                 'platform/mcu/STM32H7xx/drivers/rcc.cpp',
                 'platform/mcu/STM32H7xx/drivers/delays.cpp',
                 'platform/drivers/GPIO/gpio_stm32.c',
                 'platform/drivers/ADC/adc_stm32h7.c',
                 'platform/drivers/SPI/spi_stm32h7.c',
                 'platform/drivers/GPS/gps_stm32.cpp',
                 'platform/drivers/GPS/nmea_rbuf.c',
                 'platform/drivers/NVM/flash_stm32h7.c',
                 'platform/drivers/audio/stm32_dac.cpp',
                 'platform/drivers/audio/stm32_adc.cpp',
                 'platform/mcu/CMSIS/Device/ST/STM32H7xx/Source/system_stm32h7xx.c']

stm32h743_inc = ['platform/mcu/CMSIS/Include',
                 'platform/mcu/CMSIS/Device/ST/STM32H7xx/Include',
                 'platform/mcu/STM32H7xx',
                 'platform/mcu/STM32H7xx/drivers']

stm32h743_def = {'STM32H743xx': '', 'HSE_VALUE':'25000000'}

stm32h743_src += miosix_cm7_src
stm32h743_inc += miosix_cm7_inc
stm32h743_def += miosix_cm7_def

##
## AT32F423
##

at32f423_src = ['platform/mcu/AT32F423/boot/startup.cpp',
                'platform/mcu/AT32F423/boot/bsp.cpp',
                'platform/mcu/AT32F423/boot/libc_integration.cpp',
                'platform/mcu/AT32F423/drivers/delays.cpp',
                'platform/mcu/AT32F423/drivers/USART6.cpp',
                'platform/drivers/ADC/adc_at32.c',
                'platform/drivers/GPIO/gpio_at32f423.c',
                'platform/mcu/CMSIS/Device/Artery/AT32F423/Source/system_at32f423.c']

at32f423_inc = ['platform/mcu/AT32F423',
                'platform/mcu/AT32F423/drivers',
                'platform/mcu/CMSIS/Include',
                'platform/mcu/CMSIS/Device/Artery/AT32F423/Include']

at32f423_def = {'AT32F423CCT7':'', 'AT32F423xx':''}

at32f423_src += miosix_cm4f_src
at32f423_inc += miosix_cm4f_inc
at32f423_def += miosix_cm4f_def

##
## Renesas RX610 (RXv1, big-endian data)
##

rx610_src = ['platform/mcu/RX610/boot/libc_integration.cpp',
             'platform/mcu/RX610/drivers/delays.cpp',
             'platform/mcu/RX610/drivers/sci_rx610.c',
             'platform/mcu/RX610/drivers/adc_rx610.c',
             'platform/mcu/RX610/drivers/dac_rx610.c']

rx610_inc = ['platform/mcu/RX610',
             'platform/mcu/RX610/drivers']

rx610_def = {}

rx610_src += miosix_rx610_src
rx610_inc += miosix_rx610_inc
rx610_def += miosix_rx610_def

##
## STM32F101xF/G (XL density, no USB)
##

stm32f101_src = ['platform/mcu/STM32F1xx/boot/startup.cpp',
                 'platform/mcu/STM32F1xx/boot/bsp.cpp',
                 'platform/mcu/STM32F1xx/boot/libc_integration.cpp',
                 'platform/mcu/STM32F1xx/boot/system_stm32f1xx.c',
                 'platform/mcu/STM32F1xx/drivers/delays.cpp',
                 'platform/mcu/STM32F1xx/drivers/USART3.cpp',
                 'platform/drivers/GPIO/gpio_stm32f1.c']

stm32f101_inc = ['platform/mcu/CMSIS/Include',
                 'platform/mcu/CMSIS/Device/ST/STM32F1xx/Include',
                 'platform/mcu/STM32F1xx',
                 'platform/mcu/STM32F1xx/drivers']

stm32f101_def = {'STM32F101xG': ''}

stm32f101_src += miosix_cm3_src
stm32f101_inc += miosix_cm3_inc
stm32f101_def += miosix_cm3_def

##
## ----------------------- Platform specializations ----------------------------
##

##
## Linux
##
linux_src = ['platform/targets/linux/emulator/emulator.c',
             'platform/targets/linux/emulator/sdl_engine.c',
             'platform/drivers/display/display_libSDL.c',
             'platform/drivers/keyboard/keyboard_linux.c',
             'platform/drivers/keyboard/text_keyboard_linux.c',
             'platform/drivers/touch/touch_linux.c',
             'platform/drivers/NVM/nvmem_linux.c',
             'platform/drivers/GPS/gps_linux.c',
             'platform/mcu/x86_64/drivers/delays.c',
             'platform/mcu/x86_64/drivers/rng.cpp',
             'platform/drivers/baseband/radio_linux.cpp',
             'platform/drivers/baseband/reflector_linux.c',
             'platform/drivers/audio/audio_linux.c',
             'platform/drivers/audio/file_source.c',
             'platform/drivers/audio/audio_sdl.cpp',
             'platform/targets/linux/platform.c',
             'platform/drivers/tones/toneGenerator_sdl.cpp',
             'platform/drivers/CPS/cps_io_libc.c',
             'platform/drivers/NVM/posix_file.c']

linux_inc = ['platform/targets/linux',
             'platform/targets/linux/emulator',
             'platform/drivers/audio',
             'platform/drivers/tones']

linux_def = {'PLATFORM_LINUX': '', 'VP_USE_FILESYSTEM':''}

sdl_dep     = dependency('SDL2',     required: false)
threads_dep = dependency('threads',  required: false)
linux_src  += openrtx_src + fec_src + modem_src + vocoder_src
linux_src  += p25_src + p25_src_com + p25_modem_src + p25_imbe_src
linux_src  += dstar_src + dstar_modem_src + dstar_rtx_src + dstar_voice_src
linux_src  += dmr_src + ['platform/drivers/baseband/dmr_linux.c']
linux_src  += aprs_src + aprs_modem_src + aprs_rtx_src + aprs_app_src
linux_src  += ['openrtx/src/core/packet_engine.c', 'openrtx/src/core/slip.c']
linux_inc  += openrtx_inc
linux_def  += openrtx_def + {'CONFIG_P25': ''} + p25_imbe_def
linux_def  += dstar_voice_def + dstar_voice_tx_def
linux_def  += {'sniprintf':'snprintf', 'vsniprintf':'vsnprintf'}

#
# 160x128 colour and 128x64 monochrome emulators, with GPS, RTC, arrows and
# 0-9 keys
#
linux_default_src = linux_src + ui_src
linux_default_def = linux_def + {'CONFIG_SCREEN_WIDTH': '160', 'CONFIG_SCREEN_HEIGHT': '128', 'CONFIG_PIX_FMT_RGB565': '',
                                 'CONFIG_GPS': '', 'CONFIG_RTC': '', 'CONFIG_KBD_HAS_ARROWS': '', 'CONFIG_KBD_HAS_NUMERIC': ''}
# Draw in bands as the colour radios do, to test that mode on the emulator
if get_option('gfx_band_rows') > 0
  linux_default_def += {'CONFIG_GFX_BAND_ROWS': get_option('gfx_band_rows').to_string()}
endif
linux_small_def   = linux_def + {'CONFIG_SCREEN_WIDTH': '128', 'CONFIG_SCREEN_HEIGHT': '64', 'CONFIG_PIX_FMT_BW': '',
                                 'CONFIG_GPS': '', 'CONFIG_RTC': '', 'CONFIG_KBD_HAS_ARROWS': '', 'CONFIG_KBD_HAS_NUMERIC': ''}

#
# MD-UV3x0 emulator: 160x128 colour, GPS, RTC and 0-9 keys but no LEFT/RIGHT,
# the keypad of most radios
#
linux_uv3x0_def   = linux_def + {'CONFIG_SCREEN_WIDTH': '160', 'CONFIG_SCREEN_HEIGHT': '128', 'CONFIG_PIX_FMT_RGB565': '',
                                 'CONFIG_GPS': '', 'CONFIG_RTC': '', 'CONFIG_KBD_HAS_NUMERIC': ''}

#
# Module17 emulator: 128x64 monochrome, no GPS, RTC or 0-9 keys
#
linux_mod17_src = linux_src + ui_src
linux_mod17_def = linux_def + {'CONFIG_SCREEN_WIDTH': '128', 'CONFIG_SCREEN_HEIGHT': '64', 'CONFIG_PIX_FMT_BW': '',
                               'CONFIG_KBD_HAS_ARROWS': ''}

#
# RT-950 Pro emulator: 240x320 portrait colour, GPS, RTC, arrows, 0-9 keys and
# three tuners. It draws in bands of 8 rows as the radio does: 3840 bytes of
# RAM instead of the 150 KB of a framebuffer.
#
linux_rt950pro_def = linux_def + {'CONFIG_SCREEN_WIDTH': '240', 'CONFIG_SCREEN_HEIGHT': '320', 'CONFIG_PIX_FMT_RGB565': '',
                                  'CONFIG_GFX_BAND_ROWS': '8', 'CONFIG_UI_TUNERS': '3',
                                  'CONFIG_GPS': '', 'CONFIG_RTC': '', 'CONFIG_KBD_HAS_ARROWS': '', 'CONFIG_KBD_HAS_NUMERIC': ''}

#
# Touch screen emulator: 240x320 portrait colour, GPS, RTC, arrows and 0-9
# keys. The Android build is this one.
#
linux_touch_def = linux_def + {'CONFIG_SCREEN_WIDTH': '640', 'CONFIG_SCREEN_HEIGHT': '640', 'CONFIG_SCREEN_RESIZABLE': '',
                               'CONFIG_PIX_FMT_RGB565': '',
                               'CONFIG_GPS': '', 'CONFIG_RTC': '', 'CONFIG_KBD_HAS_ARROWS': '', 'CONFIG_KBD_HAS_NUMERIC': '',
                               'CONFIG_TOUCH': '', 'CONFIG_TEXT_KEYBOARD': ''}

linux_c_args   = ['-ffunction-sections', '-fdata-sections', '-std=gnu17']
linux_cpp_args = ['-ffunction-sections', '-fdata-sections', '-std=c++14']
linux_l_args   = ['-lm', '-lreadline']

# MacOS Clang linker uses -deadstrip instead of --gc-sections
if build_machine.system() == 'darwin'
  linux_l_args += '-Wl,-dead_strip'
else
  linux_l_args += '-Wl,--gc-sections'
endif

# Add AddressSanitizer if required
if get_option('asan')
  linux_c_args   += '-fsanitize=address'
  linux_cpp_args += '-fsanitize=address'
  linux_l_args   += '-fsanitize=address'
endif

# Add Undefined Behaviour Sanitizer if required
if get_option('ubsan')
  linux_c_args   += '-fsanitize=undefined'
  linux_cpp_args += '-fsanitize=undefined'
  linux_l_args   += '-fsanitize=undefined'
endif


##
## TYT MD-3x0 family
##
md3x0_src = ['platform/drivers/CPS/cps_io_native_MD3x0.c',
             'platform/drivers/baseband/SKY72310.c',
             'platform/drivers/baseband/radio_MD3x0.cpp',
             'platform/drivers/baseband/HR_C5000_MDx.cpp',
             'platform/drivers/keyboard/keyboard_MD3x.c',
             'platform/drivers/display/HX8353_MD3x.cpp',
             'platform/drivers/backlight/backlight_MDx.c',
             'platform/drivers/GPS/gps_stm32.cpp',
             'platform/drivers/GPS/nmea_rbuf.c',
             'platform/targets/MD-3x0/platform.c',
             'platform/targets/MD-3x0/hwconfig.c']

md3x0_inc = ['platform/targets/MD-3x0']
md3x0_def = {'PLATFORM_MD3x0': '', 'timegm': 'mktime'}

md3x0_src += openrtx_src + stm32f405_src + ui_src + mdx_src
md3x0_inc += openrtx_inc + stm32f405_inc
md3x0_def += openrtx_def + stm32f405_def

##
## TYT MD-UV380
##
mduv3x0_src = ['platform/drivers/CPS/cps_io_native_MDUV3x0.c',
               'platform/targets/MD-UV3x0/platform.c',
               'platform/targets/MD-UV3x0/hwconfig.c',
               'platform/drivers/GPS/gps_stm32.cpp',
               'platform/drivers/GPS/nmea_rbuf.c',
               'platform/drivers/keyboard/keyboard_MD3x.c',
               'platform/drivers/display/HX8353_MD3x.cpp',
               'platform/drivers/backlight/backlight_MDx.c',
               'platform/drivers/chSelector/chSelector_UV3x0.c',
               'platform/drivers/audio/Cx000_dac.cpp',
               'platform/drivers/baseband/radio_UV3x0.cpp',
               'platform/drivers/baseband/AT1846S_UV3x0.cpp',
               'platform/drivers/baseband/HR_C6000_UV3x0.cpp']

mduv3x0_inc = ['platform/targets/MD-UV3x0']
mduv3x0_def =  {'PLATFORM_MDUV3x0': '', 'timegm': 'mktime'}

mduv3x0_src += openrtx_src + stm32f405_src + ui_src + mdx_src
mduv3x0_inc += openrtx_inc + stm32f405_inc
mduv3x0_def += openrtx_def + stm32f405_def

##
## TYT MD-9600
##
md9600_src = ['platform/targets/MD-9600/platform.c',
              'platform/targets/MD-9600/hwconfig.c',
              'platform/drivers/GPS/gps_stm32.cpp',
              'platform/drivers/GPS/nmea_rbuf.c',
              'platform/drivers/display/ST7567_MD9600.c',
              'platform/drivers/keyboard/keyboard_MD9600.c',
              'platform/drivers/backlight/backlight_MDx.c',
              'platform/drivers/chSelector/chSelector_MD9600.c',
              'platform/drivers/baseband/radio_MD9600.cpp',
              'platform/drivers/CPS/cps_io_native_MD9600.c']

md9600_inc = ['platform/targets/MD-9600']
md9600_def = {'PLATFORM_MD9600': ''}

md9600_src += openrtx_src + stm32f405_src + ui_src + mdx_src
md9600_inc += openrtx_inc + stm32f405_inc
md9600_def += openrtx_def + stm32f405_def

##
## Icom ID-5100 controller head
##
## The head is core/peer's UI: it runs the OpenRTX UI on a mirror of the
## state, which the main unit masters over USART3, and keeps its settings and
## the codeplug on the main unit. The rtx stage (openrtx/src/rtx) and the M17
## protocol stack therefore stay out of this build.
##
id5100_head_src = ['platform/targets/ID5100_head/platform.c',
                   'platform/targets/ID5100_head/icom_loader.c',
                   'platform/targets/ID5100_head/hwconfig.c',
                   'platform/drivers/display/display_ID5100.c',
                   'platform/drivers/display/id5100_lcd.c',
                   'platform/drivers/backlight/backlight_ID5100.c',
                   'platform/drivers/keyboard/keyboard_ID5100.cpp',
                   'platform/drivers/touch/touch_ID5100.c',
                   'platform/drivers/GPS/gps_ID5100.cpp',
                   'platform/drivers/GPS/nmea_rbuf.c',
                   'platform/drivers/ADC/adc_stm32f1.c',
                   'platform/drivers/stubs/audio_stub.c',
                   'platform/drivers/chardev/chardev_stm32f1.c']
id5100_head_src += peer_src + peer_ui_src

# The head's codec forwards the voice prompts' frames to the main
# (codec_link.c): it decodes nothing itself
foreach f : openrtx_src
  if not (f.startswith('openrtx/src/rtx/') or
          f.startswith('openrtx/src/protocols/M17/') or
          f == 'openrtx/src/core/audio_codec.c')
    id5100_head_src += f
  endif
endforeach
id5100_head_src += ['platform/targets/ID5100_head/codec_link.c']
# The APRS station runs here, on the main's packet mode (core/peer's packet
# port): the inbox, the stations heard, the beacon from the head's GPS
id5100_head_src += aprs_src + aprs_app_src + ['openrtx/src/core/peer/aprs_peer.c']

id5100_head_inc = ['platform/targets/ID5100_head',
                   'platform/targets/ID5100_main',
                   'platform/drivers/display',
                   'platform/drivers/chardev'] + peer_inc
id5100_head_def = {'PLATFORM_ID5100_HEAD': '', 'CONFIG_PEER_UI': '',
                    'CONFIG_UI_TUNERS': '2',
                   'CONFIG_PEER_LINKS': '1'} + peer_def
# The stock clock: the 9.8304MHz crystal (X1), PLL x2 -> 19.6608MHz
id5100_head_def += {'HSE_VALUE': '9830400', 'CONFIG_STM32F1_PLL_MUL': '2'}
if get_option('id5100_debug')
  id5100_head_def += {'CONFIG_ID5100_DEBUG': '', 'CONFIG_UI_STATS': ''}
  id5100_head_src += ['platform/targets/ID5100_head/ui_stats.c']
endif

id5100_head_src += stm32f101_src + ui_src
id5100_head_inc += openrtx_inc + stm32f101_inc
id5100_head_def += openrtx_def + stm32f101_def

##
## Icom ID-5100 main unit (Renesas RX610)
##
## The radio half, core/peer's radio: it masters the state, runs the rtx
## stage (FM) with the radio and RTC drivers, and keeps the settings and the
## codeplug in the EEPROM, which the head reaches through core/peer. No UI:
## it lives on the head. Build with
## cross_rx610.txt; -Did5100_stock_image=<stock MAIN image> also produces the
## 1 MB image with Icom's boot block (never committed).
##
id5100_main_src = ['platform/targets/ID5100_main/startup.S',
                   'platform/targets/ID5100_main/bsp.cpp',
                   'platform/targets/ID5100_main/hwconfig.cpp',
                   'platform/targets/ID5100_main/platform.c',
                   'platform/targets/ID5100_main/main.cpp',
                   'platform/targets/ID5100_main/peer_main.cpp',
                   'platform/targets/ID5100_main/tuner_store.c',
                   'platform/targets/ID5100_main/head_relay.cpp',
                   'platform/targets/ID5100_main/console.cpp',
                   'platform/targets/ID5100_main/console_diag.c',
                   'platform/targets/ID5100_main/cat.cpp',
                   'platform/targets/ID5100_main/mic_keys.c',
                   'platform/targets/ID5100_main/dsp_host.c',
                   'platform/targets/ID5100_main/dsp_afsk.c',
                   'platform/targets/ID5100_main/dsp_m17.c',
                   'platform/targets/ID5100_main/dsp_phy.c',
                   'platform/targets/ID5100_main/dsp_update.c',
                   'platform/targets/ID5100_main/dsp_vocoder.c',
                   'platform/targets/ID5100_main/store.c',
                   'platform/targets/ID5100_main/power.cpp',
                   'platform/drivers/NVM/M24M02.c',
                   'platform/drivers/baseband/Id5100Sub.cpp',
                   'platform/drivers/baseband/ctcss_ID5100.cpp',
                   'platform/drivers/baseband/dtmf_ID5100.cpp',
                   'platform/drivers/baseband/toneSine_ID5100.c',
                   'platform/drivers/baseband/Id5100Bus.cpp',
                   'platform/drivers/baseband/Id5100Cal.cpp',
                   'platform/drivers/baseband/Id5100Fan.cpp',
                   'platform/drivers/baseband/Id5100Fsk.cpp',
                   'platform/drivers/baseband/Id5100Radio.cpp',
                   'platform/drivers/baseband/radio_ID5100.cpp',
                   'platform/drivers/audio/audio_ID5100.cpp',
                   'platform/drivers/RTC/rtc_S35390A.cpp',
                   'platform/drivers/NVM/nvmem_ID5100.c',
                   'platform/drivers/chardev/chardev_rx610.c',
                   'openrtx/src/rtx/rtx.cpp',
                   'openrtx/src/rtx/TxTimeout.cpp',
                   'openrtx/src/rtx/OpMode_FM.cpp',
                   'openrtx/src/core/audio_path.cpp',
                   'openrtx/src/core/state.c',
                   'openrtx/src/core/settings.c',
                   'openrtx/src/core/aprs_settings.c',
                   'openrtx/src/core/vfo.c',
                   'openrtx/src/core/nvmem_access.c',
                   'openrtx/src/core/cps.c',
                   'openrtx/src/core/battery.c',
                   'openrtx/src/core/volume.c',
                   'openrtx/src/core/crc.c',
                   'openrtx/src/core/data_slicer.c',
                   'openrtx/src/core/rtxlink/FrameCodec.cpp',
                   'openrtx/src/core/rtxlink/Link.cpp',
                   'openrtx/src/core/utils.c'] + peer_src

id5100_main_inc = ['platform/targets/ID5100_main',
                   'platform/drivers/baseband',
                   'platform/drivers/audio',
                   'platform/drivers/NVM',
                   'platform/drivers/chardev'] + peer_inc
id5100_main_def = {'PLATFORM_ID5100_MAIN': '', 'CONFIG_PEER_RADIO': '',
                   'CONFIG_PEER_LINKS': '1'} + peer_def
if get_option('id5100_tx')
  id5100_main_def += {'CONFIG_ID5100_TX': ''}
endif
if get_option('id5100_console_diag')
  id5100_main_def += {'ID5100_CONSOLE_DIAG': ''}
endif
# The direct-carrier digital modes, experimental (fsk.h): the FSK engine on
# the reference trim and DA0, and on the id5100-dsp firmware's TX DAC and
# discriminators (dsp_fsk.h). They key only with id5100_tx. Id5100Fsk.cpp,
# the engine's sequencer and the amateur bands, stays in every build: the
# DV modes check their TX frequency against its bands.
if get_option('id5100_digimodes')
  id5100_main_def += {'CONFIG_ID5100_DIGIMODES': ''}
  id5100_main_src += ['platform/targets/ID5100_main/fsk.cpp',
                      'platform/targets/ID5100_main/dsp_fsk.c']
endif
# M17 on the id5100-dsp firmware's modem, experimental. Voice needs
# id5100_voice: Codec 2 runs on the main, whose CPU clock it raises to
# 98.304 MHz, and its samples go through the DSP's 8 kHz PCM link; without
# it received frames are decoded but not heard (CONFIG_M17_RX_VOICE 0).
# M17 transmits only with id5100_m17_tx, on the DV path (radio_enableTx()).
id5100_main_dep = []
id5100_voice = get_option('id5100_voice')
if id5100_voice
  id5100_main_def += {'CONFIG_ID5100_VOICE': '', 'CONFIG_ID5100_ICLK_X8': ''}
  id5100_main_src += ['openrtx/src/core/audio_codec.c',
                      'openrtx/src/core/audio_stream.c',
                      'openrtx/src/core/dsp.cpp',
                      'platform/targets/ID5100_main/voice_main.c',
                      'platform/targets/ID5100_main/fastmath_rx.c']
  id5100_main_dep += [codec2_dep]
endif
if get_option('id5100_m17_tx')
  if not (get_option('id5100_m17') and get_option('id5100_tx') and id5100_voice)
    error('id5100_m17_tx needs id5100_m17, id5100_tx and id5100_voice')
  endif
  id5100_main_def += {'CONFIG_ID5100_M17_TX': ''}
endif
if get_option('id5100_m17')
  id5100_main_def += {'CONFIG_M17': '', 'CONFIG_M17_REMOTE_MODEM': '',
                      'CONFIG_M17_RX_VOICE': id5100_voice ? '1' : '0'}
  id5100_main_src += ['openrtx/src/rtx/OpMode_M17.cpp',
                      'openrtx/src/protocols/M17/Golay.cpp',
                      'openrtx/src/protocols/M17/MetaText.cpp',
                      'openrtx/src/protocols/M17/Callsign.cpp',
                      'openrtx/src/protocols/M17/FrameEncoder.cpp',
                      'openrtx/src/protocols/M17/FrameDecoder.cpp',
                      'openrtx/src/protocols/M17/LinkSetupFrame.cpp',
                      'openrtx/src/protocols/M17/PacketDeframer.cpp',
                      'openrtx/src/protocols/M17/PacketFramer.cpp',
                      'platform/targets/ID5100_main/m17_bits.cpp'] + m17_remote_src
  if not id5100_voice
    # OpMode_M17 links the codec; it never runs without voice
    id5100_main_src += ['openrtx/src/core/audio_codec.c',
                        'openrtx/src/core/audio_stream.c',
                        'openrtx/src/core/dsp.cpp']
    id5100_main_dep += [codec2_dep]
  endif
endif

# DMR, P25 and D-STAR on the id5100-dsp firmware's physical layers: the DSP is
# the modes' symbol modem (dsp_phy.c), the frame layers run on the main.
# Their voice needs a vocoder (id5100_vocoders); without one they run mute.
# They transmit only with id5100_digital_tx, on M17's DV path.
id5100_digital = get_option('id5100_digital')
if id5100_digital
  id5100_main_def += {'CONFIG_ID5100_DIGITAL': '', 'CONFIG_SYMBOL_MODEM': '',
                      'CONFIG_MODEM_SYMBOLS': '', 'CONFIG_MODEM_PATTERN': '',
                      'CONFIG_P25': '', 'CONFIG_DSTAR': '', 'CONFIG_DMR': ''}
  id5100_main_src += modem_src + fec_src + vocoder_src
  id5100_main_src += p25_src + p25_src_com + p25_modem_src
  id5100_main_src += dstar_src + dstar_modem_src + dstar_rtx_src
  id5100_main_src += dmr_src + dmr_soft_src + dmr_symbols_src
  id5100_main_src += ['openrtx/src/core/rtttl.c',
                      'openrtx/src/core/tones.c',
                      'openrtx/src/core/call_session.c']
  if not (id5100_voice or get_option('id5100_m17'))
    id5100_main_src += ['openrtx/src/core/audio_stream.c',
                        'openrtx/src/core/dsp.cpp']
  endif
  # The vocoders: on the DSP (dsp_vocoder.c, the owner's own AMBE overlay
  # and the DSP's IMBE), or P25's IMBE on the main, which takes most of its
  # CPU at 98 MHz. Their speech goes through the DSP's PCM link: voice builds
  id5100_vocoders = id5100_voice ? get_option('id5100_vocoders') : []
  if 'dsp' in id5100_vocoders
    id5100_main_def += {'CONFIG_VOCODER_AMBE_DSTAR': 'dsp_vocoder_ambe',
                        'CONFIG_DSTAR_VOICE': '', 'CONFIG_DSTAR_VOICE_TX': ''}
    if not ('imbe-main' in id5100_vocoders)
      id5100_main_def += {'CONFIG_VOCODER_IMBE': 'dsp_vocoder_imbe'}
    endif
  endif
  if 'imbe-main' in id5100_vocoders
    id5100_main_src += p25_imbe_src
    id5100_main_def += p25_imbe_def
    id5100_main_dep += [imbe_vocoder_dep]
  endif
  # The codec thread only hands frames on when the codec is the DSP's
  if not ('imbe-main' in id5100_vocoders)
    id5100_main_def += {'VOCODER_THREAD_STKSIZE': '4096'}
  endif
endif
# APRS on the id5100-dsp firmware's AFSK1200 packet modem: the DSP is the
# mode's frame modem (dsp_host.c), the link layer runs on the main and the
# APRS application on the head (core/peer's packet port). It transmits
# only with id5100_tx, on the DV path as a data carrier.
if get_option('id5100_aprs')
  id5100_main_def += {'CONFIG_APRS': '', 'CONFIG_FRAME_MODEM': ''}
  if get_option('id5100_tx')
    id5100_main_def += {'CONFIG_ID5100_APRS_TX': ''}
  endif
  id5100_main_src += aprs_src + aprs_rtx_src
endif
if get_option('id5100_digital_tx')
  if not (id5100_digital and get_option('id5100_tx') and id5100_voice)
    error('id5100_digital_tx needs id5100_digital, id5100_tx and id5100_voice')
  endif
  id5100_main_def += {'CONFIG_ID5100_DIGITAL_TX': ''}
endif

id5100_main_src += rx610_src
id5100_main_inc += openrtx_inc + rx610_inc
id5100_main_def += openrtx_def + rx610_def

##
## Radioddity GD-77
##
gd77_src = []
gd77_inc = []
gd77_def = {'PLATFORM_GD77': ''}

gd77_src += openrtx_src + mk22fn512_src + ui_src + gdx_src
gd77_inc += openrtx_inc + mk22fn512_inc + gdx_inc
gd77_def += openrtx_def + mk22fn512_def

##
## Baofeng DM-1801
##
dm1801_src = []
dm1801_inc = []
dm1801_def = {'PLATFORM_DM1801': ''}

dm1801_src += openrtx_src + mk22fn512_src + ui_src + gdx_src
dm1801_inc += openrtx_inc + mk22fn512_inc + gdx_inc
dm1801_def += openrtx_def + mk22fn512_def

##
## Module 17
##
mod17_src = ['platform/targets/Module17/platform.c',
             'platform/drivers/display/display_Mod17.c',
             'platform/drivers/display/SH110x_Mod17.c',
             'platform/drivers/display/SSD1309_Mod17.c',
             'platform/drivers/keyboard/keyboard_Mod17.c',
             'platform/drivers/NVM/nvmem_Mod17.c',
             'platform/drivers/NVM/eeep.c',
             'platform/drivers/CPS/cps_io_native_Mod17.c',
             'platform/drivers/baseband/radio_Mod17.cpp',
             'platform/drivers/audio/audio_Mod17.c',
             'platform/drivers/audio/MAX9814_Mod17.cpp',
             'platform/drivers/baseband/MCP4551.c']

mod17_inc = ['platform/targets/Module17']
mod17_def = {'PLATFORM_MOD17': ''}

mod17_src += openrtx_src + stm32f405_src + ui_src
mod17_inc += openrtx_inc + stm32f405_inc
mod17_def += openrtx_def + stm32f405_def

##
## Connect Systems CS70000
##
cs7000_src = ['platform/drivers/NVM/nvmem_CS7000.c',
             'platform/drivers/NVM/W25Qx.c',
             'platform/drivers/NVM/eeep.c',
             'platform/drivers/stubs/cps_io_stub.c',
             'platform/drivers/baseband/AK2365A.c',
             'platform/drivers/baseband/SKY72310.c',
             'platform/drivers/baseband/HR_C6000.cpp',
             'platform/drivers/baseband/HR_Cx000.cpp',
             'platform/drivers/baseband/HR_C6000_CS7000.cpp',
             'platform/drivers/baseband/radio_CS7000.cpp',
             'platform/drivers/keyboard/keyboard_CS7000.c',
             'platform/drivers/display/ST7735R_CS7000.c',
             'platform/drivers/backlight/backlight_CS7000.c',
             'platform/drivers/audio/Cx000_dac.cpp',
             'platform/drivers/audio/audio_CS7000.cpp',
             'platform/drivers/GPIO/gpio_shiftReg.c',
             'platform/drivers/SPI/spi_custom.c',
             'platform/drivers/SPI/spi_bitbang.c',
             'platform/drivers/GPS/gps_stm32.cpp',
             'platform/drivers/GPS/nmea_rbuf.c',
             'platform/targets/CS7000/hwconfig.c',
             'platform/targets/CS7000/platform.c']

cs7000_inc = ['platform/targets/CS7000']
cs7000_def = {'PLATFORM_CS7000': '', 'timegm': 'mktime'}

cs7000_src += openrtx_src + stm32f405_src + ui_src
cs7000_inc += openrtx_inc + stm32f405_inc
cs7000_def += openrtx_def + stm32f405_def

##
## Connect Systems CS70000-PLUS
##
cs7000p_src = ['platform/drivers/NVM/nvmem_CS7000.c',
               'platform/drivers/NVM/W25Qx.c',
               'platform/drivers/NVM/eeep.c',
               'platform/drivers/baseband/HR_C6000.cpp',
               'platform/drivers/baseband/HR_Cx000.cpp',
               'platform/drivers/baseband/HR_C6000_CS7000.cpp',
               'platform/drivers/baseband/radio_CS7000.cpp',
               'platform/drivers/baseband/AK2365A.c',
               'platform/drivers/baseband/SKY72310.c',
               'platform/drivers/audio/Cx000_dac.cpp',
               'platform/drivers/audio/audio_CS7000.cpp',
               'platform/drivers/stubs/cps_io_stub.c',
               'platform/drivers/display/ST7735R_CS7000.c',
               'platform/drivers/keyboard/keyboard_CS7000.c',
               'platform/drivers/backlight/backlight_CS7000.c',
               'platform/drivers/GPIO/gpio_shiftReg.c',
               'platform/drivers/SPI/spi_custom.c',
               'platform/drivers/SPI/spi_bitbang.c',
               'platform/targets/CS7000-PLUS/hwconfig.c',
               'platform/targets/CS7000-PLUS/platform.c']

cs7000p_inc = ['platform/targets/CS7000-PLUS']
cs7000p_def = {'PLATFORM_CS7000P': '', 'timegm': 'mktime'}

cs7000p_src += openrtx_src + stm32h743_src + miosix_cm7_src + ui_src
cs7000p_inc += openrtx_inc + stm32h743_inc + miosix_cm7_inc
cs7000p_def += openrtx_def + stm32h743_def + miosix_cm7_def

##
## Baofeng DM-1701
##
dm1701_src = ['platform/targets/DM-1701/platform.c',
              'platform/targets/DM-1701/hwconfig.c',
              'platform/drivers/keyboard/keyboard_DM1701.c',
              'platform/drivers/CPS/cps_io_native_MDUV3x0.c',
              'platform/drivers/display/HX8353_MD3x.cpp',
              'platform/drivers/backlight/backlight_MDx.c',
              'platform/drivers/chSelector/chSelector_UV3x0.c',
              'platform/drivers/audio/Cx000_dac.cpp',
              'platform/drivers/baseband/radio_UV3x0.cpp',
              'platform/drivers/baseband/AT1846S_UV3x0.cpp',
              'platform/drivers/baseband/HR_C6000_UV3x0.cpp']

dm1701_inc = ['platform/targets/DM-1701']
dm1701_def = {'PLATFORM_DM1701': '', 'timegm': 'mktime'}

dm1701_src += openrtx_src + stm32f405_src + ui_src + mdx_src
dm1701_inc += openrtx_inc + stm32f405_inc
dm1701_def += openrtx_def + stm32f405_def

##
## Radtel RT-4D
##

rt4d_src = ['platform/drivers/NVM/nvmem_rt4d.c',
            'platform/drivers/NVM/W25Qx.c',
            'platform/drivers/NVM/eeep.c',
            'platform/targets/RT-4D/platform.c',
            'platform/drivers/backlight/backlight_RT4D.c',
            'platform/drivers/stubs/audio_stub.c',
            'platform/drivers/CPS/cps_io_native_RT4D.c',
            'platform/drivers/display/display_rt4d.c',
            'platform/drivers/keyboard/keyboard_rt4d.c',
            'platform/drivers/stubs/radio_stub.c',
            'platform/drivers/SPI/spi_custom.c',
            'platform/drivers/SPI/spi_bitbang.c',
            'platform/targets/RT-4D/hwconfig.c']
rt4d_inc = ['platform/targets/RT-4D']
rt4d_def = {'PLATFORM_RT4D': ''}

rt4d_src += openrtx_src + at32f423_src + ui_src
rt4d_inc += openrtx_inc + at32f423_inc
rt4d_def += openrtx_def + at32f423_def

##
## -------------------------- Compilation arguments ----------------------------
##

linux_c_args         = linux_c_args
linux_cpp_args       = linux_cpp_args
linux_small_c_args   = linux_c_args
linux_small_cpp_args = linux_cpp_args
linux_uv3x0_c_args   = linux_c_args
linux_uv3x0_cpp_args = linux_cpp_args
linux_mod17_c_args   = linux_c_args
linux_mod17_cpp_args = linux_cpp_args
linux_rt950pro_c_args   = linux_c_args
linux_rt950pro_cpp_args = linux_cpp_args
linux_touch_c_args   = linux_c_args
linux_touch_cpp_args = linux_cpp_args

foreach k, v : linux_default_def
  if v == ''
    linux_c_args   += '-D@0@'.format(k)
    linux_cpp_args += '-D@0@'.format(k)
  else
    linux_c_args   += '-D@0@=@1@'.format(k, v)
    linux_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

foreach k, v : linux_small_def
  if v == ''
    linux_small_c_args   += '-D@0@'.format(k)
    linux_small_cpp_args += '-D@0@'.format(k)
  else
    linux_small_c_args   += '-D@0@=@1@'.format(k, v)
    linux_small_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

foreach k, v : linux_uv3x0_def
  if v == ''
    linux_uv3x0_c_args   += '-D@0@'.format(k)
    linux_uv3x0_cpp_args += '-D@0@'.format(k)
  else
    linux_uv3x0_c_args   += '-D@0@=@1@'.format(k, v)
    linux_uv3x0_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

foreach k, v : linux_mod17_def
  if v == ''
    linux_mod17_c_args   += '-D@0@'.format(k)
    linux_mod17_cpp_args += '-D@0@'.format(k)
  else
    linux_mod17_c_args   += '-D@0@=@1@'.format(k, v)
    linux_mod17_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

foreach k, v : linux_rt950pro_def
  if v == ''
    linux_rt950pro_c_args   += '-D@0@'.format(k)
    linux_rt950pro_cpp_args += '-D@0@'.format(k)
  else
    linux_rt950pro_c_args   += '-D@0@=@1@'.format(k, v)
    linux_rt950pro_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

foreach k, v : linux_touch_def
  if v == ''
    linux_touch_c_args   += '-D@0@'.format(k)
    linux_touch_cpp_args += '-D@0@'.format(k)
  else
    linux_touch_c_args   += '-D@0@=@1@'.format(k, v)
    linux_touch_cpp_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

md3x0_args = []
foreach k, v : md3x0_def
  if v == ''
    md3x0_args += '-D@0@'.format(k)
  else
    md3x0_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

mduv3x0_args = []
foreach k, v : mduv3x0_def
  if v == ''
    mduv3x0_args += '-D@0@'.format(k)
  else
    mduv3x0_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

gd77_args = []
foreach k, v : gd77_def
  if v == ''
    gd77_args += '-D@0@'.format(k)
  else
    gd77_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

dm1801_args = []
foreach k, v : dm1801_def
  if v == ''
    dm1801_args += '-D@0@'.format(k)
  else
    dm1801_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

md9600_args = []
foreach k, v : md9600_def
  if v == ''
    md9600_args += '-D@0@'.format(k)
  else
    md9600_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

mod17_args = []
foreach k, v : mod17_def
  if v == ''
    mod17_args += '-D@0@'.format(k)
  else
    mod17_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

cs7000_args = []
foreach k, v : cs7000_def
  if v == ''
    cs7000_args += '-D@0@'.format(k)
  else
    cs7000_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

cs7000p_args = []
foreach k, v : cs7000p_def
  if v == ''
    cs7000p_args += '-D@0@'.format(k)
  else
    cs7000p_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

dm1701_args = []
foreach k, v : dm1701_def
  if v == ''
    dm1701_args += '-D@0@'.format(k)
  else
    dm1701_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

rt4d_args = []
foreach k, v : rt4d_def
  if v == ''
    rt4d_args += '-D@0@'.format(k)
  else
    rt4d_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

id5100_main_args = []
foreach k, v : id5100_main_def
  if v == ''
    id5100_main_args += '-D@0@'.format(k)
  else
    id5100_main_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

id5100_head_args = []
foreach k, v : id5100_head_def
  if v == ''
    id5100_head_args += '-D@0@'.format(k)
  else
    id5100_head_args += '-D@0@=@1@'.format(k, v)
  endif
endforeach

linux_opts = {
  'sources'            : linux_default_src,
  'include_directories': linux_inc,
  'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
  'c_args'             : linux_c_args,
  'cpp_args'           : linux_cpp_args,
  'link_args'          : linux_l_args
}

linux_small_opts = {
    'sources'            : linux_default_src,
    'include_directories': linux_inc,
    'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
    'c_args'             : linux_small_c_args,
    'cpp_args'           : linux_small_cpp_args,
    'link_args'          : linux_l_args
}

linux_uv3x0_opts = {
    'sources'            : linux_default_src,
    'include_directories': linux_inc,
    'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
    'c_args'             : linux_uv3x0_c_args,
    'cpp_args'           : linux_uv3x0_cpp_args,
    'link_args'          : linux_l_args
}

linux_mod17_opts = {
    'sources'            : linux_mod17_src,
    'include_directories': linux_inc,
    'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
    'c_args'             : linux_mod17_c_args,
    'cpp_args'           : linux_mod17_cpp_args,
    'link_args'          : linux_l_args
}

linux_rt950pro_opts = {
    'sources'            : linux_default_src,
    'include_directories': linux_inc,
    'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
    'c_args'             : linux_rt950pro_c_args,
    'cpp_args'           : linux_rt950pro_cpp_args,
    'link_args'          : linux_l_args
}

linux_touch_opts = {
    'sources'            : linux_default_src,
    'include_directories': linux_inc,
    'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
    'c_args'             : linux_touch_c_args,
    'cpp_args'           : linux_touch_cpp_args,
    'link_args'          : linux_l_args
}

md3x0_opts = {
  'sources'            : md3x0_src,
  'include_directories': md3x0_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : md3x0_args,
  'cpp_args'           : md3x0_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/linker_script_MDx.ld']
}

mduv3x0_opts = {
  'sources'            : mduv3x0_src,
  'include_directories': mduv3x0_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : mduv3x0_args,
  'cpp_args'           : mduv3x0_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/linker_script_MDx.ld']
}

gd77_opts = {
  'sources'            : gd77_src,
  'include_directories': gd77_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : gd77_args,
  'cpp_args'           : gd77_args,
  'link_args'          : ['-Wl,-T../platform/mcu/MK22FN512xxx12/linker_script.ld']
}

dm1801_opts = {
  'sources'            : dm1801_src,
  'include_directories': dm1801_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : dm1801_args,
  'cpp_args'           : dm1801_args,
  'link_args'          : ['-Wl,-T../platform/mcu/MK22FN512xxx12/linker_script.ld']
}

md9600_opts = {
  'sources'            : md9600_src,
  'include_directories': md9600_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : md9600_args,
  'cpp_args'           : md9600_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/linker_script_MDx.ld']
}

mod17_opts = {
  'sources'            : mod17_src,
  'include_directories': mod17_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : mod17_args,
  'cpp_args'           : mod17_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/linker_script_mod17.ld']
}

rt4d_opts = {
  'sources'            : rt4d_src,
  'include_directories': rt4d_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : rt4d_args,
  'cpp_args'           : rt4d_args,
  'link_args'          : ['-Wl,-T../platform/mcu/AT32F423/linker_script.ld',
                          '-Wl,--print-memory-usage'],
}

id5100_main_opts = {
  'sources'            : id5100_main_src,
  'include_directories': id5100_main_inc,
  'dependencies'       : id5100_main_dep,
  'c_args'             : id5100_main_args,
  'cpp_args'           : id5100_main_args,
  'link_args'          : ['-Wl,-T../platform/targets/ID5100_main/linker_script.ld',
                          '-Wl,-Map,openrtx_id5100_main.map']
}

id5100_head_opts = {
  'sources'            : id5100_head_src,
  'include_directories': id5100_head_inc,
  'dependencies'       : [],
  'c_args'             : id5100_head_args,
  'cpp_args'           : id5100_head_args,
  'link_args'          : ['-Wl,-T../platform/targets/ID5100_head/linker_script.ld',
                          '-Wl,-Map,openrtx_id5100_head.map',
                          '-Wl,--nmagic',
                          '-Wl,--print-memory-usage'],
}

ttwrplus_opts = {
  'sources'            : ['CMakeLists.txt'],
  'include_directories': [],
  'dependencies'       : [codec2_dep],
  'c_args'             : [],
  'cpp_args'           : [],
  'link_args'          : [],
}

cs7000_opts = {
  'sources'            : cs7000_src,
  'include_directories': cs7000_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : cs7000_args,
  'cpp_args'           : cs7000_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/stm32_1m+192k_rom.ld']
}

cs7000p_opts = {
  'sources'            : cs7000p_src,
  'include_directories': cs7000p_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : cs7000p_args,
  'cpp_args'           : cs7000p_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32H7xx/linker_script_cs7000p.ld',
                          '-Wl,--print-memory-usage']
}

dm1701_opts = {
  'sources'            : dm1701_src,
  'include_directories': dm1701_inc,
  'dependencies'       : [codec2_dep],
  'c_args'             : dm1701_args,
  'cpp_args'           : dm1701_args,
  'link_args'          : ['-Wl,-T../platform/mcu/STM32F4xx/linker_script_MDx.ld']
}

##
## ---------------------------- Compilation targets ----------------------------
##

targets = [
  {
    'name'     : 'linux',
    'opts'     : linux_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'linux_smallscreen',
    'opts'     : linux_small_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'linux_mduv3x0',
    'opts'     : linux_uv3x0_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'linux_mod17',
    'opts'     : linux_mod17_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'linux_rt950pro',
    'opts'     : linux_rt950pro_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'linux_touch',
    'opts'     : linux_touch_opts,
    'flashable': false,
    'cpu'      : 'linux'
  },
  {
    'name'     : 'md3x0',
    'opts'     : md3x0_opts,
    'flashable': true,
    'wrap'     : 'MD380',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'mduv3x0',
    'opts'     : mduv3x0_opts,
    'flashable': true,
    'wrap'     : 'UV3X0',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'gd77',
    'opts'     : gd77_opts,
    'flashable': true,
    'wrap'     : 'GD-77',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'dm1801',
    'opts'     : dm1801_opts,
    'flashable': true,
    'wrap'     : 'DM-1801',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'md9600',
    'opts'     : md9600_opts,
    'flashable': true,
    'wrap'     : 'MD9600',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'mod17',
    'opts'     : mod17_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': ' ',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'rt4d',
    'opts'     : rt4d_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': ' ',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'id5100_head',
    'opts'     : id5100_head_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': '0x08004000',
    'cpu'      : 'cm3'
  },
  {
    'name'     : 'id5100_main',
    'opts'     : id5100_main_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': '0xFFF00000',
    'cpu'      : 'rx610',
    'own_main' : true
  },
  {
    'name'     : 'ttwrplus',
    'opts'     : ttwrplus_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': ' ',
    'cpu'      : 'lx7'
  },
  {
    'name'     : 'cs7000',
    'opts'     : cs7000_opts,
    'flashable': true,
    'wrap'     : 'cs7000',
    'load_addr': '0x08000000',
    'cpu'      : 'cm4'
  },
  {
    'name'     : 'cs7000p',
    'opts'     : cs7000p_opts,
    'flashable': true,
    'wrap'     : ' ',
    'load_addr': '0x08100000',
    'cpu'      : 'cm7'
  },
  {
    'name'     : 'dm1701',
    'opts'     : dm1701_opts,
    'flashable': true,
    'wrap'     : 'DM1701',
    'load_addr': '0x0800C000',
    'cpu'      : 'cm4'
  },
]

# radio_tool only wraps and flashes embedded images; its subproject fallback
# cannot configure under the emscripten toolchain, so skip it there.
if host_machine.system() == 'emscripten' or host_machine.system() == 'android'
  radio_tool = disabler()
else
  radio_tool = find_program('radio_tool')
endif
bin2sgl     = find_program('scripts/bin2sgl.py',               required:false, disabler:true)
objcopy     = find_program('objcopy',                          required:false, disabler:true)
gd77_loader = find_program('scripts/gd-77_firmware_loader.py', required:false, disabler:true)
dfu_util    = find_program('dfu-util',                         required:false, disabler:true)
west        = find_program('west',                             required:false, disabler:true)
uf2conv     = find_program('scripts/uf2conv.py',               required:false, disabler:true)
dfu_convert = find_program('scripts/dfu-convert.py',           required:false, disabler:true)
cs7000_wrap = find_program('scripts/cs7000_wrap.py',           required:false, disabler:true)
id5100_image = find_program('scripts/id5100_image.py',         required:false, disabler:true)
readelf     = find_program('readelf',                          required:false, disabler:true)

cm3_targets = []
cm4_targets = []
cm7_targets = []
rx610_targets = []
linux_targets = []

foreach t : targets

  name = 'openrtx_'+t['name']

  # ttwrplus is a Zephyr target, we compile it using west and package it in uf2 format
  if name == 'openrtx_ttwrplus'

      if build_machine.system() == 'windows'

          txt = custom_target('Copy CMakeLists.txt',
                              input            : 'CMakeLists.txt',
                              output           : 'CMakeLists.txt',
                              command          : ['xcopy', '@INPUT@', '@OUTPUT@'],
                              install          : false,
                              build_by_default : true)
      else  # Unix-like OS that has cp

          txt = custom_target('Copy CMakeLists.txt',
                              input            : 'CMakeLists.txt',
                              output           : 'CMakeLists.txt',
                              command          : ['cp', '@INPUT@', '@OUTPUT@'],
                              install          : false,
                              build_by_default : true)
      endif


      bin = custom_target(name,
                          input   : txt,
                          output  : name+'_bin',
                          command : [west,
                                    'build',
                                    '-b', 'ttwrplus',
                                    '-d', '.', '..'])

      uf2 = custom_target(name+'_uf2',
                          input   : bin,
                          output  : name+'.uf2',
                          command : [uf2conv,
                                    'zephyr/zephyr.bin',
                                    '-c',
                                    '-f', 'ESP32S3',
                                    '-b', '0x0',
                                    '-o', '@OUTPUT@'])

      custom_target(name+'_flash',
                    input   : uf2,
                    output  : name+'_flash',
                    command : [uf2conv, '-D', '@INPUT@'])

  else

    target_opts = t['opts']
    exe = executable(name,
                     sources             : target_opts['sources'] +
                                           (t.get('own_main', false) ? [] : main_src),
                     include_directories : target_opts['include_directories'],
                     dependencies        : target_opts['dependencies'],
                     c_args              : target_opts['c_args'],
                     cpp_args            : target_opts['cpp_args'],
                     link_args           : target_opts['link_args'])
    if t['flashable']

      bin = custom_target(name+'_bin',
                          output  : name+'_bin',
                          input   : exe,
                          command : [objcopy, '-O', 'binary', '@INPUT@', '@OUTPUT@'])

      # ID-5100 main unit: the app area as the big-endian flash holds it, and
      # with a stock image given, the full 1 MB image with Icom's boot block
      if name == 'openrtx_id5100_main'

        raw = custom_target(name+'_raw',
                            output  : name+'_raw.bin',
                            input   : exe,
                            command : [objcopy, '-I', 'elf32-rx-be-ns', '-O', 'binary',
                                       '--gap-fill', '0xFF',
                                       '-j', '.rvectors', '-j', '.appfvectors',
                                       '-j', '.version', '-j', '.text', '-j', '.rodata',
                                       '-j', '.init_array', '-j', '.data',
                                       '-j', '.contract', '@INPUT@', '@OUTPUT@'])

        stock = get_option('id5100_stock_image')
        if stock == ''
          custom_target(name+'_app',
                        output  : name+'_app.bin',
                        input   : [exe, raw],
                        command : [id5100_image, readelf, '@INPUT0@', '@INPUT1@',
                                   '@OUTPUT0@'],
                        build_by_default : true)
        else
          custom_target(name+'_app',
                        output  : [name+'_app.bin', name+'_full.bin'],
                        input   : [exe, raw],
                        command : [id5100_image, readelf, '@INPUT0@', '@INPUT1@',
                                   '@OUTPUT0@', stock, '@OUTPUT1@'],
                        build_by_default : true)
        endif

      # Handle GD77 custom wrapping and flashing tools
      elif name == 'openrtx_gd77' or name == 'openrtx_dm1801'

        wrap = custom_target(name+'_wrap',
                              output  : name+'_bin.sgl',
                              input   : bin,
                              command : [bin2sgl,
                                        '--in', '@INPUT@',
                                        '--out', '@OUTPUT@',
                                        '--mode', t['wrap']])

        custom_target(name+'_flash',
                      input   : wrap,
                      output  : name+'_flash',
                      command : [gd77_loader, '-f', '@INPUT@', '-m', t['wrap']])

      # Module17 uses dfu-tool for flashing
      elif name == 'openrtx_mod17'

        custom_target(name+'_flash',
                      input   : bin,
                      output  : name+'_flash',
                      command : [dfu_util,
                                 '-d', '0483:df11',
                                 '-a', '0',
                                 '-D', '@INPUT@',
                                 '-s', '0x08000000'])

      elif name == 'openrtx_cs7000' or name == 'openrtx_cs7000p'

        custom_target(name+'_dfu',
                      output  : name+'_dfu',
                      input   : bin,
                      command : [dfu_convert, '-b', t['load_addr']+':@INPUT@', '@OUTPUT@'])

        custom_target(name+'_wrap',
                      output  : name+'_wrap',
                      input   : bin,
                      command : [cs7000_wrap, '@INPUT@', '@OUTPUT@'])

        custom_target(name+'_flash',
                      input   : bin,
                      output  : name+'_flash',
                      command : [dfu_util,
                                 '-d', '0483:df11',
                                 '-a', '0',
                                 '-D', '@INPUT@',
                                 '-s', t['load_addr']])
      else

        wrap = custom_target(name+'_wrap',
                             output  : name+'_wrap',
                             input   : bin,
                             command : [radio_tool,
                                        '--wrap',
                                        '-o', '@OUTPUT@',
                                        '-r', t['wrap'],
                                        '-s', t['load_addr']+':@INPUT@'])

        custom_target(name+'_flash',
                      input   : wrap,
                      output  : name+'_flash',
                      command : [radio_tool, '-d', '0', '-f', '-i', '@INPUT@'])

      endif

    endif

    if t['cpu'] == 'cm3'
      cm3_targets += exe
    elif t['cpu'] == 'cm4'
      cm4_targets += exe
    elif t['cpu'] == 'cm7'
      cm7_targets += exe
    elif t['cpu'] == 'rx610'
      rx610_targets += exe
    elif t['cpu'] == 'linux'
      linux_targets += exe
    endif

  endif
endforeach

cm3 = alias_target('cm3', cm3_targets)
cm4 = alias_target('cm4', cm4_targets)
cm7 = alias_target('cm7', cm7_targets)
rx610 = alias_target('rx610', rx610_targets)
linux = alias_target('linux', linux_targets)

##
## WebAssembly (Emscripten) build of the Linux emulator, only defined when
## configured with cross_wasm.txt. Uses Emscripten's bundled SDL2 and pthreads;
## -sPROXY_TO_PTHREAD moves main() to a worker so the blocking thread model of
## the emulator keeps working while the browser main thread stays responsive.
##
if host_machine.system() == 'emscripten'
  wasm_args = ['-sUSE_SDL=2', '-pthread']
  wasm_opts = linux_opts + {
    'dependencies': [codec2_dep],
    'c_args'      : linux_c_args + wasm_args,
    'cpp_args'    : linux_cpp_args + wasm_args,
    'link_args'   : wasm_args + ['-sPROXY_TO_PTHREAD', '-sPTHREAD_POOL_SIZE=16',
                                 '-sALLOW_MEMORY_GROWTH=1', '-sINITIAL_MEMORY=64MB'],
    'name_suffix' : 'html',
  }
  wasm = executable('openrtx_wasm', main_src, kwargs: wasm_opts)
  alias_target('wasm', wasm)
endif

##
## Android (NDK) build of the touch screen emulator, only defined when configured with
## cross_android.txt. SDL's Android activity loads the application as a shared
## library named libmain.so and calls SDL_main() in it.
##
if host_machine.system() == 'android'
  # The phone's hardware replaces what the emulator simulates
  android_src = ['platform/targets/linux/android/android_host.c',
                 'platform/targets/linux/android/android_keys.c',
                 'platform/drivers/GPS/gps_android.c']
  foreach src : linux_default_src
    if src != 'platform/drivers/GPS/gps_linux.c'
      android_src += src
    endif
  endforeach

  # The phone dims and sleeps its screen by its own settings, and has its own
  # back gesture
  android_def = ['-DCONFIG_SCREEN_HOST_BACKLIGHT', '-DCONFIG_TOUCH_HOST_BACK']
  android_opts = linux_touch_opts + {
    'sources'     : android_src,
    'c_args'      : linux_touch_c_args + android_def,
    'cpp_args'    : linux_touch_cpp_args + android_def,
    'dependencies': [dependency('sdl2'), threads_dep, codec2_dep],
    'link_args'   : ['-lm', '-llog', '-Wl,--gc-sections', '-Wl,--no-undefined',
                     '-Wl,--exclude-libs,ALL',
                     '-Wl,-z,max-page-size=16384'],
    'build_rpath' : '',
  }
  android = shared_library('main', main_src, kwargs: android_opts)
  alias_target('android', android)
endif

##
## ----------------------------------- Unit Tests ------------------------------
##

unit_test_lean_opts = {'c_args'             : linux_c_args,
                       'cpp_args'           : linux_cpp_args,
                       'include_directories': linux_inc,
                       'dependencies'       : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep, catch2_dep],
                       'link_args'          : linux_l_args}

# The emulator's sources, compiled once for the tests that build them with
# the flags of unit_test_lean_opts: those take them as objects through
# unit_test_opts; a test compiling them with flags of its own lists
# unit_test_full_src
unit_test_full_src = linux_src + ui_src
unit_test_lib = static_library('unit_test_linux', unit_test_full_src,
                               c_args              : linux_c_args,
                               cpp_args            : linux_cpp_args,
                               include_directories : linux_inc,
                               dependencies        : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
                               build_by_default    : false)
unit_test_opts = unit_test_lean_opts + {'objects' : unit_test_lib.extract_all_objects(recursive : false)}
unit_test_src = []

m17_golay_test = executable('m17_golay_test',
                            sources : unit_test_src + ['tests/unit/M17_golay.cpp'],
                            kwargs  : unit_test_opts)

m17_viterbi_test = executable('m17_viterbi_test',
                               sources : unit_test_src + ['tests/unit/M17_viterbi.cpp'],
                               kwargs  : unit_test_opts)

m17_callsign_test = executable('m17_callsign_test',
                      sources : unit_test_src + ['tests/unit/M17_callsign.cpp'],
                      kwargs  : unit_test_opts)

m17_metatext_test = executable('m17_metatext_test',
                      sources : unit_test_src + ['tests/unit/M17_metatext.cpp'],
                      kwargs  : unit_test_opts)
                 
# Test signals shared by the M17 tests (tests/platform/M17Signal.hpp)
m17_signal_src = ['tests/platform/NoisyChannel.cpp', 'tests/platform/M17Signal.cpp']
m17_signal_inc = linux_inc + ['tests/platform']

m17_demodulator_test = executable('m17_demodulator_test',
                            sources: unit_test_src + m17_signal_src + ['tests/unit/M17_demodulator.cpp'],
                            kwargs: unit_test_opts + {'include_directories' : m17_signal_inc})

m17_rrc_test = executable('m17_rrc_test',
                          sources: unit_test_src + ['tests/unit/M17_rrc.cpp'],
                          kwargs: unit_test_opts)

id5100_cal_test = executable('id5100_cal_test',
                             sources : ['tests/unit/id5100_cal.cpp',
                                        'platform/drivers/baseband/Id5100Cal.cpp'],
                             include_directories : ['platform/drivers/baseband'],
                             cpp_args : linux_cpp_args,
                             dependencies : [catch2_dep])

id5100_fan_test = executable('id5100_fan_test',
                             sources : ['tests/unit/id5100_fan.cpp',
                                        'platform/drivers/baseband/Id5100Fan.cpp'],
                             include_directories : ['platform/drivers/baseband'],
                             cpp_args : linux_cpp_args,
                             dependencies : [catch2_dep])

id5100_sub_test = executable('id5100_sub_test',
                             sources : ['tests/unit/id5100_sub.cpp',
                                        'platform/drivers/baseband/Id5100Sub.cpp'],
                             include_directories : ['platform/drivers/baseband'],
                             cpp_args : linux_cpp_args,
                             dependencies : [catch2_dep])

cps_test = executable('cps_test',
                      sources : unit_test_src + ['tests/unit/cps.cpp'],
                      kwargs  : unit_test_opts)

settings_test = executable('settings_test',
                           sources : unit_test_src + ['tests/unit/settings.cpp'],
                           kwargs  : unit_test_opts)

vfo_test = executable('vfo_test',
                      sources : unit_test_src + ['tests/unit/vfo.cpp'],
                      kwargs  : unit_test_opts)

linux_inputStream_test = executable('linux_inputStream_test',
                                    sources : unit_test_src + ['tests/unit/linux_inputStream_test.cpp'],
                                    kwargs  : unit_test_opts)

minmea_conversion_test = executable('minmea_conversion_test',
                                     sources : unit_test_src + ['tests/unit/convert_minmea_coord.cpp'],
                                     kwargs  : unit_test_opts)

ui_ptt_gate_test = executable('ui_ptt_gate_test',
                              sources : unit_test_src + ['tests/unit/ui_ptt_gate.cpp'],
                              kwargs  : unit_test_opts)

ui_event_queue_test = executable('ui_event_queue_test',
                                  sources : unit_test_src + ['tests/unit/ui_event_queue.cpp'],
                                  kwargs  : unit_test_opts)

ui_check_standby_test = executable('ui_check_standby_test',
                                    sources : unit_test_src + ['tests/unit/ui_check_standby.cpp'],
                                    kwargs  : unit_test_opts)

ui_strings_test = executable('ui_strings_test',
                             sources : unit_test_src + ['tests/unit/ui_strings.cpp'],
                             kwargs  : unit_test_opts)

ui_view_slot_test = executable('ui_view_slot_test',
                               sources : unit_test_src + ['tests/unit/ui_view_slot.cpp'],
                               kwargs  : unit_test_opts)

dstar_route_test = executable('dstar_route_test',
                              sources : unit_test_src + ['tests/unit/dstar_route.cpp'],
                              kwargs  : unit_test_opts)

heard_test = executable('heard_test',
                        sources : unit_test_src + ['tests/unit/heard.cpp'],
                        kwargs  : unit_test_opts)

# The digital mode screens as the ID-5100 head draws them: 320x128
# monochrome, two tuners, every digital mode, the display stubbed
ui_head_screens_def = ['-UCONFIG_GFX_BAND_ROWS', '-UCONFIG_PIX_FMT_RGB565', '-DCONFIG_PIX_FMT_BW',
                                       '-UCONFIG_SCREEN_WIDTH', '-DCONFIG_SCREEN_WIDTH=320',
                                       '-UCONFIG_SCREEN_HEIGHT', '-DCONFIG_SCREEN_HEIGHT=128',
                                       '-DCONFIG_UI_TUNERS=2', '-DCONFIG_MESSAGES']
ui_head_screens_src = ['tests/unit/ui_head_screens.cpp']
foreach f : unit_test_full_src
  if f != 'platform/drivers/display/display_libSDL.c'
    ui_head_screens_src += f
  endif
endforeach
ui_head_screens_test = executable('ui_head_screens_test',
                                  sources : ui_head_screens_src,
                                  kwargs  : unit_test_lean_opts + {
                                    'c_args'   : linux_c_args + ui_head_screens_def,
                                    'cpp_args' : linux_cpp_args + ui_head_screens_def})

ui_screen_test = executable('ui_screen_test',
                            sources : unit_test_src + ['tests/unit/ui_screen.cpp'],
                            kwargs  : unit_test_opts)

ui_key_repeat_test = executable('ui_key_repeat_test',
                                sources : unit_test_src + ['tests/unit/ui_key_repeat.cpp'],
                                kwargs  : unit_test_opts)

ui_list_test = executable('ui_list_test',
                          sources : unit_test_src + ['tests/unit/ui_list.cpp'],
                          kwargs  : unit_test_opts)
ui_text_input_test = executable('ui_text_input_test',
                                sources : unit_test_src + ['tests/unit/ui_text_input.cpp'],
                                kwargs  : unit_test_opts)
ui_settings_test = executable('ui_settings_test',
                              sources : unit_test_src + ['tests/unit/ui_settings.cpp'],
                              kwargs  : unit_test_opts)
# Built as the RT-950 Pro emulator, the target with several tuners
ui_tuners_test = executable('ui_tuners_test',
                            sources : unit_test_full_src + ['tests/unit/ui_tuners.cpp'],
                            kwargs  : unit_test_lean_opts + {
                              'c_args'   : linux_rt950pro_c_args,
                              'cpp_args' : linux_rt950pro_cpp_args})

m17_packet_test = executable('m17_packet_test',
                              sources : unit_test_src + ['tests/unit/M17_packet.cpp'],
                              kwargs  : unit_test_opts)

m17_decoder_test = executable('m17_decoder_test',
                              sources : unit_test_src + ['tests/unit/M17_decoder.cpp'],
                              kwargs  : unit_test_opts)

volume_test = executable('volume_test',
                         sources : unit_test_src + ['tests/unit/volume.cpp'],
                         kwargs  : unit_test_opts)

dsp_oversampling_test = executable('dsp_oversampling_test',
                                    sources : unit_test_src + ['tests/unit/dsp_oversampling.cpp'],
                                    kwargs  : unit_test_opts)

dsp_lowpass_test = executable('dsp_lowpass_test',
                              sources : unit_test_src + ['tests/unit/dsp_lowpass.cpp'],
                              kwargs  : unit_test_opts)

dsp_interpolator_test = executable('dsp_interpolator_test',
                                   sources : unit_test_src + ['tests/unit/dsp_interpolator.cpp'],
                                   kwargs  : unit_test_opts)

dsp_agc_test = executable('dsp_agc_test',
                          sources : unit_test_src + ['tests/unit/dsp_agc.cpp'],
                          kwargs  : unit_test_opts)

modem_gardner_test = executable('modem_gardner_test',
                                sources : unit_test_src + ['tests/unit/Modem_gardner.cpp'],
                                kwargs  : unit_test_opts)

dsp_dcblock_test = executable('dsp_dcblock_test',
                              sources : unit_test_src + ['tests/unit/dsp_dcblock.cpp'],
                              kwargs  : unit_test_opts)

# The test reads the built-in font blobs, so it gets their directory as an
# absolute path.
gfx_text_test_opts = unit_test_opts + {'include_directories' : linux_inc + ['openrtx/src/core'],
                                       'cpp_args' : linux_cpp_args +
      ['-DFONT_DIR="' + meson.project_source_root() / 'openrtx/fonts' + '"']}
gfx_text_test = executable('gfx_text_test',
                            sources : unit_test_src + ['tests/unit/gfx_text.cpp'],
                            kwargs  : gfx_text_test_opts)

slevel_test = executable('slevel_test',
                         sources : unit_test_src + ['tests/unit/slevel.cpp'],
                         kwargs  : unit_test_opts)

# Drawing in bands must match drawing in a framebuffer: the test is built both
# ways, with only the graphics code and a display stub keeping what it is sent.
gfx_band_src = ['openrtx/src/core/graphics.c',
                'openrtx/src/core/fonts/lv_font_bin.c',
                'openrtx/src/core/fontData.c',
                'tests/unit/gfx_band.cpp']
gfx_band_def = ['-UCONFIG_GFX_BAND_ROWS', '-DCONFIG_GFX_BAND_ROWS=16']
gfx_band_test = executable('gfx_band_test',
                           sources : gfx_band_src,
                           kwargs  : unit_test_lean_opts + {
                             'c_args'   : linux_c_args + gfx_band_def,
                             'cpp_args' : linux_cpp_args + gfx_band_def})
gfx_frame_def = ['-UCONFIG_GFX_BAND_ROWS']
gfx_frame_test = executable('gfx_frame_test',
                            sources : gfx_band_src,
                            kwargs  : unit_test_lean_opts + {
                              'c_args'   : linux_c_args + gfx_frame_def,
                              'cpp_args' : linux_cpp_args + gfx_frame_def})

# Rectangles filled a row at a time and circles drawn a span at a time must
# give the screen drawing a pixel at a time gives: colour in a framebuffer and
# in bands, and monochrome as the ID-5100 head draws it.
gfx_fill_src = ['openrtx/src/core/graphics.c',
                'openrtx/src/core/fonts/lv_font_bin.c',
                'openrtx/src/core/fontData.c',
                'openrtx/src/ui/render/DrawCtx.cpp',
                'tests/unit/gfx_fill.cpp']
gfx_fill_opts = unit_test_lean_opts + {'include_directories' : linux_inc + ['openrtx/src/ui']}
gfx_fill_variants = {
  'gfx_fill_test'      : gfx_frame_def,
  'gfx_fill_band_test' : gfx_band_def,
  'gfx_fill_bw_test'   : gfx_frame_def + ['-UCONFIG_PIX_FMT_RGB565', '-DCONFIG_PIX_FMT_BW',
                                          '-UCONFIG_SCREEN_WIDTH', '-DCONFIG_SCREEN_WIDTH=320',
                                          '-UCONFIG_SCREEN_HEIGHT', '-DCONFIG_SCREEN_HEIGHT=128'],
}
gfx_fill_tests = {}
foreach name, def : gfx_fill_variants
  gfx_fill_tests += {name : executable(name, sources : gfx_fill_src,
                                       kwargs : gfx_fill_opts + {
                                         'c_args'   : linux_c_args + def,
                                         'cpp_args' : linux_cpp_args + def})}
endforeach

audio_codec_test = executable('audio_codec_test',
                              sources : unit_test_src + ['tests/unit/audio_codec.cpp'],
                              kwargs  : unit_test_opts)

# Baseband replay (tests/platform/M17Replay.hpp): a command line tool and a
# unit test replaying a committed recording through the same class. The test
# gets the asset directory as an absolute path so it does not depend on the
# directory it is run from.
m17_replay_src = ['tests/platform/M17Replay.cpp']
m17_replay_inc = linux_inc + ['tests/platform']
m17_replay_tool = executable('m17_replay_tool',
                             sources             : unit_test_full_src + m17_replay_src + ['tests/platform/m17_replay_tool.cpp'],
                             c_args              : linux_c_args,
                             cpp_args            : linux_cpp_args,
                             include_directories : m17_replay_inc,
                             dependencies        : [sdl_dep, threads_dep, codec2_dep, imbe_vocoder_dep, mbelib_fx_dep],
                             link_args           : linux_l_args)

m17_replay_test_opts = unit_test_opts + {'include_directories' : m17_replay_inc,
                                         'cpp_args' : linux_cpp_args +
      ['-DREPLAY_ASSET_DIR="' + meson.project_source_root() / 'tests/unit/assets' + '"']}
m17_replay_test = executable('m17_replay_test',
                             sources : unit_test_src + m17_replay_src + m17_signal_src + ['tests/unit/M17_replay.cpp'],
                             kwargs  : m17_replay_test_opts)

# P25
p25_cqpsk_signal_src = ['tests/platform/P25CqpskSignal.cpp']
p25_cqpsk_signal_inc = linux_inc + ['tests/platform']

p25_audio_queue_test = executable('p25_audio_queue_test',
                              sources : unit_test_src + ['tests/unit/P25_audio_queue.cpp'],
                              kwargs  : unit_test_opts)

p25_o25_loopback_test = executable('p25_o25_loopback_test',
                                   sources : unit_test_src + ['tests/unit/P25_o25_loopback.cpp'],
                                   kwargs  : unit_test_opts)

p25_cqpsk_test = executable('p25_cqpsk_test',
                            sources : unit_test_src + p25_cqpsk_signal_src + ['tests/unit/P25_cqpsk.cpp'],
                            kwargs  : unit_test_opts + {'include_directories' : p25_cqpsk_signal_inc})

p25_o25_nid_test = executable('p25_o25_nid_test',
                              sources : unit_test_src + ['tests/unit/P25_o25_nid.cpp'],
                              kwargs  : unit_test_opts)

p25_o25_golay_test = executable('p25_o25_golay_test',
                                sources : unit_test_src + ['tests/unit/P25_o25_golay_erasures.cpp'],
                                kwargs  : unit_test_opts)

p25_o25_hamming_test = executable('p25_o25_hamming_test',
                                  sources : unit_test_src + ['tests/unit/P25_o25_hamming_erasures.cpp'],
                                  kwargs  : unit_test_opts)

p25_o25_framing_test = executable('p25_o25_framing_test',
                                  sources : unit_test_src + ['tests/unit/P25_o25_framing.cpp'],
                                  kwargs  : unit_test_opts)

p25_trellis_test = executable('p25_trellis_test',
                              sources : unit_test_src + ['tests/unit/P25_trellis.cpp'],
                              kwargs  : unit_test_opts)

p25_reed_solomon_test = executable('p25_reed_solomon_test',
                                   sources : unit_test_src + ['tests/unit/P25_reed_solomon.cpp'],
                                   kwargs  : unit_test_opts)

p25_squelch_test = executable('p25_squelch_test',
                              sources : unit_test_src + ['tests/unit/P25_squelch.cpp'],
                              kwargs  : unit_test_opts)

p25_data_test = executable('p25_data_test',
                           sources : unit_test_src + ['tests/unit/P25_data.cpp'],
                           kwargs  : unit_test_opts)

p25_baab_test = executable('p25_baab_test',
                           sources : unit_test_src + ['tests/unit/P25_baab.cpp'],
                           kwargs  : unit_test_opts)

p25_imbe_concealment_test = executable('p25_imbe_concealment_test',
                                       sources : unit_test_src + ['tests/unit/P25_imbe_concealment.cpp'],
                                       kwargs  : unit_test_opts)

p25_tsbk_test = executable('p25_tsbk_test',
                           sources : unit_test_src + ['tests/unit/P25_tsbk.cpp'],
                           kwargs  : unit_test_opts)

p25_trunk_follow_test = executable('p25_trunk_follow_test',
                                   sources : unit_test_src + ['tests/unit/P25_trunk_follow.cpp'],
                                   kwargs  : unit_test_opts)

p25_link_control_test = executable('p25_link_control_test',
                                   sources : unit_test_src + ['tests/unit/P25_link_control.cpp'],
                                   kwargs  : unit_test_opts)

p25_trunk_loopback_test = executable('p25_trunk_loopback_test',
                                     sources : unit_test_src + ['tests/unit/P25_trunk_loopback.cpp'],
                                     kwargs  : unit_test_opts)

p25_frequency_offset_test = executable('p25_frequency_offset_test',
                                       sources : unit_test_src + ['tests/unit/P25_frequency_offset.cpp'],
                                       kwargs  : unit_test_opts)

p25_trunk_site_test = executable('p25_trunk_site_test',
                                 sources : unit_test_src + ['tests/unit/P25_trunk_site.cpp'],
                                 kwargs  : unit_test_opts)

p25_channel_plan_test = executable('p25_channel_plan_test',
                                   sources : unit_test_src + ['tests/unit/P25_channel_plan.cpp'],
                                   kwargs  : unit_test_opts)

p25_pdu_test = executable('p25_pdu_test',
                          sources : unit_test_src + ['tests/unit/P25_pdu.cpp'],
                          kwargs  : unit_test_opts)

p25_pdu_loopback_test = executable('p25_pdu_loopback_test',
                                   sources : unit_test_src + ['tests/unit/P25_pdu_loopback.cpp'],
                                   kwargs  : unit_test_opts)

p25_sms_packet_test = executable('p25_sms_packet_test',
                                 sources : unit_test_src + ['tests/unit/P25_sms_packet.cpp'],
                                 kwargs  : unit_test_opts)

# D-STAR
viterbi_test = executable('viterbi_test',
                          sources : ['tests/unit/viterbi.cpp'],
                          kwargs  : unit_test_lean_opts)

gmsk_test = executable('gmsk_test',
                       sources : ['tests/unit/gmsk.cpp'],
                       kwargs  : unit_test_lean_opts)

dstar_header_test = executable('dstar_header_test',
                               sources : ['openrtx/src/core/crc.c',
                                          'openrtx/src/core/golay.c',
                                          'tests/unit/DSTAR_header.cpp']
                                         + dstar_src,
                               kwargs  : unit_test_lean_opts)

dstar_slowdata_test = executable('dstar_slowdata_test',
                                 sources : ['openrtx/src/core/crc.c',
                                            'openrtx/src/core/golay.c',
                                            'tests/unit/DSTAR_slowdata.cpp']
                                           + dstar_src,
                                 kwargs  : unit_test_lean_opts)

dstar_frame_test = executable('dstar_frame_test',
                              sources : ['openrtx/src/core/crc.c',
                                         'openrtx/src/core/golay.c',
                                         'tests/unit/DSTAR_frame.cpp']
                                        + dstar_src,
                              kwargs  : unit_test_lean_opts)

dstar_voice_test = executable('dstar_voice_test',
                              sources : ['openrtx/src/core/crc.c',
                                         'openrtx/src/core/golay.c',
                                         'tests/unit/DSTAR_voice.cpp']
                                        + dstar_src,
                              kwargs  : unit_test_lean_opts)

dstar_modem_test = executable('dstar_modem_test',
                              sources : unit_test_src
                                        + ['tests/unit/DSTAR_modem.cpp'],
                              kwargs  : unit_test_opts)

vocoder_test = executable('vocoder_test',
                          sources : unit_test_src + ['tests/unit/vocoder.cpp'],
                          kwargs  : unit_test_opts)

# DMR
dmr_soft_test_opts = {'c_args'             : linux_c_args,
                      'cpp_args'           : linux_cpp_args +
      ['-DASSET_DIR="' + meson.project_source_root() / 'tests/unit/assets' + '"'],
                      'include_directories': ['openrtx/include',
                                              'platform/targets/linux'],
                      'dependencies'       : [catch2_dep],
                      'link_args'          : linux_l_args}

dmr_csbk_test = executable('dmr_csbk_test',
                           sources : unit_test_src + ['tests/unit/DMR_csbk.cpp'],
                           kwargs  : unit_test_opts)

dmr_csbk_control_test = executable('dmr_csbk_control_test',
                                   sources : unit_test_src + ['tests/unit/DMR_csbkControl.cpp'],
                                   kwargs  : unit_test_opts)

dmr_csbk_service_test = executable('dmr_csbk_service_test',
                                   sources : unit_test_src + ['tests/unit/DMR_csbkService.cpp'],
                                   kwargs  : unit_test_opts)

dmr_channel_access_test = executable('dmr_channel_access_test',
                                     sources : unit_test_src + ['tests/unit/DMR_channelAccess.cpp'],
                                     kwargs  : unit_test_opts)

dmr_ta_test = executable('dmr_ta_test',
                         sources : unit_test_src + ['tests/unit/DMR_talkerAlias.cpp'],
                         kwargs  : unit_test_opts)

dmr_data_header_test = executable('dmr_data_header_test',
                                  sources : unit_test_src + ['tests/unit/DMR_dataHeader.cpp'],
                                  kwargs  : unit_test_opts)

dmr_data_packet_test = executable('dmr_data_packet_test',
                                  sources : unit_test_src + ['tests/unit/DMR_dataPacket.cpp'],
                                  kwargs  : unit_test_opts)

dmr_ip_datagram_test = executable('dmr_ip_datagram_test',
                                  sources : unit_test_src + ['tests/unit/DMR_ipDatagram.cpp'],
                                  kwargs  : unit_test_opts)

dmr_text_message_test = executable('dmr_text_message_test',
                                   sources : unit_test_src + ['tests/unit/DMR_textMessage.cpp'],
                                   kwargs  : unit_test_opts)

dmr_location_test = executable('dmr_location_test',
                               sources : unit_test_src + ['tests/unit/DMR_location.cpp'],
                               kwargs  : unit_test_opts)

dmr_mnis_test = executable('dmr_mnis_test',
                           sources : unit_test_src + ['tests/unit/DMR_mnis.cpp'],
                           kwargs  : unit_test_opts)

dmr_data_control_test = executable('dmr_data_control_test',
                                   sources : unit_test_src + ['tests/unit/DMR_dataControl.cpp'],
                                   kwargs  : unit_test_opts)

dmr_lc_rotation_test = executable('dmr_lc_rotation_test',
                                  sources : unit_test_src + ['tests/unit/DMR_lcRotation.cpp'],
                                  kwargs  : unit_test_opts)

dmr_call_test = executable('dmr_call_test',
                           sources : unit_test_src + ['tests/unit/DMR_callControl.cpp'],
                           kwargs  : unit_test_opts)

dmr_receiver_test = executable('dmr_receiver_test',
                               sources : unit_test_src + ['tests/unit/DMR_receiver.cpp'],
                               kwargs  : unit_test_opts)

dmr_repeater_slot_test = executable('dmr_repeater_slot_test',
                                   sources : unit_test_src + ['tests/unit/DMR_repeaterSlot.cpp'],
                                   kwargs  : unit_test_opts)

dmr_voice_sequence_test = executable('dmr_voice_sequence_test',
                                     sources : unit_test_src + ['tests/unit/DMR_voiceSequence.cpp'],
                                     kwargs  : unit_test_opts)

dmr_soft_coding_test = executable('dmr_soft_coding_test',
                                  sources : dmr_soft_src + ['tests/unit/DMR_softCoding.cpp',
                                                            'openrtx/src/core/crc.c',
                                                            'openrtx/src/core/golay.c',
                                                            'openrtx/src/core/hamming.c'],
                                  kwargs  : dmr_soft_test_opts)

# DMR on a symbol modem: the demodulator fed symbols, and the baseband of
# dmr_symbols.cpp on the test's modem
dmr_symbols_test = executable('dmr_symbols_test',
                              sources : dmr_soft_src +
                                        ['tests/unit/DMR_symbols.cpp',
                                         'platform/drivers/baseband/dmr_symbols.cpp',
                                         'platform/mcu/x86_64/drivers/delays.c',
                                         'openrtx/src/core/crc.c',
                                         'openrtx/src/core/golay.c',
                                         'openrtx/src/core/hamming.c'],
                              kwargs  : unit_test_lean_opts)

dmr_soft_modem_test = executable('dmr_soft_modem_test',
                                 sources : unit_test_src + dmr_soft_src + ['tests/unit/DMR_softModem.cpp'],
                                 kwargs  : unit_test_opts)

dmr_soft_seam_test = executable('dmr_soft_seam_test',
                                sources : dmr_soft_src + ['tests/unit/DMR_softBaseband.cpp',
                                          'platform/drivers/baseband/dmr_soft.cpp',
                                          'openrtx/src/protocols/modem/BasebandInput.cpp',
                                          'openrtx/src/core/baseband_capture.c',
                                          'openrtx/src/protocols/modem/BasebandOutput.cpp',
                                          'openrtx/src/protocols/modem/SymbolSink.cpp',
                                          'openrtx/src/protocols/DMR/LinkControl.c',
                                          'openrtx/src/protocols/DMR/Csbk.c',
                                          'openrtx/src/protocols/DMR/DataHeader.c',
                                          'openrtx/src/protocols/DMR/DataPacket.c',
                                          'openrtx/src/protocols/DMR/TalkerAlias.c',
                                          'openrtx/src/protocols/DMR/LcRotation.c',
                                          'openrtx/src/protocols/DMR/VoiceFrame.c',
                                          'openrtx/src/protocols/DMR/VoiceSequence.c',
                                          'openrtx/src/core/crc.c',
                                          'openrtx/src/core/golay.c',
                                          'openrtx/src/core/hamming.c'],
                                # The baseband streams of a radio, faked: not
                                # the emulator's, which has no transmitter
                                c_args  : linux_c_args + ['-UPLATFORM_LINUX'],
                                cpp_args: linux_cpp_args + ['-UPLATFORM_LINUX'],
                                include_directories: ['tests/harness/dmr_soft',
                                                      'openrtx/include'],
                                dependencies: [threads_dep, catch2_dep],
                                link_args: linux_l_args)

opmode_dmr_test = executable('opmode_dmr_test',
                             sources : ['tests/unit/OpMode_DMR.cpp',
                                        'openrtx/src/rtx/OpMode_DMR.cpp',
                                        'openrtx/src/protocols/DMR/Receiver.c',
                                        'openrtx/src/protocols/DMR/CallControl.c',
                                        'openrtx/src/protocols/DMR/LinkControl.c',
                                        'openrtx/src/protocols/DMR/Csbk.c',
                                        'openrtx/src/protocols/DMR/CsbkControl.c',
                                        'openrtx/src/protocols/DMR/CsbkService.c',
                                        'openrtx/src/protocols/DMR/ChannelAccess.c',
                                        'openrtx/src/protocols/DMR/TalkerAlias.c',
                                        'openrtx/src/protocols/DMR/LcRotation.c',
                                        'openrtx/src/protocols/DMR/DataControl.c',
                                        'openrtx/src/protocols/DMR/DataHeader.c',
                                        'openrtx/src/protocols/DMR/DataPacket.c',
                                        'openrtx/src/protocols/DMR/IpDatagram.c',
                                        'openrtx/src/protocols/DMR/TextMessage.c',
                                        'openrtx/src/protocols/DMR/Location.c',
                                        'openrtx/src/protocols/DMR/Mnis.c',
                                        'openrtx/src/core/crc.c'],
                             c_args  : linux_c_args + ['-DCONFIG_DMR_DEBUG'],
                             cpp_args: linux_cpp_args + ['-DCONFIG_DMR_DEBUG'],
                             include_directories: ['openrtx/include',
                                                   'platform/targets/linux'],
                             dependencies: [catch2_dep],
                             link_args: linux_l_args)

opmode_dmr_novoice_test = executable('opmode_dmr_novoice_test',
                             sources : ['tests/unit/OpMode_DMR.cpp',
                                        'openrtx/src/rtx/OpMode_DMR.cpp',
                                        'openrtx/src/protocols/DMR/Receiver.c',
                                        'openrtx/src/protocols/DMR/CallControl.c',
                                        'openrtx/src/protocols/DMR/LinkControl.c',
                                        'openrtx/src/protocols/DMR/Csbk.c',
                                        'openrtx/src/protocols/DMR/CsbkControl.c',
                                        'openrtx/src/protocols/DMR/CsbkService.c',
                                        'openrtx/src/protocols/DMR/ChannelAccess.c',
                                        'openrtx/src/protocols/DMR/TalkerAlias.c',
                                        'openrtx/src/protocols/DMR/LcRotation.c',
                                        'openrtx/src/protocols/DMR/DataControl.c',
                                        'openrtx/src/protocols/DMR/DataHeader.c',
                                        'openrtx/src/protocols/DMR/DataPacket.c',
                                        'openrtx/src/protocols/DMR/IpDatagram.c',
                                        'openrtx/src/protocols/DMR/TextMessage.c',
                                        'openrtx/src/protocols/DMR/Location.c',
                                        'openrtx/src/protocols/DMR/Mnis.c',
                                        'openrtx/src/core/crc.c'],
                             c_args  : linux_c_args + ['-DCONFIG_DMR_DEBUG', '-DCONFIG_DMR_NO_VOICE'],
                             cpp_args: linux_cpp_args + ['-DCONFIG_DMR_DEBUG', '-DCONFIG_DMR_NO_VOICE'],
                             include_directories: ['openrtx/include',
                                                   'platform/targets/linux'],
                             dependencies: [catch2_dep],
                             link_args: linux_l_args)

dmr_audio_test = executable('dmr_audio_test',
                            sources : ['tests/unit/dmr_audio.cpp',
                                       'openrtx/src/core/dmr_audio.c',
                                       'openrtx/src/core/mic_frame.c',
                                       'openrtx/src/core/dsp.cpp',
                                       'openrtx/src/protocols/DMR/VoiceFrame.c'],
                            c_args  : linux_c_args,
                            cpp_args: linux_cpp_args,
                            include_directories: ['tests/harness/dmr_audio',
                                                  'openrtx/include'],
                            dependencies: [threads_dep, catch2_dep],
                            link_args: linux_l_args)

dmr_audio_level_test = executable('dmr_audio_level_test',
                                  sources : ['tests/unit/dmr_audio_level.cpp',
                                             'openrtx/src/core/dmr_audio.c',
                                             'openrtx/src/core/mic_frame.c',
                                             'openrtx/src/core/dsp.cpp',
                                             'openrtx/src/protocols/DMR/VoiceFrame.c'],
                                  c_args  : linux_c_args,
                                  cpp_args: linux_cpp_args,
                                  include_directories: ['tests/harness/dmr_audio_level',
                                                        'openrtx/include'],
                                  dependencies: [threads_dep, catch2_dep],
                                  link_args: linux_l_args)

dmr_debug_test = executable('dmr_debug_test',
                            sources : ['tests/unit/dmr_debug.cpp',
                                       'openrtx/src/core/dmr_debug.c'],
                            c_args  : ['-std=gnu17', '-Dsniprintf=snprintf',
                                       '-Dvsniprintf=vsnprintf'],
                            cpp_args: ['-std=c++14'],
                            include_directories: ['tests/harness/dmr_debug',
                                                  'openrtx/include',
                                                  'platform/mcu/STM32F4xx'],
                            dependencies: [threads_dep, catch2_dep])

dmr_text_test = executable('dmr_text_test',
                           sources : ['openrtx/src/core/messages.c',
                                      'tests/unit/rtx_packet_stub.cpp',
                                      'openrtx/src/protocols/DMR/MessageSource.c',
                                      'tests/unit/DMR_messageSource.cpp'],
                           kwargs  : unit_test_lean_opts)

call_session_test = executable('call_session_test',
                               sources : ['tests/unit/call_session.cpp',
                                          'openrtx/src/core/call_session.c'],
                               kwargs  : unit_test_lean_opts)

tx_timeout_test = executable('tx_timeout_test',
                             sources : unit_test_src + ['tests/unit/TxTimeout.cpp'],
                             kwargs  : unit_test_opts)

golay_test = executable('golay_test',
                        sources : ['tests/unit/golay.cpp',
                                   'openrtx/src/core/golay.c'],
                        kwargs  : unit_test_lean_opts)

hamming_test = executable('hamming_test',
                          sources : ['tests/unit/hamming.cpp',
                                     'openrtx/src/core/hamming.c'],
                          kwargs  : unit_test_lean_opts)

crc_test = executable('crc_test',
                      sources : ['tests/unit/crc.cpp',
                                 'openrtx/src/core/crc.c'],
                      kwargs  : unit_test_lean_opts)

bch_test = executable('bch_test',
                      sources : ['tests/unit/bch.cpp'],
                      kwargs  : unit_test_lean_opts)

reed_solomon_test = executable('reed_solomon_test',
                               sources : ['tests/unit/reed_solomon.cpp'],
                               kwargs  : unit_test_lean_opts)

trellis_test = executable('trellis_test',
                          sources : ['tests/unit/trellis.cpp'],
                          kwargs  : unit_test_lean_opts)

ringbuf_test = executable('ringbuf_test',
                          sources : ['tests/unit/ringbuf.cpp'],
                          kwargs  : unit_test_lean_opts)

# Built from input.c alone, to stub keyboard and system tick
input_repeat_test = executable('input_repeat_test',
                                sources : ['openrtx/src/core/input.c',
                                           'tests/unit/input_repeat.cpp'],
                                kwargs  : unit_test_lean_opts)

rtx_tx_disable_test = executable('rtx_tx_disable_test',
                                  sources : unit_test_src + ['tests/unit/rtx_tx_disable.cpp'],
                                  kwargs  : unit_test_opts)

m17_packet_disassembly_test = executable('m17_packet_disassembly_test',
                                         sources : unit_test_src + ['tests/unit/M17_packet_disassembly.cpp'],
                                         kwargs  : unit_test_opts)

m17_packet_framing_test = executable('m17_packet_framing_test',
                                     sources : unit_test_src + ['tests/unit/M17_packet_framing.cpp'],
                                     kwargs  : unit_test_opts)

m17_sms_packet_test = executable('m17_sms_packet_test',
                                  sources : unit_test_src + ['tests/unit/M17_sms_packet.cpp'],
                                  kwargs  : unit_test_opts)

m17_packet_opmode_test = executable('m17_packet_opmode_test',
                                     sources : unit_test_src + ['tests/unit/M17_packet_opmode.cpp'],
                                     kwargs  : unit_test_opts)

aprs_packet_test = executable('aprs_packet_test',
                              sources : unit_test_src + ['tests/unit/aprs_test_frame.cpp',
                                                        'tests/unit/APRS_packet.cpp',
                                                        'tests/unit/APRS_symbols.cpp'],
                              kwargs  : unit_test_opts)

aprs_test_opts = unit_test_opts + {'cpp_args' : linux_cpp_args +
      ['-DAPRS_ASSET_DIR="' + meson.project_source_root() / 'tests/unit/assets' + '"']}
aprs_test = executable('aprs_test',
                       sources : unit_test_src + ['tests/unit/APRS.cpp'],
                       kwargs  : aprs_test_opts)

aprs_rx_performance_test = executable('aprs_rx_performance_test',
                                      sources : unit_test_src
                                                + ['tests/platform/NoisyChannel.cpp',
                                                   'tests/platform/APRSSignal.cpp',
                                                   'tests/unit/APRS_rx_performance.cpp'],
                                      kwargs  : unit_test_opts + {'include_directories' : m17_signal_inc})

aprs_modulator_test = executable('aprs_modulator_test',
                                 sources : unit_test_src
                                           + ['tests/unit/APRS_modulator.cpp'],
                                 kwargs  : unit_test_opts)

aprs_position_test = executable('aprs_position_test',
                                sources : unit_test_src
                                          + ['tests/unit/APRS_position.cpp',
                                             'tests/unit/APRS_position_parse.cpp',
                                             'tests/unit/APRS_freq.cpp'],
                                kwargs  : unit_test_opts)

aprs_digipeater_test = executable('aprs_digipeater_test',
                                  sources : unit_test_src + ['tests/unit/APRS_digipeater.cpp'],
                                  kwargs  : unit_test_opts)

aprs_opmode_test = executable('aprs_opmode_test',
                              sources : unit_test_src
                                        + ['tests/unit/APRS_opmode.cpp'],
                              kwargs  : unit_test_opts)

csma_test = executable('csma_test',
                       sources : unit_test_src + ['tests/unit/csma_test.cpp'],
                       kwargs  : unit_test_opts)

# OpMode_APRS built for a radio with a frame modem, against a fake one
aprs_frame_modem_defs = ['-DCONFIG_FRAME_MODEM', '-DCONFIG_APRS']
aprs_frame_modem_test = executable('aprs_frame_modem_test',
                                   sources : ['openrtx/src/rtx/OpMode_APRS.cpp',
                                              'openrtx/src/core/csma.c',
                                              'openrtx/src/core/crc.c',
                                              'platform/mcu/x86_64/drivers/delays.c',
                                              'tests/unit/APRS_frame_modem.cpp']
                                             + aprs_src,
                                   kwargs  : unit_test_lean_opts + {
                                     'c_args'   : linux_c_args + aprs_frame_modem_defs,
                                     'cpp_args' : linux_cpp_args + aprs_frame_modem_defs})

# Built without unit_test_src: the stub replaces the rtx_addPacketRx() and
# rtx_addPacketTx() definitions from rtx.cpp. The CONFIG_MESSAGES_* sizes are
# pinned so the size arithmetic in the tests holds whatever the defaults in
# messages.c or a target's overrides are.
messages_test_defs = ['-DCONFIG_MESSAGES_MAX_ENTRIES=32',
                      '-DCONFIG_MESSAGES_POOL_BYTES=3200',
                      '-DCONFIG_MESSAGES_MAX_SOURCES=2',
                      '-DCONFIG_MESSAGES_RX_SLOTS=1']
messages_test = executable('messages_test',
                           sources : ['openrtx/src/core/messages.c',
                                      'tests/unit/rtx_packet_stub.cpp',
                                      'tests/unit/messages.cpp'],
                           kwargs  : unit_test_lean_opts + {
                             'c_args'   : linux_c_args + messages_test_defs,
                             'cpp_args' : linux_cpp_args + messages_test_defs})

aprs_msg_test = executable('aprs_msg_test',
                           sources : ['openrtx/src/core/messages.c',
                                      'openrtx/src/core/aprs_msg.c',
                                      'openrtx/src/core/aprs_traffic.c',
                                      'openrtx/src/core/aprs_settings.c',
                                      'openrtx/src/core/stations.c',
                                      'openrtx/src/protocols/APRS/packet.c',
                                      'openrtx/src/protocols/M17/AprsPacket.c',
                                      'openrtx/src/core/crc.c',
                                      'tests/unit/rtx_packet_stub.cpp',
                                      'tests/unit/aprs_test_frame.cpp',
                                      'tests/unit/aprs_msg.cpp'],
                           kwargs  : unit_test_lean_opts)

slip_test = executable('slip_test',
                       sources : unit_test_src + ['tests/unit/slip.cpp'],
                       kwargs  : unit_test_opts)

beacon_test = executable('beacon_test',
                         sources : unit_test_src + ['tests/unit/beacon_test.cpp'],
                         kwargs  : unit_test_opts)

m17_aprs_packet_test = executable('m17_aprs_packet_test',
                                  sources : unit_test_src + ['tests/unit/M17_aprs_packet.cpp'],
                                  kwargs  : unit_test_opts)

aprs_beacon_test = executable('aprs_beacon_test',
                              sources : ['openrtx/src/core/aprs_beacon.c',
                                         'openrtx/src/core/beacon.c',
                                         'openrtx/src/protocols/APRS/packet.c',
                                         'openrtx/src/protocols/M17/AprsPacket.c',
                                         'tests/unit/rtx_packet_stub.cpp',
                                         'tests/unit/aprs_beacon_test.cpp',
                                         'tests/unit/aprs_beacon_tick_test.cpp'],
                              kwargs  : unit_test_lean_opts)

aprs_source_test = executable('aprs_source_test',
                              sources : ['openrtx/src/core/messages.c',
                                         'openrtx/src/core/aprs_msg.c',
                                         'openrtx/src/core/aprs_traffic.c',
                                         'openrtx/src/core/aprs_settings.c',
                                         'openrtx/src/core/stations.c',
                                         'openrtx/src/protocols/APRS/packet.c',
                                         'openrtx/src/protocols/M17/AprsPacket.c',
                                         'openrtx/src/core/crc.c',
                                         'tests/unit/rtx_packet_stub.cpp',
                                         'tests/unit/aprs_source_stubs.cpp',
                                         'tests/unit/aprs_source_test.cpp'],
                              kwargs  : unit_test_lean_opts + {
                                'c_args'   : linux_c_args + messages_test_defs,
                                'cpp_args' : linux_cpp_args + messages_test_defs
                                             + ['-DAPRS_TEST_DATA="' + meson.project_source_root() / 'tests/unit/data' + '"']})

aprs_traffic_test = executable('aprs_traffic_test',
                               sources : ['openrtx/src/core/aprs_traffic.c',
                                          'openrtx/src/protocols/APRS/packet.c',
                                          'openrtx/src/core/crc.c',
                                          'tests/unit/aprs_traffic_test.cpp'],
                               kwargs  : unit_test_lean_opts)

aprs_settings_test = executable('aprs_settings_test',
                               sources : ['openrtx/src/core/aprs_settings.c',
                                          'tests/unit/aprs_settings_test.cpp'],
                               kwargs  : unit_test_lean_opts)

stations_test = executable('stations_test',
                           sources : ['openrtx/src/core/stations.c',
                                      'tests/unit/stations_test.cpp'],
                           kwargs  : unit_test_lean_opts)

aprs_qsy_test = executable('aprs_qsy_test',
                           sources : unit_test_src + ['tests/unit/aprs_qsy_test.cpp'],
                           kwargs  : unit_test_opts)

m17_sms_test = executable('m17_sms_test',
                          sources : ['openrtx/src/core/messages.c',
                                     'tests/unit/rtx_packet_stub.cpp',
                                     'openrtx/src/protocols/M17/MessageSource.cpp',
                                     'openrtx/src/protocols/M17/SmsPacket.cpp',
                                     'tests/unit/m17_sms.cpp'],
                          kwargs  : unit_test_lean_opts)

m17_ip_frame_test = executable('m17_ip_frame_test',
                               sources : unit_test_src + ['tests/unit/M17_ip_frame.cpp'],
                               kwargs  : unit_test_opts)

m17_ip_packet_test = executable('m17_ip_packet_test',
                                sources : unit_test_src + ['tests/unit/M17_ip_packet.cpp'],
                                kwargs  : unit_test_opts)

m17_jitter_buffer_test = executable('m17_jitter_buffer_test',
                                    sources : unit_test_src + ['tests/unit/M17_jitter_buffer.cpp'],
                                    kwargs  : unit_test_opts)

m17_reflector_client_test = executable('m17_reflector_client_test',
                                       sources : unit_test_src + ['tests/unit/M17_reflector_client.cpp'],
                                       kwargs  : unit_test_opts)

m17_reflector_link_test = executable('m17_reflector_link_test',
                                     sources : unit_test_src + ['tests/unit/M17_reflector_link.cpp'],
                                     kwargs  : unit_test_opts)



peer_test = executable('peer_test',
                       sources : unit_test_full_src + peer_core_src +
                                 ['tests/unit/peer.cpp',
                                  'tests/unit/chardev_loopback.cpp'],
                       kwargs  : unit_test_lean_opts +
                                 {'c_args' : linux_c_args + peer_args,
                                  'cpp_args' : linux_cpp_args + peer_args,
                                  'include_directories' : linux_inc + peer_inc})
peer_packets_test = executable('peer_packets_test',
                               sources : unit_test_full_src + peer_core_src +
                                         ['tests/unit/peer_packets.cpp',
                                          'tests/unit/chardev_loopback.cpp'],
                               kwargs  : unit_test_lean_opts +
                                         {'c_args' : linux_c_args + peer_args,
                                          'cpp_args' : linux_cpp_args + peer_args,
                                          'include_directories' : linux_inc + peer_inc})
id5100_store_test = executable('id5100_store_test',
                               sources : unit_test_src +
                                         ['tests/unit/id5100_store.cpp',
                                          'platform/targets/ID5100_main/store.c',
                                          'platform/drivers/NVM/M24M02.c'],
                               kwargs  : unit_test_opts)

id5100_fsk_test = executable('id5100_fsk_test',
                             sources : ['tests/unit/id5100_fsk.cpp',
                                        'platform/drivers/baseband/Id5100Fsk.cpp',
                                        'openrtx/src/core/crc.c'],
                             kwargs  : unit_test_lean_opts +
                                       {'include_directories' :
                                        ['platform/drivers/baseband',
                                         'openrtx/include']})

id5100_tuner_store_test = executable('id5100_tuner_store_test',
                                     sources : ['tests/unit/id5100_tuner_store.cpp',
                                                'platform/targets/ID5100_main/tuner_store.c',
                                                'openrtx/src/core/crc.c'],
                                     kwargs  : unit_test_lean_opts)

# The DSP boot-flash update relay against a model of Icom's Image A
id5100_dsp_update_test = executable('id5100_dsp_update_test',
                                    sources : ['tests/unit/id5100_dsp_update.cpp',
                                               'platform/targets/ID5100_main/dsp_update.c'],
                                    kwargs  : unit_test_lean_opts)

# OpenRTX's M17 frames, the reference the big-endian main is checked against
id5100_m17_bits_test = executable('id5100_m17_bits_test',
                                  sources : unit_test_src +
                                            ['platform/targets/ID5100_main/m17_bits.cpp',
                                             'tests/unit/id5100_m17_bits.cpp'],
                                  kwargs  : unit_test_opts)

# The id5100-dsp FSK feature's messages (dsp_fsk.c), on a stand-in link
id5100_dsp_fsk_test = executable('id5100_dsp_fsk_test',
                                 sources : ['tests/unit/id5100_dsp_fsk.cpp',
                                            'platform/targets/ID5100_main/dsp_fsk.c'],
                                 kwargs  : unit_test_lean_opts +
                                           {'include_directories' :
                                            ['platform/targets/ID5100_main',
                                             'openrtx/include']})

# The voice prompts' link messages and the DSP's PCM frames
id5100_voice_test = executable('id5100_voice_test',
                               sources : ['tests/unit/id5100_voice.cpp',
                                          'platform/targets/ID5100_main/dsp_m17.c'],
                               kwargs  : unit_test_lean_opts)

# The DSP's status, its 0.7 sections against id5100-dsp's protocol.md
id5100_dsp_status_test = executable('id5100_dsp_status_test',
                                    sources : ['tests/unit/id5100_dsp_status.cpp',
                                               'platform/targets/ID5100_main/dsp_m17.c'],
                                    kwargs  : unit_test_lean_opts)

# The DSP's AFSK1200 packet modem: its frames both ways, and its status
id5100_dsp_afsk_test = executable('id5100_dsp_afsk_test',
                                  sources : ['tests/unit/id5100_dsp_afsk.cpp',
                                             'platform/targets/ID5100_main/dsp_afsk.c',
                                             'platform/targets/ID5100_main/dsp_m17.c'],
                                  kwargs  : unit_test_lean_opts)

# The DSP as the symbol modem of P25 and D-STAR: their frames through the
# DSP's physical layer messages
id5100_dsp_phy_test = executable('id5100_dsp_phy_test',
                                 sources : unit_test_src +
                                           ['tests/unit/id5100_dsp_phy.cpp',
                                            'platform/targets/ID5100_main/dsp_phy.c'],
                                 kwargs  : unit_test_opts)

# OpMode_M17 on a remote modem: the test stands in for the modem and speaks
# the ID-5100 DSP's messages
m17_remote_def = ['-DCONFIG_M17_REMOTE_MODEM']
m17_remote_modem_test = executable('m17_remote_modem_test',
                                   sources : unit_test_full_src + m17_remote_src +
                                             ['platform/targets/ID5100_main/dsp_m17.c',
                                              'tests/unit/M17_remote_modem.cpp'],
                                   kwargs  : unit_test_lean_opts +
                                             {'c_args' : linux_c_args + m17_remote_def,
                                              'cpp_args' : linux_cpp_args + m17_remote_def})

id5100_dsp_vocoder_test = executable('id5100_dsp_vocoder_test',
                                     sources : unit_test_src +
                                               ['platform/targets/ID5100_main/dsp_vocoder.c',
                                                'tests/unit/ID5100_dsp_vocoder.cpp'],
                                     kwargs  : unit_test_opts)

rtxlink_link_test = executable('rtxlink_link_test',
                               sources : unit_test_src +
                                         ['tests/unit/rtxlink_link.cpp',
                                          'tests/unit/chardev_loopback.cpp'],
                               kwargs  : unit_test_opts)

test('M17 Golay Unit Test',   m17_golay_test)
test('ID-5100 DSP vocoder Unit Test', id5100_dsp_vocoder_test)
test('M17 Viterbi Unit Test', m17_viterbi_test)
test('M17 Demodulator Test',  m17_demodulator_test)
test('M17 RRC Test',          m17_rrc_test)
test('M17 Callsign Unit Test',          m17_callsign_test)
test('M17 Meta Text Unit Test',         m17_metatext_test)
test('Codeplug Test',         cps_test)
test('Settings Test',         settings_test)
test('VFO Test', vfo_test)
test('ID5100 SUB Test',       id5100_sub_test)
test('ID-5100 Calibration Test', id5100_cal_test)
test('ID-5100 Tuner Store Test', id5100_tuner_store_test)
test('ID-5100 DSP Update Test', id5100_dsp_update_test)
test('ID-5100 Voice Test', id5100_voice_test)
test('ID-5100 M17 Bits Test', id5100_m17_bits_test)
test('ID-5100 Fan Test', id5100_fan_test)
test('ID-5100 FSK Test', id5100_fsk_test)
test('ID-5100 DSP PHY Test', id5100_dsp_phy_test)
test('ID-5100 DSP Status Test', id5100_dsp_status_test)
test('ID-5100 DSP FSK Test', id5100_dsp_fsk_test)
## test('Linux InputStream Test', linux_inputStream_test)
test('minmea conversion Test', minmea_conversion_test)
test('UI Check Standby Test', ui_check_standby_test)
test('UI PTT Gate Test', ui_ptt_gate_test)
test('UI Event Queue Test', ui_event_queue_test)
test('UI Strings Test', ui_strings_test)
test('UI View Slot Test', ui_view_slot_test)
test('D-STAR Route Test', dstar_route_test)
test('Heard Test', heard_test)
test('UI Head Screens Test', ui_head_screens_test)
test('UI Screen Test', ui_screen_test)
test('UI Key Repeat Test', ui_key_repeat_test)
test('UI List Test', ui_list_test)
test('UI Text Input Test', ui_text_input_test)
test('UI Settings Test', ui_settings_test)
test('UI Tuners Test', ui_tuners_test)
test('M17 Packet Frame Test', m17_packet_test)
test('M17 Frame Decoder Test', m17_decoder_test)
test('DSP Oversampling Test', dsp_oversampling_test)
test('DSP Low Pass Decimator Test', dsp_lowpass_test)
test('DSP DC Block Test',    dsp_dcblock_test)
test('DSP Low Pass Interpolator Test', dsp_interpolator_test)
test('DSP AGC Test',         dsp_agc_test)
test('Modem Gardner TED Test', modem_gardner_test)
test('GFX Text Test',        gfx_text_test)
test('S-Level Test', slevel_test)
test('GFX Band Test',        gfx_band_test)
test('GFX Framebuffer Test', gfx_frame_test)
test('GFX Fill Test',        gfx_fill_tests['gfx_fill_test'])
test('GFX Fill Band Test',   gfx_fill_tests['gfx_fill_band_test'])
test('GFX Fill Mono Test',   gfx_fill_tests['gfx_fill_bw_test'])
test('Audio Codec Test',     audio_codec_test)
test('M17 Baseband Replay Test', m17_replay_test, timeout : 120) # ~40 s in CI with coverage
test('Ring Buffer Test', ringbuf_test)
test('TX Timeout Test', tx_timeout_test)
test('Call Session Test', call_session_test)
test('DMR CSBK Test', dmr_csbk_test)
test('DMR CSBK Control Test', dmr_csbk_control_test)
test('DMR CSBK Service Test', dmr_csbk_service_test)
test('DMR Channel Access Test', dmr_channel_access_test)
test('DMR Talker Alias Test', dmr_ta_test)
test('DMR Data Header Test', dmr_data_header_test)
test('DMR Data Packet Test', dmr_data_packet_test)
test('DMR IP Datagram Test', dmr_ip_datagram_test)
test('DMR Text Message Test', dmr_text_message_test)
test('DMR Location Test', dmr_location_test)
test('DMR MNIS Test', dmr_mnis_test)
test('DMR Data Control Test', dmr_data_control_test)
test('DMR Link Control Rotation Test', dmr_lc_rotation_test)
test('DMR Call Control Test', dmr_call_test)
test('DMR Receiver Test', dmr_receiver_test)
test('DMR Repeater Slot Test', dmr_repeater_slot_test)
test('DMR Voice Sequence Test', dmr_voice_sequence_test)
test('DMR Software Baseband Coding Test', dmr_soft_coding_test)
test('DMR Software Baseband Modem Test', dmr_soft_modem_test)
test('DMR Symbol Modem Test', dmr_symbols_test)
test('DMR Software Baseband Seam Test', dmr_soft_seam_test)
test('DMR Operating Mode Test', opmode_dmr_test)
test('DMR Voice Pipeline Test', dmr_audio_test)
test('DMR Encode Level Test', dmr_audio_level_test)
test('DMR Debug Tap Test', dmr_debug_test)
test('DMR Text Message Source Test', dmr_text_test)
test('Viterbi Unit Test', viterbi_test)
test('GMSK Unit Test', gmsk_test)
test('D-STAR Header Unit Test', dstar_header_test)
test('D-STAR Slow Data Unit Test', dstar_slowdata_test)
test('D-STAR Frame Unit Test', dstar_frame_test)
test('D-STAR Voice Frame Unit Test', dstar_voice_test)
test('D-STAR Modem Loopback Test', dstar_modem_test)
test('Vocoder Test', vocoder_test)
test('P25 Audio Queue Test', p25_audio_queue_test)
test('P25 o25 Modem Loopback Unit Test', p25_o25_loopback_test)
test('P25 CQPSK Receive Test', p25_cqpsk_test)
test('P25 o25 NID Unit Test', p25_o25_nid_test)
test('P25 o25 Golay Erasure Unit Test', p25_o25_golay_test)
test('P25 o25 Hamming Erasure Unit Test', p25_o25_hamming_test)
test('P25 o25 Framing Unit Test', p25_o25_framing_test)
test('P25 Trellis Unit Test', p25_trellis_test)
test('P25 Reed-Solomon Unit Test', p25_reed_solomon_test)
test('P25 Squelch Unit Test', p25_squelch_test)
test('P25 Header and Link Data Unit Test', p25_data_test)
test('P25 BAAB-B Annex B Vector Test', p25_baab_test)
test('P25 IMBE Concealment Unit Test', p25_imbe_concealment_test)
test('P25 TSBK Unit Test', p25_tsbk_test)
test('P25 Trunk Follow Unit Test', p25_trunk_follow_test)
test('P25 Link Control Unit Test', p25_link_control_test)
test('P25 Trunk Control Channel Loopback Test', p25_trunk_loopback_test)
test('P25 Frequency Offset Unit Test', p25_frequency_offset_test)
test('P25 Trunk Site Unit Test', p25_trunk_site_test)
test('P25 Channel Plan Unit Test', p25_channel_plan_test)
test('P25 PDU Packet Test', p25_pdu_test)
test('P25 PDU Modem Loopback Test', p25_pdu_loopback_test)
test('P25 SMS Packet Test', p25_sms_packet_test)
test('Golay Unit Test', golay_test)
test('Hamming Unit Test', hamming_test)
test('CRC Test', crc_test)
test('BCH Unit Test', bch_test)
test('Reed-Solomon Unit Test', reed_solomon_test)
test('Trellis Unit Test', trellis_test)
test('Input Repeat Test',    input_repeat_test)
test('RTX TX Disable Test', rtx_tx_disable_test)
test('M17 Packet Disassembly Test', m17_packet_disassembly_test)
test('M17 Packet Framing Test', m17_packet_framing_test)
test('M17 SMS Packet Test', m17_sms_packet_test)
test('M17 Packet OpMode Test', m17_packet_opmode_test)
test('Messages Test', messages_test)
test('M17 SMS Source Test', m17_sms_test)
test('Volume Filter Test', volume_test)
test('M17 IP Frame Test', m17_ip_frame_test)
test('M17 IP Packet Test', m17_ip_packet_test)
test('M17 Jitter Buffer Test', m17_jitter_buffer_test)
test('M17 Reflector Client Test', m17_reflector_client_test)
test('M17 Reflector Link Test', m17_reflector_link_test)
test('rtxlink Link Test', rtxlink_link_test)
test('Peer Test', peer_test)
test('Peer Packets Test', peer_packets_test)
test('ID-5100 Store Test', id5100_store_test)
test('M17 Remote Modem Test', m17_remote_modem_test)
test('APRS Packet Test', aprs_packet_test)
test('APRS Test', aprs_test)
test('APRS RX Performance Test', aprs_rx_performance_test)
test('APRS Modulator Test', aprs_modulator_test)
test('APRS Position Test', aprs_position_test)
test('APRS Digipeater Test', aprs_digipeater_test)
test('APRS OpMode Test', aprs_opmode_test)
test('CSMA Test', csma_test)
test('APRS Frame Modem Test', aprs_frame_modem_test)
test('ID-5100 DSP AFSK Test', id5100_dsp_afsk_test)
test('APRS Message Source Test', aprs_msg_test)
test('Slip Test', slip_test)
test('Beacon Test', beacon_test)
test('M17 APRS Packet Test', m17_aprs_packet_test)
test('APRS Beacon Producer Test', aprs_beacon_test)
test('APRS Source Test', aprs_source_test)
test('APRS Traffic Test', aprs_traffic_test)
test('Stations Test', stations_test)
test('APRS Settings Test', aprs_settings_test)
test('APRS QSY Test', aprs_qsy_test)
