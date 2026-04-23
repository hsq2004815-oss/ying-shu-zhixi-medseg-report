#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIBGOAHEAD_DIR_DEFAULT="$(cd "$ROOT_DIR/.." && pwd)/libgoahead"
LIBGOAHEAD_DIR="${LIBGOAHEAD_DIR:-$LIBGOAHEAD_DIR_DEFAULT}"

require_cmd() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "Missing required command: $1" >&2
    exit 1
  fi
}

require_cmd gcc
require_cmd g++
require_cmd make

if [[ ! -d "$LIBGOAHEAD_DIR" ]]; then
  echo "libgoahead directory not found: $LIBGOAHEAD_DIR" >&2
  echo "Please deploy edge_maintain_prj1 and libgoahead under the same parent directory," >&2
  echo "or export LIBGOAHEAD_DIR=/path/to/libgoahead before running this script." >&2
  exit 1
fi

echo "[1/3] Building libgoahead in $LIBGOAHEAD_DIR"
make -C "$LIBGOAHEAD_DIR" clean all

echo "[2/3] Syncing libgoahead artifacts into project lib/"
install -m 755 "$LIBGOAHEAD_DIR/libgo.so" "$ROOT_DIR/lib/libgo.so"
install -m 644 "$LIBGOAHEAD_DIR/libgo.a" "$ROOT_DIR/lib/libgo.a"

echo "[3/3] Building edge-maintain-goahead"
make -C "$ROOT_DIR" clean all

echo
echo "Build completed successfully."
file "$ROOT_DIR/edge-maintain-goahead" "$ROOT_DIR/lib/libgo.so" || true
