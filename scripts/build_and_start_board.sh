#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "[1/2] Building project for current board..."
bash "$ROOT_DIR/scripts/build_board_native.sh"

echo "[2/2] Starting service..."
bash "$ROOT_DIR/scripts/start_board.sh"
