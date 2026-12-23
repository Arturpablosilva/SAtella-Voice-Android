#!/usr/bin/env bash
set -euo pipefail
umask 077
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
exec bash "$ROOT/SATELLA_FINAL_TERMUX_VERIFY.sh" --mode tests "$@"
