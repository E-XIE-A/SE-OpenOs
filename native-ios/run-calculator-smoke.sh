#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
command -v swiftc >/dev/null || { echo "Missing swiftc; install Swift or run on a Mac with Xcode." >&2; exit 2; }
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT
swiftc \
  "$ROOT/native-ios/Sources/SEOpenOS/SECalculatorEngine.swift" \
  "$ROOT/tests/CalculatorEngineSmoke.swift" \
  -o "$TMP_DIR/calculator-smoke"
"$TMP_DIR/calculator-smoke"
