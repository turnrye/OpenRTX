# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-2.0-or-later

project('mbelib_fx', 'c', default_options : ['c_std=c99'])

# mbelib-fx by AI5US (GPL-2.0-or-later, derived from mbelib-neo and mbelib):
# the fixed-point AMBE 3600x2400 decoder of D-STAR voice, built as a static
# library the same way codec2 is. Only the decoder: the encoder and the
# speech analysis are left out (decoder_only.patch), and so is IMBE, which
# P25 takes from imbe_vocoder. Its Golay words are decoded by the firmware's
# golay23_decode() (golay_core.patch), which the firmware links.

mbelib_fx_inc = include_directories('include')
mbelib_fx_args = ['-DMBEFX_ENABLE_AMBE=1',
                  '-DMBEFX_ENABLE_IMBE=0',
                  '-DMBEFX_ENABLE_AMBE_ENCODER=0',
                  '-DMBEFX_GOLAY_CORE=1']
openrtx_core_args = ['-I' + (meson.global_source_root() / 'openrtx/include')]
mbelib_fx_src = ['src/ambe.c',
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
