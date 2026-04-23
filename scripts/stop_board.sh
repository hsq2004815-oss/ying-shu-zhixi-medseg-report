#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="$ROOT_DIR/edge-maintain-goahead"

pkill -f "$BIN" >/dev/null 2>&1 || true
echo "edge-maintain-goahead stopped"
