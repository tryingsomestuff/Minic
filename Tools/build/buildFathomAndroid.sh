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

do_title "Building Fathom for Android"

cd $dir/Fathom/src

lib=fathom_${v}_android.o
echo "Building $lib"

OPT="-Wall -Wno-char-subscripts -Wno-unused-function -Wno-deprecated $d -DNDEBUG -O3 -flto -I."
$CC -c -std=gnu99 $OPT tbprobe.c -o $lib

cd -
