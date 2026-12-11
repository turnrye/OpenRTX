project('libtetra', 'c', default_options : ['c_std=gnu17'])

# libtetra, the TETRA layer 2 and 3 library by Wojciech Kaczmarski SP5WWP
# (GPL-3.0-or-later), built as a static library the same way codec2 is.
#
# Its air interface encryption (src/crypto and src/tmo_crypto.c: TEA, TB5,
# TA61) is under another licence and restricted by ETSI. It is not part of
# OpenRTX: those files are never listed here, and the configuration header
# in include/tetra, which this build uses as it is, turns the feature off.

libtetra_inc = include_directories('include')
libtetra_src = ['src/common.c',
                'src/dmo_rx.c',
                'src/l1/burst.c',
                'src/l1/l1.c',
                'src/l2/coding.c',
                'src/l2/conv.c',
                'src/l2/dmo_mac.c',
                'src/l2/lmac.c',
                'src/l2/speech.c',
                'src/l2/tmo_mac.c',
                'src/l2/tmo_ul_mac.c',
                'src/l3/dmo_cc.c',
                'src/l3/lip.c',
                'src/l3/sds.c',
                'src/l3/tmo_l3.c',
                'src/l3/tmo_mle.c',
                'src/tmo_rx.c',
                'src/util/bits.c']

add_project_arguments('-w', language : 'c')

libtetra = static_library('tetra',
                          libtetra_src,
                          include_directories : [libtetra_inc,
                                                 include_directories('src')],
                          install : false)

libtetra_dep = declare_dependency(include_directories : libtetra_inc,
                                  link_with : libtetra)

# The builders of direct mode slots, which libtetra keeps with its tools:
# the transmit side of OpenRTX is made of them
dmo_scenario = static_library('dmo_scenario',
                              'tools/dmo_scenario.c',
                              include_directories : include_directories('src'),
                              dependencies : libtetra_dep,
                              install : false)
dmo_scenario_dep = declare_dependency(
    include_directories : include_directories('tools'),
    link_with : dmo_scenario)

# The internals of the receiver, for tests that play the base station
libtetra_internal_dep = declare_dependency(
    include_directories : include_directories('src'))

# Signal generators and a reference receiver, for the tests and the bench
if not meson.is_cross_build()
  cc    = meson.get_compiler('c')
  m_dep = cc.find_library('m', required : false)
  foreach tool : ['tetra_demod', 'tetra_rx', 'tetra_tmo_gen', 'tetra_dmo_gen']
    executable(tool,
               'tools' / tool + '.c',
               include_directories : include_directories('src'),
               link_with : dmo_scenario,
               dependencies : [libtetra_dep, m_dep])
  endforeach
endif
