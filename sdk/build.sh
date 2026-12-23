#!/usr/bin/env bash
# Builds a program for SE OpenOS: sdk/build.sh PROGRAM.c [--install disk.img]
exec python3 "$(dirname "${BASH_SOURCE[0]}")/build.py" "$@"
