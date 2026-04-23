#!/bin/sh
#
# Safe maintenance restart simulation for edge_maintain_prj.

set -eu

SERVICE_NAME="${1:-edge-log-agent}"
PROJECT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
LOG_FILE="$PROJECT_DIR/logs/edge-maintain.log"

mkdir -p "$(dirname "$LOG_FILE")"

{
  echo "$(date '+%F %T') [INFO] maintenance restart requested for ${SERVICE_NAME}"
  echo "$(date '+%F %T') [INFO] simulated restart finished for ${SERVICE_NAME}"
} >> "$LOG_FILE"

printf 'restart simulation completed for service=%s\n' "$SERVICE_NAME"
