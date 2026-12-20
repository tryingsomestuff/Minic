#!/bin/bash

set -e

export CXX=i686-w64-mingw32-g++
export CC=i686-w64-mingw32-gcc

source $(dirname $0)/common
cd_root

FATHOM_PRESENT=0
if [ -e Fathom/src/tbprobe.h ]; then
   FATHOM_PRESENT=1
   echo "found Fathom lib, trying to build"
   $(dirname $0)/buildFathomGW32.sh "$@"
fi

do_title "Building Minic for Win32"

exe=${e}_${v}_mingw_x32
if [ "$t" != "-march=native" ]; then
   tname=$(echo $t | sed 's/-m//g' | sed 's/arch=//g' | sed 's/ /_/g')
   exe=${exe}_${tname}
fi
exe=${exe}.exe

echo "Building $exe"
OPT="-Wall -Wno-char-subscripts -Wno-reorder $d -DNDEBUG -O3 -flto $t $STDVERSION $n -Wno-unknown-pragmas"
echo $OPT

FATHOMLIB=""
if [ $FATHOM_PRESENT = "1" ]; then
   lib=fathom_${v}_mingw_x32
   if [ "$t" != "-march=native" ]; then
      tname=$(echo $t | sed 's/-m//g' | sed 's/arch=//g' | sed 's/ /_/g')
      lib=${lib}_${tname}
   fi
   lib=${lib}.o
   OPT="$OPT -I$dir/Fathom/src"
   FATHOMLIB="$dir/Fathom/src/$lib"
fi

minic_build "$buildDir/$exe" "$OPT -ISource -ISource/nnue" "$FATHOMLIB -static -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -lstdc++ -lgcc" || exit 1
i686-w64-mingw32-strip $buildDir/$exe
