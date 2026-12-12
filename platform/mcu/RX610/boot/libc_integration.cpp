/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * newlib console hooks: no console, stdout/stderr are dropped. On the RX,
 * size_t is unsigned long, so these return _ssize_t (long), not int.
 */
#include <reent.h>
#include <errno.h>
#include <unistd.h>

extern "C" {

_ssize_t _write_r(struct _reent *ptr, int fd, const void *buf, size_t cnt)
{
    (void) buf;
    if(fd == STDOUT_FILENO || fd == STDERR_FILENO)
        return cnt;

    ptr->_errno = EBADF;
    return -1;
}

_ssize_t _read_r(struct _reent *ptr, int fd, void *buf, size_t cnt)
{
    (void) buf;
    (void) cnt;
    if(fd == STDIN_FILENO)
        return 0;

    ptr->_errno = EBADF;
    return -1;
}

}
