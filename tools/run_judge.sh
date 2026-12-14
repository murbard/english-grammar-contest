#!/usr/bin/env bash
# Enforce the 4 GiB cgroup v2 memory cap with swap disabled (RULES.md Section 8).
# Usage: ./tools/run_judge.sh <model.gfc> <segments.txt> [division]
set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "Usage: $0 <model.gfc> <segments.txt> [tiny|small|medium|large|xl|open]" >&2
    exit 2
fi

MODEL="$1"
SEGMENTS="$2"
DIVISION="${3:-open}"
ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
GFC_BIN="${ROOT_DIR}/gfc"

if [ ! -x "$GFC_BIN" ]; then
    echo "Error: $GFC_BIN not found. Run 'make' first." >&2
    exit 2
fi

# 4 GiB exact byte limit (4,294,967,296 bytes) with swap disabled.
if command -v systemd-run >/dev/null 2>&1; then
    exec systemd-run --user --scope --quiet \
        -p MemoryMax=4294967296 \
        -p MemorySwapMax=0 \
        -- "$GFC_BIN" score "$MODEL" "$SEGMENTS" --division "$DIVISION"
else
    echo "Warning: systemd-run not available; running without cgroup v2 memory accounting." >&2
    exec "$GFC_BIN" score "$MODEL" "$SEGMENTS" --division "$DIVISION"
fi
