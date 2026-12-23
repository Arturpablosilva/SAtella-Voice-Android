#!/usr/bin/env bash
set -euo pipefail
umask 077
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
# Real object compilation only; full AML plugin is not implemented in V221.
exec bash "$ROOT/SATELLA_FINAL_TERMUX_VERIFY.sh" --mode build "$@"
