#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Deploys this TTS server to Railway with `railway up`.
#
# Usage: deploy.sh [FIRMWARE.bin]
#
# Given a firmware image (tools/board.sh BOARD ota passes its build's), the
# server also hands it to gadgets built with CONFIG_MUSE_OTA_PULL, which
# install it over Wi-Fi within the hour. fw/ stays out of git: the image holds
# the gadget's keys.
#
# The target is the service linked here, RAILWAY_ARGS from the environment
# (GitHub sets it with RAILWAY_TOKEN), or from an untracked railway.env beside
# this script, e.g.
#   RAILWAY_ARGS="-p <project id> -e <environment id> -s <service id>"
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
command -v railway >/dev/null 2>&1 || {
  echo "error: no Railway CLI; brew install railway, then railway login" >&2; exit 1; }
if [ $# -ge 1 ]; then
  [ -f "$1" ] || { echo "error: no firmware image at $1" >&2; exit 1; }
  mkdir -p "$DIR/fw"
  cp "$1" "$DIR/fw/firmware.bin"
  echo ">> firmware $(du -h "$DIR/fw/firmware.bin" | cut -f1) for over-the-air updates"
fi
RAILWAY_ARGS="${RAILWAY_ARGS:-}"   # set by .github/workflows/speaker.yml
# shellcheck disable=SC1091
[ -f "$DIR/railway.env" ] && . "$DIR/railway.env"
# --no-gitignore: fw/ is kept out of git, not out of the deploy.
# shellcheck disable=SC2086
exec railway up "$DIR" --path-as-root --no-gitignore --detach $RAILWAY_ARGS
