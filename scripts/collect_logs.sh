#!/bin/sh
#
# Collect local maintenance logs and recent system logs into one bundle.

set -eu

PROJECT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OUT_DIR="$PROJECT_DIR/logs/bundles"
OUT_FILE="$OUT_DIR/log_bundle_$(date +%Y%m%d_%H%M%S).log"

mkdir -p "$OUT_DIR"

{
  echo "==== edge_maintain_prj log bundle ===="
  echo "generated_at=$(date '+%F %T')"
  echo

  echo "==== system journal ===="
  journalctl -n 120 --no-pager 2>/dev/null || tail -n 120 /var/log/syslog 2>/dev/null || true
  echo

  for file in "$PROJECT_DIR/logs/edge-maintain.log" "$PROJECT_DIR/logs/agent.log" "$PROJECT_DIR/logs/upgrade.log"; do
    echo "==== $file ===="
    if [ -f "$file" ]; then
      tail -n 120 "$file"
    else
      echo "missing"
    fi
    echo
  done
} > "$OUT_FILE"

echo "$OUT_FILE"
