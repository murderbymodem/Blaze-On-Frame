#!/usr/bin/env python3
"""Unpacks the parts of an SDK image that a compiler needs.

usage: unpack_sysroot.py <image.tar.gz> <folder>

The image's absolute links (/lib/...) would point at this computer's own files,
so they are rewritten to stay inside the folder. Anything else that would lead
outside it stops the unpacking (Python's "data" filter).
"""
import os
import sys
import tarfile

KEEP = ("lib", "lib64", "usr/include", "usr/lib", "usr/share/pkgconfig")


def main():
    archive, target = sys.argv[1:3]
    os.makedirs(target)
    with tarfile.open(archive, "r|gz") as tar:
        for member in tar:
            name = os.path.normpath(member.name)
            licence = name.startswith("usr/share/doc/") and name.endswith("/copyright")
            if not licence and not any(name == k or name.startswith(k + "/") for k in KEEP):
                continue
            member.name = name
            if member.issym() and member.linkname.startswith("/"):
                member.linkname = os.path.relpath(member.linkname.lstrip("/"), os.path.dirname(name) or ".")
            if member.isdir():
                member.mode |= 0o700
            tar.extract(member, target, filter="data")


main()
