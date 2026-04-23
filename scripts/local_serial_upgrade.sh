#!/bin/sh
#
# Safe serial upgrade probe for edge_maintain_prj.

set -eu

PREFERRED_PORT="${1:-/dev/ttyUSB0}"
PROJECT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
LOG_FILE="$PROJECT_DIR/logs/upgrade.log"
PORT=""

for candidate in "$PREFERRED_PORT" /dev/ttyUSB0 /dev/ttyS0 /dev/ttyAMA0; do
  if [ -e "$candidate" ]; then
    PORT="$candidate"
    break
  fi
done

mkdir -p "$(dirname "$LOG_FILE")"

if [ -n "$PORT" ]; then
  {
    echo "$(date '+%F %T') [INFO] serial upgrade channel ready on ${PORT}"
    echo "$(date '+%F %T') [INFO] simulated serial flashing command prepared"
  } >> "$LOG_FILE"
  printf 'serial upgrade ready: port=%s\n' "$PORT"
  exit 0
fi

{
  echo "$(date '+%F %T') [WARN] serial upgrade channel waiting for device"
} >> "$LOG_FILE"
printf 'serial upgrade waiting: no tty device found\n'
exit 2
