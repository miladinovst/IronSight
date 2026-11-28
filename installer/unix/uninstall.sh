#!/usr/bin/env bash
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local}"
if [ "$(id -u)" -eq 0 ]; then
    PREFIX="/usr/local"
fi

rm -f "$PREFIX/bin/ironsight-cli" "$PREFIX/bin/ironsight"
echo "Uninstalled IronSight from $PREFIX/bin"
