#!/usr/bin/env python3
"""Synthetic fixture tests; no external modules or device content."""
import contextlib
import errno
import io
import json
import os
from pathlib import Path
import struct
import tempfile
from types import SimpleNamespace
from unittest import mock
import verify_termux as v

def reject_read(path, **kwargs):
    try:
        v.read_regular(path, **kwargs)
    except (OSError, ValueError):
        return
    raise AssertionError("unsafe read accepted")


def traversal_fixtures(root):
    directory = root / "directory"
    directory.mkdir()
    leaf = directory / "file"
    v.exclusive_file(leaf, "safe")
    alias = root / "directory_alias"
    alias.symlink_to(directory, target_is_directory=True)
    reject_read(alias / "file")
    reject_read(alias)
    reject_read(directory)
    reject_read(leaf, limit=3)
    reject_read(directory / ".." / "directory" / "file")
    reject_read(root / "missing")
    fifo = root / "fifo"
    os.mkfifo(fifo)
    reject_read(fifo)

    if hasattr(os, "O_PATH"):
        real_open = os.open
        calls = []
        def search_only(path, flags, *args, **kwargs):
            calls.append((path, flags))
            if flags & os.O_DIRECTORY and not flags & os.O_PATH:
                raise PermissionError(errno.EACCES, "synthetic Android denial")
            return real_open(path, flags, *args, **kwargs)
        with mock.patch.object(v.os, "open", side_effect=search_only):
            assert v.read_regular(leaf) == b"safe"
            reject_read(alias / "file")
        assert calls[0][0] == "/" and calls[0][1] & os.O_PATH
        for _, flags in calls:
            assert flags & os.O_NOFOLLOW and flags & os.O_CLOEXEC
            if flags & os.O_DIRECTORY:
                assert flags & os.O_PATH
        print("O_PATH ANDROID SEARCH-ONLY SIMULATION: PASS")
    else:
        print("O_PATH SIMULATION: SKIP (platform lacks O_PATH)")


def report_fixtures(root):
    meta = {"commit": "synthetic"}
    sentinel = "PRIVATE_FIXTURE_LOG_NOT_FOR_CLIPBOARD"
    for scenario in ("normal", "read_denied", "collision"):
        work = root / scenario
        work.mkdir()
        v.exclusive_file(work / "fixture.log", sentinel)
        runner = v.Runner(work)
        runner.rows.append({"name": "FIXTURE", "status": "SKIP", "detail": sentinel})
        if scenario == "collision":
            v.exclusive_file(work / "FINAL_TERMUX_REPORT.json", "untouched")
        output = io.StringIO()
        with contextlib.ExitStack() as stack:
            stack.enter_context(contextlib.redirect_stdout(output))
            stack.enter_context(mock.patch.object(v.platform, "machine", return_value="aarch64"))
            stack.enter_context(mock.patch.object(v.shutil, "which", return_value="/fake/clipboard"))
            clipboard = stack.enter_context(mock.patch.object(
                v.subprocess, "run", return_value=SimpleNamespace(returncode=0)))
            if scenario == "read_denied":
                stack.enter_context(mock.patch.object(v, "read_regular", side_effect=
                    PermissionError(errno.EACCES, sentinel)))
            rc = runner.finish(meta)
        clipboard.assert_called_once()
        copied = clipboard.call_args.kwargs["input"].decode()
        assert sentinel not in copied and sentinel not in output.getvalue()
        assert copied.endswith("\n") and "V221.1" in copied
        txt = work / "FINAL_TERMUX_REPORT.txt"
        hashes = work / "FINAL_TERMUX_SHA256SUMS.txt"
        assert txt.is_file()
        if scenario == "normal":
            assert rc == 77 and "FAIL=0" in copied
            assert json.loads((work / "FINAL_TERMUX_REPORT.json").read_text())["totals"]["FAIL"] == 0
            names = set()
            for line in hashes.read_text().splitlines():
                sha, name = line.split("  ", 1)
                assert sha == v.digest((work / name).read_bytes())
                names.add(name)
            assert names == {"fixture.log", "FINAL_TERMUX_REPORT.json", txt.name}
        else:
            assert rc == 1 and "FAIL=0" not in copied
            assert not hashes.exists()
            assert (work / "FINAL_TERMUX_STATUS.txt").read_text() == copied
            if scenario == "collision":
                assert (work / "FINAL_TERMUX_REPORT.json").read_text() == "untouched"
    print("REPORT FINALIZATION / SANITIZED CLIPBOARD: PASS (3 scenarios)")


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
        traversal_fixtures(root)
        report_fixtures(root)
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
