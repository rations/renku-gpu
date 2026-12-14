# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS. a4_area needs the RenkuOS libdrm (libdrm_amdgpu), found through
# pkg-config: set PKG_CONFIG_PATH to its meson-uninstalled folder to use a
# build tree.

CFLAGS ?= -O2 -g
CXXFLAGS ?= -O2 -g
WARN = -Wall -Wextra -Werror

all: a4_area a4_direct

a4_area: a4_area.c
	$(CC) $(CFLAGS) $(WARN) $(shell pkg-config --cflags libdrm_amdgpu) \
		-o $@ a4_area.c $(shell pkg-config --libs libdrm_amdgpu libdrm)

# Needs only the system's kits: libbe for the application, libgame for
# BDirectWindow.
a4_direct: a4_direct.cpp
	$(CXX) $(CXXFLAGS) $(WARN) -o $@ a4_direct.cpp -lbe -lgame

clean:
	rm -f a4_area a4_direct

.PHONY: all clean
