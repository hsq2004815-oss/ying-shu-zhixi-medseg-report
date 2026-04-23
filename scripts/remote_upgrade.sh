#!/bin/sh
#
# Safe remote upgrade simulation for edge_maintain_prj.

set -eu

VERSION="${1:-0.1.1}"
PROJECT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
LOG_FILE="$PROJECT_DIR/logs/upgrade.log"
PACKAGE_NAME="edge-maintain-${VERSION}.pkg"

mkdir -p "$(dirname "$LOG_FILE")"

{
  echo "$(date '+%F %T') [INFO] remote upgrade requested for version ${VERSION}"
  echo "$(date '+%F %T') [INFO] checking package metadata for ${PACKAGE_NAME}"
  echo "$(date '+%F %T') [INFO] simulated package verification passed"
  echo "$(date '+%F %T') [INFO] simulated remote upgrade completed"
} >> "$LOG_FILE"

printf 'remote upgrade completed: version=%s package=%s\n' "$VERSION" "$PACKAGE_NAME"
