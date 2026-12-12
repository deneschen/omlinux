# SPDX-License-Identifier: GPL-2.0-or-later
#
# Host regression tests for bsp/drivers/ce/sunxi_ce_cdev.c.
# The driver is compiled against a mock kernel API; nothing here is built by
# kbuild and nothing touches a board.

CC ?= cc
CDEV_SRC ?= ../../sunxi_ce_cdev.c
BIN := ce_host_test
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter \
	  -Wno-sign-compare -Wno-pointer-sign -fno-strict-aliasing
CPPFLAGS += -Iinclude -DCE_CDEV_SRC='"$(CDEV_SRC)"'

all: check

$(BIN): test_ce_cdev.c mock_kernel.c include/mock_kernel.h $(CDEV_SRC)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ test_ce_cdev.c mock_kernel.c

check: $(BIN)
	./$(BIN)

verbose: $(BIN)
	./$(BIN) -v

clean:
	rm -f $(BIN)

.PHONY: all check verbose clean
