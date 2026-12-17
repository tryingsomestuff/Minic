---
applyTo: "Source/position*,Source/moveGen.*,Source/movePseudoLegal.*,Source/moveApply.*,Source/attack.*,Source/bitboard*,Source/hash.*,Source/definition.*,Source/pieceTools.hpp,Source/material.*,Source/extendedPosition.*"
description: "Board representation, move encoding, generation, legality and state transitions"
---

# Positions, moves and legality

Reference: [positions-and-moves.md](../../Doc/technical/positions-and-moves.md).

## Types and coordinates

- Squares go from `a1 = 0` to `h8 = 63`; the file is `sq & 7` and the rank is `sq >> 3`. White/black are 0/1 and `~color` flips them.
- `Square` and `DepthType` are signed 8-bit (`MAX_DEPTH = 127`), and `ScoreType` and `MiniMove` are signed 16-bit. Do intermediate arithmetic in `int` and convert back explicitly.
- Pieces use a signed color encoding. Use `PieceIdx()` and the related helpers for table indices; never strip color with `abs()` when the table expects colored pieces.
- Use `isValidMove()`, `sameMove()` and `Move2MiniMove()`. The upper 16 bits of a `Move` hold a transient ordering score, so comparing raw `Move` integers is wrong.

## One position, several synchronized representations

`Position` holds a mailbox (`_b`), piece bitboards (`_allB`, `allPieces[c]`), material, kings, the full hash `h`, the pawn-and-king hash `ph`, the per-color non-pawn hashes `nph`, castling, en passant and counters, plus non-owning `RootInformation*` and evaluator pointers. All of these must describe the same position before the next search or eval.

- Never mutate only the mailbox or only the bitboards. Go through the existing move helpers.
- `ph` covers pawns **and kings**. `nonPawnKey()` excludes both pawns and kings.
- The full hash does not include `fifty`. An en passant square is only set and hashed when an opposing pawn is adjacent to the destination.
- Zobrist column 13 is not a piece: `ZT[3][13]`/`ZT[4][13]` are the side-to-move keys and `ZT[ep][13]` is the en passant key. Castling uses `ZTCastling[mask]`.

## Copy/make

- Search copies the parent into the next stack slot, then runs `applyMove()` on the child. A failed `applyMove()` returns false **after** mutating the child: recopy the parent, never reuse it.
- Build `MoveInfo` from the pre-move position. It is the only source of the victim, en passant and old king-frame data needed by the board and NNUE updates.
- `applyNull()` flips side/hash, clears en passant and advances ply counters only; `fifty` is unchanged.
- `halfmoves` starts at **1** for the standard initial FEN. The search stack is indexed by absolute `halfmoves`; killers and limits use relative `height`.

## Castling and Chess960

- A castling move is encoded king-to-**rook-origin**. Use `correctedMove2ToKingDest()`/`correctedMove2ToRookDest()` for landing squares, including any history indexed by the king's destination.
- King/rook origins live in the shared `RootInformation`. Do not assume orthodox squares, and handle cases where a start square is also another piece's landing square.
- A Shredder-FEN file letter in the castling field forces `DynamicConfig::FRC` on.

## Generation is not legality

- `GP_cap` excludes quiet promotions; `GP_quiet` includes quiet promotions and castling. Evasions only narrow the candidates.
- The post-move king-safety check in `applyMove()` is the legality filter. `isPseudoLegal()` (used on TT moves) does not replace it. En passant can expose a slider check.
- Coverage is geometry, attack is coverage restricted to targets, and neither one means a move is legal. `between[a][b]` excludes both endpoints.

## When changing a transition or adding a move type

Update generation, pseudo-legality, application, every hash domain (`h`, `ph`, `nph`), material, castling/en passant/`fifty`, NNUE updates, SEE, ordering and protocol move conversion together. Validate with perft (`-perft_test`, plus `-perft_test_long_fischer` for castling). For the representation checks, use the `DEBUG_HASH`/`DEBUG_PHASH`/`DEBUG_NONPAWNHASH`/`DEBUG_MATERIAL`/`DEBUG_BITBOARD`/`DEBUG_APPLY` gates in `config.hpp`. Every build script passes `-DNDEBUG`, so assertions stay off unless you remove that flag.
