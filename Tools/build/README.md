## Build scripts

Builds made through these scripts identify themselves with the base version,
the six-character Git commit, and an optional `-dirty` suffix (for example,
`3.47-af45d8-dirty`). The dirty marker covers tracked worktree/index changes
and untracked files under `Source`; generated build outputs in submodules are
ignored. Builds outside a Git checkout report `unknown` as the commit.

## Parallel and incremental builds

Every script compiles through `minic_build` (in `common`), which runs
`objects.mk`: one object per source, built with `BUILD_JOBS` parallel jobs
(default: the `-jN` of the calling `make`, else every processor), then one link.
Header dependencies are tracked, so only changed sources are recompiled.
Objects live in `.build/<output>-<hash>/`, one directory per compiler and flag
set; `make clean` removes them. The standard headers listed in
`Source/precompiled.hpp` are precompiled once per directory (`MINIC_PCH=0`
disables it), and `MINIC_VERBOSE=1` prints the full commands.

A script passes its compile flags (also used for the link) and its link-only
arguments separately: the Fathom object, libraries, `-static...` and the WASM
`-s` settings go to the link only. The link happens in the object directory and
its outputs are then copied to the requested path.

`build.sh` runs both PGO passes in one object directory (variant `pgo`): GCC
finds each object's `.gcda` next to it. A completed optimized pass leaves
`pgo.done`; while it is up to date, the next PGO build only copies the
executable. `NOLTO=1` drops `-flto` for faster iterations.

## MPI build

`MPI=1 make` (or an uncommented `WITH_MPI` in `Source/config.hpp`) builds the
distributed engine `Dist/Minic3/minic_dev_linux_x64_mpi` with the MPI compiler
wrappers: `MPICXX`/`MPICC` if set, else the first found of `mpiicpx`/`mpicxx`
and `mpiicx`/`mpicc`. The PGO training run goes through `mpirun -np 1`, as some
MPI distributions cannot start a process without `mpirun`.

## Cross-compilation toolchains

| Script | Toolchain | Location |
|---|---|---|
| `buildGW.sh`, `buildGW32.sh` | MinGW-w64, POSIX thread model | `PATH` (`x86_64-w64-mingw32-g++`, `i686-w64-mingw32-g++`) |
| `buildRPi32.sh`, `buildRPi64.sh` | GNU cross compilers | `PATH` (`arm-linux-gnueabihf-g++`, `aarch64-linux-gnu-g++`) |
| `buildAndroid.sh` | Android NDK (r27c) | `ANDROID_NDK_HOME`, default `~/android` |
| `buildWASM.sh` | Emscripten SDK (`em++`) | `EMSDK`, default `~/emsdk` |

The produced binaries run on the build machine with `wine` (`wine32` for the
32-bit executable) and `qemu-user-static`:

```
> wine Dist/Minic3/minic_dev_mingw_x64.exe bench 10
> qemu-aarch64-static -L /usr/aarch64-linux-gnu Dist/Minic3/minic_dev_linux_x64_armv8 bench 10
> qemu-arm-static -L /usr/arm-linux-gnueabihf Dist/Minic3/minic_dev_linux_x32_armv7 bench 10
> unshare -Urpf --mount-proc qemu-arm-static Dist/Minic3/minic_dev_android bench 10
```

The 32-bit Android libc aborts when its process id exceeds 65535, hence the new
PID namespace.

## Android debug

```
> qemu-arm-static -L /usr/arm-linux-gnueabihf -g 1234 ./Dist/Minic3/minic_dev_android -analyze "start" 20 -minOutputLevel 0
# in another terminal
> gdb-multiarch -q --nh -ex 'set architecture arm' -ex 'file ./Dist/Minic3/minic_dev_android' -ex 'target remote localhost:1234'
```
