/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <unistd.h>
#include <reent.h>
#include "interfaces/vcom.h"
#include "filesystem/file_access.h"

using namespace std;

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \internal
 * _write_r, write to a file
 */
int _write_r(struct _reent *ptr, int fd, const void *buf, size_t cnt)
{
    #ifdef ENABLE_STDIO
    if(fd == STDOUT_FILENO || fd == STDERR_FILENO)
    {
        vcom_writeBlock(buf, cnt);
        return cnt;
    }
    #else
    (void) ptr;
    (void) fd;
    (void) buf;
    (void) cnt;
    #endif

    /* If fd is not stdout or stderr */
    ptr->_errno = EBADF;
    return -1;
}

/**
 * \internal
 * _read_r, read from a file.
 */
int _read_r(struct _reent *ptr, int fd, void *buf, size_t cnt)
{
    #ifdef ENABLE_STDIO
    if(fd == STDIN_FILENO)
    {
        for(;;)
        {
            ssize_t r = vcom_readBlock(buf, cnt);
            if((r < 0) || (r == (ssize_t)(cnt))) return r;
        }
    }
    #else
    (void) ptr;
    (void) fd;
    (void) buf;
    (void) cnt;
    #endif

    /* If fd is not stdin */
    ptr->_errno = EBADF;
    return -1;
}

#ifndef ENABLE_STDIO
/**
 * \internal
 * __assert_func, called by a failed assert(). Without stdio there is no
 * console to print the failure to, so restart the system as abort() does,
 * through _exit(), instead of pulling in newlib's stdio printf, about 5 KB
 * of flash.
 */
void __assert_func(const char *file, int line, const char *func,
                   const char *expr)
{
    (void) file;
    (void) line;
    (void) func;
    (void) expr;

    _exit(1);
}
#endif

#ifdef __cplusplus
}
#endif
