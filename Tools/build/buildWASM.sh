#!/bin/bash

# Emscripten SDK, ~/emsdk unless EMSDK is set
EMSDK=${EMSDK:-$HOME/emsdk}
if [ ! -e "$EMSDK/emsdk_env.sh" ]; then
   echo "Emscripten SDK not found in $EMSDK (set EMSDK)"
   exit 1
fi
source "$EMSDK/emsdk_env.sh"

# https://emscripten.org/docs/tools_reference/emcc.html
# em++ (not emcc) links the C++ standard library when only objects are given
export CXX=em++
export CC=emcc

# The network cannot be embedded: incbin relies on assembler directives WebAssembly does not support
export EMBEDDEDNNUEPATH=none

source $(dirname $0)/common
cd_root

FATHOM_PRESENT=0
if [ -e Fathom/src/tbprobe.h ]; then
   FATHOM_PRESENT=1
   echo "found Fathom lib, trying to build"
   $(dirname $0)/buildFathomWASM.sh "$@"
fi

do_title "Building Minic for WASM"

OPT="-fconstexpr-steps=100000000 -Wall -Wno-char-subscripts -Wno-reorder $d -DNDEBUG -O3 -flto $STDVERSION $n -Wno-unknown-pragmas -DWITHOUT_FILESYSTEM -fconstexpr-depth=1000000"
OPT="$OPT -s USE_PTHREADS=1"
# link-only settings
LINKOPT="-s MODULARIZE=1 -s EXPORT_NAME="Minic" -s ENVIRONMENT=web,worker"
#LINKOPT="$LINKOPT -s PTHREAD_POOL_SIZE=1"
LINKOPT="$LINKOPT -s PROXY_TO_PTHREAD"
LINKOPT="$LINKOPT --pre-js Tools/build/wasm/pre.js"
LINKOPT="$LINKOPT -s NO_EXIT_RUNTIME=1"
LINKOPT="$LINKOPT -s EXPORTED_RUNTIME_METHODS=['ccall']"
#LINKOPT="$LINKOPT -s EXPORT_ALL=1"
LINKOPT="$LINKOPT -s ALLOW_MEMORY_GROWTH=1 -s INITIAL_MEMORY=71303168 -s MAXIMUM_MEMORY=2147483648"
#LINKOPT="$LINKOPT -s FILESYSTEM=0 --closure 0 --minify 0"
#LINKOPT="$LINKOPT -s STRICT=0 -s ASSERTIONS=0 -s ALLOW_UNIMPLEMENTED_SYSCALLS"

FATHOMLIB=""
if [ $FATHOM_PRESENT = "1" ]; then
   lib=fathom_${v}_linux_x64_wasm.o
   OPT="$OPT -I$dir/Fathom/src"
   FATHOMLIB="$dir/Fathom/src/$lib"
fi

exe=${e}_${v}_linux_x64_wasm.js
echo "Building $exe"
echo $OPT $LINKOPT

minic_build "$buildDir/$exe" "$OPT -ISource -ISource/nnue" "$FATHOMLIB $LINKOPT -lpthread" || exit 1
