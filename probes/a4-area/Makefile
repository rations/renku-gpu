# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS against the RenkuOS libdrm (libdrm_amdgpu), found through
# pkg-config: set PKG_CONFIG_PATH to its meson-uninstalled folder to use a
# build tree.

CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -Werror $(shell pkg-config --cflags libdrm_amdgpu)
LDLIBS += $(shell pkg-config --libs libdrm_amdgpu libdrm)

a4_area: a4_area.c
	$(CC) $(CFLAGS) -o $@ a4_area.c $(LDLIBS)

clean:
	rm -f a4_area

.PHONY: clean
