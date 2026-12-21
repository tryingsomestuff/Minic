#include "com.hpp"

#include "attack.hpp"
#include "distributed.h"
#include "dynamicConfig.hpp"
#include "logging.hpp"
#include "moveApply.hpp"
#include "movePseudoLegal.hpp"
#include "searcher.hpp"
#include "transposition.hpp"
#include "xboard.hpp"

namespace COM {

Protocol     protocol;
State        state;
std::string  command;
RootPosition position;
DepthType    depth;

GameInfo gameInfo;

GameInfo & GetGameInfo(){ return gameInfo; }

#ifdef WITH_NNUE
NNUEEvaluator evaluator;
#endif

std::mutex mutex;
std::mutex mutexGUI;

namespace {
// Protocol and search threads share score history. Readers remain unsynchronized.
std::mutex gameHistoryMutex;

// Searches that answered the GUI (see receiveMoves). Rank 0 broadcasts its count with each command, so that
// other ranks process a command sent after a bestmove only once their own search has answered too.
std::atomic<uint64_t> answeredSearches {0};
}

void GameInfo::write(std::ostream & os) const{
   if (_gameStates.empty()) return;
   Logging::LogIt(Logging::logInfo) << "Writing game states (" + std::to_string(size()) + ")";

   os << "[Event \"Minic game\"]" << std::endl;
   os << "[FEN \"" + GetFEN(initialPos) + "\"]" << std::endl;

   auto halfmoves = initialPos.halfmoves;
   auto moves = initialPos.moves;
   auto prev = initialPos;
   for (const auto & gs : _gameStates){
      os << ((halfmoves++)%2?(std::to_string((moves++))+". ") : "") << showAlgAbr(gs.lastMove,prev) << " ";
      prev = gs.p;
   }
   os << std::endl;
   os << std::endl;
}

void GameInfo::clear(const Position & initial){
   std::lock_guard lock(gameHistoryMutex);
   Logging::LogIt(Logging::logInfo) << "Clearing game states";
   _gameStates.clear();
   initialPos = initial;
   initialSearchScore.reset();
}

void GameInfo::append(const GameStateInfo & stateInfo){
   std::lock_guard lock(gameHistoryMutex);
   _gameStates.push_back(stateInfo);
   _gameStates.back().p.h = computeHash(_gameStates.back().p); // be sure to have an updated hash
}

void GameInfo::replace(GameInfo&& updated) {
   std::lock_guard lock(gameHistoryMutex);
   // Preserve searched-root scores along the unchanged prefix when replaying game moves.
   if (GetFEN(initialPos) == GetFEN(updated.initialPos)) {
      updated.initialSearchScore = initialSearchScore;
      const size_t commonSize    = std::min(size(), updated.size());
      for (size_t i = 0; i < commonSize; ++i) {
         const auto& oldState = _gameStates[i];
         auto&       newState = updated._gameStates[i];
         if (oldState.lastMove != newState.lastMove || oldState.p.h != newState.p.h || oldState.p.fifty != newState.p.fifty) break;
         newState.searchScore = oldState.searchScore;
      }
   }
   *this = std::move(updated);
}

void GameInfo::setSearchScore(const Position& p, ScoreType score) {
   std::lock_guard lock(gameHistoryMutex);
   const auto      recorded = getPosition(p.halfmoves);
   if (!recorded || computeHash(*recorded) != computeHash(p) || recorded->fifty != p.fifty) {
      Logging::LogIt(Logging::logWarn) << "Cannot store search score: root does not match game history at ply " << p.halfmoves;
      return;
   }
   const size_t offset = p.halfmoves - initialPos.halfmoves;
   if (offset == 0) initialSearchScore = score;
   else
      _gameStates[offset - 1].searchScore = score;
   Logging::LogIt(Logging::logInfo) << "Stored root search score at ply " << p.halfmoves << ": " << score;
}

std::optional<ScoreType> GameInfo::getSearchScore(uint16_t halfmove) const {
   std::lock_guard lock(gameHistoryMutex);
   if (halfmove < initialPos.halfmoves) return {};
   const size_t offset = halfmove - initialPos.halfmoves;
   if (offset > size()) return {};
   return offset == 0 ? initialSearchScore : _gameStates[offset - 1].searchScore;
}

size_t GameInfo::size() const {
   return _gameStates.size();
}

std::vector<Move> GameInfo::getMoves() const{
   std::vector<Move> moves;
   for (const auto & gs : _gameStates){
      moves.push_back(gs.lastMove);
   }
   return moves;
}

std::optional<Hash> GameInfo::getHash(uint16_t halfmove) const{
   if (halfmove < initialPos.halfmoves) return {};
   const size_t startingPly = initialPos.halfmoves;
   const size_t offset = halfmove - startingPly;
   if (offset > size()) return {};
   return offset == 0 ? computeHash(initialPos) : _gameStates[offset-1].p.h; // halfmove starts at 1, not 0 ...
}

std::optional<Move> GameInfo::getMove(uint16_t halfmove) const{
   if (halfmove < initialPos.halfmoves) return {};
   const size_t startingPly = initialPos.halfmoves;
   const size_t offset = halfmove - startingPly;
   if (offset > size()) return {};
   return offset == 0 ? INVALIDMOVE : _gameStates[offset-1].lastMove; // halfmove starts at 1, not 0 ...
}

std::optional<Position> GameInfo::getPosition(uint16_t halfmove) const{
   if (halfmove < initialPos.halfmoves) return {};
   const size_t startingPly = initialPos.halfmoves;
   const size_t offset = halfmove - startingPly;
   if (offset > size()) return {};
   return offset == 0 ? initialPos : _gameStates[offset-1].p; // halfmove starts at 1, not 0 ...
}

void newGame() {

   // write previous game
   if (DynamicConfig::pgnOut){
      std::ofstream os("games_" + std::to_string(GETPID()) + "_" + std::to_string(0) + ".pgn", std::ofstream::app);
      GetGameInfo().write(os);
      os.close();
   }

#ifdef WITH_NNUE
   position.associateEvaluator(evaluator);
#endif
   readFEN(std::string(startPosition), position); // this set the COM::position position status
   GetGameInfo().clear(position);

   // reset dynamic state depending on opponent
   DynamicConfig::ratingFactor      = 1.;
   DynamicConfig::ratingAdv         = 0;
   DynamicConfig::opponent          = "";
   DynamicConfig::ratingAdvReceived = false;

   // re-init all threads data
   ThreadPool::instance().clearGame();
}

void init(const Protocol pr) {
   Logging::LogIt(Logging::logInfo) << "Init COM";
   state = st_none;
   depth = -1;
   protocol = pr;
   TimeMan::resetLag();
   newGame();
}

void readLine() {
   const size_t bufSize = 4096*10;
   char buffer[bufSize]; // only usefull if WITH_MPI
   // only main process read stdin (either with or with mpi)
   if (Distributed::isMainProcess()) {
      Logging::LogIt(Logging::logInfo) << "Waiting for input ...";
      command.clear();
      if (!std::getline(std::cin, command)) {
         // stdin closed (GUI gone or end of a piped script): leave like a regular "quit" instead of spinning on empty input
         Logging::LogIt(Logging::logInfo) << "End of input, quitting";
         command = "quit";
      }
      Logging::LogIt(Logging::logInfo) << "Received command : \"" << command << "\"";
      assert(command.size() < bufSize - sizeof(uint64_t));
      strcpy(buffer, command.c_str()); // only usefull if WITH_MPI
      const uint64_t answered = answeredSearches.load();
      memcpy(buffer + bufSize - sizeof(uint64_t), &answered, sizeof(uint64_t));
   }
   // in a multi-process context, bcast the buffer (and sync the command string)
   if (Distributed::moreThanOneProcess()) {
      // don't rely on Bcast to do a "passive wait", most implementation is doing a busy-wait, so use 100% cpu
      Distributed::asyncBcast(buffer, bufSize, Distributed::_requestInput, Distributed::_commInput);
      Distributed::waitRequest(Distributed::_requestInput);
      // other ranks
      if (!Distributed::isMainProcess()) {
         command = buffer;
         // a command rank 0 read after its search answered (the next "position" and "go" after a bestmove...) must not
         // be processed before this rank's search answered too: it would change the position that search plays on
         uint64_t answered = 0;
         memcpy(&answered, buffer + bufSize - sizeof(uint64_t), sizeof(uint64_t));
         while (answeredSearches.load() < answered) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
   }
}

bool receiveMoves(Move move, Move ponderMove) {
   std::lock_guard lock(mutexGUI); // cannot treat GUI bestmove while receiving new position
   Logging::LogIt(Logging::logInfo) << "move " << ToString(move) << " (state " << static_cast<int>(state) << ")";
   Logging::LogIt(Logging::logInfo) << "ponder move " << ToString(ponderMove);

   // share the same move and ponder move with all process
   if (Distributed::moreThanOneProcess()) {
      array1d<Move, 2> moves = {move, ponderMove};
      // don't rely on Bcast to do a "passive wait", most implementation is doing a busy-wait, so use 100% cpu
      Distributed::asyncBcast(moves.data(), 2, Distributed::_requestMove, Distributed::_commMove);
      Distributed::waitRequest(Distributed::_requestMove);
      move       = moves[0];
      ponderMove = moves[1];
   }
   // rank 0 counts its answer before the GUI can see it, the other ranks once their position is updated (see readLine)
   if (Distributed::isMainProcess()) ++answeredSearches;

   // if possible, get a ponder move
   if (ponderMove != INVALIDMOVE) {
      Position p2 = position;
#ifdef WITH_NNUE
      NNUEEvaluator evaluator2;
      p2.associateEvaluator(evaluator2);
      p2.resetNNUEEvaluator(p2.evaluator());
#endif
      // apply best move and verify ponder move is ok
      const MoveInfo moveInfo(p2, move);
      if (!(applyMove(p2, moveInfo) && isPseudoLegal(p2, ponderMove))) {
         Logging::LogIt(Logging::logInfo) << "Illegal ponder move " << ToString(ponderMove) << " " << ToString(p2);
         ponderMove = INVALIDMOVE; // do be sure ...
      }
   }

   bool ret     = true;
   bool answered = false; // a move or a result was sent to the GUI

   Logging::LogIt(Logging::logInfo) << "search async done (state " << static_cast<int>(state) << ")";
   
   // in searching only mode we have to return a move to GUI
   // but uci protocol also expect a bestMove when pondering or analysing to wake up the GUI
   // in xboard the engine only plays when it still plays the side to move: an analysis never plays, and a search
   // stopped by force, a side change or a usermove for its side is dropped, the GUI owns the position
   if (protocol == p_xboard && (state == st_analyzing || !XBoard::engineToMove())) {
      Logging::LogIt(Logging::logInfo) << "xboard engine no longer to move (state " << static_cast<int>(state) << "), no move sent";
      ret = false;
   }
   else if (state == st_searching || state == st_pondering || state == st_analyzing) {
      answered = true;
      const std::string tag = Logging::ct == Logging::CT_uci ? "bestmove" : "move";
      Logging::LogIt(Logging::logInfo) << "sending move to GUI " << ToString(move);
      if (move == INVALIDMOVE) {
         // no legal move (check mated / stalemate): uci answers a null move, xboard expects the result
         ret = false;
         if (protocol == p_xboard) {
            if (isPosInCheck(position)) Logging::LogIt(Logging::logGUI) << (position.c == Co_White ? "0-1 {Black mates}" : "1-0 {White mates}");
            else                        Logging::LogIt(Logging::logGUI) << "1/2-1/2 {Stalemate}";
         }
         else {
            Logging::LogIt(Logging::logGUI) << tag << " " << "0000";
         }
      }
      else {
         // update current position with given move (in fact this is not good for UCI protocol)
         if (!makeMove(move, true, tag, ponderMove)) {
            Logging::LogIt(Logging::logGUI) << "info string Bad move ! " << ToString(move);
            Logging::LogIt(Logging::logInfo) << ToString(position);
            ret = false;
         }
      }
   }
   // xboard game state (history, side to move) follows the answer, still under mutexGUI so no command interleaves
   if (protocol == p_xboard && answered) XBoard::moveApplied(ret, move);

   Distributed::sync(Distributed::_commMove, "after sending move to GUI");
   Logging::LogIt(Logging::logInfo) << "Putting state to none (state was " << static_cast<int>(state) << ")";
   state = st_none;
   if (!Distributed::isMainProcess()) ++answeredSearches;

   return ret;
}

bool makeMove(const Move m, const bool disp, const std::string & tag, const Move pondermove) {
   // there is a possible race condition here, as position can be changed from UCI or XBOARD command line
   // while it is still in use here. For instance in a multi-process context where the move has already been send to GUI by rank 0
   // and other ranks are still using the previous position. Thus mutexGUI...
   if (!isValidMove(m)) {
      Logging::LogIt(Logging::logWarn) << "Rejected invalid move " << ToString(m);
      return false;
   }
   if (!isPseudoLegal(position, m)) {
      Logging::LogIt(Logging::logWarn) << "Rejected non pseudo-legal move " << ToString(m) << " on " << ToString(position);
      return false;
   }
#ifdef WITH_NNUE
   position.resetNNUEEvaluator(position.evaluator());
#endif
   const MoveInfo moveInfo(position, m);
   const bool b = applyMove(position, moveInfo); // this update the COM::position position status
   if (disp && m != INVALIDMOVE) {
      Logging::LogIt(Logging::logGUI) << tag << " " << ToString(m)
                                      << (Logging::ct == Logging::CT_uci && isValidMove(pondermove) ? (" ponder " + ToString(pondermove)) : "");
   }
   Logging::LogIt(Logging::logInfo) << ToString(position);
   return b;
}

void stop() {
   std::lock_guard lock(mutex); // cannot stop and start at the same time
   Logging::LogIt(Logging::logInfo) << "Stopping previous search";
   ThreadPool::instance().stop();
}

void stopPonder() {
   if (state == st_pondering) { stop(); }
}

void waitSearchEnd() {
   Logging::LogIt(Logging::logInfo) << "Start to wait";
   ThreadPool::instance().main().wait();
   Logging::LogIt(Logging::logInfo) << "End of wait";
}

bool searchInProgress() {
   if (!ThreadPool::instance().main().searching()) return false;
   if (state != st_none) return true;
   // the move was already sent (receiveMoves is done), the rest of the driver does not need mutexGUI
   waitSearchEnd();
   return false;
}

// this is a non-blocking call (search wise)
void thinkAsync(const COM::State givenState) {
   std::lock_guard lock(mutex); // cannot stop and start at the same time
   Logging::LogIt(Logging::logInfo) << "Thinking... (state was " << static_cast<int>(state) << " going for " << static_cast<int>(givenState) << ")";
   if (depth < 0) depth = MAX_DEPTH;
   Logging::LogIt(Logging::logInfo) << "depth          " << static_cast<int>(depth);
   // here is computed the time for next search (and store it in the Threadpool for now)
   ThreadPool::instance().currentMoveMs = TimeMan::getNextMSecPerMove(position);
   Logging::LogIt(Logging::logInfo) << "currentMoveMs  " << ThreadPool::instance().currentMoveMs;
   Logging::LogIt(Logging::logInfo) << ToString(position);

   // will later be copied on all thread data and thus "reset" them
   ThreadData d;
   d.p           = position;
   d.depth       = depth;
   d.isAnalysis  = givenState == st_analyzing;
   d.isPondering = givenState == st_pondering;
   ThreadPool::instance().startSearch(d); // data is copied !
}

Move moveFromCOM(const std::string & mstr) {
   Square from  = INVALIDSQUARE;
   Square to    = INVALIDSQUARE;
   MType  mtype = T_std;
   if (!readMove(position, trim(mstr), from, to, mtype)) return INVALIDMOVE;
   return ToMove(from, to, mtype);
}
} // namespace COM
