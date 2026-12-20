#!/usr/bin/env python3
# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Prints what a Windows minidump (such as an Unreal Engine crash report's
# UEMinidump.dmp, written under Wine) says about the crash: the exception code,
# its address, the module and offset the address falls in, and the module list.
#
#   minidump-info.py <file.dmp> [--modules]
#
# The format is Microsoft's (minidumpapiset.h): a MINIDUMP_HEADER, a directory
# of streams, ExceptionStream (6) and ModuleListStream (4) read here. Only reads
# the file; run it with python3 -I.

import struct
import sys


def read_string(data, rva):
    if rva == 0 or rva + 4 > len(data):
        return "?"
    (length,) = struct.unpack_from("<I", data, rva)
    raw = data[rva + 4:rva + 4 + length]
    return raw.decode("utf-16-le", "replace")


def main():
    if len(sys.argv) < 2:
        sys.exit("usage: minidump-info.py <file.dmp> [--modules]")
    data = open(sys.argv[1], "rb").read()
    if len(data) < 32:
        sys.exit("empty or cut short (%d bytes): no dump was written" % len(data))
    signature, version, count, directory = struct.unpack_from("<IIII", data, 0)
    if signature != 0x504D444D:  # "MDMP"
        sys.exit("not a minidump")
    streams = {}
    for i in range(count):
        kind, size, rva = struct.unpack_from("<III", data, directory + 12 * i)
        streams.setdefault(kind, (size, rva))

    modules = []
    if 4 in streams:
        size, rva = streams[4]
        (n,) = struct.unpack_from("<I", data, rva)
        for i in range(n):
            # MINIDUMP_MODULE is 108 bytes: base, size, checksum, time, name rva, ...
            base, msize, _, _, name_rva = struct.unpack_from(
                "<QIIII", data, rva + 4 + 108 * i)
            modules.append((base, msize, read_string(data, name_rva)))

    def where(address):
        for base, msize, name in modules:
            if base <= address < base + msize:
                return "%s+0x%x" % (name.split("\\")[-1], address - base)
        return "not in any module"

    if 6 in streams:
        size, rva = streams[6]
        thread_id, _ = struct.unpack_from("<II", data, rva)
        code, flags, record, address, nparams, _ = struct.unpack_from(
            "<IIQQII", data, rva + 8)
        params = struct.unpack_from("<%dQ" % min(nparams, 15), data, rva + 8 + 32)
        print("thread 0x%x: exception 0x%08x at 0x%x (%s)"
              % (thread_id, code, address, where(address)))
        print("parameters: " + " ".join("0x%x" % p for p in params))
    else:
        print("no exception stream")

    if "--modules" in sys.argv:
        for base, msize, name in sorted(modules):
            print("0x%016x %10d %s" % (base, msize, name))


main()
