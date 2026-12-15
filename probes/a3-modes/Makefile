# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS; needs only the Be API (libbe).

CXXFLAGS ?= -O2 -g
CXXFLAGS += -Wall -Wextra -Werror
LDLIBS += -lbe

a3_modes: a3_modes.cpp
	$(CXX) $(CXXFLAGS) -o $@ a3_modes.cpp $(LDLIBS)

clean:
	rm -f a3_modes

.PHONY: clean
