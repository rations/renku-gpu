# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS against the RenkuOS libdrm, found through pkg-config: set
# PKG_CONFIG_PATH to its meson-uninstalled folder to use a build tree.

CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -Werror $(shell pkg-config --cflags libdrm)
LDLIBS += $(shell pkg-config --libs libdrm)

a1_events: a1_events.c
	$(CC) $(CFLAGS) -o $@ a1_events.c $(LDLIBS)

clean:
	rm -f a1_events

.PHONY: clean
