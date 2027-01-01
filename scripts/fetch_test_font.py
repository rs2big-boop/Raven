#!/usr/bin/env python3
"""Fetch a hash-pinned, permissively licensed DejaVu test font.

This fixture is used only for CI, not copied into the Raven distribution.
The upstream font license is saved alongside the font.
"""
import argparse
import hashlib
import io
from pathlib import Path
import tarfile
import urllib.request

URL = "https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.tar.bz2"
ARCHIVE_SHA256 = "fa9ca4d13871dd122f61258a80d01751d603b4d3ee14095d65453b4e846e17d7"
FONT_SHA256 = "7da195a74c55bef988d0d48f9508bd5d849425c1770dba5d7bfc6ce9ed848954"
PREFIX = "dejavu-fonts-ttf-2.37/"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read_member(archive, member, maximum):
    info = archive.getmember(member)
    if not info.isfile() or info.size > maximum:
        raise RuntimeError(f"Invalid font fixture member: {member}")
    with archive.extractfile(info) as source:
        data = source.read(maximum + 1)
    if len(data) != info.size:
        raise RuntimeError(f"Incomplete font fixture member: {member}")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--archive", type=Path, help="Optional previously downloaded archive; checksum still verified")
    args = parser.parse_args()
    maximum = 16 * 1024 * 1024
    if args.archive:
        with args.archive.open("rb") as source:
            data = source.read(maximum + 1)
    else:
        request = urllib.request.Request(URL, headers={"User-Agent": "Raven-font-fixture/1"})
        with urllib.request.urlopen(request, timeout=60) as source:
            data = source.read(maximum + 1)
    if len(data) > maximum or sha(data) != ARCHIVE_SHA256:
        raise RuntimeError("DejaVu 2.37 archive checksum/size mismatch")
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:bz2") as archive:
        font = read_member(archive, PREFIX + "ttf/DejaVuSans.ttf", 2 * 1024 * 1024)
        license_text = read_member(archive, PREFIX + "LICENSE", 64 * 1024)
    if sha(font) != FONT_SHA256:
        raise RuntimeError("DejaVuSans.ttf checksum mismatch")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(font)
    args.out.with_name("DejaVu-LICENSE.txt").write_bytes(license_text)
    print(f"Verified DejaVu Sans 2.37: {args.out}")


if __name__ == "__main__":
    main()
