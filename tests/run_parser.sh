#!/bin/sh
# Runs the parser tests on freshly generated fixtures (upstream tests/run.ps1,
# parser part). Usage: run_parser.sh <parser-tests binary> <tests dir>
set -eu
bin=$1
tests=$2
run=$(mktemp -d "${TMPDIR:-/tmp}/docxreader-test.XXXXXX")
trap 'rm -rf "$run"' EXIT
python3 "$tests/fixtures.py" "$run/generated"
python3 "$tests/fixtures.py" "$run/corpus" --corpus
mkdir "$run/corpus/local-parent"
cp "$run/generated/simple.docx" "$run/corpus/local-parent/"
ln -s "$run/corpus/local-parent" "$run/corpus/linked"
ln -s "$run/generated/simple.docx" "$run/corpus/link.docx"
printf target > "$run/corpus/link-target.txt"
ln -s "$run/corpus/link-target.txt" "$run/corpus/link-export.txt"
"$bin" "$run/generated" "$run/parser-export.txt" "$run/corpus"
