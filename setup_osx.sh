#!/bin/sh

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd) || exit 1
cd "$SCRIPT_DIR/third_party" || exit 1

echo "==== Installing dependencies ===="

if [ ! -d build ]; then
mkdir build
fi

cd build
cmake ../SDL2-2.0.8
make -j
cd "$SCRIPT_DIR" || exit 1


