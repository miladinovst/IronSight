#!/usr/bin/env bash
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local}"
if [ "$(id -u)" -eq 0 ]; then
    PREFIX="/usr/local"
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_SRC=""
if [ -x "$SCRIPT_DIR/ironsight-cli" ]; then
    BIN_SRC="$SCRIPT_DIR/ironsight-cli"
elif [ -x "$SCRIPT_DIR/../../build/ironsight-cli" ]; then
    BIN_SRC="$SCRIPT_DIR/../../build/ironsight-cli"
else
    echo "Error: ironsight-cli binary not found. Run ./build.sh first." >&2
    exit 1
fi

install -d "$PREFIX/bin"
install -m 0755 "$BIN_SRC" "$PREFIX/bin/ironsight-cli"
ln -sf "$PREFIX/bin/ironsight-cli" "$PREFIX/bin/ironsight"
echo "Installed IronSight to $PREFIX/bin/ironsight-cli (alias: ironsight)"
