# Time management and parallel search

[Index](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/README.md) | [Previous: evaluation](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/evaluation.md) | [Next: disabled techniques](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/disabled-features.md)

Primary sources: [timeMan.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/timeMan.cpp),
[timeMan.hpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/timeMan.hpp), [searcher.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/searcher.cpp),
[searcherDriver.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/searcherDriver.cpp),
[searcherPVS.hpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/searcherPVS.hpp),
[threading.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/threading.cpp),
[com.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/com.cpp),
[uci.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/uci.cpp),
[xboard.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/xboard.cpp),
[skill.hpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/skill.hpp),
[definition.hpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/definition.hpp) and
[distributed.cpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/distributed.cpp).

## Why an engine needs time management

A chess engine never "finishes" a search: deeper is almost always better, so the
question is how much of the clock to spend on the current move. Spending too
little wastes the advantage of thinking; spending too much risks losing on time
or leaving nothing for later critical positions. Engines therefore split the
problem in two:

- an *initial allocation*, computed once from the clock, increment and
  expected number of remaining moves;
- *in-search adjustments*, which spend more when the search looks unstable
  (the best score drops, the best move keeps changing) and less when the
  answer is obvious (only one legal move).

Minic follows this design with two layers. `TimeMan::getNextMSecPerMove()`
converts protocol clock information into an initial allocation;
`COM::thinkAsync()` stores it in `ThreadPool::currentMoveMs`, and
`ThreadPool::distributeData()` copies it into each worker's `currentMoveMs`.
During search, callers never read `currentMoveMs` directly but call
`Searcher::getCurrentMoveMs()`, which applies difficulty, game-score evolution,
variability and caps.

### Soft and hard limits

A *soft* limit decides whether a new iteration is worth starting: if the next
depth is unlikely to complete in time, starting it wastes time because an
unfinished iteration is usually discarded. A *hard* limit aborts a search that
is already running, to protect the clock. Minic compares both against the same
adjusted allocation `getCurrentMoveMs()` (itself bounded by `TimeMan::maxTime`),
at two places:

| Test | Where | Comparison |
|---|---|---|
| Soft (forecast) | Search driver, after each completed depth of the main worker (first MultiPV line only), when `TimeMan::isDynamic` | `elapsed * 1.2 * EBF > allowed` stops iterative deepening. |
| Hard (abort) | `timeCheck()` at PVS entry, sampled every 1024 calls, once a first iteration has completed | `elapsed > allowed` raises the stop flag, discarding the unfinished iteration. |

`maxTime` is a cap on the adjusted allocation, not a separate deadline, and a
final 2 ms floor (`msecMinimalSearch`) can exceed it (see below).

### Protection against flagging

Several layers keep the engine from losing on time, from the normal case to
an almost empty clock:

| Layer | Where | Effect |
|---|---|---|
| Safety margin | `getNextMSecPerMove()` | Every allocation keeps `margin = max(min(1% of the clock, 3000 ms), MinMoveOverHead, 1.5 * measured lag)` off the clock. |
| Measured lag | `getNextMSecPerMove()`, from consecutive clocks | Time charged outside the search (GUI, communication, protocol processing, thread wake-up), see [protocol inputs](#protocol-inputs). |
| Processing overhead | `uci.cpp` (`position`), `xboard.cpp` (opponent move) | Subtracted from the target time (`TimeMan::overHead`). |
| Lag reserve | Sudden death without useful increment | The measured lag of the next 28 moves is reserved before sharing the clock, see [sudden death](#sudden-death). |
| Hard limit | `maxTime = min(clock - margin, 7 * target)` | Caps every in-search time extension (emergency, booming, variability). |
| Search floor | `msecMinimalSearch` = 2 ms | With little clock the engine still searches a few milliseconds; it never plays a random move for lack of time. |
| First iteration | `timeCheck()` | The time stop waits for a completed iteration, so there is always a move to play. |
| No completed iteration | `searchDriver()`, `instantMove()` | A search stopped from outside before its first iteration (`stop` or `?` right after `go`, early ponder miss) plays the best ordered legal move instead of none. |
| Panic | `TimeMan::panic`, `instantMove()` | Below twice the cost of a short search plus the lag, an instant move without search (TT move or best ordered move), see [panic mode](#panic-mode). |

[`-timeTest` and `Tools/timeman/tc_sweep.py`](#simulating-a-time-control--timetest)
replay these rules over random games to check them for any time control.

## Protocol inputs

UCI `go` first resets `isDynamic`, `nbMoveInTC`, `msecPerMove`, `msecInTC`,
`msecInc`, `msecUntilNextTC` and `moveToGo` to "unset" (`false`/`-1`), then
parses:

| UCI parameter | Effect |
|---|---|
| `wtime` / `btime` | Only the side to move's value is kept, in `msecUntilNextTC`; sets `isDynamic`. |
| `winc` / `binc` | Only the side to move's value is kept, in `msecInc`. |
| `movestogo` | `moveToGo`. |
| `movetime` | `msecPerMove`. |
| `nodes` | `TimeMan::maxNodes`. |
| `depth`, `mate` | `depth`: depth limit in plies. `mate <n>`: no depth limit, the search stops once a mate in at most `n` moves is found (stores `n` in `goMate`, see [mate-finder stop](#mate-finder-stop)). Both set `msecPerMove = INFINITETIME`. |
| `infinite` | Analysis state, `msecPerMove = INFINITETIME`. |
| `ponder` | Pondering state. |
| none of `infinite`, `depth`, `mate`, `movetime`, `nodes`, `wtime`, `btime`, `movestogo` | Depth 10 search with infinite time (`winc`, `binc` and `ponder` do not count as parameters here). |

`TimeMan::maxNodes` is not part of the reset list, so a node limit given by
one `go nodes` remains in force for later `go` commands until another value is
assigned. `TimeMan::overHead` is the time spent processing the last UCI
`position` command, or in XBoard the time from receiving the opponent move to
launching the search; it is subtracted from the target time.

XBoard sets the same variables: `level` stores a moves-per-session control
(`nbMoveInTC`, `msecInTC`, `msecInc`) and, since the whole control is still
available at that point, also `msecUntilNextTC = msecInTC` with `isDynamic`;
`time` then updates the remaining clock in `msecUntilNextTC` before each
engine move and sets `isDynamic`; `st` gives a fixed move time and `sd` a
fixed depth with infinite time (both clear `isDynamic`).

### `isDynamic`: is the remaining clock known?

`TimeMan::isDynamic` means exactly one thing: **`msecUntilNextTC` holds the
engine's real remaining clock**. It is the difference between managing a time
budget over a game and obeying a per-search limit (fixed move time, fixed
depth, node count, analysis).

Only commands that give the remaining clock set it: UCI `wtime`/`btime` (for
the side to move) and XBoard `level`/`time`. Everything that does not give it
clears it together with `msecUntilNextTC = -1`: UCI `go` before parsing,
XBoard `st`/`sd`, and the developer tools (`-analyze`, test suites, data
conversion). An increment (`winc`/`binc`) or a move count (`movestogo`) alone
does not tell how much time is left, so it does not set the flag.

Readers rely on that meaning:

| Reader | Use of `isDynamic` |
|---|---|
| `getNextMSecPerMove()`, repeating control | Required: the formula divides the remaining clock until the next control. Without it the engine reports a fatal "bad timing configuration" error (no protocol path leaves it unset since XBoard `level` gives the whole control as remaining clock). |
| `getNextMSecPerMove()`, UCI moves-to-go and sudden death | Required: both formulas divide the remaining clock. Without it the engine reports a fatal "bad timing configuration" error and exits with status 1, for instance for `go movestogo 40` or `go btime ...` while White is to move. |
| `getCurrentMoveMs()` | Apply the move-difficulty and position-evolution time adjustments, which are capped by a fraction of the remaining clock. |
| `searchDriver()` | Forced-move detection (`isFiniteTimeSearch`), the iteration-emergency trigger and the "not enough time for the next depth" stop. A fixed `movetime` or depth search is neither extended nor cut short by them. |

`maxTime = min(msecUntilNextTC - margin, 7 * targetTime)` also reads the
remaining clock, so a control branch can only produce a sensible cap when the
flag is set.

The `MinMoveOverHead` option (`DynamicConfig::moveOverHead`, default 50 ms,
range 10 to 1000 ms) is the minimum safety margin. Out-of-range values are
rejected with a warning and leave the previous value in place.

The engine also measures the lag charged to its clock outside the search
(GUI, communication, scheduling). The search driver stores the duration of
each engine search in `TimeMan::lastThinkMs`; on the next engine move,
`getNextMSecPerMove()` expects the clock to be the previous one minus that
duration plus the increment, and the missing part is the observed lag. The
estimate `lagEstimate` follows a larger value at once and forgets a smaller
one by 10% per move; the minimum margin becomes
`max(MinMoveOverHead, 1.5 * lagEstimate)`. A measure is only taken between two
consecutive engine moves of the same game with a known clock (not across a
new control, a takeback or a new position), and negative or implausible
values (over 10 s, for instance a pondering credit) are ignored. A new game
(`ucinewgame`, XBoard `new`) resets it.

## Initial allocation

`getNextMSecPerMove()` tests the controls in this order:

| Control | Initial behavior |
|---|---|
| Fixed nodes (`maxNodes > 0`) | `targetTime = maxTime = INFINITETIME` (30 days); node counting drives stopping. |
| Fixed move time (`msecPerMove > 0`) | `targetTime = maxTime = msecPerMove`, returned immediately (no overhead subtraction). This branch also covers `depth`, `mate`, `infinite` and `sd`, which use `INFINITETIME`. |
| Repeating control (`nbMoveInTC > 0`, XBoard `level` with moves) | `(remaining + (k-1)*inc - margin) / k` with `k = nbMoveInTC - ((p.moves - 1) % nbMoveInTC)` moves until the next control, times the pondering correction. Requires `isDynamic`. |
| UCI moves-to-go (`moveToGo > 0`) | `(remaining + (moveToGo-1)*inc - margin) / moveToGo`, times the pondering correction. Requires `isDynamic`. |
| Sudden death (otherwise) | Divide by an estimated move horizon and add an increment bonus, times the pondering correction (below). Requires `isDynamic`. |

The `k-1` increments account for the increment of a move being received only
after it: the last move before a control brings none. XBoard and UCI therefore
give identical allocations for the same control, pondering or not.

The dynamic margin is 1% of the remaining time, clamped between the minimum
margin (`MinMoveOverHead`, raised by the measured lag) and 3000 ms:

```cpp
auto getMargin = [&](TimeType remainingTime){
   return std::max(std::min(msecMarginMax, static_cast<TimeType>(msecMarginCoef * static_cast<float>(remainingTime))), msecMarginMin);
};
```

### Sudden death

With only a remaining clock, the engine acts "as if" a fixed number of moves
were left. An increment of at most `msecMinimal = 20` ms (including a missing
increment, stored as `-1`) is a *risky situation*: the horizon is 28 moves and
the increment is ignored, because an engine cannot rely on an increment that
may not arrive or is eaten by communication delays. With a useful increment
(at least 40 ms) the horizon is `16 - max(gameLengthContrib, gamePhaseContrib)`,
where `gameLengthContrib = int(min(15, halfmoves/10))` and
`gamePhaseContrib = int((1 - gp) * 15)` grow as the game gets long or material
disappears. In between, a weight blends both, so that the allocation does not
jump when the increment crosses 20 ms. With $T$ the remaining clock, $M$ the
margin, $I$ the increment and $c$ the larger correction:

$$
w = \min\Big(1, \frac{\max(0, I - 20)}{20}\Big),\qquad
n = 28\,(1-w) + (16 - c)\,w,\qquad
R = (1-w)\,\min\big(28\,L,\; T/2\big),\qquad
f = \frac{\max(0,\,T-M-R)}{n},
$$

$$
b = w \cdot \min(0.9\,I,\;T-M-f),\qquad
ms = \operatorname{trunc}\big((f+b)\cdot c_{\mathrm{ponder}}\big).
$$

$R$ is the *lag reserve*, with $L$ the measured lag (see protocol inputs).
Without a useful increment nothing refills the clock, and each move really
costs its allocation plus the lag; reserving the lag of the next 28 moves
before sharing the clock makes each move cost about $(T-M)/28$ lag included,
so the clock keeps decaying as planned instead of draining faster. The reserve
is capped at half of the clock so that a very short control with a large lag
still thinks, and it vanishes with a useful increment ($w = 1$), which already
covers the lag. Without measured lag ($L = 0$) nothing changes.

The cap $T-M-f$ prevents the increment bonus from spending clock that the base
fraction already consumed; it matters when the horizon shrinks to 1 late in a
game. A "Minic is in time trouble ..." comment is printed when
`nmoves * msecMinimal > msecUntilNextTC`.

### Pondering correction

*Pondering* is searching on the opponent's time, on the move the engine
expects the opponent to play. The repeating, moves-to-go and sudden-death
branches multiply by `ponderingCorrection`, which is 1.5 when the main worker's
`isPondering` flag is set and 1 otherwise:

```cpp
const float ponderingCorrection = (ThreadPool::instance().main().getData().isPondering ? 3 : 2) / 2.f;
```

`thinkAsync()` computes the allocation before `startSearch()` distributes the
new `ThreadData`, so the flag read here is the one left by the previous search.
`ponderhit` clears it, whereas a ponder search ended by `stop` leaves it set;
the 1.5 factor therefore applies to the search that follows such a stopped
ponder search, not to the ponder search itself. With several threads,
`ponderhit` clears only the main worker's flag: if the final vote then copies a
helper's `ThreadData` into the main worker, the helper's still-set flag comes
back with it, and the next allocation is also multiplied by 1.5.

### Final targets

After the control-specific computation:

```cpp
targetTime = std::max(ms - overHead, msecMinimalSearch);
// maxTime will be our limit even in case of trouble
maxTime = std::min(msecUntilNextTC - msecMargin, targetTime * 7);
```

`msecMinimalSearch` (2 ms) is the smallest budget given to a search. Even with
very little clock left the engine still searches: depth 1 always completes,
and a few milliseconds typically reach depth 6 to 9. The floor can exceed an
otherwise tiny remaining budget; it is best-effort behavior, not a proof
against flagging. `msecMinimal` (20 ms) keeps its other meaning, the time lost
per move, for the risky increment and the time-trouble message.

## Search start shortcuts

Before iterative deepening, `searchDriver()` can bypass the search:

- `bongCloud` (runtime option, disabled by default): if the side to move still
  has castling rights, play the first king step of a fixed list (e2, d1, f1, d2,
  f2 for White) found in the pseudo-legal move list. Legality is not checked,
  so this joke option can in principle step into check.
- `Level == 0` or `p.halfmoves < RandomPly` (default 0): play
  `randomMover()`'s random legal move. Lack of time never selects it: with
  less than 20 ms the engine still plays a short real search.
- Panic (`TimeMan::panic`, main worker of a game search with a known clock):
  play an instant move without searching, the TT move if any, else the best
  legal move according to the usual move ordering (good captures, killers,
  history). See [panic mode](#panic-mode).

### Panic mode

When the clock is too short for even the smallest search, an instant move
gives the best chance not to flag and leaves the opponent to spend its own
clock. `getNextMSecPerMove()` decides it after the allocation:

```text
panic = remaining clock < panicFactor * (searchCostEstimate + lagEstimate)     (panicFactor = 2)
```

`searchCostEstimate` is the measured duration of a search given the smallest
budget (`msecMinimalSearch`), depth 1 and thread wake-up included: it follows
a longer duration at once and forgets a shorter one by 10% per measure,
starting from 5 ms; panic moves are not measured. `lagEstimate` is the lag
measured from the clocks (see protocol inputs), which also contains the
protocol processing, so the threshold is about 10 ms with a local GUI and one
thread, more with many threads or a slow GUI. Both estimates are reset by a
new game. An instant move costs only the lag, so the clock stops draining
except through the lag: without lag, a game without increment does not
flag, while a lag larger than the remaining clock cannot be avoided.

## Adjusting time during search

`getCurrentMoveMs()` returns `INFINITETIME` while the main worker is pondering
or analysing. Otherwise, only when a remaining clock is known
(`TimeMan::isDynamic`), it applies the difficulty categories:

| Signal | Effect on `currentMoveMs` |
|---|---|
| `MD_forced` | `ret >> 4` (divide by 16). |
| `MD_easy` | `ret >> 3`; never produced by the current source (marked "not used anymore"; `easyMoveMargin = 180` is unused). |
| `MD_moobAttackIID` / `MD_moobDefenceIID` (iteration emergency) | `min(msecUntilNextTC / 5, ret * 3)`. |
| `PE_boomingAttack` / `PE_boomingDefence` | `min(msecUntilNextTC / 5, ret * 1)`. |
| `PE_moobingAttack` / `PE_moobingDefence` | `min(msecUntilNextTC / 5, ret * 2)`. |

An iteration emergency takes precedence: the position-evolution switch runs
only when no emergency extended the time, so the factors are never multiplied
together. Then, for every control:

```cpp
ret = std::min(TimeMan::maxTime, static_cast<TimeType>(static_cast<float>(ret) * MoveDifficultyUtil::variabilityFactor())); // inside [0.5 .. 2]
return std::max(ret, TimeMan::msecMinimalSearch); // if not much time left, let's try something ...;
```

Consequences: booming's factor 1 can still *reduce* the allocation through the
one-fifth-of-clock cap; the final floor can exceed `maxTime`; and because the
variability factor is applied even without a clock, a fixed `movetime` search
can stop before the requested time when variability has decayed below 1 (the
cap prevents it from exceeding the requested time).

### Forced moves

When only one legal move exists, searching deeply is pointless. The driver
detects this with a one-ply root search, performed only by the main worker of
rank zero (the only process deciding when an MPI search stops), in a
single-PV, finite-clock search (`isFiniteTimeSearch`: no node
or skill depth limit, `currentMoveMs < INFINITETIME`, a known remaining clock
(`isDynamic`), not pondering/analysing) with `currentMoveMs > 100`:

```cpp
_data.score = pvs<true>(matedScore(0), matingScore(0), p, 1, 0, _data.pv, _data.seldepth, 0, isInCheck, false); // depth 1 search to get real valid moves
// only one : check evasion or zugzwang
if (rootScores.size() == 1) {
   moveDifficulty = MoveDifficultyUtil::MD_forced;
}
```

The search still runs, but with one sixteenth of the allocation.

## Within-search instability versus between-search evolution

Iterative deepening (below) produces one score per completed depth. If the
score stays flat, deeper search is unlikely to change the decision and time can
be saved. If it drops, the engine has probably just discovered a problem with
its intended move and needs time to find an alternative: this is when extra
time has the largest payoff. Minic uses three signals of this kind.

### Iteration emergency (within one search)

In dynamic timing, after a completed depth above 14 whose score is more than 64
below the score of depth - 2, the main worker switches from standard
difficulty to an emergency category, at most once per search (the test
requires `MD_std`, so a forced move never becomes an emergency):

```cpp
if (TimeMan::isDynamic && 
    depth > MoveDifficultyUtil::emergencyMinDepth && 
    moveDifficulty == MoveDifficultyUtil::MD_std &&
    _data.score < getSearchData().scores[depth - 2] - MoveDifficultyUtil::emergencyMargin) {
   moveDifficulty = _data.score > MoveDifficultyUtil::emergencyAttackThreshold ? MoveDifficultyUtil::MD_moobAttackIID
                                                                               : MoveDifficultyUtil::MD_moobDefenceIID;
```

A score above `emergencyAttackThreshold` (130) selects the attack-labelled
category, otherwise defence; both currently use factor 3. Comparing with
depth - 2 rather than depth - 1 compares iterations of the same parity, which
damps the odd/even oscillation typical of alpha-beta scores. The `IID` in the
category names refers to iterative-deepening instability; it is not evidence
that the disabled internal iterative deepening heuristic runs.

### Booming and moobing (between game moves)

At a real game root (`isMainThread() && !subSearch && postMove`), the driver
compares the final search scores recorded for the two previous roots with the
same side to move:

```cpp
bool Searcher::isBooming(uint16_t halfmove){
   if (halfmove < 4) { return false; }  // no booming at the beginning of the game of course
   const auto previous = COM::GetGameInfo().getSearchScore(halfmove - 2);
   const auto former   = COM::GetGameInfo().getSearchScore(halfmove - 4);
   if (!previous || !former || isMateScore(*previous) || isMateScore(*former)) return false;
   constexpr ScoreType boomMargin = 80;
   return *previous >= *former + boomMargin;
}
```

`isMoobing()` is symmetric with `*previous <= *former - moobMargin` (80).
"Booming" means the score rose by at least 80 over the last two own moves,
"moobing" that it fell by at least 80; booming is tested first. Missing or
mate-range scores, or a root before ply 4, disable the classification. The
previous score selects attack/defence with the same 130 threshold.

The recorded values are the final root scores of earlier searches, stored by
`GameInfo::setSearchScore()` only when the searched root matches the game
history at that ply (hash and fifty counter), not evaluations read from the
search stack. The
[GameInfo section](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/tables-and-history.md#gameinfo-the-actual-game)
explains preservation, validation and publication.

### Variability

After every completed depth above 12 with a nonempty PV (main worker, first
MultiPV line, whatever the control), a score change greater than
`emergencyMargin / 4` (16) relative to depth - 2 multiplies the global
`MoveDifficultyUtil::variability` by `1 + depth / 100`; otherwise it is
multiplied by 0.98. The main worker resets it to 1 at the start of each
search. Its time factor is

$$
f(v)=\frac{2}{1+\exp(1-v)}=2\,\sigma(v-1),
$$

where $\sigma$ is the logistic function: $f(1)=1$, $f$ tends to 2 for very
unstable searches and stays above $2/(1+e)\approx 0.54$ when $v$ decays toward
0. It is a heuristic instability measure, not the NNUE uncertainty output.

### Inactive search-side uses of these signals

The same signals were meant to make the *search* more prudent, not only
longer. In `pvs()` the code computes `pvsData.isBooming*`/`isMoobing*`
flags, but nothing reads them; `isEmergencyDefence`/`isEmergencyAttack` are
forced to `false` (their producer `moveDifficulty == MD_moob...IID` is
commented out); `situationDepthCorrection` is the constant 0 with the
booming/moobing expression commented out; and the LMR toggle
`enableReduceLessOnEmergencyDefence` is `false`. They are disabled by default.
Re-enabling the depth correction means restoring the commented expressions;
note that `depthCorrection` is added to the depth index of `lmpLimit`, whose
second dimension has `lmpMaxDepth + 1 = 11` entries; the index is clamped to
`lmpMaxDepth`, so a correction of 1 at depth 10 reuses the last entry. See
[disabled features](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/disabled-features.md#iteration-emergency-and-game-history-depth-corrections).

## Iterative deepening and aspiration windows

*Iterative deepening* searches depth 1, then 2, 3, and so on. A finished depth
always leaves a usable best move, which is what makes time-based stopping
possible, and it fills the TT and history tables that make the next depth
cheaper. The full driver is described in the
[search chapter](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/search.md#the-driver-iterative-deepening-and-aspiration);
only its timing-relevant aspects are summarized here.

Each depth after `aspirationMinDepth` (4) is searched in an *aspiration window*:
a narrow interval around the previous score instead of the full range. A
narrow window causes more cutoffs, hence a faster search, but the result is only
trustworthy if it falls strictly inside it. Otherwise the search is repeated
with a wider bound:

```cpp
ScoreType delta =
    (SearchConfig::doWindow && depth > SearchConfig::aspirationMinDepth)
        ? SearchConfig::aspirationInit + std::max(0, SearchConfig::aspirationDepthInit - SearchConfig::aspirationDepthCoef * depth)
        : matingScore(0); // MATE not INFSCORE in order to enter the loop below once
ScoreType alpha       = std::max(static_cast<ScoreType>(currentScore[multi] - delta), matedScore(0));
ScoreType beta        = std::min(static_cast<ScoreType>(currentScore[multi] + delta), matingScore(0));
```

With the default values the initial half-width is `5 + max(0, 40 - 3 * depth)`.
On each failure `delta` grows by `delta / 4 * exp(1 - gamePhase)` (faster in
endgames) and becomes the full window once it exceeds `max(128, 4096 / depth)`.
After a fail-low (`score <= alpha`) the retry depth is restored, `beta` is
pulled to `(alpha + beta) / 2` and `alpha` lowered to `score - delta`; after a
fail-high `beta` is raised to `score + delta` and the retry depth is reduced by
one (but not below 1). With a single PV the main worker prints such retries
with a `?` (fail-low) or `!` (fail-high) mark. A window failure repeats work at
the same depth, so the cost of an iteration depends on score stability, which
is one reason the forecast below is only approximate.

## Forecasting the next iteration

The *effective branching factor* (EBF) is the growth ratio of the tree from one
depth to the next. Minic estimates it from cumulative node counts of
consecutive completed depths, starting from 1.7 and recomputing only after
depth 12. Because the stop test precedes the recomputation, it uses the
previously held estimate:

```cpp
if (TimeMan::isDynamic && static_cast<TimeType>(static_cast<double>(getTimeDiff(startTime))*1.2*EBF) > getCurrentMoveMs()) {
   stopFlag = true;
   ...
   break;
}

// compute EBF
if (depth > 12) {
   EBF = getSearchData().nodes[depth] / static_cast<double>(asLeastOne(getSearchData().nodes[depth - 1]));
```

Since the work up to depth $d$ took $t$, depth $d+1$ is expected to finish
near $t\cdot\mathrm{EBF}$; the factor 1.2 adds a safety margin. With an
elapsed time of 500 ms and an EBF of 2.4 the test compares
$500\times1.2\times2.4=1440$ ms with the adjusted allocation. Aspiration
retries, TT reuse, changed branching and helper cooperation all make this an
approximation. The soft test only exists for dynamic controls; fixed
`movetime` searches rely on the hard limit alone.

## Stop checks

`timeCheck()` is called at PVS entry by the main worker or by a stoppable
co-searcher (auxiliary searchers used by data-generation tools). Its countdown
`periodicCheck` is a function-local `static`, shared by every caller, reloaded
with `min(maxNodes, 1024)` when a node limit is set and 1024 otherwise:

```cpp
if (TimeMan::maxNodes > 0 && nodeCount > TimeMan::maxNodes) {
   stopFlag = true;
   ...
}
if (getData().depth > 0 && getTimeDiff(startTime) > getCurrentMoveMs()) {
   stopFlag = true;
   ...
}
Distributed::pollStat();
```

The main worker's node count is the pool-wide `nodes + qnodes` (the reduced
MPI counter when several processes run). A secondary MPI process additionally
pulls rank zero's stop flag here. Helper workers never test time: they stop
when `ThreadPool::stop()` sets their flag.

Qsearch checks `stopFlag` but does not sample elapsed time, so a large qsearch
excursion delays detection. The driver also checks the node limit after each
depth. `TimeMan::maxNodes` is zeroed during depth 1 and restored afterwards on
the main process, and the time stop is only taken once an iteration has
completed (`getData().depth > 0`), so at least one iteration always completes
and there is always a move to play, even with an empty clock. Depth 1 with
quiescence takes a few milliseconds at most; a `stop` command from the GUI is
still obeyed at once.

`Clock` is `std::chrono::system_clock`, not `steady_clock`, so a wall-clock
adjustment during a search can distort the measured elapsed time.

During pondering and analysis the allocation is infinite. If such a search
reaches its depth limit early, the main worker sleeps in 1 ms steps until
`ponderhit` (UCI clears `isPondering`) or a stop. After a `ponderhit` the
allocation computed at `go ponder` applies, and elapsed time is still measured
from the start of the ponder search, so time already spent pondering counts
against it.

### Mate-finder stop

Mate-finder mode (`MateFinder` option, `-mateFinder 1`, or a UCI `go mate <n>`
search, see `DynamicConfig::mateFinderMode()`) changes only *when* the search
ends, never *how* it searches: pruning, reductions and extensions are those of
an ordinary search, so finding a mate costs no more than in normal play.

- The depth limit is removed (`maxDepth = MAX_DEPTH` in `searchDriver()`), so
  a `go depth` limit or the `-mateFinder` tool depth do not apply.
- After each completed iteration, the main worker leaves iterative deepening
  as soon as the first line has a mate score. Being mated always stops the
  search (no forced mate exists for the side to move); a mate for the side to
  move stops it too, except that with `go mate <n>` it must be in at most `n`
  moves, otherwise the search continues.
- This exit is handled like reaching the maximum depth: `stopFlag` is not set,
  so an analysis or ponder search still waits for `stop` or `ponderhit` before
  `bestmove`, and time or node limits still apply.
- The main worker's mating line is kept instead of the depth-weighted thread
  vote, which could otherwise prefer a helper's non-mating move.

Because selective search can need more nominal depth than the `2n-1` plies of
a mate in `n`, there is no fixed depth that guarantees a mate; stopping on the
score avoids guessing one.

## Strength limitation

The `Level` option (0 to 100, default 100) weakens play; `Skill::enabled()` is
true for levels 1 to 99, and level 0 is the random mover. With
`UCI_LimitStrength`, each search overwrites `Level` with
`Skill::convertElo2Level()` applied to `UCI_Elo` (500 to 2800, default 1500), a
cubic fit followed by `max(0, (elo' - 500) / 29 - 10)`. An enabled skill
either:

- limits nodes, when `nodesBasedLevel` is set: `maxNodes = exp((elo + 840) / 240)`
  with `elo = 29 * (Level + 10) + 500`; or
- limits depth to `1 + 2 * sqrt(max(0, Level - 20))`, forces at least 4 PVs
  and picks a move with `Skill::pick()`, which adds a level-dependent bonus
  plus a random term to each non-mate PV score and keeps the best result (a
  Stockfish-derived formula). This path bypasses thread voting and sends no
  ponder move. A search without a completed iteration (opening random move,
  panic move, or ordering move after an early stop) has no PV list, so its
  move is kept.

## Lazy SMP

### The idea

Splitting an alpha-beta tree among threads is hard: the tree is very
unbalanced, and most of its value comes from cutoffs that are only known
after the first move of a node has been searched. Historic schemes (YBWC, DTS)
split nodes explicitly and need much synchronization. *Lazy SMP* takes the
opposite approach: every worker runs its own complete iterative-deepening
search of the same root position, with no work splitting, and the workers
communicate only through the shared transposition table (TT). A worker that
finishes a subtree stores the result in the TT, and the others find it there
instead of searching it. Since threads are not perfectly synchronized and
have different histories, they explore slightly different trees and fill
the TT ahead of each other. It scales well in practice because there is
almost no locking or idle time, at the cost of duplicated work, which makes
the speedup sublinear.

### Lifecycle

Each worker (`Searcher`) has its own position stack, NNUE accumulators, move
histories, correction tables and pawn cache. They share the TT and global
search settings. `ThreadPool::distributeData()` gives helpers the requested
depth `MAX_DEPTH`; they rely on stop coordination.

`ThreadPool::startSearch()`:

1. Waits for the previous main worker.
2. Updates `COM::state` late enough not to disturb the previous search.
3. Sets the atomic `Searcher::startLock` and distributes copied `ThreadData`
   and `currentMoveMs`.
4. Wakes worker zero, whose `searchLauncher()` starts the helpers before
   entering its own driver.

Helpers spin on `startLock` in the driver before the iteration loop. The main
worker releases it when it begins depth 2 (or at the end of the search if it
finishes earlier), so helpers do not compete with the cheap first iteration.
`startThread()` also clears each worker's `stopFlag`.

### Depth skipping

A worker with index `i = (rank * Threads + id - 1) % 20` skips depth `d` when
`((d + skipPhase[i]) / skipSize[i]) % 2` is odd, a scheme taken from
Stockfish. `rank` is the MPI process (0 without MPI), so the index runs on
across processes:

```cpp
constexpr array1d<int,threadSkipSize> skipSize  = {1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4};
constexpr array1d<int,threadSkipSize> skipPhase = {0, 1, 0, 1, 2, 3, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 6, 7};
...
if (!subSearch && (Distributed::rank > 0 || !isMainThread())) {
   const auto i = (static_cast<size_t>(Distributed::rank) * ThreadPool::instance().size() + id() - 1) % threadSkipSize;
   if (((depth + skipPhase[i]) / skipSize[i]) % 2){
      ...
      continue; // next depth
   }
}
```

For example, helper 1 searches depths 2, 4, 6, ...; helper 2 searches 1, 3,
5, ...; helper 3 searches 1, 4, 5, 8, 9, ...; helper 4 searches 3, 4, 7, 8, ...
Only the main worker of rank 0 never skips: the main worker of another MPI
process skips like a helper, otherwise every process would search the same
depths (measured with `Tools/mpi/mpibench.py`, 50 positions at depth 16, 4
runs: 4 processes reached the depth 1.03 times faster than one thread in
geometric mean before, 1.26 times after). Helpers are thus spread over different depths,
which diversifies the trees and makes some helpers reach deeper iterations
earlier. The skip sits inside the MultiPV loop, so with several PVs every line
of a skipped depth is skipped.

### Result voting

When the main worker leaves its loop it selects the result by a depth-weighted
vote. With $W$ the workers whose PV is nonempty, $m_w$ the first move of
worker $w$'s PV and $d_w$ its last completed depth:

$$
V(m)=\sum_{w\in W,\;m_w=m} d_w,\qquad m^\star=\arg\max_m V(m).
$$

The map is scanned in increasing `MiniMove` order with a strict `>`, so ties go
to the smallest `MiniMove` value. Among the supporters of $m^\star$, the
deepest worker (lowest index on equal depth) supplies the whole `ThreadData`
(score, PV, depth):

```cpp
std::map<MiniMove, int> voteCount;
for (const auto& s : ThreadPool::instance()) {
   const auto& d = s->getData();
   if (!d.pv.empty()) {
      const int w = static_cast<int>(d.depth);
      voteCount[Move2MiniMove(d.pv[0])] += w;
   }
}
```

Voting makes the choice robust against one helper that went deep on a narrow,
possibly wrong line; it is not simply "take the deepest thread". An enabled
depth-based skill level uses `Skill::pick()` instead.

The driver then waits for `ponderhit`/stop if needed, stops helpers and waits
for them, records the root search score in `GameInfo`, synchronizes MPI
statistics/TT, prints the final line and emits the move. Selection happens
before the helper stop/wait, while helpers may still be updating their data.

### Synchronization: what exists and what is not guaranteed

Worker wake/wait uses a per-worker mutex and condition variable; helper release
uses the atomic start lock. GUI command operations use COM mutexes. Each
worker owns a `_mutexPV` that it takes while publishing its best line; the
vote takes the `_mutexPV` of each worker it reads (both loops and the final
copy of the chosen worker's data), so it never reads a line being published.
The `stopFlag` members are `std::atomic<bool>` (raised by the protocol thread,
the main worker or MPI, read in the search; same nodes and speed on `bench` as
the former plain `bool`), and the TT is shared
without locks or atomic entry storage; its XOR validation rejects torn entries
but is not formal synchronization. The game-history mutex protects modifying
methods and the score getter/setter, not all readers. These facts do not
amount to a C++ memory-model proof of race freedom; review synchronization
explicitly when adding shared state.

### Disabled thread-related features

- `LIMIT_THREADS_TO_HARDWARE_THREADS` (commented out in
  [config.hpp](https://github.com/tryingsomestuff/Minic/blob/master/Source/config.hpp)):
  disabled by default. When defined, `ThreadPool::setup()` caps `Threads` at
  `std::thread::hardware_concurrency()`, which counts logical hardware threads
  (including SMT siblings), so hyper-threading remains usable. Without
  it the `Threads` option accepts 1 to 1023.
- `enableThreadBaseReduction` (`constexpr false` in the LMR code of
  `searcherPVS.hpp`): disabled by default. It would add `id() % 2` to the
  reduction of quiet moves, so odd-index workers reduce one ply more, another
  way to diversify helper trees. `threadReductionIdx` is a related placeholder
  fixed to 0.
- `REPRODUCTIBLE_RESULTS` (commented out): disabled by default. When defined,
  `ThreadPool::clearSearch()` also clears the TT before every search, and
  `Searcher::clearSearch()` clears the pawn table and forces the history and
  correction-history reset, removing cross-search state; multi-threaded runs
  remain timing dependent.

See [disabled features](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/disabled-features.md)
for the full inventory.

## Optional distributed search

Distributed search runs several Minic processes, possibly on different
machines, that cooperate through the Message Passing Interface (MPI) library.
`WITH_MPI` is commented out in `config.hpp`, so it is disabled by default;
`distributed.h` then provides mostly empty inline stubs, a world size of 1 and
`isMainProcess() == true`. Enabling it requires `MPI=1 make` (or uncommenting
`WITH_MPI`); `Tools/build/build.sh` then adds the define, compiles with the MPI
compiler wrappers (`MPICXX`/`MPICC`, else `mpiicpx`/`mpicxx`) into
`minic_dev_linux_x64_mpi`, and the engine is started through `mpirun`.
`MPI_Init_thread` must provide `MPI_THREAD_MULTIPLE`, otherwise the engine
stops with a fatal error.

The design extends Lazy SMP across processes:

- Rank zero reads commands and broadcasts each input line (its length first)
  and the played and ponder moves; other ranks silence their output (with
  `-minOutputLevel` their GUI output is printed as comments).
- Each command goes with the number of searches rank zero had answered when
  it read it (`answeredSearches` in `com.cpp`). Another rank processes the
  command only once its own search has answered as many, so a `position` sent
  right after a `bestmove` cannot change the position a slower rank is still
  playing on.
- Secondary processes search with `MAX_DEPTH` and `INFINITETIME`: they never
  decide to stop by themselves. Each process exposes a stop flag in a
  one-sided MPI window, owned by `Distributed` for the whole run (searchers are
  recreated when `Threads` changes). Rank zero writes `true` into the flag of
  every other process once (`MPI_Put`), from `ThreadPool::stop()`, which also
  runs at the end of each of its searches; the others only read their own flag
  (`Distributed::stopFromR0()`) in `timeCheck()` and after each depth, without
  communication. Every process clears its flag in
  `ThreadPool::startSearch()`, before the start barrier of the next search, by
  which time the previous stop has landed. Pulling rank zero's flag remotely
  instead cost about 20 % of speed with 4 processes on one machine
  (`Tools/mpi/mpibench.py`, depth 16: 2.9 to 3.6 times one process).
- TT entries written by a main worker (`TT::setEntry()` passes
  `isMainThread()` as its `distribute` argument) deeper than
  `distributedTTMinDepth` (default 0: every main search entry, no qsearch or
  eval-only entry) are copied (if a `try_lock` succeeds) into a send buffer of
  `distributedTTBufSize` entries (default 256, the starting size, adapted between
  searches, see below). These and
  `distributedTTFlushMs` are exposed as options only in `WITH_SEARCH_TUNING`
  builds. `Distributed::progressTT()`, called when the buffer is full and from
  `timeCheck()` (`pollTT()`), completes the all-gather in flight, stores the
  received entries at once (`TT::setSharedEntry()`: like a local store, except
  that a deeper local entry of the same position is kept), and sends the
  buffer when it is full, or not empty and `distributedTTFlushMs` (default 5)
  elapsed; unused slots are sent empty. While the previous all-gather is still
  in flight, a full buffer keeps the deeper of each new entry and the entry at
  a rotating cursor; the other one is lost. `syncTT()` completes outstanding
  exchanges at the end of each search and logs per rank the entries offered,
  sent, dropped, received and stored (with `-minOutputLevel 0`).
- The buffer size is the same on every rank (each exchange is an all-gather)
  and adapts between searches (`adaptTTBufSize()` at the end of `syncTT()`):
  the ranks reduce the worst drop rate; above 5 % of the offered entries the
  size doubles at once (up to 4096), and after 8 searches in a row below 0.5 %
  (each long enough to fill 8 buffers) it halves (down to 32). Drops mean the
  exchanges take longer than filling the buffer, which grows with the number
  of processes and the network latency. On one machine it settles around 512
  to 1024 entries with 2 processes, 1024 to 2048 with 4 and 2048 to 4096 with 8
  (shared memory and TCP alike); with a fixed 256 the first searches of an
  8-process game dropped up to 60 % of the entries. Its effect on the time to
  depth was not measured on an idle machine.
- Node counters are summed with nonblocking all-reductions polled from
  `timeCheck()`.
- Dedicated communicators separate input, TT, statistics, moves and stopping.
  On each communicator, every rank posts the same collectives in the same
  order. Ranks post a varying number of asynchronous exchanges during a search
  (TT, statistics), so `syncTT()` and `syncStat()` first agree on their count
  (a reduction), then wait and catch up. The energy reports
  (`energyMonitor.cpp`) are reductions too and run on every rank, also at exit.

Network traffic is dominated by the TT exchange. An entry is sent as an
`EntryHash` of 24 bytes (64-bit key, 12-byte `TT::Entry`, padding), and every
exchange is an all-gather, so each process receives the entries of all the
others. Measured on the loopback interface (`--tcp`, see
[Testing and debugging the MPI build](https://github.com/tryingsomestuff/Minic/blob/master/Doc/technical/development.md#testing-and-debugging-the-mpi-build)),
during a 10 s search with the default settings (`distributedTTMinDepth` 0,
`distributedTTBufSize` 256): 8.3 MB/s in total with 2 processes, 43 MB/s with 4,
against a few kB/s while idle. Each process produces about 4 MB/s of entries
and receives about (N - 1) times that, so with one process per machine each
machine receives about 4 MB/s with 2 machines, 11 MB/s with 4, and would
receive about 28 MB/s with 8 and 60 MB/s with 16 (extrapolated). A gigabit
link (about 110 MB/s) is then saturated around 25 to 30 machines, and storing
the received entries costs CPU in the same proportion. Raising
`distributedTTMinDepth` cuts the volume strongly for a small loss of time to
depth on one machine (with TCP and 4 processes: 1.46 times one process at 0,
1.40 at 1, 1.33 at 3); on a slower network or with many machines a higher value
may pay. These figures were measured on one machine, not on a real network.

With more than one process, the engine name reported to UCI and XBoard (base
version, commit and an optional `-dirty` marker) gets a `_<N>proc` suffix.

## Worked sudden-death allocation

Assume remaining clock 60000 ms, increment 500 ms, starting material,
`halfmoves = 1`, no pondering correction, zero processing overhead and
`MinMoveOverHead` (and measured lag) no greater than 600 ms. This is non-risky (`w = 1`):

```text
margin = min(3000, 0.01*60000) = 600
gameLengthContrib = int(min(15, 1/10)) = 0
gamePhaseContrib = int((1-1)*15) = 0
horizon = 16
base = (60000-600)/16 = 3712.5
incrementBonus = min(450, 60000-600-3712.5) = 450
initialAllocation = int(4162.5) = 4162
targetTime = 4162
maxTime = min(59400, 7*4162) = 29134
```

With variability 1 and standard difficulty, the allowance is 4162 ms.
Historical moobing doubles it to 8324; an iteration emergency triples it, but
the remaining-clock/5 cap yields 12000. A forced move gives `4162 >> 4 = 260`
ms. These categories are selected, not multiplied.

## Simulating a time control (`-timeTest`)

`-timeTest` replays the allocation of `getNextMSecPerMove()` over a random
game (`TimeMan::simulate()`), without searching. The engine plays White;
Black's random moves cost nothing to the engine clock. The clock receives the
increment after each engine move and, for repeating controls, the whole
control again every `movesInTC` engine moves.

```text
-timeTest [initial ms=50000] [increment ms=0] [moves in TC=-1] [GUI lag ms=0] [mode=auto] [ponder=0] [spend=target] [max engine moves=300]
```

| Mode | Simulated control | Allocation branch |
|---|---|---|
| `auto` or `xboard`, moves in TC <= 0 | Sudden death, UCI `wtime`/`winc` or XBoard `level 0 ...` | Sudden death |
| `auto` or `xboard`, moves in TC > 0 | XBoard `level N ...` (remaining clock updated as by `time`) | Repeating control |
| `uci`, moves in TC > 0 | The same control as UCI `wtime`/`movestogo` | Moves to go |
| `fixed` | `initial` ms per move, UCI `movetime` or XBoard `st` | Fixed move time |

The spend policy says how much of the allocation the simulated search really
uses, mimicking `Searcher::getCurrentMoveMs()`: every value is capped by the
hard limit `maxTime` and floored at `msecMinimalSearch` (2 ms).

| Spend | Time used on each move |
|---|---|
| `target` | The allocation. |
| `max` | The hard limit on every move (worst case). |
| `burst` | An iteration emergency every tenth move: `min(3 * target, clock / 5)`. |
| `vary` | The allocation times a random factor in [0.5, 2], like the variability factor. |

`ponder=1` sets the main worker's `isPondering` flag, so the 1.5 pondering
correction is applied; ponder hits are not simulated, so no time is gained
back. The GUI lag is subtracted from the clock after each move. The simulation
feeds the same measurements as the search driver (`lastThinkMs` after each
move), so the measured lag raises the margin, the short-search cost is
estimated and panic moves are played as in a real game; `MinMoveOverHead`
(`-moveOverHead <ms>`) sets the minimum margin. A panic move costs only the
lag. The game ends after the given number of engine moves, at the end of the
random game, or at move 300; random games are usually much longer than real
ones.

The output follows the usual developer-tool logging levels: the header and
the summary are `logInfoPrio` messages (shown with `-minOutputLevel 3`), the
per-move table is `logInfo` (`-minOutputLevel 2`). Each engine move shows the
moves until the next control, the remaining clock, the target time, the hard
limit `maxTime` and the time spent (0 for a panic move). The summary reports
the engine moves played, the total time spent, the lowest remaining clock, how
many moves would flag if the hard limit were fully used (including GUI lag),
the measured lag, and the moves searched with less than 20 ms and the panic
moves with the first of each. Whatever the output level, the command exits
with status 1 when the clock runs out, so a script or a pytest case detects
it.

```sh
minic -timeTest 60000 500 -minOutputLevel 2           # 1 min + 0.5 s sudden death, every move
minic -timeTest 300000 0 40 -minOutputLevel 3         # XBoard: 40 moves in 5 min, summary only
minic -timeTest 300000 0 40 0 uci -minOutputLevel 3   # same control, UCI movestogo
minic -timeTest 1000 0 -1 0 fixed -minOutputLevel 3   # 1 s per move
minic -timeTest 180000 2000 -1 0 auto 0 burst -minOutputLevel 3   # 3 + 2 with emergencies
minic -timeTest 15000 0 -1 0 auto 0 target 300 -minOutputLevel 3  # 15 s without increment: short searches, then panic moves
minic -timeTest 60000 500 -1 100 -minOutputLevel 3   # 100 ms GUI lag, measured and covered by the margin
```

### Exploring with `Tools/timeman/tc_sweep.py`

The script runs many random games per scenario in parallel (with
`-NNUEFile none`, as no evaluation is needed), aggregates them (median, min,
max) and draws figures. Time controls are written `60+0.6` (sudden death, in
seconds), `40/900` or `40/900+1` (repeating) and `fixed:1000` (ms per move).

| Command | Output |
|---|---|
| `run TC... [--mode uci] [--lag] [--overhead] [--spend] [--ponder] [--games] [--moves]` | Statistics table, one PNG per TC (clock, time per move with target and hard limit, share of the clock spent per move, control boundaries and flags) and a comparison PNG. |
| `sweep` | Safety and efficiency grid over common TCs (15+0.1 to 40/7200+30), GUI lags and spend policies: CSV and bar chart of flagged games and clock left at move 40. |
| `overhead TC --lag MS` | Smallest `MinMoveOverHead` that never flags (the measured lag usually makes the default enough). |
| `consistency` | XBoard `level` and UCI `movestogo` allocations are identical, fixed time is exact, and the 20 ms risky-increment switch. |

The statistics are: flagged games, moves where the hard limit would flag,
moves searched with less than 20 ms and panic moves with the first of each, lowest clock, clock left at engine moves 20, 40 and 60 (in % of the base
time), clock left when a repeating control ends, and the largest ratio
between two consecutive targets. The pytest `time_*` cases run a few of these
scenarios and only check that the clock never runs out.

### What the simulation shows

- **Increment controls are front-loaded.** With a horizon of 16 moves, the base
  time is mostly spent in the first 40 to 50 moves (about 5% left at move 40
  for 60+0.6, 180+2 or 600+5); the engine then plays on the increment, using
  about 90% of its clock on each move.
- **Repeating controls** end each control with about the dynamic margin left
  (for example 233 ms for 40/900), as intended.
- **Without increment**, sudden death keeps about 25% of the clock at move 40
  and 12% at move 60. The allocation decays geometrically with the 28-move
  risky horizon: it falls under 20 ms (the `moves <20ms` statistic) around
  engine move 48 at 3+0, 93 at 15+0 and 131 at 60+0, where the engine keeps
  searching with a few milliseconds (`msecMinimalSearch`). Panic moves (the
  `panic moves` statistic) only start around move 170 to 250, and without lag
  these controls do not flag.
- **With lag and without increment, the flag is delayed, not avoided.** Each
  move costs its allocation plus the lag, and the lag reserve `R` keeps clock
  for it. In the random games, the median flag is around engine move 42 at
  3+0 with a 50 ms lag, 88 at 15+0 and 126 at 60+0; 60+0 with a 20 ms lag
  does not flag within 150 moves. A long enough game without increment still
  flags: the lag of every move has to be paid from a clock that is never
  refilled.
- **The margin must cover the GUI lag**, which is why the lag is measured
  (see protocol inputs). With a 100 ms lag and the default 50 ms
  `MinMoveOverHead`, 60+0.6, 180+2 and 600+5 do not flag because the margin
  follows `1.5 * lagEstimate`. No margin helps when the lag eats the whole
  increment: 15+0.1 with a 100 ms lag flags anyway.
- **The risky-increment switch is continuous.** For a 10 s base, increments of
  19, 20, 21, 30 and 50 ms give 353, 353, 362, 463 and 663 ms on the first
  move.
- **The last move of a repeating control** stays within the clock (for
  40/7200+30, 210 s for 212 s left), because only the `k-1` increments
  received before the control ends are counted.

## Measuring a timing change

Use both fixed-node/fixed-depth searches and real time controls. The former
isolate tree changes; the latter expose overhead, emergencies, instability and
SMP timing. Compare actual move times, overruns, completed depths and
historical-score availability, not just nodes per second. `-timeTest` and
`Tools/timeman/tc_sweep.py` (above) replay allocation sequences with random
moves to check that a control never runs out of clock and to compare
allocation profiles. A timing repair can be Elo-neutral while correcting
the signal it uses; only controlled matches establish its strength effect.
