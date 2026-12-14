# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS, with the libglvnd and Mesa development packages
# (docs/SETUP.md): EGL and libOpenGL from glvnd, and libbe.

CXXFLAGS ?= -O2 -g
CXXFLAGS += -Wall -Wextra -Werror

m10_gl: m10_gl.cpp
	$(CXX) $(CXXFLAGS) -o $@ m10_gl.cpp -lEGL -lOpenGL -lbe

clean:
	rm -f m10_gl

.PHONY: clean
