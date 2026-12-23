#!/usr/bin/env python3
"""SAtella Voice V219.2 — Offline ELF64 AArch64 Auditor (uses readelf)."""
import argparse
import re
import subprocess
import sys

REQUIRED_AML_EXPORTS = {"OnModLoad", "OnAllModsLoaded", "__GetModInfo"}
FORBIDDEN_NEEDED_SUBSTR = ("termux", "libstdc++", "libc++_shared", "libgcc_s")
ALLOWED_ANDROID_NEEDED = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so"}


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True, check=False)


def audit(path: str) -> int:
    fails = []
    warns = []

    hdr = run(["readelf", "-h", path])
    if hdr.returncode != 0:
        print(f"FAIL: readelf -h failed: {hdr.stderr.strip()}")
        return 2

    htext = hdr.stdout
    is_elf64 = "ELF64" in htext
    is_aarch64 = "AArch64" in htext
    is_dyn = bool(re.search(r"Type:\s+DYN\b", htext))

    print(f"FILE: {path}")
    print(f"  ELF64={is_elf64} AArch64={is_aarch64} ET_DYN={is_dyn}")
    if not is_elf64:
        fails.append("Not ELF64")
    if not is_aarch64:
        fails.append("Not AArch64 (x86_64 stub is NOT a valid Android plugin)")
    if not is_dyn:
        fails.append("Not ET_DYN (expected shared object .so)")

    dynamic = run(["readelf", "-d", path])
    if dynamic.returncode: fails.append("readelf -d failed")
    dyn = dynamic.stdout
    needed = re.findall(r"\(NEEDED\).*?\[([^\]]+)\]", dyn)
    runpaths = re.findall(r"\((RUNPATH|RPATH)\).*?\[([^\]]+)\]", dyn)
    print(f"  DT_NEEDED: {needed}")
    print(f"  RUNPATH/RPATH: {runpaths}")

    for lib in needed:
        low = lib.lower()
        if any(s in low for s in FORBIDDEN_NEEDED_SUBSTR):
            fails.append(f"Forbidden/undesired DT_NEEDED: {lib}")
        elif lib not in ALLOWED_ANDROID_NEEDED:
            warns.append(f"Non-standard DT_NEEDED (verify Bionic/AML): {lib}")

    for kind, val in runpaths:
        if "termux" in val.lower() or "/data/data/" in val.lower():
            fails.append(f"Private Termux {kind}: {val}")
        else:
            fails.append(f"Unexpected {kind}: {val}")

    reloc = run(["readelf", "-rW", path])
    if reloc.returncode: fails.append("readelf -rW failed")
    rels = reloc.stdout
    rel_count = len(re.findall(r"R_AARCH64_|R_X86_64_", rels))
    print(f"  Relocations: {rel_count}")

    dynsyms = run(["readelf", "--dyn-syms", "-W", path])
    allsyms = run(["readelf", "-sW", path])
    if dynsyms.returncode or allsyms.returncode: fails.append("symbol inspection failed")
    syms = dynsyms.stdout
    exports = set()
    undefs = []
    for line in syms.splitlines():
        parts = line.split()
        if len(parts) < 8 or not parts[0].endswith(":"):
            continue
        ndx, name = parts[6], parts[7]
        if ndx == "UND":
            undefs.append(name)
        elif parts[4] in ("GLOBAL", "WEAK") and parts[5] in ("DEFAULT", "PROTECTED"):
            exports.add(name.split("@")[0])

    print(f"  Dynamic UND symbols: {len(undefs)}")
    missing_aml = sorted(REQUIRED_AML_EXPORTS - exports)
    if missing_aml:
        fails.append(f"Missing AML exports: {missing_aml}")
    else:
        print(f"  AML exports: OK ({sorted(REQUIRED_AML_EXPORTS)})")

    if re.search(r"\bGlossHookDelete(?:All)?\b", allsyms.stdout + rels):
        fails.append("Forbidden symbol reference: GlossHookDelete")

    for w in warns:
        print(f"  WARN: {w}")
    for f in fails:
        print(f"  FAIL: {f}")

    if fails:
        print("AUDIT RESULT: FAIL")
        return 1
    print("AUDIT RESULT: PASS" + (" (with warnings)" if warns else ""))
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Audit ELF64 AArch64 shared library for Android/AML.")
    ap.add_argument("elf", help="Path to ELF file (.so or .o)")
    args = ap.parse_args()
    return audit(args.elf)


if __name__ == "__main__":
    sys.exit(main())
