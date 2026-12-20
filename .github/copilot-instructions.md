# Minic repository instructions

Minic is a C++20 UCI/XBoard chess engine with a separate Python/PyTorch NNUE trainer in `Train/`. The detailed developer guide is in [Doc/technical/](../Doc/technical/README.md). Area-specific rules are in [.github/instructions/](instructions/) and apply automatically by file path.

## Build, test, format

- `make` is the normal build (PGO, output `Dist/Minic3/minic_dev_linux_x64`). Use `NOPROFILE=1 make` for iteration (parallel and incremental; add `NOLTO=1` for the fastest rebuilds). `EXE=<name>` and `EVALFILE=<path|none>` are handled by `Tools/build/common`.
- Tests run the copy in `Tourney/`. Use `NOPROFILE=1 make dist`, then `pytest -q -s Test/test.py` (select with `-k perft_test`, `-k 'see_test or eval_test'` and so on).
- Format C++ with `clang-format -i <files>` (Google-based, 3-space indent, 150 columns). There is no lint command. `Tools/build/CMakeLists.txt` is only an IWYU harness.
- Builds use `-DNDEBUG`, so `assert`s are off unless that flag is removed.

## Architecture in one screen

- `Source/minic.cpp` calls `minic()` in `Source/minic.hpp`, which initializes options, logging, hash/eval tables, the thread pool, Syzygy and NNUE, then runs either a `DEBUG_TOOL` CLI command (`cli*.cpp`) or the UCI/XBoard loop.
- `COM` owns the protocol root (`COM::position`) and the real game history (`GameInfo`). `uci.cpp`/`xboard.cpp` submit searches to the singleton `ThreadPool`, and each worker gets copies.
- `Position` is copy/make: each ply copies its parent into `Searcher::stack[halfmoves]` and runs `applyMove()`. The mailbox, bitboards, material, hashes and NNUE accumulator must stay in sync.
- `Searcher::searchDriver()` does iterative deepening, aspiration and MultiPV. `Searcher::pvs<>` lives in `searcherPVS.hpp`, and qsearch in `searcherQSearch.cpp`.
- Evaluation is HCE (`eval.cpp`, `evalConfig.*`, `evalDef.hpp`) plus optional NNUE (`Source/nnue/`), which is used only after a network loads.

## Configuration layers: say which one you mean

| Layer | Where | Changed by |
|---|---|---|
| Compile-time gate | `#define WITH_...` in `Source/config.hpp` | Edit and rebuild. A compiled-out feature does not exist in the binary. |
| Search technique flag / local switch | `SearchConfig::doXxx`, `constexpr enableXxx` in `depthPolicy()` | Edit and rebuild. These are never options. |
| Search/eval parameter | `CONST_SEARCH_TUNING` in `searchConfig.*`, terms in `evalConfig.*` | Edit, or use a `WITH_SEARCH_TUNING`/`WITH_EVAL_TUNING` build. |
| Runtime option | `DynamicConfig` global registered in `option.cpp` | `setoption` or `-<identifier> <value>`. |

Many techniques are present but disabled or inert (a producer forced to 0, a zero weight, a commented-out block). Before claiming that something runs, check [disabled-features.md](../Doc/technical/disabled-features.md) and the `sid_*` statistics.

## Working rules

- Put tunables in `searchConfig.*`, `evalConfig.*`/`evalDef.hpp` or `DynamicConfig` plus `option.cpp`, never as scattered literals.
- Keep the narrow types from `definition.hpp`: `DepthType` is `int8_t` and `ScoreType` is `int16_t`. Compute in `int` and bound every table index.
- Correctness, speed and strength are separate claims. Perft, SEE and eval tests prove correctness; `bench`/NPS shows search shape and speed; only matched games show Elo. Don't infer one from another.
- Make one change per experiment, and keep unrelated fixes out of it.
- When you change enabled heuristics, equations, state ownership, reset behaviour or file formats, update the matching chapter in `Doc/technical/`. Unimplemented ideas go in `TODO.md`.

## Where to read first

| Task | Chapter |
|---|---|
| Ownership, startup, protocol flow | [architecture.md](../Doc/technical/architecture.md) |
| Board, moves, hashes, castling | [positions-and-moves.md](../Doc/technical/positions-and-moves.md) |
| PVS, pruning, LMR, qsearch | [search.md](../Doc/technical/search.md), [search-policy-reference.md](../Doc/technical/search-policy-reference.md) |
| Ordering, histories, SEE | [move-ordering.md](../Doc/technical/move-ordering.md) |
| TT, caches, `GameInfo`, reset policy | [tables-and-history.md](../Doc/technical/tables-and-history.md) |
| HCE, NNUE, correction history | [evaluation.md](../Doc/technical/evaluation.md), [classical-evaluation-reference.md](../Doc/technical/classical-evaluation-reference.md), [nnue-reference.md](../Doc/technical/nnue-reference.md) |
| Time, pondering, Lazy SMP, MPI | [time-and-parallelism.md](../Doc/technical/time-and-parallelism.md) |
| Build, CLI diagnostics, debug gates, CI | [development.md](../Doc/technical/development.md) |
| Terminology and look-alike names | [glossary.md](../Doc/technical/glossary.md) |
