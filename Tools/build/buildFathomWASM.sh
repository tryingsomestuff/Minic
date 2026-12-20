#!/bin/bash

# Emscripten SDK, ~/emsdk unless EMSDK is set
EMSDK=${EMSDK:-$HOME/emsdk}
if [ ! -e "$EMSDK/emsdk_env.sh" ]; then
   echo "Emscripten SDK not found in $EMSDK (set EMSDK)"
   exit 1
fi
source "$EMSDK/emsdk_env.sh"

export CXX=emcc
export CC=emcc

source $(dirname $0)/common
cd_root

do_title "Building Fathom for WASM"

cd $dir/Fathom/src

lib=fathom_${v}_linux_x64_wasm.o
echo "Building $lib"

OPT="-Wall -Wno-char-subscripts $d -DNDEBUG -O3 -flto -I."
$CC -c -std=gnu99 $OPT tbprobe.c -o $lib 

cd -
