#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="$ROOT_DIR/edge-maintain-goahead"
LOG_DIR="$ROOT_DIR/runtime"
LOG_FILE="$LOG_DIR/edge-maintain-goahead.log"
PORT="${EDGE_MAINTAIN_PORT:-8081}"

if [[ ! -x "$BIN" ]]; then
  echo "Binary not found or not executable: $BIN" >&2
  echo "Run scripts/build_board_native.sh first." >&2
  exit 1
fi

mkdir -p "$LOG_DIR"

pkill -f "$BIN" >/dev/null 2>&1 || true

(
  cd "$ROOT_DIR"
  export LD_LIBRARY_PATH="$ROOT_DIR/lib:${LD_LIBRARY_PATH:-}"
  nohup "$BIN" >"$LOG_FILE" 2>&1 < /dev/null &
)

sleep 2

if ! pgrep -f "$BIN" >/dev/null 2>&1; then
  echo "Service failed to start. Recent log:" >&2
  tail -n 40 "$LOG_FILE" >&2 || true
  exit 1
fi

BOARD_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"

echo "Service started."
echo "Binary: $BIN"
echo "Log:    $LOG_FILE"
if [[ -n "${BOARD_IP:-}" ]]; then
  echo "Open:   http://${BOARD_IP}:${PORT}/index.html"
else
  echo "Open:   http://<board-ip>:${PORT}/index.html"
fi
