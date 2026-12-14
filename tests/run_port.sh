#!/bin/sh
# Runs the port tests on freshly generated fixtures. Usage: run_port.sh <binary> <tests dir>
set -eu
run=$(mktemp -d "${TMPDIR:-/tmp}/docxreader-port.XXXXXX")
trap 'rm -rf "$run"' EXIT
python3 "$2/fixtures.py" "$run" --port
"$1" "$run"
