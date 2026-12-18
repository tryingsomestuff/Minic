#include "timeMan.hpp"

#include "dynamicConfig.hpp"
#include "logging.hpp"
#include "moveApply.hpp"
#include "position.hpp"
#include "searcher.hpp"
#include "threading.hpp"

namespace TimeMan {

TimeType msecPerMove = 777, msecInTC = -1, msecInc = -1, msecUntilNextTC = -1, overHead = 0;
TimeType targetTime = 0, maxTime = 0;
int      moveToGo = -1, nbMoveInTC = -1;
uint64_t maxNodes = 0;
bool     isDynamic = false;

TimeType lastThinkMs = -1, lagEstimate = 0, searchCostEstimate = defaultSearchCost;
bool     panic = false;

namespace {
TimeType prevRemaining    = -1;    // engine clock given for the previous engine move
int      prevHalfmoves    = -1;    // position of the previous engine move
bool     prevEndedControl = false; // the previous engine move was the last one of a repeating control

// The clock received now should be the previous one, minus our thinking time, plus the increment.
// What is missing is spent outside the search (GUI, communication, process scheduling): the lag.
void updateLagEstimate(const Position& p, const bool lastMoveOfControl) {
   // the previous search had the smallest budget (and was not an instant panic move): its real duration, depth 1 and
   // thread wake-up included, is what a short search costs (targetTime and panic still hold the previous decision here)
   if (lastThinkMs >= 0 && !panic && targetTime <= msecMinimalSearch) searchCostEstimate = std::max(lastThinkMs, searchCostEstimate * 9 / 10);
   if (isDynamic && prevRemaining >= 0 && lastThinkMs >= 0 && !prevEndedControl && p.halfmoves == prevHalfmoves + 2) {
      const TimeType observed = prevRemaining - lastThinkMs + std::max(msecInc, static_cast<TimeType>(0)) - msecUntilNextTC;
      // a negative or huge value means the clock was set differently (pondering credit, clock edit, ...)
      if (observed >= 0 && observed < 10000) {
         // follow a larger lag at once, forget a smaller one slowly
         lagEstimate = std::max(observed, lagEstimate * 9 / 10);
         if (lagEstimate > DynamicConfig::moveOverHead)
            Logging::LogIt(Logging::logInfo) << "Measured lag " << lagEstimate << " ms is above MinMoveOverHead " << DynamicConfig::moveOverHead << " ms";
      }
   }
   prevRemaining    = isDynamic ? msecUntilNextTC : -1;
   prevHalfmoves    = p.halfmoves;
   prevEndedControl = lastMoveOfControl;
   lastThinkMs      = -1;
}
} // namespace

void init() {
   Logging::LogIt(Logging::logInfo) << "Init timeman";
   resetLag();
}

void resetLag() {
   lastThinkMs        = -1;
   lagEstimate        = 0;
   searchCostEstimate = defaultSearchCost;
   panic              = false;
   prevRemaining    = -1;
   prevHalfmoves    = -1;
   prevEndedControl = false;
}

TimeType getNextMSecPerMove(const Position& p) {

   const bool lastMoveOfControl = (nbMoveInTC > 0 && nbMoveInTC - ((p.moves - 1) % nbMoveInTC) == 1) || moveToGo == 1;
   updateLagEstimate(p, lastMoveOfControl);
   panic = false;

   // the minimum margin covers the measured lag, with some room for jitter
   const TimeType msecMarginMin  = std::max(static_cast<TimeType>(DynamicConfig::moveOverHead), lagEstimate * 3 / 2);
   const TimeType msecMarginMax  = 3000; // maximum margin
   const float    msecMarginCoef = 0.01f; // part of the remaining time use as margin
   auto getMargin = [&](TimeType remainingTime){
      return std::max(std::min(msecMarginMax, static_cast<TimeType>(msecMarginCoef * static_cast<float>(remainingTime))), msecMarginMin);
   };

   TimeType ms = -1; // this is what we will compute here

   Logging::LogIt(Logging::logInfo) << "msecPerMove     " << msecPerMove;
   Logging::LogIt(Logging::logInfo) << "msecInTC        " << msecInTC;
   Logging::LogIt(Logging::logInfo) << "msecInc         " << msecInc;
   Logging::LogIt(Logging::logInfo) << "nbMoveInTC      " << nbMoveInTC;
   Logging::LogIt(Logging::logInfo) << "msecUntilNextTC " << msecUntilNextTC;
   Logging::LogIt(Logging::logInfo) << "currentNbMoves  " << static_cast<int>(p.moves);
   Logging::LogIt(Logging::logInfo) << "moveToGo        " << static_cast<int>(moveToGo);
   Logging::LogIt(Logging::logInfo) << "maxNodes        " << maxNodes;

   const TimeType msecIncLoc = (msecInc > 0) ? msecInc : 0;

   TimeType msecMargin = msecMarginMin;

   if (maxNodes > 0) {
      Logging::LogIt(Logging::logInfo) << "Fixed nodes per move";
      targetTime = INFINITETIME;
      maxTime    = INFINITETIME;
      return targetTime;
   }

   else if (msecPerMove > 0) {
      Logging::LogIt(Logging::logInfo) << "Fixed time per move";
      targetTime = msecPerMove;
      maxTime    = msecPerMove;
      return targetTime;
   }

   else if (nbMoveInTC > 0) { // mps is given (xboard style)
      assert(nbMoveInTC > 0);
      Logging::LogIt(Logging::logInfo) << "Xboard style TC";
      if (!isDynamic){
         // "level" always gives the remaining clock (the whole control), and "time" updates it
         Logging::LogIt(Logging::logFatal) << "bad timing configuration ... (missing dynamic time info for XBoard style TC)";
      }
      else {
         assert(msecUntilNextTC > 0);
         // we have some dynamic information here :
         // - the next TC will be in : (nbMoveInTC - ((p.moves - 1) % nbMoveInTC)) moves
         // - current remaining time is msecUntilNextTC
         // remainings increment sum is computed (the increment of a move is only received after it,
         // so k moves before the next control bring k-1 increments)
         // a margin will be used
         // a correction factor is applied for pondering, as in the UCI moves to go and sudden death cases
         const int moveUntilNextTC = nbMoveInTC - ((p.moves - 1) % nbMoveInTC); // this modulus is a bit slow probably
         const TimeType remainingIncr = (moveUntilNextTC - 1) * msecIncLoc;
         const float ponderingCorrection = (ThreadPool::instance().main().getData().isPondering ? 3 : 2) / 2.f;
         msecMargin = getMargin(msecUntilNextTC);
         ms = static_cast<TimeType>((static_cast<float>(msecUntilNextTC + remainingIncr - msecMargin) / static_cast<float>(moveUntilNextTC)) * ponderingCorrection);
      }
   }

   else if (moveToGo > 0) { // moveToGo is given (uci style)
      assert(msecUntilNextTC > 0);
      Logging::LogIt(Logging::logInfo) << "UCI style TC";
      if (!isDynamic){
         Logging::LogIt(Logging::logFatal) << "bad timing configuration ... (missing dynamic UCI time info)";
      }
      else {
         // we have dynamic information here :
         // - move to go before next TC
         // - current remaining time
         // remainings increment sum is computed (moveToGo moves bring moveToGo-1 increments, received after each move)
         // a margin will be used
         // a correction factor is applied for UCI pondering in order to search longer ///@todo why only 3/2 ...
         const TimeType remainingIncr = (moveToGo - 1) * msecIncLoc;
         const float ponderingCorrection = (ThreadPool::instance().main().getData().isPondering ? 3 : 2) / 2.f;
         msecMargin = getMargin(msecUntilNextTC);
         ms = static_cast<TimeType>((static_cast<float>(msecUntilNextTC + remainingIncr - msecMargin) / static_cast<float>(moveToGo) ) * ponderingCorrection);
      }
   }

   else { // sudden death style
      assert(msecUntilNextTC >= 0);
      Logging::LogIt(Logging::logInfo) << "Suddendeath style";
      if (!isDynamic) Logging::LogIt(Logging::logFatal) << "bad timing configuration ... (missing dynamic time info for sudden death style TC)";
      // we have only remaining time available
      // we will do "as if" nmoves still need to be played
      // we will take into account the time needed to parse input and get current position (overhead)
      // in situation where increment is smaller than minimum margin we will be a lot more conservative
      // a margin will be used
      // a correction factor is applied for UCI pondering in order to search longer ///@todo why only 3/2 ...
      // be carefull here !, using xboard (for instance under cutechess), we won't receive an increment
      // moreover, we won't assume that receiving an increment once is enough to be sure we will receive it next time
      // so we won't try to live on increment too soon. This will only happens when the game goes on and "nmoves" gets smaller...

      // an increment smaller than the minimal time lost by move is useless, this is a "risky TC situation":
      // fixed horizon of 28 moves, no increment bonus. A larger increment is trusted progressively, the weight w
      // going from 0 (useful increment of 0) to 1 (useful increment of msecMinimal and more, the usual case), so
      // that the allocation does not jump when the increment crosses msecMinimal.
      const TimeType usefulInc = std::max(static_cast<TimeType>(0), msecIncLoc - msecMinimal);
      const float    w         = std::min(1.f, static_cast<float>(usefulInc) / static_cast<float>(msecMinimal));
      // in case of a non risky situation, we can make some correction
      // if game is long we will hope the end is near (between 0 and 15)
      const int gameLengthContrib = static_cast<int>(std::min(15.f, p.halfmoves / 10.f));
      // if material is low we will hope the end is near (between 0 and 15)
      ScoreType sw = 0;
      ScoreType sb = 0;
      const float gp = gamePhase(p.mat, sw, sb);
      const int gamePhaseContrib  = static_cast<int>((1.f-gp)*15);
      // the applied correction will be the bigger one
      const int nmovesCorrection = std::max(gameLengthContrib, gamePhaseContrib);
      const float nmoves = (1.f - w) * 28.f + w * static_cast<float>(16 - nmovesCorrection);

      if (nmoves * msecMinimal > msecUntilNextTC){
         Logging::LogIt(Logging::logGUI) << Logging::_protocolComment[Logging::ct] << "Minic is in time trouble ...";
      }

      msecMargin = getMargin(msecUntilNextTC);
      // without (useful) increment nothing refills the clock: each move costs its allocation plus the measured lag, so the
      // lag of the moves still to play is reserved first (at most half of the clock, so that very short controls can still think)
      const float lagReserve = (1.f - w) * std::min(28.f * static_cast<float>(lagEstimate), 0.5f * static_cast<float>(msecUntilNextTC));
      const float frac = std::max(0.f, static_cast<float>(msecUntilNextTC - msecMargin) - lagReserve) / nmoves;
      const float incrBonus = w * std::min(0.9f * msecIncLoc, msecUntilNextTC - msecMargin - frac);
      const float ponderingCorrection = (ThreadPool::instance().main().getData().isPondering ? 3 : 2) / 2.f;
      ms = static_cast<TimeType>( (frac + incrBonus) * ponderingCorrection);

      Logging::LogIt(Logging::logInfo) << "increment weight  " << w;
      Logging::LogIt(Logging::logInfo) << "msecIncLoc        " << msecIncLoc;
      Logging::LogIt(Logging::logInfo) << "msecUntilNextTC   " << msecUntilNextTC;
      Logging::LogIt(Logging::logInfo) << "gameLengthContrib " << gameLengthContrib;
      Logging::LogIt(Logging::logInfo) << "gamePhaseContrib  " << gamePhaseContrib;
      Logging::LogIt(Logging::logInfo) << "nmoves            " << nmoves;
      Logging::LogIt(Logging::logInfo) << "p.moves           " << static_cast<int>(p.moves);
      Logging::LogIt(Logging::logInfo) << "p.halfmoves       " << static_cast<int>(p.halfmoves);
      Logging::LogIt(Logging::logInfo) << "lagReserve        " << lagReserve;
      Logging::LogIt(Logging::logInfo) << "frac              " << frac;
      Logging::LogIt(Logging::logInfo) << "incrBonus         " << incrBonus;
      Logging::LogIt(Logging::logInfo) << "ms                " << ms;
   }

   // take overhead into account
   // and if not much time left, keep searching with a very small budget (depth 1 always completes)
   targetTime = std::max(ms - overHead, msecMinimalSearch);
   // maxTime will be our limit even in case of trouble
   maxTime = std::min(msecUntilNextTC - msecMargin, targetTime * 7);
   // panic: not even a short search fits in the clock anymore, an instant move gives the best chance not to flag
   // (and to make the opponent flag first)
   panic = msecUntilNextTC < panicFactor * (searchCostEstimate + lagEstimate);
   if (panic)
      Logging::LogIt(Logging::logInfo) << "Panic: " << msecUntilNextTC << " ms left, short search " << searchCostEstimate << " ms, lag "
                                       << lagEstimate << " ms, playing an instant move";
   return targetTime;
}

bool simulate(const TCType tcType, const TimeType initialTime, const TimeType increment, const int movesInTC, const TimeType guiLag, const bool pondering,
              const SpendPolicy spend, const int maxEngineMoves){

   static const array1d<std::string, 4> modeNames  = {"sudden death", "repeating control (XBoard level)", "moves to go (UCI)", "fixed time per move"};
   static const array1d<std::string, 4> spendNames = {"target", "max", "burst", "vary"};
   const bool withControls = tcType == TC_repeating || tcType == TC_movestogo;
   if (initialTime <= 0 || (withControls && movesInTC <= 0)) {
      Logging::LogIt(Logging::logError) << "Bad TC simulation parameters (initial time must be > 0, moves in TC must be > 0 for repeating controls)";
      return false;
   }

   // set TimeMan as the protocol would
   maxNodes        = 0;
   resetLag();
   overHead        = 0;
   msecPerMove     = tcType == TC_fixed ? initialTime : static_cast<TimeType>(-1);
   isDynamic       = tcType != TC_fixed;
   nbMoveInTC      = tcType == TC_repeating ? movesInTC : -1;
   msecInTC        = withControls ? initialTime : static_cast<TimeType>(-1);
   msecInc         = tcType == TC_fixed ? static_cast<TimeType>(-1) : increment;
   msecUntilNextTC = tcType == TC_fixed ? static_cast<TimeType>(-1) : initialTime;
   moveToGo        = -1;

   // the pondering correction reads the main worker flag left by the previous search
   ThreadData& mainData       = ThreadPool::instance().main().getData();
   const bool  savedPondering = mainData.isPondering;
   mainData.isPondering       = pondering;

   Logging::LogIt(Logging::logInfoPrio) << "TC simulation: " << modeNames[tcType] << ", time " << initialTime << " ms"
                                   << (withControls ? ", " + std::to_string(movesInTC) + " moves per control" : "")
                                   << ", increment " << std::max(increment, static_cast<TimeType>(0)) << " ms, GUI lag " << guiLag << " ms"
                                   << ", move overhead " << DynamicConfig::moveOverHead << " ms" << (pondering ? ", pondering correction" : "")
                                   << ", spend " << spendNames[spend];
   Logging::LogIt(Logging::logInfo) << "move  to-go  remaining  target     max   spent";

   std::mt19937                          rng(std::random_device{}());
   std::uniform_real_distribution<float> varyFactor(0.5f, 2.f);

   RootPosition p{std::string(startPosition)};
   Position p2 = p;
#ifdef WITH_NNUE
   NNUEEvaluator evaluator;
   p2.associateEvaluator(evaluator);
   p2.resetNNUEEvaluator(p2.evaluator());
#endif

   TimeType remaining    = initialTime; // engine clock (not used with a fixed time per move)
   TimeType minRemaining = remaining;
   TimeType totalSpent   = 0;
   int      ownMoves     = 0;
   int      unsafeMax    = 0;
   int      shortMoves   = 0;  // moves searched with less than msecMinimal (time trouble)
   int      firstShort   = -1;
   int      panicMoves   = 0;  // instant moves played without search (panic)
   int      firstPanic   = -1;
   bool     flagged      = false;

   while (p2.moves < 300 && ownMoves < maxEngineMoves) {
      // the engine plays White, Black moves cost nothing to the engine clock
      if (p2.c == Co_White) {
         const int toGo = withControls ? movesInTC - ownMoves % movesInTC : -1;
         if (tcType != TC_fixed) msecUntilNextTC = remaining;
         if (tcType == TC_movestogo) moveToGo = toGo;
         const TimeType target = getNextMSecPerMove(p2);
         if (panic) {
            ++panicMoves;
            if (firstPanic < 0) firstPanic = ownMoves + 1;
         }
         else if (target < msecMinimal) {
            ++shortMoves;
            if (firstShort < 0) firstShort = ownMoves + 1;
         }
         // using the hard limit must not flag either
         if (tcType != TC_fixed && maxTime + guiLag > remaining) ++unsafeMax;
         // what the search would really use, as Searcher::getCurrentMoveMs(): adjusted, capped by maxTime, at least 20 ms
         TimeType spent = target;
         switch (spend) {
            case SP_target: break;
            case SP_max:    spent = maxTime; break;
            case SP_burst:
               if (ownMoves % 10 == 9 && tcType != TC_fixed)
                  spent = std::min(remaining / MoveDifficultyUtil::maxStealDivisor, target * MoveDifficultyUtil::emergencyFactorIID);
               break;
            case SP_vary:   spent = static_cast<TimeType>(static_cast<float>(target) * varyFactor(rng)); break;
         }
         spent = std::max(std::min(spent, maxTime), msecMinimalSearch);
         if (panic) spent = 0; // instant move, as the search driver does
         std::ostringstream row;
         row << std::setw(4) << ownMoves + 1 << "  " << std::setw(5) << (toGo > 0 ? std::to_string(toGo) : "-") << "  "
             << std::setw(9) << (tcType == TC_fixed ? std::string("-") : std::to_string(remaining)) << "  " << std::setw(6) << target << "  "
             << std::setw(6) << maxTime << "  " << std::setw(6) << spent;
         Logging::LogIt(Logging::logInfo) << row.str();
         remaining  -= spent + guiLag;
         lastThinkMs = spent; // as the search driver does, so that the lag is measured on the next move
         totalSpent += spent;
         ++ownMoves;
         if (tcType != TC_fixed) {
            if (remaining < 0) {
               flagged = true;
               break;
            }
            minRemaining = std::min(minRemaining, remaining);
            if (increment > 0) remaining += increment;
            if (withControls && ownMoves % movesInTC == 0) remaining += initialTime; // next control
         }
      }
      const bool isInCheck = isPosInCheck(p2);
      ThreadData _data;
      DISCARD randomMover(p2, _data.pv, isInCheck);
      if (_data.pv.empty()) break;
      if (const MoveInfo moveInfo(p2, _data.pv[0]); !applyMove(p2, moveInfo)) break;
   }

   mainData.isPondering = savedPondering;

   Logging::LogIt(Logging::logInfoPrio) << "End of TC simulation: " << (flagged ? "FAILED, clock ran out" : "success") << " after " << ownMoves
                                   << " engine moves, " << totalSpent << " ms spent"
                                   << (tcType == TC_fixed ? std::string("") : ", lowest remaining " + std::to_string(minRemaining) + " ms")
                                   << (unsafeMax ? ", hard limit (max) would flag on " + std::to_string(unsafeMax) + " moves" : "")
                                   << (lagEstimate > 0 ? ", measured lag " + std::to_string(lagEstimate) + " ms" : "")
                                   << (shortMoves ? ", " + std::to_string(shortMoves) + " moves under " + std::to_string(msecMinimal) + " ms (from move "
                                                        + std::to_string(firstShort) + ")" : "")
                                   << (panicMoves ? ", " + std::to_string(panicMoves) + " instant panic moves (from move " + std::to_string(firstPanic) + ")" : "");
   return !flagged;
}

} // namespace TimeMan
