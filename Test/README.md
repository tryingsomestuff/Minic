# Minic pytest entry point

## Running the tests

The suite requires Python with `pytest` and the engine executable at
`Tourney/minic_dev_linux_x64`. From the repository root, build and copy the
engine there, then run all tests:

```sh
NOPROFILE=1 make dist
pytest -q -s Test/test.py
```

To run a single case, select its pytest ID:

```sh
pytest -q -s Test/test.py -k gameinfo_test
```

Each case launches a separate engine process and asserts that its exit code is
zero. Standard output is captured and printed (`-s` makes it visible), but neither
standard output nor standard error is asserted. The CLI smoke tests therefore
check successful execution, not exact scores, move lists, or protocol responses.
The developer commands require a build with `DEBUG_TOOL` enabled, as in the
default configuration.

## Test cases

### `perft_test`

**Engine arguments:** `-perft_test`

Runs the built-in perft comparisons on four positions: the starting position at
depth 5 (4,865,609 nodes), Kiwipete at depth 4 (4,085,603), a rook-and-pawn
endgame at depth 6 (11,030,083), and a promotion/castling position at depth 5
(15,833,292). Exercises move generation and application, including special moves.

### `see_test`

**Engine arguments:** `-see_test`

Runs the built-in static exchange evaluation (SEE) regression suite, checking
whether exchanges meet their specified score thresholds.

### `gameinfo_test`

**Engine arguments:** `-gameinfo_test`

Checks optional root-search scores, UCI history replay and branch
invalidation, XBoard rewind, new-game resets, and booming/moobing thresholds.
Also checks repetition-history reads with no move preceding the initial position,
and that the initial position still counts toward repetition, including threefold
repetition at PV nodes.
Scores belong to searched roots and use the side-to-move perspective; unsearched
positions remain unscored. Only completed search results are recorded, after SMP
result selection, separately from the search stack's static evaluations.

Booming/moobing compares scores two and four plies before the current root.
Missing or mate-range scores disable the heuristic; a rise or fall of at least
80 points triggers it. Rebuilding a history preserves scores only along its
unchanged prefix, including an identical initial FEN.

### `uci_test`

**Engine arguments:** `-uci`

Sends `uci`, `isready`, `go depth 10`, `wait`, and `quit` on standard input.
Exercises UCI initialization, readiness, a search from the starting position,
waiting for completion, and shutdown.

### `xboard_analysis_exit_test`, `xboard_analysis_usermove_test`, `xboard_force_test`

**Engine arguments:** `-xboard`

Start an analysis and end it with `exit` (after a `usermove e2e4` for the
second case), or start a deep search and send `force` then `usermove e2e4` (third
case); then send `go` and `wait`. The engine must print exactly one `move`, for
White in the first case and Black in the others, and no `Bad move`: a search or
analysis ended by the GUI plays no move, and `go` searches once it has stopped.

### `uci_early_stop_test`, `uci_level_early_stop_test`, `uci_level_random_ply_test`, `xboard_move_now_test`, `xboard_mated_test`, `xboard_stalemate_test`

**Engine arguments:** `-uci` or `-xboard`

Check the protocol answer (`test_protocol_answer`). A `stop` (UCI) or `?`
(XBoard) right after `go` must still give a legal move, not `0000`, also with a
reduced `Level`, which picks among MultiPV lines that do not exist yet; so must
an opening random move (`RandomPly`) with a reduced `Level`. In XBoard, a
mated or stalemated side to move must answer the result (`1-0 {White mates}`,
`1/2-1/2 {Stalemate}`) instead of a move.

### `test_uci_go_right_after_bestmove`

**Engine arguments:** `-uci`

Sends the next `position` and `go depth 1` as soon as each `bestmove` arrives,
20000 times, like a GUI facing an instant opponent. Every `go` must be
answered within 5 s and never refused as "already in progress": the search
that just sent its `bestmove` may still be finishing its driver, and the new
`go` waits for it instead of being dropped (a stalled connection in a GUI).

### `test_mpi`

**Engine:** `Dist/Minic3/minic_dev_linux_x64_mpi` through `mpirun`

Optional: skipped without an MPI build (`MPI=1 make`) or `mpirun`. Runs
[Tools/mpi/mpitest.py](../Tools/mpi/mpitest.py) with 2 processes: a 20-ply
timed game, then `quit` during a search. Every `bestmove` must come within the
harness timeout and every process must exit.

### `spsa_test`

**Engine arguments:** `-spsa`

Exercises exporting tunable engine options in SPSA format. Does not run a tuning
session or validate the exported values.

### `time_test`

**Engine arguments:** `-timeTest 1000 0 20 0`

Runs the time-management simulation of a repeating control (XBoard style): an
initial time of 1,000 ms for 20 moves per control, no increment and no GUI
lag. The simulation exits with a non-zero status, failing the test, if the
engine clock runs out.

### `time_*` safety cases

**Engine arguments:** `-timeTest <scenario> -NNUEFile none`

Each case simulates one time control over a random game and fails if the
engine clock runs out. The scenarios are chosen to never flag on 20 random
games each:

| Case | Scenario |
|---|---|
| `time_sudden_inc_test` | 60 s + 0.6 s sudden death. |
| `time_sudden_noinc_test` | 60 s sudden death without increment, 100 engine moves. |
| `time_burst_test` | 180 s + 2 s with an iteration emergency every tenth move. |
| `time_xboard_burst_test` | XBoard 40 moves in 300 s with emergencies. |
| `time_movestogo_vary_test` | UCI movestogo 40 moves in 900 s with a random time factor. |
| `time_fixed_test` | Fixed 1 s per move. |
| `time_ponder_test` | 15 s + 0.1 s with the pondering correction. |
| `time_lag_test` | 60 s + 0.5 s, 100 ms GUI lag, 150 ms `MinMoveOverHead`, random time factor. |

`Tools/timeman/tc_sweep.py` explores and plots many more scenarios.

### `qsearch_test`

**Engine arguments:** `-qsearch start`

Runs quiescence search without pruning from the starting position and reports
its score.

### `eval_test`

**Engine arguments:** `-eval start`

Evaluates the starting position using the active evaluator: NNUE when enabled
and loaded, otherwise handcrafted evaluation.

### `gen_test`

**Engine arguments:** `-gen start`

Generates, scores, sorts, and lists moves from the starting position. Does not
assert the move count or ordering.

### `see_cli_test`

**Engine arguments:** `-see start e2e4 0`

Exercises the individual SEE command, asking whether `e2e4` from the starting
position meets a score threshold of zero. Complements the built-in `see_test`
suite.

### `kpk_test`

**Engine arguments:** `-kpk "8/8/8/8/8/8/4k1P1/6K1 w - - 0 1"`

Probes the built-in king-and-pawn-versus-king evaluator with White's king on g1
and pawn on g2, Black's king on e2, and White to move. Does not assert the
reported score.
