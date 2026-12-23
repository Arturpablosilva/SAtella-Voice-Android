#!/usr/bin/env bash
set -euo pipefail
umask 077
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
# Only run AFTER independently reviewing and approving the pinned checkout.
exec python3 -B "$ROOT/v221/tools/verify_termux.py" "$@"
