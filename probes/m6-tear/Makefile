# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS, with the Vulkan headers and loader packages (docs/SETUP.md).

CXXFLAGS ?= -O2 -g
CXXFLAGS += -Wall -Wextra -Werror

m6_tear: m6_tear.cpp
	$(CXX) $(CXXFLAGS) -o $@ m6_tear.cpp -lbe -lvulkan

clean:
	rm -f m6_tear

.PHONY: clean
