# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-2.0-or-later

project('mbelib_fx', 'c', default_options : ['c_std=c99'])

# mbelib-fx by AI5US (GPL-2.0-or-later, derived from mbelib-neo and mbelib):
# the fixed-point AMBE 3600x2400 vocoder of D-STAR voice, built as a static
# library the same way codec2 is. The encoder and its speech analysis are
# built (decoder_only.patch can leave them out); a firmware that does not
# transmit voice does not call them, and the linker drops them. IMBE is
# left out: P25 takes it from imbe_vocoder. Its Golay words are decoded by
# the firmware's golay23_decode() (golay_core.patch), which the firmware
# links.

# Revision of this overlay, which the firmware checks: meson applies an
# overlay only when it fetches the subproject, so a directory fetched with an
# older one keeps it. 2: the encoder is built.
mbelib_fx_overlay = 2

mbelib_fx_inc = include_directories('include')
mbelib_fx_args = ['-DMBEFX_ENABLE_AMBE=1',
                  '-DMBEFX_ENABLE_IMBE=0',
                  '-DMBEFX_ENABLE_AMBE_ENCODER=1',
                  '-DMBEFX_GOLAY_CORE=1']
openrtx_core_args = ['-I' + (meson.global_source_root() / 'openrtx/include')]
mbelib_fx_src = ['src/ambe.c',
                 'src/analysis.c',
                 'src/synth.c',
                 'src/ecc.c',
                 'src/fxmath.c',
                 'src/tables_common.c',
                 'src/tables_ecc.c',
                 'src/tables_ambe.c']

add_project_arguments('-w', language : 'c')

mbelib_fx = static_library('mbelib_fx',
                           mbelib_fx_src,
                           include_directories : mbelib_fx_inc,
                           c_args              : mbelib_fx_args + openrtx_core_args,
                           install             : false)

mbelib_fx_dep = declare_dependency(include_directories : mbelib_fx_inc,
                                   compile_args        : mbelib_fx_args,
                                   link_with           : mbelib_fx)
