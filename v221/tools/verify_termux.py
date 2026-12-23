#!/usr/bin/env python3
"""Offline verifier. Only a pinned, clean, explicitly allowlisted tree is executed."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import resource
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BASE_FILES = {
    ".gitignore", "AGENTS.md", "README.md", "abi.S", "abi.cpp",
    "capture_queue.h", "monitor_metrics.h", "npc_capture.cpp", "test_capture.cpp",
    "test_monitor.cpp", "utf8_validator.h", "voice_arm64.S",
}
BRANCH = "experimental/v2192"
MODS = Path("/storage/emulated/0").resolve() / "Android_Unprotected/Data/com.rockstargames.gtasa/mods"
HISTORICAL = Path.home().resolve() / "SAtella_Bridge_Android/satella_voice_v2_1bfk8T/aml_voice_v2095_vkwtuu6d/build_v20953_gsvphysm"
GUARD_SHA = "16e8c7ac3cff1b9d0ea38cb52f9080c6b921c14d70c5ccda0ab89353de3d881b"
NPC_SHA = "0ac80be0d0d9424fc981592a051dfe9ec5525a6ad6e10c7c246d1e6e0f52430c"
SOURCES = ("credential_validator.h", "request_guard.cpp", "tts_engine.cpp",
           "https_native.cpp", "decoder.cpp", "wav_memory.cpp", "voice_native.cpp",
           "aml_voice_integrated.cpp")
# Heuristics only. Never print matches or arbitrary source lines.
SECRET = re.compile(rb"AIza[A-Za-z0-9_-]{35}|AQ\.[A-Za-z0-9_-]{20,}|"
                    rb"-----BEGIN [A-Z ]*PRIVATE KEY-----|"
                    rb"(?:gh[pousr]_|github_pat_|sk-(?:proj-)?)[A-Za-z0-9_-]{16,}|"
                    rb"(?i:(?:api[_ -]?key|access[_ -]?token|authorization|password|secret)"
                    rb"\s*[:=]\s*[\"'][^\r\n\"']{16,}[\"'])")
# C/C++ comment removal with string/character literal protection. Conservative
# token matching afterward also flags declarations and identifiers in strings.
LEX = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')
FORBIDDEN = re.compile(r"\bGlossHookDelete(?:All)?\b")
SKIP = 77


def read_regular(path, limit=128 * 1024 * 1024):
    """Reject symlinks in ALL path components, then use O_NOFOLLOW and fstat."""
    path = Path(path).absolute()
    # Android may allow search/traversal without directory enumeration.
    # O_PATH does not require read permission on the directory itself.
    # Never use a resolved leaf or fall back to following symbolic links.
    if not path.name or ".." in path.parts or limit < 0:
        raise ValueError("invalid regular file path or limit")
    directory_flags = (getattr(os, "O_PATH", os.O_RDONLY) | os.O_DIRECTORY |
                       os.O_NOFOLLOW | os.O_CLOEXEC)
    fd = os.open("/", directory_flags)
    try:
        if not stat.S_ISDIR(os.fstat(fd).st_mode):
            raise ValueError("root is not a directory")
        for part in path.parts[1:-1]:
            nxt = os.open(part, directory_flags, dir_fd=fd)
            try:
                if not stat.S_ISDIR(os.fstat(nxt).st_mode):
                    raise ValueError("intermediate path is not a directory")
            except BaseException:
                os.close(nxt)
                raise
            os.close(fd)
            fd = nxt
        item = os.open(path.name, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC |
                       os.O_NONBLOCK, dir_fd=fd)
        with os.fdopen(item, "rb") as file:
            s = os.fstat(file.fileno())
            if not stat.S_ISREG(s.st_mode) or s.st_size > limit:
                raise ValueError("nonregular or oversized file")
            data = file.read(limit + 1)
            end = os.fstat(file.fileno())
            if len(data) != s.st_size or len(data) > limit or (
                s.st_mtime_ns, s.st_ctime_ns, s.st_size
            ) != (end.st_mtime_ns, end.st_ctime_ns, end.st_size):
                raise ValueError("file changed during read")
            return data
    finally:
        os.close(fd)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def exclusive_file(path, data):
    with open(path, "x", encoding="utf-8") as file:
        file.write(data)


def git(*args, binary=False):
    result = subprocess.run(["git", "-C", str(ROOT), *args], check=True,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                            timeout=30)
    return result.stdout if binary else result.stdout.decode().strip()


def approved_tree(commit):
    if not re.fullmatch(r"[a-f0-9]{40}", commit):
        raise ValueError("expected full externally approved Git commit")
    if git("rev-parse", "HEAD") != commit or git("branch", "--show-current") != BRANCH:
        raise ValueError("commit or branch mismatch")
    if git("status", "--porcelain", "--untracked-files=all", "--ignored"):
        raise ValueError("working tree not clean (including ignored files)")
    tree = {}
    for record in git("ls-tree", "-rz", commit, binary=True).split(b"\0"):
        if not record:
            continue
        meta, name = record.split(b"\t", 1)
        mode, kind, sha = meta.decode().split()
        name = name.decode("utf-8")
        if mode not in ("100644", "100755") or kind != "blob" or not re.fullmatch(r"[a-zA-Z0-9_./-]+", name):
            raise ValueError("nonregular or unexpected Git entry")
        tree[name] = sha
    allowed = {s.strip() for s in read_regular(ROOT / "v2192/ALLOWED_FILES.txt").decode().splitlines()
               if s.strip() and not s.startswith("#")}
    if set(tree) != BASE_FILES | allowed:
        raise ValueError("tree does not match explicit allowlist")
    for name, sha in tree.items():
        data = read_regular(ROOT / name, 2 * 1024 * 1024)
        blob = hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()
        if blob != sha:
            raise ValueError("Git blob mismatch: " + name)
        if SECRET.search(data) and name.endswith((".cpp", ".h", ".S", ".sh")):
            raise ValueError("possible literal secret in allowlisted source: " + name)
        if name.startswith(("v2192/", "v220/", "v221/")) and name.endswith((".cpp", ".h", ".S")):
            source = data.decode("utf-8")
            source = LEX.sub(lambda m: " " if m.group().startswith(("//", "/*")) else m.group(), source)
            if FORBIDDEN.search(source):
                raise ValueError("forbidden source reference: " + name)
    checks = {}
    for line in read_regular(ROOT / "v2192/V218_SHA256SUMS.txt").decode().splitlines():
        sha, name = line.split()
        if name in checks or name not in BASE_FILES:
            raise ValueError("invalid baseline manifest")
        checks[name] = sha
    if set(checks) != BASE_FILES or any(digest(read_regular(ROOT / f)) != h for f, h in checks.items()):
        raise ValueError("baseline SHA256 mismatch")
    return {p: digest(read_regular(ROOT / p)) for p in sorted(tree)}


def snapshot_mods():
    # /storage/emulated/0 can be an Android-managed mount, not necessarily a symlink.
    # Never traverse children, inspect APKs, read config files or follow symlinks.
    if not MODS.is_dir():
        raise FileNotFoundError("mods directory unavailable")
    results = {}
    fd = os.open(MODS, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        for name in sorted(os.listdir(fd)):
            if not name.endswith(".so"):
                continue
            info = os.stat(name, dir_fd=fd, follow_symlinks=False)
            if not stat.S_ISREG(info.st_mode):
                raise ValueError("nonregular .so entry")
            # Directory has already been opened, and leaf is never followed.
            leaf = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=fd)
            with os.fdopen(leaf, "rb") as f:
                before = os.fstat(f.fileno())
                if not stat.S_ISREG(before.st_mode):
                    raise ValueError("nonregular .so")
                sha = hashlib.sha256()
                while True:
                    block = f.read(1024 * 1024)
                    if not block:
                        break
                    sha.update(block)
                after = os.fstat(f.fileno())
                if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                        after.st_size, after.st_mtime_ns, after.st_ctime_ns):
                    raise ValueError("mod changed during hashing")
                results[name] = {"size": before.st_size, "sha256": sha.hexdigest()}
    finally:
        os.close(fd)
    return results


def elf_npc(data):
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("not ELF64 little endian")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if header[1] != 3 or header[2] != 183:
        raise ValueError("not AArch64 ET_DYN")
    phoff, phsize, count = header[5], header[9], header[10]
    if phsize != 56 or not count or phoff + phsize * count > len(data):
        raise ValueError("invalid program header table")
    loads, notes = [], []
    for i in range(count):
        typ, flags, off, va, _, filesz, memsz, _ = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + phsize * i)
        if off + filesz > len(data):
            raise ValueError("segment exceeds file")
        if typ == 1:
            if filesz > memsz:
                raise ValueError("invalid PT_LOAD")
            loads.append((flags, off, va, filesz, memsz))
        if typ == 4:
            notes.append(data[off:off + filesz])
    def word(addr):
        offsets = [off + addr - va for flags, off, va, fs, _ in loads
                   if flags & 1 and va <= addr and addr + 4 <= va + fs]
        if len(offsets) != 1:
            raise ValueError("ambiguous/nonexecutable VA")
        return struct.unpack_from("<I", data, offsets[0])[0], offsets[0]
    results = []
    for addr, expected in ((0x2948c, 0x94000e98), (0x295f4, 0x94000e3e),
                           (0x29748, 0x94000de9)):
        insn, offset = word(addr)
        imm = insn & 0x3ffffff
        target = addr + ((imm - (1 << 26) if imm & (1 << 25) else imm) * 4)
        results.append({"va": hex(addr), "file_offset": hex(offset),
                        "word": hex(insn), "target": hex(target),
                        "ok": insn == expected and insn >> 26 == 0x25 and target == 0x2ceec})
    prologue, off = word(0x2ceec)
    build_ids = []
    for note in notes:
        pos = 0
        while pos + 12 <= len(note):
            ns, ds, typ = struct.unpack_from("<III", note, pos)
            pos += 12
            nend = pos + ns
            desc = pos + ((ns + 3) & ~3)
            end = desc + ((ds + 3) & ~3)
            if end > len(note):
                break
            if typ == 3 and note[pos:nend].rstrip(b"\0") == b"GNU":
                build_ids.append(note[desc:desc+ds].hex())
            pos = end
    return {"sha256": digest(data), "historical_sha_match": digest(data) == NPC_SHA,
            "loads": loads, "callsites": results, "prologue": hex(prologue),
            "prologue_file_offset": hex(off), "build_ids": build_ids,
            "ok": digest(data) == NPC_SHA and all(x["ok"] for x in results)
                  and prologue == 0xfc180fea}


def audit_historical(source, output):
    entries = []
    status = 0
    for name in SOURCES:
        try:
            data = read_regular(source / name, 4 * 1024 * 1024)
            sha = digest(data)
            match = bool(SECRET.search(data))
            # Only allowlisted filename references, never source lines.
            references = [p for p in SOURCES if p != name and p.encode() in data]
            guard_ok = name != "request_guard.cpp" or sha == GUARD_SHA
            entries.append({"name": name, "sha256": sha, "size": len(data),
                            "possible_secret": match, "guard_match": guard_ok, "references": references})
            if match or not guard_ok:
                status = 1
        except FileNotFoundError:
            entries.append({"name": name, "missing": True})
            if status == 0:
                status = SKIP
        except (OSError, ValueError):
            entries.append({"name": name, "unreadable_or_unsafe": True})
            status = 1
    exclusive_file(output, json.dumps({"entries": entries, "status": status,
        "note": "Heuristics are not proof of absence of secrets. No credential file or marker read."}, indent=2) + "\n")
    return status


class Runner:
    def __init__(self, work):
        self.work = work
        self.rows = []
        self.active = None
        self.compiler = shutil.which("clang++") or shutil.which("g++")
        self.env = {"PATH": os.environ.get("PATH", ""), "HOME": str(work),
                    "TMPDIR": str(work), "LC_ALL": "C", "LANG": "C"}
        if "PREFIX" in os.environ:
            self.env["PREFIX"] = os.environ["PREFIX"]

    def add(self, name, status, detail=""):
        row = {"name": name, "status": status, "detail": detail}
        self.rows.append(row)
        print(f"[{status}] {name}: {detail}", flush=True)

    def invoke(self, name, args, seconds=120):
        log = self.work / (name + ".log")
        with open(log, "xb") as out:
            try:
                self.active = subprocess.Popen(args, cwd=self.work, env=self.env,
                                               stdout=out, stderr=subprocess.STDOUT,
                                               start_new_session=True)
                try:
                    return self.active.wait(timeout=seconds)
                except subprocess.TimeoutExpired:
                    os.killpg(self.active.pid, signal.SIGKILL)
                    self.active.wait()
                    return 124
                except BaseException:
                    try:
                        os.killpg(self.active.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    self.active.wait()
                    raise
                finally:
                    self.active = None
            except OSError:
                return 126

    def status(self, name, rc, detail=""):
        self.add(name, "PASS" if rc == 0 else "SKIP" if rc == SKIP else "FAIL",
                 f"rc={rc}" + (f" / signal={-rc}" if rc < 0 else "") + ("; " + detail if detail else ""))

    def compile_run(self, name, files, args=(), extra=()):
        if not self.compiler:
            self.add(name, "SKIP", "compiler absent")
            return SKIP
        binary = self.work / name
        flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                 "-DSATELLA_V219_ALLOW_INSTALL=0", "-DSATELLA_V221_ALLOW_INSTALL=0"]
        if platform.machine() == "aarch64":
            flags.append("-ffixed-x18")
        rc = self.invoke(name + "_compile", [self.compiler, *flags, *extra,
                  *[str(ROOT / x) for x in files], "-o", str(binary)])
        if rc:
            self.status(name, rc, "compilation; log preserved")
            return rc
        rc = self.invoke(name + "_run", [str(binary), *args], 180)
        self.status(name, rc, "execution; log preserved" + ("; real memory read skipped separately" if "--skip-self-read" in args else ""))
        return rc

    def locks(self):
        if not self.compiler:
            self.add("INSTALL_LOCKS", "SKIP", "compiler absent")
            return
        check = self.work / "locks.cpp"
        exclusive_file(check, '#include "v221/hooks/aml_glosshook_v221.h"\nint main() {return 0;}\n')
        base = [self.compiler, "-std=c++17", "-fsyntax-only", "-I", str(ROOT), str(check)]
        ok = self.invoke("locks_zero", base) == 0
        for macro in ("SATELLA_V219_ALLOW_INSTALL", "SATELLA_V221_ALLOW_INSTALL"):
            rc = self.invoke(macro, [*base, "-D" + macro + "=1"])
            log = (self.work / (macro + ".log")).read_text(errors="replace")
            ok = ok and rc != 0 and macro + " must remain 0" in log
        self.add("INSTALL_LOCKS", "PASS" if ok else "FAIL", "0 compiles, 1 rejected by #error")

    def modules(self):
        # Detect the VM's self-read sandbox policy separately from queue logic.
        probe = self.work / "self_read.cpp"
        exclusive_file(probe, """#include <sys/uio.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
int main() {
    char a='A', b=0;
    iovec l{&b,1}, r{&a,1};
    ssize_t n=process_vm_readv(getpid(),&l,1,&r,1,0);
    int e=errno;
    printf("rc=%zd errno=%d\\n",n,e);
    if(n==1 && b=='A') return 0;
    return (n<0 && (e==EPERM || e==EACCES || e==ENOSYS)) ? 77 : 1;
}
""")
        read_rc = SKIP
        if self.compiler:
            exe = self.work / "self_read"
            read_rc = self.invoke("self_read_compile", [self.compiler, str(probe), "-o", str(exe)])
            if read_rc == 0:
                read_rc = self.invoke("self_read_run", [str(exe)])
        if read_rc == SKIP and platform.machine() == "aarch64":
            self.add("SELF_MEMORY_READ", "FAIL", "required syscall unavailable on ARM64")
        else:
            self.status("SELF_MEMORY_READ", read_rc, "real self-process syscall")
        # Preserve historic source unchanged; known unused statics are warnings.
        if read_rc == 0:
            self.compile_run("V218_CAPTURE", ["test_capture.cpp"], extra=("-Wno-error=unused-variable",))
        else:
            self.add("V218_CAPTURE", "SKIP", "baseline requires real self-process read")
        self.compile_run("V218_MONITOR", ["test_monitor.cpp"],
                         extra=("-Wno-error=unused-variable", "-Wno-error=unused-function"))
        self.compile_run("MPSC_QUEUE", ["v2192/queue/test_mpsc_queue.cpp"],
                         ("--skip-self-read",) if read_rc != 0 else ())
        for name, files in [
            ("SRS_LOGIC", ["v2192/abi/test_srs_logic.cpp", "v2192/abi/shadow_return_stack.cpp"]),
            ("MPSC_BENCH_16_32_64_128", ["v2192/queue/bench_mpsc_capacities.cpp"]),
            ("HOOK_LIFECYCLE_MOCK", ["v2192/hooks/test_hook_lifecycle.cpp"]),
            ("V220_TTS_MOCK", ["v220/test_tts_pipeline.cpp"]),
            ("V221_PIPELINE_MOCK", ["v221/tts/test_v221_pipeline.cpp"]),
        ]:
            self.compile_run(name, files)
        if platform.machine() != "aarch64":
            for name in ("ARM64_FIXED", "ARM64_SHADOW"):
                self.add(name, "SKIP", "requires aarch64")
        else:
            files = ["v221/tools/abi_lab_v221.cpp", "v2192/abi/voice_arm64_fixed.S",
                     "v2192/abi/voice_arm64_shadow.S", "v2192/abi/shadow_return_stack.cpp",
                     "v221/tools/abi_register_probe.S"]
            self.compile_run("ARM64_FIXED", files, ("fixed",))
            self.compile_run("ARM64_SHADOW", files, ("shadow",))
        self.add("FIXED_STACK_ARGS_ACTIVE", "SKIP", "unsupported ABI; active wrapper shifts SP")
        self.add("SHADOW_PRODUCTION", "SKIP", "unwind/PAC/longjmp not validated")
        self.add("GLOSS_REAL", "SKIP", "real GlossHook backend not present in repository")
        self.add("TTS_REAL_WORKER", "SKIP", "V221 mock has no real transport or worker")
    
    def build(self):
        # Compile real audited assembly objects, never substitute a stub plugin.
        clang = shutil.which("clang")
        readelf = shutil.which("readelf") or shutil.which("llvm-readelf")
        if not clang or not readelf:
            self.add("ANDROID_ARM64_OBJECTS", "SKIP", "clang/readelf absent")
        else:
            ok = True
            for kind in ("fixed", "shadow", "probe"):
                obj = self.work / ("wrapper_" + kind + ".o")
                rc = self.invoke("build_" + kind, [clang, "--target=aarch64-linux-android35",
                    "-c", str(ROOT / ("v221/tools/abi_register_probe.S" if kind == "probe" else "v2192/abi/voice_arm64_" + kind + ".S")), "-o", str(obj)])
                if rc == 0:
                    rc = self.invoke("elf_" + kind, [readelf, "-h", "-r", "-sW", str(obj)])
                    info = (self.work / ("elf_" + kind + ".log")).read_text(errors="replace")
                    ok = ok and rc == 0 and "AArch64" in info and "ELF64" in info and not FORBIDDEN.search(info)
                else:
                    ok = False
            self.add("ANDROID_ARM64_OBJECTS", "PASS" if ok else "FAIL", "actual wrapper object compilation, not a plugin")
        # Negative auditor fixture: the host Python executable is not an AML plugin.
        if readelf:
            rc = self.invoke("elf_audit_negative", [sys.executable, "-B",
                str(ROOT / "v2192/tools/audit_elf.py"), sys.executable])
            self.add("ELF_AUDITOR_NEGATIVE", "PASS" if rc == 1 else "FAIL",
                     "non-AML executable rejected")
        else:
            self.add("ELF_AUDITOR_NEGATIVE", "SKIP", "readelf absent")
        self.add("ANDROID_PLUGIN", "SKIP", "no complete native V221 AML entrypoint / real TTS adapter; ABI not contracted")

    def aml(self):
        paths = ("mod/iaml.h", "mod/amlmod.h", "AML_PrecompiledLibs/include/Gloss.h",
                 "AML_PrecompiledLibs/arm64-v8a/libGlossHook.a")
        details = {}
        missing = False
        bad = False
        for path in paths:
            try:
                data = read_regular(Path.home().resolve() / "aml-core-src" / path)
                details[path] = digest(data)
                if path.endswith("Gloss.h"):
                    details["GlossHookBranchBL_declared"] = b"GlossHookBranchBL" in data
                    details["GlossHookDisable_declared"] = b"GlossHookDisable" in data
                if path.endswith("iaml.h"):
                    details["HookBL_declared"] = b"HookBL" in data
            except FileNotFoundError:
                missing = True
                details[path] = "missing"
            except (ValueError, OSError):
                bad = True
                details[path] = "unsafe/unreadable"
        archive = Path.home().resolve() / "aml-core-src" / paths[-1]
        readelf = shutil.which("readelf") or shutil.which("llvm-readelf")
        if paths[-1] in details and re.fullmatch("[a-f0-9]{64}", details[paths[-1]]) and readelf:
            rc = self.invoke("gloss_archive_symbols", [readelf, "-sW", str(archive)])
            if rc == 0:
                log = (self.work / "gloss_archive_symbols.log").read_text(errors="replace")
                for symbol in ("GlossHookBranchBL", "GlossHookDisable"):
                    if not re.search(r"(?m)^.*\bGLOBAL\s+\S+\s+(?!UND\b)\S+\s+" + symbol + r"$", log):
                        bad = True
            else:
                bad = True
        else:
            missing = True
        exclusive_file(self.work / "aml.json", json.dumps(details, indent=2) + "\n")
        self.add("AML_FILES", "FAIL" if bad else "SKIP" if missing else "PASS", "local hashes only")
        self.add("AML_1_4_ABI", "SKIP", "installed vtable/contract not established")
    
    def totals(self):
        return {x: sum(r["status"] == x for r in self.rows) for x in ("PASS", "FAIL", "SKIP")}

    def summary(self, meta):
        totals = self.totals()
        stages = [
            ("Ambiente", ("ENVIRONMENT",)), ("Integridade", ("GIT_INTEGRITY", "INSTALL_LOCKS", "GIT_AFTER")),
            ("ABI ARM64", ("ARM64_FIXED", "ARM64_SHADOW", "FIXED_STACK_ARGS_ACTIVE", "SHADOW_PRODUCTION")),
            ("Fila", ("MPSC_QUEUE", "MPSC_BENCH_16_32_64_128", "SELF_MEMORY_READ")),
            ("AML/GlossHook", ("AML_FILES", "AML_1_4_ABI", "HOOK_LIFECYCLE_MOCK", "GLOSS_REAL")),
            ("V20953", ("V20953_AUDIT",)), ("Pipeline offline", ("V220_TTS_MOCK", "V221_PIPELINE_MOCK")),
            ("Build Android", ("ANDROID_ARM64_OBJECTS", "ANDROID_PLUGIN")),
            ("Instalacao", ("INSTALL_READY",)), ("Dublagem final", ("TTS_REAL_WORKER", "REAL_GAME_TEST"))]
        lines = ["===== SATELLA V221.1 FINAL TERMUX VERIFICATION =====",
                 "COMMIT: " + meta.get("commit", "unverified"), "ARCH: " + platform.machine()]
        for label, names in stages:
            passed = sum(any(r["name"] == n and r["status"] == "PASS" for r in self.rows) for n in names)
            pct = 100 * passed // len(names)
            bars = pct // 10
            lines.append(f"{label}: {'🟩' * bars}{'⬜' * (10-bars)} {pct}% ({passed}/{len(names)} checks)")
        for r in self.rows:
            lines.append(f'{r["status"]}: {r["name"]}')
        lines += [f"PASS={totals['PASS']} FAIL={totals['FAIL']} SKIP={totals['SKIP']}",
                  "INSTALACAO: BLOQUEADA", "REQUISICOES GEMINI: 0",
                  "RELATORIOS LOCAIS: " + str(self.work),
                  "NOTA: SKIP nao equivale a PASS. Apenas resumo sanitizado."]
        if any(r["name"].startswith("REPORT_") and r["status"] == "FAIL" for r in self.rows):
            lines.append("ATENCAO: relatorios incompletos; consulte este resumo final.")
        return "\n".join(lines) + "\n"

    def finish(self, meta):
        # Every output is exclusive. A failed artifact must not hide diagnostic
        # status or prevent the clipboard attempt. Never print raw exceptions.
        def attempt(name, action):
            try:
                action()
                return True
            except (OSError, ValueError) as exc:
                self.add(name, "FAIL", type(exc).__name__ + "; artifact unavailable")
                return False

        report = dict(meta, verifier_version="221.1", results=self.rows,
                      totals=self.totals(), install_allowed=False,
                      real_gemini_requests=0, production_ready=False)
        json_ok = attempt("REPORT_JSON", lambda: exclusive_file(
            self.work / "FINAL_TERMUX_REPORT.json", json.dumps(report, indent=2) + "\n"))
        txt_ok = attempt("REPORT_TXT", lambda: exclusive_file(
            self.work / "FINAL_TERMUX_REPORT.txt", self.summary(meta)))

        def write_manifest():
            files = sorted(self.work.iterdir())
            # This directory is freshly created with private permissions.
            # Reject unexpected symlinks or nonregular entries rather than
            # treating a partial inventory as a valid complete manifest.
            hashes = []
            for p in files:
                if not stat.S_ISREG(p.lstat().st_mode):
                    raise ValueError("nonregular report artifact")
                hashes.append(digest(read_regular(p)) + "  " + p.name + "\n")
            exclusive_file(self.work / "FINAL_TERMUX_SHA256SUMS.txt", "".join(hashes))

        if json_ok and txt_ok:
            manifest_ok = attempt("REPORT_HASHES", write_manifest)
        else:
            manifest_ok = False
            self.add("REPORT_HASHES", "FAIL", "not produced; report write failed")
        if not (json_ok and txt_ok and manifest_ok):
            # Earlier reports are immutable snapshots. Save an authoritative
            # final status separately, if possible; always print it below.
            attempt("REPORT_FINAL_STATUS", lambda: exclusive_file(
                self.work / "FINAL_TERMUX_STATUS.txt", self.summary(meta)))

        summary = self.summary(meta)
        print(summary, end="", flush=True)
        clip = shutil.which("termux-clipboard-set")
        if clip and platform.machine() == "aarch64":
            try:
                copied = subprocess.run([clip], input=summary.encode(), timeout=8,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                if copied.returncode:
                    print("Clipboard unavailable; copy summary manually.")
            except (OSError, subprocess.TimeoutExpired):
                print("Clipboard unavailable; copy summary manually.")
        totals = self.totals()
        return 1 if totals["FAIL"] else SKIP if totals["SKIP"] else 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--approved-commit", required=True)
    parser.add_argument("--mode", choices=("full", "tests", "build"), default="full")
    args = parser.parse_args()
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    work = Path(tempfile.mkdtemp(prefix="satella_v221_verify_", dir=str(Path.home().resolve())))
    runner = Runner(work)
    meta = {"commit": "unverified", "mode": args.mode}
    before = None
    def interrupted(signum, _frame):
        if runner.active is not None:
            try:
                os.killpg(runner.active.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        raise InterruptedError("signal " + str(signum))
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGINT, interrupted)
    try:
        manifest = approved_tree(args.approved_commit)
        meta["commit"] = args.approved_commit
        meta["source_sha256"] = manifest
        runner.add("GIT_INTEGRITY", "PASS", "pinned clean tree + exact allowlist + baseline 12/12")
        toolnames = ("clang", "clang++", "g++", "python3", "git", "ssh", "readelf",
                     "llvm-objdump", "objdump", "timeout", "sha256sum")
        tools = {t: bool(shutil.which(t)) for t in toolnames}
        meta["tools"] = tools
        sdk = None
        if shutil.which("getprop"):
            sdk = subprocess.run(["getprop", "ro.build.version.sdk"], capture_output=True,
                                 text=True, timeout=5).stdout.strip()
        meta["sdk"] = sdk if sdk and sdk.isdigit() else None
        meta["arch"] = platform.machine()
        meta["space_free_bytes"] = shutil.disk_usage(work).free
        meta["mem_available_bytes"] = None
        try:
            match = re.search(r"^MemAvailable:\s+(\d+) kB", Path("/proc/meminfo").read_text(), re.M)
            if match:
                meta["mem_available_bytes"] = int(match.group(1))*1024
        except OSError:
            pass
        try:
            features = re.findall(r"^Features\s*:\s*(.*)$", Path("/proc/cpuinfo").read_text(), re.M)
            meta["arm64_features"] = {x: bool(features and all(x in f.split() for f in features))
                                       for x in ("bti", "paca", "pacg")}
        except OSError:
            meta["arm64_features"] = None
        meta["termux_version"] = os.environ.get("TERMUX_VERSION", "") if re.fullmatch(
            r"[0-9A-Za-z.+-]{1,64}", os.environ.get("TERMUX_VERSION", "")) else None
        for tool in ("clang++", "g++", "git", "ssh", "readelf"):
            if tools[tool]:
                runner.invoke("version_" + tool.replace("+", "p"), [tool, "-V" if tool == "ssh" else "--version"], 5)
        runner.add("ENVIRONMENT", "PASS" if meta["arch"] == "aarch64" and meta["sdk"] == "35" and tools["clang++"] and tools["git"] and tools["readelf"] else "SKIP",
                   "target requires Android 15 ARM64; host tests remain useful")
        if args.mode == "full":
            try:
                before = snapshot_mods()
                meta["mods_before"] = before
                runner.add("MODS_BEFORE", "PASS", f"{len(before)} regular .so files")
            except FileNotFoundError:
                runner.add("MODS_BEFORE", "SKIP", "mods inaccessible/absent")
            except (OSError, ValueError):
                runner.add("MODS_BEFORE", "FAIL", "unsafe/unreadable mods")
            if before and "libGeminiNPC64_ptBR.so" in before:
                try:
                    data = read_regular(MODS / "libGeminiNPC64_ptBR.so")
                    result = elf_npc(data)
                    meta["gemininpc_static"] = result
                    runner.add("GEMININPC_ELF", "PASS" if result["ok"] and result["sha256"] ==
                               before["libGeminiNPC64_ptBR.so"]["sha256"] else "FAIL", "static only")
                except (OSError, ValueError, struct.error):
                    runner.add("GEMININPC_ELF", "FAIL", "unsafe/unreadable ELF or incompatible layout")
            else:
                runner.add("GEMININPC_ELF", "SKIP", "library unavailable")
            runner.aml()
            runner.status("V20953_AUDIT", audit_historical(HISTORICAL, work / "v20953_manifest.json"),
                          "allowlist only; no secret values")
        runner.status("VERIFIER_FIXTURES", runner.invoke("verifier_fixtures", [sys.executable, "-B", str(ROOT / "v221/tools/test_verify.py")]), "synthetic files only")
        runner.locks()
        if any(r["status"] == "FAIL" for r in runner.rows):
            raise ValueError("preflight failed; remaining code not executed")
        if args.mode != "build":
            runner.modules()
        if args.mode != "tests":
            runner.build()
        if approved_tree(args.approved_commit) != manifest:
            raise ValueError("repository changed during test")
        runner.add("GIT_AFTER", "PASS", "sources unchanged")
    except (OSError, ValueError, subprocess.SubprocessError, InterruptedError) as exc:
        # No exception payloads in clipboard. Detailed controlled error type only.
        # Private log only, no raw data or stderr copied.
        runner.add("ABORT", "FAIL", type(exc).__name__ + "; execution halted")
        try:
            exclusive_file(work / "abort.log", type(exc).__name__ + ": " + str(exc)[:1000] + "\n")
        except (OSError, ValueError) as log_exc:
            runner.add("REPORT_ABORT_LOG", "FAIL", type(log_exc).__name__ + "; private log unavailable")
    finally:
        if before is not None:
            try:
                after = snapshot_mods()
                meta["mods_after"] = after
                meta["mods_diff"] = sorted(k for k in before.keys() | after.keys()
                                           if before.get(k) != after.get(k))
                runner.add("MODS_AFTER", "PASS" if before == after else "FAIL",
                           f"{len(after)} files; differences={len(meta['mods_diff'])}")
            except (OSError, ValueError):
                runner.add("MODS_AFTER", "FAIL", "could not verify after snapshot")
        runner.add("INSTALL_READY", "SKIP", "installation prohibited")
        runner.add("REAL_GAME_TEST", "SKIP", "GTA not started, no hooks installed")
    return runner.finish(meta)


if __name__ == "__main__":
    sys.exit(main())
