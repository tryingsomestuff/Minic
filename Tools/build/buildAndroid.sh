#!/bin/bash

# Android NDK root (r27c is known to work), ~/android unless ANDROID_NDK_HOME is set
ANDROID_NDK_HOME=${ANDROID_NDK_HOME:-$HOME/android}
ANDROID_NDK_PATH=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/
if [ ! -x "$ANDROID_NDK_PATH/armv7a-linux-androideabi34-clang++" ]; then
   echo "Android NDK not found in $ANDROID_NDK_HOME (set ANDROID_NDK_HOME)"
   exit 1
fi

export CXX=$ANDROID_NDK_PATH/armv7a-linux-androideabi34-clang++
export CC=$ANDROID_NDK_PATH/armv7a-linux-androideabi34-clang

source $(dirname $0)/common
cd_root

FATHOM_PRESENT=0
if [ -e Fathom/src/tbprobe.h ]; then
   FATHOM_PRESENT=1
   echo "found Fathom lib, trying to build"
   $(dirname $0)/buildFathomAndroid.sh "$@"
fi

do_title "Building Minic for Android"

# -flto is leading to some bugs ...
OPT="-Wall -Wno-char-subscripts -Wno-reorder -Wno-missing-braces -Wno-constant-logical-operand $d -DNDEBUG -O3 $STDVERSION $n -Wno-unknown-pragmas -fconstexpr-steps=1000000000"
#OPT="-s -Wall -Wno-char-subscripts -Wno-reorder -Wno-missing-braces $d -ggdb3 $STDVERSION $n -Wno-unknown-pragmas -fconstexpr-steps=1000000000"

FATHOMLIB=""
if [ $FATHOM_PRESENT = "1" ]; then
   lib=fathom_${v}_android.o
   OPT="$OPT -I$dir/Fathom/src"
   FATHOMLIB="$dir/Fathom/src/$lib"
fi

exe=${e}_${v}_android
echo "Building $exe"
echo $OPT

minic_build "$buildDir/$exe" "$OPT -ISource -ISource/nnue" "$FATHOMLIB -s -static -static-libgcc -static-libstdc++" || exit 1
