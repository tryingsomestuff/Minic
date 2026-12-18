#pragma once

#include "definition.hpp"

struct Position;

/*!
 * Time managament in Minic
 * GUI protocol is setting internal TimeMan variable as possible.
 * Then Timeman is responsible to compute msec for next move, using getNextMSecPerMove(), based on GUI available information.
 * Then Searcher::currentMoveMs is set to getNextMSecPerMove at the begining of a search.
 * Then, during a search Searcher::getCurrentMoveMs() is used to check the available time.
 */

namespace TimeMan {
extern TimeType msecPerMove, msecInTC, msecInc, msecUntilNextTC, overHead;
extern TimeType targetTime, maxTime;
extern int      moveToGo, nbMoveInTC;
extern uint64_t maxNodes;
extern bool     isDynamic; // true only when msecUntilNextTC holds the engine's real remaining clock (UCI wtime/btime, XBoard level/time)
// lag measurement: the search driver stores the duration of each engine search in lastThinkMs, getNextMSecPerMove()
// compares the next clock with the expected one and raises the minimum margin above the measured lag (lagEstimate)
extern TimeType lastThinkMs, lagEstimate;
// panic mode: with less clock than panicFactor times the cost of a short search plus the lag, getNextMSecPerMove() sets
// panic and the search driver plays an instant move (TT move or best ordered move) instead of searching
extern TimeType searchCostEstimate; // measured duration of a short search (time trouble), including thread wake-up
extern bool     panic;
const TimeType  defaultSearchCost = 5; // before any short search was measured (ms)
const int       panicFactor       = 2;
void resetLag(); // new game

const TimeType msecMinimal       = 20; // the minimum time "lost" by move (for instance when parsing input), used for the risky increment and time trouble
const TimeType msecMinimalSearch = 2;  // the smallest time given to a search: even with very little clock left, a short real search
                                       // (depth 1 always completes) is played instead of a random move

void init();

[[nodiscard]] TimeType getNextMSecPerMove(const Position& p);

enum TCType { TC_suddendeath, TC_repeating, TC_movestogo, TC_fixed };

// How much of the allocation the simulated engine actually spends on each move, mimicking Searcher::getCurrentMoveMs()
// (always capped by maxTime and floored at the 20 ms minimum)
enum SpendPolicy { SP_target, // exactly the target time
                   SP_max,    // the hard limit on every move (worst case)
                   SP_burst,  // iteration emergency every tenth move: min(3 * target, remaining / 5)
                   SP_vary }; // target times a random factor in [0.5, 2] (variability)

// Replays the allocation of getNextMSecPerMove() over a random game where the engine plays White.
// TC_suddendeath : one clock of initialTime (+ increment)
// TC_repeating   : XBoard "level movesInTC ..." control, initialTime added every movesInTC moves (+ increment)
// TC_movestogo   : the same control expressed as UCI "wtime/movestogo"
// TC_fixed       : fixed time per move (UCI "movetime", XBoard "st"), initialTime per move
// The game stops after maxEngineMoves engine moves, at the end of the random game, or at move 300.
// Returns false if the engine clock runs out.
[[nodiscard]] bool simulate(const TCType tcType, const TimeType initialTime, const TimeType increment = -1, const int movesInTC = -1,
                            const TimeType guiLag = 0, const bool pondering = false, const SpendPolicy spend = SP_target,
                            const int maxEngineMoves = 300);

} // namespace TimeMan
