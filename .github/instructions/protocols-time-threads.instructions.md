---
applyTo: "Source/uci.*,Source/xboard.*,Source/com.*,Source/timeMan.*,Source/threading.*,Source/option.*,Source/dynamicConfig.*,Source/distributed.*,Source/skill.*,Source/opponent.*,Source/minic.*"
description: "UCI/XBoard protocols, runtime options, GameInfo, time management and Lazy SMP"
---

# Protocols, options, time and threads

References: [architecture.md](../../Doc/technical/architecture.md), [time-and-parallelism.md](../../Doc/technical/time-and-parallelism.md), [development.md](../../Doc/technical/development.md#runtime-options-and-their-registration), [tables-and-history.md](../../Doc/technical/tables-and-history.md#gameinfo-the-actual-game).

## Ownership and lifecycle

- `COM::position` is the protocol-visible root, and `COM::GameInfo` holds the real game history and optional searched-root scores. Workers receive copies through `ThreadData`.
- Even with `Threads = 1`, the protocol thread is separate from the main search worker (searcher 0), and the protocol loop keeps reading commands during a search.
- UCI `position` rebuilds a temporary `GameInfo` and `replace()` keeps scores only along the unchanged prefix. XBoard is stateful (`receiveOppMove()`, `moveApplied()`, and `replay()` on undo). `new` turns Chess960 off.
- `COM::receiveMoves()` also applies the engine move to `COM::position` under UCI. The next `position` command is authoritative.
- In XBoard a search result is sent and applied (`moveApplied()`, inside `receiveMoves()` under `mutexGUI`) only while `XBoard::engineToMove()`: never for an analysis or after `force` (which stops the search), a side change or a `usermove` for the engine side. The XBoard loop waits (`COM::waitSearchEnd()`, outside `mutexGUI`) for a stopped search before launching the next one; `COM::stop()` alone is asynchronous. Never wait for a search while holding `mutexGUI`: `receiveMoves()` needs it to finish. The one exception is `COM::searchInProgress()`: once `receiveMoves()` set `COM::state` to `st_none`, only the driver tail remains, so it waits for it. Use it, not `main().searching()`, to refuse commands during a search, or a command sent right after `bestmove` is dropped.
- Not every `searchDriver()` call is the live game. Keep auxiliary searches (selfplay, tools) out of the game-score history.

## Runtime options

- To add an option: declare it in `dynamicConfig.hpp`, give it a default in `dynamicConfig.cpp`, and register it in `registerCOMOptions()` in `option.cpp` with a `k_*` type that matches the C++ type, a widget, a range and an optional callback. Add a `GETOPT` line for command-line use, then read the global where it is used. One registration serves both UCI and XBoard.
- `SetValue()` validates the type and range and refuses changes while searching. Command-line `-<identifier> value` uses the `DynamicConfig` name, **bypasses** range checks, and expects booleans as `1`/`0`.
- Callbacks have side effects: `Hash` reallocates and clears the TT, `PawnHash` reallocates the pawn caches, and `Threads` recreates the workers and clears game state.
- Never put a runtime setting in `config.hpp`. A compiled-out feature cannot be enabled by adding a UCI option.

## Time management

- `TimeType` is milliseconds. `timeCheck()` runs only on the main worker (and stoppable co-searchers) every ≤1024 nodes using a function-local static countdown. qsearch checks `stopFlag` but not the clock.
- `Clock` is `system_clock`. During ponder and analysis the allocation is infinite, and after `ponderhit` elapsed time counts from the start of pondering.
- `maxNodes` is zeroed during depth 1, so one iteration always completes.
- Iteration emergency (within one search) is different from booming/moobing (across game moves). Both currently feed time management only.
- Validate timing with `-timeTest` / `TimeMan::simulate()`, and also with real time controls. Fixed-node results do not show timing behaviour.

## Threads (Lazy SMP)

- Workers search independently and share only the lock-free TT. Helpers are released through an atomic start lock and stop when `ThreadPool::stop()` sets their flags.
- `stopFlag` is a plain `bool`. Result voting takes only the main worker's `_mutexPV` in its second loop. The `GameInfo` mutex protects the mutators and score get/set, not every reader.
- Review the synchronization explicitly when adding shared state, because none of this amounts to proven race freedom.
- `WITH_MPI` (off by default) is separate from local SMP.
