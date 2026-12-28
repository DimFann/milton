#!/bin/bash
set -eu
cd "$(dirname "$0")"
cmake -S . -B build "$@"
cmake --build build --parallel 8
