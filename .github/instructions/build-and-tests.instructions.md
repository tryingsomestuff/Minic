---
applyTo: "Makefile,Tools/build/**,Test/**,Source/config.hpp,Source/cli*,.github/workflows/**"
description: "Build scripts, compile-time gates, developer CLI and the pytest smoke suite"
---

# Build, gates, CLI and tests

Reference: [development.md](../../Doc/technical/development.md), [architecture.md](../../Doc/technical/architecture.md#three-configuration-layers).

- `make` runs `config` (fetches `Tourney/nn.bin` when needed), initializes the `Fathom` submodule and calls `Tools/build/build.sh`. Variables are handled by `Tools/build/common`: `NOPROFILE=1` skips PGO, `EXE=<name>` renames the output, and `EVALFILE=<path|none>` sets the embedded network. The output is `Dist/Minic3/minic_dev_linux_x64`. `MPI=1` builds the distributed engine (`-DWITH_MPI`, MPI compiler wrappers, output `minic_dev_linux_x64_mpi`); run it through `mpirun`.
- The build compiles `Source/*.cpp Source/nnue/*.cpp Source/nnue/learn/*.cpp` by glob, so new `.cpp` files are picked up automatically. `Tools/build/CMakeLists.txt` is only an IWYU harness.
- Every script in `Tools/build` compiles through `minic_build` (`Tools/build/common` + `objects.mk`): parallel (`BUILD_JOBS`, else `make -jN`, else all processors) and incremental, objects in `.build/` (`make clean`). Give it compile flags and link-only arguments (Fathom object, libraries, `-static`, WASM `-s`) separately. A PGO `make` with no source change only copies the executable; `NOLTO=1` speeds up iterations.
- Keep expensive constant tables out of headers: a header `const` initialized by a loop is evaluated again by every translation unit (about 2.5 s per file for `lmrReduction`, hence its definition in `searchConfig.cpp`). The Git version is only in `Source/version.cpp`.
- Every build script, including the debug and sanitizer ones, passes `-DNDEBUG`. Remove it if an `assert` must fire. Sanitizers: `Tools/build/dosanitize`.
- pytest runs `Tourney/minic_dev_linux_x64`, so run `NOPROFILE=1 make dist` first. `make dist` copies the default-named binary (`minic_dev_linux_x64_mpi` with `MPI=1`), not an `EXE=` experiment.
- pytest IDs: `perft_test`, `see_test`, `gameinfo_test`, `pawnhistory_test`, `uci_test`, `spsa_test`, `time_test`, `qsearch_test`, `eval_test`, `gen_test`, `see_cli_test`, `kpk_test`, plus `xboard_analysis_exit_test`, `xboard_analysis_usermove_test`, `xboard_force_test` (`test_xboard_single_move`) and `uci_early_stop_test`, `uci_level_early_stop_test`, `uci_level_random_ply_test`, `xboard_move_now_test`, `xboard_mated_test`, `xboard_stalemate_test` (`test_protocol_answer`), which also check the printed answer, and `test_uci_go_right_after_bestmove` (a `go` sent right after each `bestmove` must be answered), and `test_mpi` (skipped without an MPI build; runs `Tools/mpi/mpitest.py` with 2 processes). Each one starts the engine and checks its exit code, so the suite is a smoke test, not an Elo test.
- When adding a test case, add a `pytest.param` to `Test/test.py` that calls a developer command, and describe it in `Test/README.md`. Self-checking logic belongs in a `bool Test...()` function in a `cli_*Test.cpp` file (see `cli_gameInfoTest.cpp`, `cli_pawnHistoryTest.cpp`) dispatched from `cliManagement()` in `cli.cpp`; returning `false` makes `main` exit with `EXIT_FAILURE`.
- `config.hpp` gates are compile-time only. The desktop default enables `WITH_UCI`, `WITH_XBOARD`, `WITH_MAGIC`, `WITH_NNUE`, `WITH_STATS`, `WITH_SYZYGY`, `USE_PARTIAL_SORT`, `DEBUG_TOOL` (forced) and the pawn/non-pawn correction histories. A disabled gate may not even compile; check before claiming it works.
- CLI commands that take a position accept a quoted full FEN or `start`, `fine70`, `shirov`, `shirov2`, `mate4`. `-qsearch` uses `qsearchNoPruning()`, not the production qsearch.
- CI (`.github/workflows`) builds with `make`, then runs `Tools/build/docov` (its own coverage build and workloads; `COV_PROFILE=full`, `COV_FAIL_ON_ERROR=1`). A separate `mpi` job builds with `MPI=1 NOPROFILE=1 make` against OpenMPI and runs `Tools/mpi/mpitest.py --np 2`.
- Formatting: `clang-format -i <files>` (Google-based, 3-space indent, 150 columns). There is no lint command.
