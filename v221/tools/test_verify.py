#!/usr/bin/env python3
"""Synthetic fixture tests; no external modules or device content."""
import os
from pathlib import Path
import struct
import tempfile
import verify_termux as v

def main():
    with tempfile.TemporaryDirectory(prefix="satella_verify_fixture_") as tmp:
        root = Path(tmp)
        f = root / "regular"
        v.exclusive_file(f, "test")
        assert v.read_regular(f) == b"test"
        try:
            v.exclusive_file(f, "overwrite")
            raise AssertionError("overwrite accepted")
        except FileExistsError:
            pass
        link = root / "link"
        link.symlink_to(f)
        try:
            v.read_regular(link)
            raise AssertionError("symlink accepted")
        except OSError:
            pass
        out = root / "manifest.json"
        assert v.audit_historical(root, out) == 77
        try:
            v.audit_historical(root, out)
            raise AssertionError("manifest overwritten")
        except FileExistsError:
            pass

        # Synthetic file: virtual address is NOT file offset.
        base = 0x29000
        data = bytearray(0x5000)
        struct.pack_into("<16sHHIQQQIHHHHHH", data, 0,
                         b"\x7fELF\x02\x01\x01"+bytes(9), 3, 183, 1, 0, 64,
                         0, 0, 64, 56, 1, 0, 0, 0)
        struct.pack_into("<IIQQQQQQ", data, 64, 1, 5, 0x1000, base, base, 0x4000, 0x4000, 0x1000)
        for va, word in ((0x2948c, 0x94000e98), (0x295f4, 0x94000e3e),
                         (0x29748, 0x94000de9), (0x2ceec, 0xfc180fea)):
            struct.pack_into("<I", data, 0x1000+va-base, word)
        result = v.elf_npc(bytes(data))
        assert all(row["ok"] for row in result["callsites"])
        assert result["prologue"] == "0xfc180fea"
        assert result["callsites"][0]["file_offset"] == "0x148c"
        assert not result["ok"]  # hash mismatch, must not pass
        try:
            v.elf_npc(bytes(data[:80]))
            raise AssertionError("truncated ELF accepted")
        except ValueError:
            pass
    print("VERIFIER FIXTURES: PASS (exclusive, symlink, missing manifest, VA mapping, bad ELF)")
if __name__ == "__main__":
    main()
