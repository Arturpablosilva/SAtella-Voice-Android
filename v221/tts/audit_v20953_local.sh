#!/usr/bin/env bash
set -euo pipefail
umask 077
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
# Fixed historical source directory and allowlist. Output always exclusive.
if [[ $# -gt 0 ]]; then
  echo "Use the master script for the complete audit. No arbitrary source paths accepted." >&2
  exit 2
fi
exec python3 -B - "$ROOT/tools/verify_termux.py" <<'PY'
import importlib.util, os, pathlib, sys, tempfile
spec = importlib.util.spec_from_file_location("satella_verify", sys.argv[1])
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
os.umask(0o077)
out = pathlib.Path(tempfile.mkdtemp(prefix="satella_v20953_audit_", dir=str(pathlib.Path.home().resolve()))) / "manifest.json"
status = m.audit_historical(m.HISTORICAL, out)
print("Manifest (local only):", out)
print("PASS" if status == 0 else "SKIP" if status == 77 else "FAIL")
sys.exit(status)
PY
