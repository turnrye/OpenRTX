project('openacelp', 'c', default_options : ['c_std=gnu17'])

# OpenACELP, the TETRA speech codec (EN 300 395-2) by Wojciech Kaczmarski
# SP5WWP (GPL-3.0-or-later): fixed-point encoder and decoder, built as a
# static library the same way codec2 is.

openacelp_inc = include_directories('include')
openacelp_src = ['src/oa_bits.c',
                 'src/oa_dec.c',
                 'src/oa_dsp.c',
                 'src/oa_enc.c',
                 'src/oa_tables_tetra.c']

add_project_arguments('-w', language : 'c')

# On a Cortex-M4 or M7 the codec uses the saturating instructions through
# the ACLE intrinsics of arm_acle.h, which GCC has from version 10. With an
# older compiler it is told that the core has no such instructions, and
# falls back to its portable arithmetic, which gives the same results.
cc = meson.get_compiler('c')
if cc.get_id() == 'gcc' and cc.version().version_compare('<10')
  add_project_arguments('-U__ARM_FEATURE_DSP', language : 'c')
endif

openacelp = static_library('openacelp',
                           openacelp_src,
                           include_directories : [openacelp_inc,
                                                  include_directories('src')],
                           install : false)

openacelp_dep = declare_dependency(include_directories : openacelp_inc,
                                   link_with : openacelp)
