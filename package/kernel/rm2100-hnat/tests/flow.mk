# SPDX-License-Identifier: GPL-2.0-only
TOPDIR := $(CURDIR)
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

TEST_DIR := $(TOPDIR)/package/kernel/rm2100-hnat/tests
TEST_OUT := $(TOPDIR)/build_dir/rm2100/flow-test
HNAT_DIR := $(wildcard $(KERNEL_BUILD_DIR)/rm2100-hnat-*)

.PHONY: test-flow
test-flow:
	test -f "$(HNAT_DIR)/hnat.h"
	mkdir -p "$(TEST_OUT)"
	$(KERNEL_MAKE) M="$(TEST_DIR)" MO="$(TEST_OUT)" RM2100_DIR="$(HNAT_DIR)" \
		RM2100_INCDIR="$(INCLUDE_DIR)" flow_test.o
	$(TARGET_CC) -static "$(TEST_OUT)/flow_test.o" -o "$(TEST_OUT)/flow_test"
	qemu-mipsel "$(TEST_OUT)/flow_test"
