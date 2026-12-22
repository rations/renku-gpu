# Copyright 2026, rations. MIT License.
# Builds on RenkuOS and on Linux. VULKAN_HEADERS: a directory holding vulkan/,
# if the compiler doesn't find it by itself.
CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra
VULKAN_HEADERS ?=

callcost: callcost.c
	$(CC) $(CFLAGS) $(if $(VULKAN_HEADERS),-I$(VULKAN_HEADERS)) -o $@ $< -lvulkan

clean:
	rm -f callcost
.PHONY: clean
