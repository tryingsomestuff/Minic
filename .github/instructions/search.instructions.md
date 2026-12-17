---
applyTo: "Source/searcher*,Source/searchConfig.*,Source/moveSort.*,Source/tables.*,Source/transposition.*,Source/correctionHistory.*,Source/stats.hpp"
description: "PVS, qsearch, selectivity, move ordering, TT and history tables"
---

# Search, ordering and tables

References: [search.md](../../Doc/technical/search.md), [search-policy-reference.md](../../Doc/technical/search-policy-reference.md), [move-ordering.md](../../Doc/technical/move-ordering.md), [tables-and-history.md](../../Doc/technical/tables-and-history.md), [disabled-features.md](../../Doc/technical/disabled-features.md).

## Stack and coordinates

- Allocate positions only through `initRootPositionOnStack()`, `initChildPositionOnStack()` and the evaluator helpers (`initChildEvaluatorOnStack()`), so that the stack slot, copied position and NNUE accumulator stay aligned.
- `pvs()`/`qsearch()` assert `height == p.halfmoves - rootHalfmoves`. Real moves and null moves advance both values. Same-position probes (singular exclusion, null-move verification, IID) keep `height` unchanged.
- The TT-move child is initialized **after** the singular probe, because the probe reuses the same stack slots.
- In the main move loop the NNUE update is deferred until after the legality and pruning checks. Never propagate a pruned child or one that is still associated with the parent's evaluator.
- `DepthType` is `int8_t` and `ScoreType` is `int16_t`. Compute in `int`, clamp (`clampDepth()`), and bound every table index, in particular for tables sized by a `*MaxDepth` constant.

## Score domains are not interchangeable

- **Raw static evaluation**: `staticScore` / `stack[halfmoves].eval`. A node in check stores `matedScore(height)`.
- **Corrected static evaluation**: `correctedStaticScore` adds the correction-history terms.
- **TT-substituted estimate**: `evalScore` may be replaced by a TT search score; `evalScoreIsHashScore` records when that happened.
- **`pruningEval`**: never add correction to a TT search score.
- **Move score**: `Move2Score()` is an ordering priority, not a position score.
- **`improving`** compares raw stack evals two plies apart (`height > 1`, not in check).
- **TT `e` field**: some writers store a TT-substituted `evalScore` rather than raw eval. Audit every writer and reader before relying on `e` provenance.

## Switch layers (check each one before saying a feature runs)

1. Compile-time macros in `config.hpp`.
2. `SearchConfig::doXxx` `inline const bool` flags. These are never UCI options, even in tuning builds.
3. Local `constexpr bool enableXxx` in `depthPolicy()`, applied with `if constexpr`.
4. Numeric `CONST_SEARCH_TUNING` parameters: `const` normally, mutable and registered as options under `WITH_SEARCH_TUNING`.
5. Inert producers. The emergency, situation and asymmetry depth corrections are currently forced to 0 and `CMHWeight = {8,0,0,0}`, so code can run and still change nothing.

Put new tunables in `searchConfig.*`, and register them for `WITH_SEARCH_TUNING` in `option.cpp`; don't scatter literals through search code.

## TT

- The bound byte also carries the TT-PV, check and generation flags, so test individual bits.
- Mate scores are stored relative to the node (`createHashScore()`) and restored on read (`adjustHashScore()`).
- Excluded-move searches use a perturbed hash. Keep exclusion-specific bounds separate.
- The TT is shared between workers without locks; XOR validation only rejects torn entries.
- Changing the TT format means updating every writer and reader, mate conversion, validation and MPI transport.

## Ordering

- Ordering is scoring plus partial picking (`pickNextLazy()` in PVS, `pickNext()` in qsearch), not a staged MovePicker.
- `computeScore()` leaves already-nonzero scores alone, so ProbCut scores are reused.
- Ordering scores also feed LMR, history pruning and bad-capture classification. An ordering change is not isolated from those consumers.
- Pawn history (ordering), the pawn cache (HCE) and pawn correction (eval bias) are three different things.

## Reset policy

`clearSearch()` keeps the learned histories and correction tables; `clearGame()` clears them too. Changing reset frequency changes strength, even when no heuristic formula changes.

## Validation

- Correctness: `-perft_test`, `-see_test`, `-pawnhistory_test`, `-gameinfo_test`, then `pytest -q -s Test/test.py` after `make dist`. Use `Tools/build/dosanitize` for index changes.
- Search shape: `bench` node counts and `sid_*` statistics (`WITH_STATS`, plus `WITH_BETACUTSTATS` for cutoff sources).
- Strength: matched games only. Fewer nodes or higher NPS are not proof of a strength gain.
