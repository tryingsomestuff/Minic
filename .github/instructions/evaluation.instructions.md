---
applyTo: "Source/eval*,Source/score.*,Source/kpk.*,Source/egt.*,Source/nnue.hpp,Source/positionTools.*"
description: "HCE, endgame knowledge, NNUE selection and correction history"
---

# Evaluation

References: [evaluation.md](../../Doc/technical/evaluation.md), [classical-evaluation-reference.md](../../Doc/technical/classical-evaluation-reference.md), [disabled-features.md](../../Doc/technical/disabled-features.md#evaluation-hce).

- `eval()` returns a score for the **side to move**. HCE internally accumulates white-positive MG/EG pairs (`EvalScore`) and tapers them with `ScaleScore(s, gp, egScaling)`. `endgameScaling` applies to EG only.
- The game phase `gp` is in [0, 1], where 1 means full material. The material-table value is quantized to 1/255 and can differ slightly from the float `gamePhase()`, which matters near thresholds such as the NNUE bucket boundary.
- `EvalData` fields (danger, mobility, threats, `evalDone`) are not guaranteed to be populated. NNUE and TT-cached paths skip HCE, and search rebuilds what it needs with `evalFeatures()`.
- `useNNUE` becomes true only after a network loads successfully. It is distinct from the `WITH_NNUE` gate and from the existence of an embedded file.
- The pawn-and-king cache key covers pawns and kings only. Any term whose inputs go further (for example the passed-pawn race) must be computed outside the cache.
- Put evaluation terms in `evalConfig.*`/`evalDef.hpp` (mutable under `WITH_EVAL_TUNING`), not as literals in `eval.cpp`.
- Style sliders are inert at their neutral value 50. Several complexity/forwardness terms and other HCE remnants are inert or disabled; check [disabled-features.md](../../Doc/technical/disabled-features.md) before assuming a term is active.
- Correction history learns static-eval **bias** from selected search results (pawn and non-pawn tables on by default; horizon table behind `WITH_HORIZON_CORRHIST`). Never apply it to a TT search score.
- Validate with `-eval`/`-evalHCE <fen>`, `pytest -k 'eval_test or kpk_test'` and, for symmetry-sensitive terms, `DEBUG_EVALSYM`. An eval comparison says nothing about legality, and the reverse is also true.
