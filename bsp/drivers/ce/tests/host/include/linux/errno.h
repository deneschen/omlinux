/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "mock_kernel.h"
/* glibc errno.h pulls constants from the host UAPI header. */
#include_next <linux/errno.h>
