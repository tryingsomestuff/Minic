#!/bin/bash
ulimit -s unlimited

# MPI=1 (or an uncommented WITH_MPI in config.hpp) builds the distributed version with the MPI
# compiler wrappers: MPICXX/MPICC if set, else the first found of Intel MPI and the generic ones
if [ "${MPI:-0}" = "1" ] || grep -q "^#define WITH_MPI" $(dirname $0)/../../Source/config.hpp ; then
   echo "Build with mpi"
   MPIDEF=""
   grep -q "^#define WITH_MPI" $(dirname $0)/../../Source/config.hpp || MPIDEF="-DWITH_MPI"
   export MPI=1
   find_mpi(){
      for c in "$@"; do
         if command -v $c > /dev/null; then echo $c; return 0; fi
      done
      return 1
   }
   CXX=${MPICXX:-$(find_mpi mpiicpx mpicxx)} || { echo "No MPI C++ compiler wrapper found (mpiicpx, mpicxx), set MPICXX"; exit 1; }
   CC=${MPICC:-$(find_mpi mpiicx mpicc)} || { echo "No MPI C compiler wrapper found (mpiicx, mpicc), set MPICC"; exit 1; }
   export CXX CC
   which mpirun
else
   if [ -z $CXX ]; then
      export CXX=g++
   fi
   if [ -z $CC ]; then
      export CC=gcc
   fi
fi

source $(dirname $0)/common
cd_root

FATHOM_PRESENT=0
if [ -e Fathom/src/tbprobe.h ]; then
   FATHOM_PRESENT=1
   echo "Found Fathom lib, trying to build"
   $(dirname $0)/buildFathom.sh "$@"
fi

do_title "Building Minic for Linux"

if [ -n "$FORCEDNAME" ]; then
   exe=$FORCEDNAME
   exe=${dir}/${exe}
else
   exe=${e}_${v}_linux_x64
   if [ "$t" != "-march=native" ]; then
      tname=$(echo $t | sed 's/-m//g' | sed 's/arch=//g' | sed 's/ /_/g')
      exe=${exe}_${tname}
   fi
   if [ "${MPI:-0}" = "1" ]; then
      exe=${exe}_mpi
   fi
   exe=${buildDir}/${exe}
fi

echo "Building $exe"
do_sep

WARN="-Wall -Wcast-qual -Wno-reorder -Wmaybe-uninitialized -Wuninitialized -pedantic -Wextra -Wshadow -Wno-unknown-pragmas -Wno-unknown-warning-option -Wno-missing-braces -Wno-constant-logical-operand"
#-Wno-char-subscripts
if "$CXX" --version 2>&1 | grep -qi 'clang'; then
   echo "Using LLVM-based compiler (clang/icpx)"
   #WARN="$WARN -fconstexpr-steps=1000000000"
   PROF_GEN="-fprofile-generate=${buildDir}/"
   # Find the llvm-profdata matching the compiler version to avoid version mismatch
   LLVM_PROFDATA="llvm-profdata"
   COMPILER_BINDIR=$($CXX --version 2>&1 | grep InstalledDir | sed 's/.*InstalledDir: *//')
   if [ -n "$COMPILER_BINDIR" ] && [ -x "$COMPILER_BINDIR/llvm-profdata" ]; then
      LLVM_PROFDATA="$COMPILER_BINDIR/llvm-profdata"
      echo "Using llvm-profdata from compiler installation: $LLVM_PROFDATA"
   fi
   PROF_MERGE="$LLVM_PROFDATA merge -output=${buildDir}/code.profdata ${buildDir}/*.profraw"
   PROF_USE="-fprofile-use=${buildDir}/code.profdata"
else
   #WARN="$WARN -fconstexpr-loop-limit=1000000000"
   PROF_GEN="-fprofile-generate"
   PROF_MERGE=""
   PROF_USE="-fprofile-use"
fi
#-fopt-info
#-Wconversion

STRIP=""
if [ ! -n "$DEBUGMINIC" ]; then
  echo "******* RELEASE BUILD *******"
  OPT="-DNDEBUG -fno-math-errno -O3 -funroll-loops $n"
  #-ffast-math ?
  if [ -n "$VTUNEMINIC" ]; then
     echo "***** with VTUNE params *****"
     # for VTUNE and other analyzer
     OPT="$OPT -g" ; DEPTH=20
  else
     STRIP="-s" ; DEPTH=20
  fi
else
  echo "******* DEBUG BUILD *******"
  #OPT="-s -ffunction-sections -fdata-sections -Os -s -DNDEBUG -Wl,--gc-sections" ; DEPTH=16
  OPT="-DNDEBUG -O3 -g -ggdb -fno-omit-frame-pointer" ; DEPTH=10
  #OPT="-DNDEBUG -g" ; DEPTH=10
  #OPT="-g -rdynamic" ; DEPTH=10
fi

LIBS="-lpthread -ldl"
# -lopenblas"

if grep "^#define WITH_FMTLIB" Source/config.hpp ; then
   LIBS="$LIBS -lfmt"
fi

d="$d ${MPIDEF:-}"

OPT="$WARN $d $OPT $t $STDVERSION -fno-exceptions"
if [ -n "$FORCEDNAME" ]; then
   OPT="$OPT -ffp-contract=off" # to ensure reproductible result in AVX2 (FMA) for OpenBench
fi

# -flto is making g++ 9.3.0 under cygwin segfault
# NOLTO=1 skips the link-time optimization (a faster link while iterating, a slower engine)
uname -a | grep CYGWIN
if [ $? == 1 ] && [ -z "$NOLTO" ]; then
   OPT="$OPT -flto=auto"
fi

FATHOMLIB=""
if [ $FATHOM_PRESENT = "1" ]; then
   lib=fathom_${v}_linux_x64
   if [ "$t" != "-march=native" ]; then
      tname=$(echo $t | sed 's/-m//g' | sed 's/arch=//g' | sed 's/ /_/g')
      lib=${lib}_${tname}
   fi
   lib=${lib}.o
   OPT="$OPT -I$dir/Fathom/src"
   FATHOMLIB="$dir/Fathom/src/$lib"
fi

CFLAGS="$OPT -ISource -ISource/nnue"
LDFLAGS="$FATHOMLIB $STRIP $LIBS"

rm -f *.gcda ${buildDir}/*.gcda *.profraw ${buildDir}/*.profraw *.profdata ${buildDir}/*.profdata

if [ -n "$NOPROFILE" ]; then
   echo "compilation without profiling"
   minic_build "$exe" "$CFLAGS" "$LDFLAGS" || { do_title "Some error"; exit 1; }
else
   # Both PGO passes share one object directory (variant "pgo"), so GCC finds the profile of
   # each object; pgo.done marks a completed optimized pass, which is skipped while up to date.
   if MINIC_BUILD_MODE=query minic_build "$exe" "$CFLAGS" "$LDFLAGS" pgo "$PROF_USE" && [ -e "$MINIC_BUILD_OBJDIR/pgo.done" ]; then
      echo "profiled build is up to date"
      minic_build "$exe" "$CFLAGS" "$LDFLAGS" pgo "$PROF_USE" || { do_title "Some error"; exit 1; }
   else
      rm -f "$MINIC_BUILD_OBJDIR/pgo.done"
      find "$MINIC_BUILD_OBJDIR" -name '*.gcda' -delete 2>/dev/null
      MINIC_BUILD_MODE=force minic_build "$exe" "$CFLAGS" "$LDFLAGS" pgo "$PROF_GEN" || { do_title "Some error"; exit 1; }
      echo "end of first compilation"
      echo "running Minic for profiling : $exe"
      # MPI singleton init (without mpirun) is not supported by every MPI distribution
      if [ "${MPI:-0}" = "1" ]; then mpirun -np 1 $exe bench $DEPTH -minOutputLevel 0
      else $exe bench $DEPTH -minOutputLevel 0
      fi
      $PROF_MERGE
      echo "starting optimized compilation"
      MINIC_BUILD_MODE=force minic_build "$exe" "$CFLAGS" "$LDFLAGS" pgo "$PROF_USE" || { do_title "Some error"; exit 1; }
      touch "$MINIC_BUILD_OBJDIR/pgo.done"
      find "$MINIC_BUILD_OBJDIR" -name '*.gcda' -delete
   fi
fi
do_title "Done "

rm -f *.gcda ${buildDir}/*.gcda *.profraw ${buildDir}/*.profraw *.profdata ${buildDir}/*.profdata
