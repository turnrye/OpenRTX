# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

# nanopb 0.4.9.1, the protobuf runtime of core/peer. Its sources are compiled
# with each firmware that uses them, with that firmware's flags.
project('nanopb', 'c', version : '0.4.9.1')

nanopb_inc = include_directories('.')
nanopb_src = files('pb_common.c', 'pb_encode.c', 'pb_decode.c')

# Embedded configuration: no error strings, no 64-bit fields, encode to and
# decode from buffers only. Every unit that includes pb.h needs the same.
nanopb_def = {'PB_NO_ERRMSG' : '', 'PB_WITHOUT_64BIT' : '',
              'PB_BUFFER_ONLY' : ''}
