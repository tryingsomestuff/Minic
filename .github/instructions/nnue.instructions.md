---
applyTo: "Source/nnue/**,Train/**"
description: "NNUE inference, file format, incremental updates and the Python training pipeline"
---

# NNUE inference and training

References: [nnue-reference.md](../../Doc/technical/nnue-reference.md), [evaluation.md](../../Doc/technical/evaluation.md#nnue-features-and-architecture), [Train/README.md](../../Train/README.md).

- `Train/` is a separate Python/PyTorch pipeline (plus the C++ `training_data_loader.cpp`). It is not part of the engine build; don't wire it into `make`.
- The network format version is `0xc0ffee03`, unrelated to the engine version. Expected file sizes are 151049100 bytes (no uncertainty head) and 151049300 bytes (with the head). The Python exporter always writes the head.
- The stream is grouped **by layer**: version, white transformer, black transformer, then fc0 ×2 buckets, fc1 ×2, fc2 ×2, fc3 ×2, and the optional uncertainty heads. Each block is weights (input-major) followed by biases.
- Feature indices, dimensions, export grouping, bucket logic, the size/version checks and both inference layouts (scalar and SIMD) must change **together** on the C++ and Python sides. Commented-out alternatives (king-square buckets, the 16-block king layout) need matching trainer, loader and network.
- Weights are shared and read-mostly. Accumulators are per stack slot. `Position` copies only point at an evaluator; they don't own it.
- `associateEvaluator()` marks the evaluator dirty, and reset/update clears it. Propagation asserts it is not dirty: dirty is a validity marker, not an automatic repair.
- King moves (and castling) rebuild that perspective's accumulator, and castling must also move the rook features. Ordinary moves insert/erase rows in both perspectives.
- A null-move child keeps the parent's evaluator, and only the side-to-move order differs.
- `WITH_NNUE_UNCERTAINTY` reads the head when the net has one, and otherwise uses a zero head (variance 1, same as without the gate), so standard networks still load. Search does not read `EvalData::uncertainty`.
- `WITH_NNUE_PREFETCH` changes memory scheduling only.
- To validate: compare trainer output, exported scalar/SIMD inference and incremental-vs-reset values (`DEBUG_NNUE_UPDATE`) over quiet, capture, en passant, promotion, king and castling moves, both buckets and both sides to move. Do this before treating the change as a search/Elo experiment.
