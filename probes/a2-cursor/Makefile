# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS against the RenkuOS libdrm, found through pkg-config: set
# PKG_CONFIG_PATH to its meson-uninstalled folder to use a build tree.
# Built as libdrm and the accelerant are, with positive POSIX errors, so
# errno compares with EACCES as libdrm sets it.

CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -Werror -DB_USE_POSITIVE_POSIX_ERRORS \
	$(shell pkg-config --cflags libdrm)
LDLIBS += $(shell pkg-config --libs libdrm) -lposix_error_mapper

a2_cursor: a2_cursor.c
	$(CC) $(CFLAGS) -o $@ a2_cursor.c $(LDLIBS)

clean:
	rm -f a2_cursor

.PHONY: clean
