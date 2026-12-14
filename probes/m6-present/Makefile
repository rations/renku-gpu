# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS, with the Vulkan headers and loader packages (docs/SETUP.md).
# vksurfaceprobe.cpp itself keeps the licence it has where it came from (README.md).

CXXFLAGS ?= -O1 -g
CXXFLAGS += -Wall

vksurfaceprobe: vksurfaceprobe.cpp
	$(CXX) $(CXXFLAGS) -o $@ vksurfaceprobe.cpp -lbe -lvulkan

clean:
	rm -f vksurfaceprobe

.PHONY: clean
