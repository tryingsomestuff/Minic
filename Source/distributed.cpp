#include "distributed.h"

#include "searcher.hpp"
#include "searchConfig.hpp"
#include "threading.hpp"

#ifdef WITH_MPI

#include <atomic>
#include <memory>
#include <mutex>

#include "dynamicConfig.hpp"
#include "logging.hpp"
#include "stats.hpp"

// Collectives (blocking or not) must be posted by every rank in the same order on each communicator.
// Ranks post a varying number of asynchronous exchanges during a search (TT, statistics), so before waiting
// on such an exchange the ranks first agree on how many were posted (see syncTT and syncStat).
namespace Distributed {
int         worldSize;
int         rank;
std::string name;

const MPI_Datatype TraitMpiType<bool>     ::type = MPI_CXX_BOOL;
const MPI_Datatype TraitMpiType<char>     ::type = MPI_CHAR;
const MPI_Datatype TraitMpiType<Counter>  ::type = MPI_LONG_LONG_INT;
const MPI_Datatype TraitMpiType<EntryHash>::type = MPI_CHAR; // WARNING : size must be adapted *sizeof(EntryHash)
const MPI_Datatype TraitMpiType<Move>     ::type = MPI_INT;


MPI_Comm _commTT         = MPI_COMM_NULL;
MPI_Comm _commTT2        = MPI_COMM_NULL;
MPI_Comm _commStat       = MPI_COMM_NULL;
MPI_Comm _commStat2      = MPI_COMM_NULL;
MPI_Comm _commInput      = MPI_COMM_NULL;
MPI_Comm _commMove       = MPI_COMM_NULL;
MPI_Comm _commStopFromR0 = MPI_COMM_NULL;

MPI_Request _requestTT         = MPI_REQUEST_NULL;
MPI_Request _requestStat       = MPI_REQUEST_NULL;
MPI_Request _requestInput      = MPI_REQUEST_NULL;
MPI_Request _requestMove       = MPI_REQUEST_NULL;

MPI_Win _winStopFromR0;
// exposed by _winStopFromR0 for the whole run (searchers are recreated when Threads changes): rank 0 writes its stop
// into the flag of every other rank
std::atomic<bool> _stopFromR0 {false};
std::mutex        _stopPushMutex;
static_assert(std::atomic<bool>::is_always_lock_free && sizeof(std::atomic<bool>) == sizeof(bool));

array1d<Counter, Stats::sid_maxid> _countersBufSend;
array1d<Counter, Stats::sid_maxid> _countersBufRecv[2];
uint8_t _doubleBufferStatParity;
uint64_t _nbStatPoll;

uint64_t         _ttBufSize; // entries per exchange, the same on every rank, adapted between searches (adaptTTBufSize)
// adaptation bounds and thresholds (dropped entries per mille of the offered ones, worst rank)
constexpr uint64_t _ttBufSizeMin       = 32;
constexpr uint64_t _ttBufSizeMax       = 4096;
constexpr Counter  _ttDropGrowPermille = 50;
constexpr Counter  _ttDropShrinkPermille = 5;
constexpr int      _ttCleanSearchesToShrink = 8; // the drop rate jumps when the buffer gets too small: shrink slowly
int                _ttCleanSearches = 0;
uint64_t         _ttCurPos;
bool             _ttReceived;  // the entries of the last exchange were stored
Clock::time_point _ttLastSend;
std::vector<EntryHash> _ttBufSend[2];
std::vector<EntryHash> _ttBufRecv;
uint8_t     _doubleBufferTTParity;
std::mutex  _ttMutex;
uint64_t    _nbTTTransfert;
uint64_t    _ttReplaceCursor; // where a full send buffer takes a deeper entry

// TT exchange counters of the current search, in entries (printed by syncTT)
struct TTExchangeStats {
   uint64_t offered  = 0; // entries deep enough given to setEntry
   uint64_t sent     = 0;
   uint64_t dropped  = 0; // lost (the new one or a shallower one) while the previous exchange was still in flight
   uint64_t received = 0; // valid entries from the other ranks
   uint64_t applied  = 0; // received entries stored in the local TT
};
TTExchangeStats _ttStats;

void checkError(int err, const std::string& context) {
   if (err != MPI_SUCCESS) {
      char error_string[MPI_MAX_ERROR_STRING];
      int length;
      MPI_Error_string(err, error_string, &length);
      Logging::LogIt(Logging::logFatal) << "MPI error" << (context.empty() ? "" : " in " + context) 
                                        << ": " << error_string << " (code: " << err << ")";
   }
}

void init() {
   std::cout << Logging::_protocolComment[Logging::ct] << "Initializing MPI ..." << std::endl;
   int provided;
   checkError(MPI_Init_thread(nullptr, nullptr, MPI_THREAD_MULTIPLE, &provided));
   checkError(MPI_Comm_size(MPI_COMM_WORLD, &worldSize));
   checkError(MPI_Comm_rank(MPI_COMM_WORLD, &rank));
   char processor_name[MPI_MAX_PROCESSOR_NAME];
   int  name_len;
   checkError(MPI_Get_processor_name(processor_name, &name_len));
   name = processor_name;

   if (!isMainProcess()) DynamicConfig::minOutputLevel = Logging::logOff;

   if (provided < MPI_THREAD_MULTIPLE) { Logging::LogIt(Logging::logFatal) << "The threading support level is lesser than needed"; }

   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commTT));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commTT2));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commStat));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commStat2));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commInput));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commMove));
   checkError(MPI_Comm_dup(MPI_COMM_WORLD, &_commStopFromR0));

   // Initialize MPI requests to NULL
   _requestTT = MPI_REQUEST_NULL;
   _requestStat = MPI_REQUEST_NULL;
   _requestInput = MPI_REQUEST_NULL;
   _requestMove = MPI_REQUEST_NULL;

   _nbStatPoll             = 0ull;
   _doubleBufferStatParity = 0;

   _ttBufSize = static_cast<uint64_t>(SearchConfig::distributedTTBufSize);
   _ttBufSend[0].resize(_ttBufSize);
   _ttBufSend[1].resize(_ttBufSize);
   _ttBufRecv.resize(worldSize * _ttBufSize);
   _ttCurPos      = 0ull;
   _ttReceived    = true;
   _ttLastSend    = Clock::now();
   _nbTTTransfert = 0ull;
   _ttReplaceCursor = 0ull;
   _doubleBufferTTParity = 0;
}

void lateInit() {
   if (moreThanOneProcess()) {
      checkError(MPI_Win_create(&_stopFromR0, sizeof(bool), sizeof(bool), MPI_INFO_NULL, _commStopFromR0, &_winStopFromR0), "MPI_Win_create");
      checkError(MPI_Win_fence(0, _winStopFromR0), "MPI_Win_fence in lateInit");
   }
}

void setStopFromR0(bool stop) {
   if (!moreThanOneProcess()) return;
   // each rank clears its own flag before the start barrier of a search
   if (!stop) {
      _stopFromR0.store(false);
      return;
   }
   // rank 0 writes the stop into every other rank once, so that they never poll a remote flag during the search
   if (!isMainProcess() || _stopFromR0.exchange(true)) return;
   std::lock_guard lock(_stopPushMutex); // can be called from the protocol and the search threads
   const bool value = true;
   for (int r = 1; r < worldSize; ++r) {
      checkError(MPI_Win_lock(MPI_LOCK_EXCLUSIVE, r, 0, _winStopFromR0), "MPI_Win_lock in setStopFromR0");
      checkError(MPI_Put(&value, 1, TraitMpiType<bool>::type, r, MPI_Aint(0), 1, TraitMpiType<bool>::type, _winStopFromR0), "MPI_Put in setStopFromR0");
      checkError(MPI_Win_unlock(r, _winStopFromR0), "MPI_Win_unlock in setStopFromR0");
   }
}

bool stopFromR0() { return _stopFromR0.load(); }

void finalize() {
   checkError(MPI_Comm_free(&_commTT), "MPI_Comm_free _commTT");
   checkError(MPI_Comm_free(&_commTT2), "MPI_Comm_free _commTT2");
   checkError(MPI_Comm_free(&_commStat), "MPI_Comm_free _commStat");
   checkError(MPI_Comm_free(&_commStat2), "MPI_Comm_free _commStat2");
   checkError(MPI_Comm_free(&_commInput), "MPI_Comm_free _commInput");
   checkError(MPI_Comm_free(&_commMove), "MPI_Comm_free _commMove");
   checkError(MPI_Comm_free(&_commStopFromR0), "MPI_Comm_free _commStopFromR0");

   if (moreThanOneProcess()) checkError(MPI_Win_free(&_winStopFromR0), "MPI_Win_free");

   checkError(MPI_Finalize(), "MPI_Finalize");
}

void abortAll(int code) {
   MPI_Abort(MPI_COMM_WORLD, code);
   std::_Exit(code); // MPI_Abort should not return
}

bool isMainProcess() { return rank == 0; }

bool moreThanOneProcess() {
   return worldSize > 1;
}

// classic busy wait
void sync(MPI_Comm& com, const std::string& msg) {
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logDebug) << "syncing: " << msg;
   checkError(MPI_Barrier(com), "MPI_Barrier: " + msg);
   Logging::LogIt(Logging::logDebug) << "...done";
}

// "softer" wait on other process
void waitRequest(MPI_Request& req) {
   if (!moreThanOneProcess()) return;
   // don't rely on MPI to do a "passive wait", most implementations are doing a busy-wait, so use 100% cpu
   if (Distributed::isMainProcess()) { checkError(MPI_Wait(&req, MPI_STATUS_IGNORE), "MPI_Wait in waitRequest"); }
   else {
      while (true) {
         int flag;
         checkError(MPI_Test(&req, &flag, MPI_STATUS_IGNORE), "MPI_Test in waitRequest");
         if (flag) break;
         else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
   }
}

void initStat() {
   if (!moreThanOneProcess()) return;
   _countersBufSend.fill(0ull);
   _countersBufRecv[0].fill(0ull);
   _countersBufRecv[1].fill(0ull);
}

void sendStat() {
   if (!moreThanOneProcess()) return;
   // launch an async reduce
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " sendstat";
   asyncAllReduceSum(_countersBufSend.data(), _countersBufRecv[_doubleBufferStatParity % 2].data(), Stats::sid_maxid, _requestStat, _commStat);
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " sendstat done";
   ++_nbStatPoll;
}

void pollStat() { // only called from main thread
   if (!moreThanOneProcess()) return;
   int flag = 1;
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " pollstat";
   checkError(MPI_Test(&_requestStat, &flag, MPI_STATUS_IGNORE), "MPI_Test in pollStat");
   // if previous comm is done, launch another one
   if (flag) {
      ++_doubleBufferStatParity;
      // gather stats from all local threads
      for (size_t k = 0; k < Stats::sid_maxid; ++k) {
         _countersBufSend[k] = 0ull;
         for (const auto& it : ThreadPool::instance()) { _countersBufSend[k] += it->stats.counters[k]; }
      }
      sendStat();
   }
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " pollstat done";
}

// get all rank to a common synchronous state at the end of search
void syncStat() { // only called from main thread
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Syncing stat";
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " syncstat";
   // wait for equilibrium
   uint64_t globalNbPoll = 0ull;
   allReduceMax(&_nbStatPoll, &globalNbPoll, 1, _commStat2);
   while (_nbStatPoll < globalNbPoll) {
      checkError(MPI_Wait(&_requestStat, MPI_STATUS_IGNORE), "MPI_Wait in syncStat loop");
      sendStat();
   }

   // final resync
   checkError(MPI_Wait(&_requestStat, MPI_STATUS_IGNORE), "MPI_Wait in syncStat final 1");
   pollStat();
   checkError(MPI_Wait(&_requestStat, MPI_STATUS_IGNORE), "MPI_Wait in syncStat final 2");

   _countersBufRecv[(_doubleBufferStatParity + 1) % 2] = _countersBufRecv[(_doubleBufferStatParity) % 2];

   //showStat(); // debug
   //sync(_commStat, __PRETTY_FUNCTION__);
   Logging::LogIt(Logging::logInfo) << "...ok";
   _nbStatPoll = 0;
   Logging::LogIt(Logging::logDebug) << Logging::_protocolComment[Logging::ct] << rank << " syncstat done";
}

void showStat() {
   // show reduced stats
   for (size_t k = 0; k < Stats::sid_maxid; ++k) {
      Logging::LogIt(Logging::logInfo) << Stats::Names[k] << " " << _countersBufRecv[(_doubleBufferStatParity + 1) % 2][k];
   }
}

Counter counter(Stats::StatId id) {
   // because doubleBuffer is by design not initially filled, we return locals data at the beginning)
   const Counter global = _countersBufRecv[(_doubleBufferStatParity + 1) % 2][id];
   return global != 0 ? global : ThreadPool::instance().counter(id, true);
}

// write the entries received from the other ranks into the local TT (the all-gather also returns ours)
void receiveTT() {
   for (size_t k = 0; k < _ttBufRecv.size(); ++k) {
      if (k / _ttBufSize == static_cast<size_t>(rank)) continue;
      const auto& i = _ttBufRecv[k];
      if (i.h == nullHash) continue;
      ++_ttStats.received;
      if (TT::setSharedEntry(i.h, i.e)) ++_ttStats.applied;
   }
}

// under _ttMutex, main thread: completes the exchange in flight (its entries are stored at once) and sends the buffer
// when it is full, or not empty and distributedTTFlushMs elapsed. Every rank posts its exchanges in the same order
// (one at a time), whatever triggers them.
void progressTT() {
   int flag;
   checkError(MPI_Test(&_requestTT, &flag, MPI_STATUS_IGNORE), "MPI_Test in progressTT");
   if (!flag) return;
   if (!_ttReceived) {
      receiveTT();
      _ttReceived = true;
   }
   const bool due = _ttCurPos == _ttBufSize ||
                    (_ttCurPos > 0 && SearchConfig::distributedTTFlushMs > 0 && getTimeDiff(_ttLastSend) >= SearchConfig::distributedTTFlushMs);
   if (!due) return;
   auto& sendBuffer = _ttBufSend[_doubleBufferTTParity % 2];
   std::fill(sendBuffer.begin() + static_cast<std::ptrdiff_t>(_ttCurPos), sendBuffer.end(), EntryHash{});
   DEBUGCOUT("sending data " + std::to_string(_nbTTTransfert))
   asyncAllGather(sendBuffer.data(), _ttBufRecv.data(), _ttBufSize * sizeof(EntryHash), _requestTT, _commTT);
   ++_nbTTTransfert;
   _ttStats.sent += _ttCurPos;
   // switch to other buffer and reset position
   ++_doubleBufferTTParity;
   _ttCurPos   = 0ull;
   _ttReceived = false;
   _ttLastSend = Clock::now();
}

void setEntry(const Hash h, const TT::Entry& e) {
   if (!moreThanOneProcess()) return;
   // do not share entry near leaf, their are changing to quickly
   if (e.d > SearchConfig::distributedTTMinDepth) {
      if (_ttMutex.try_lock()) { // this can be called from multiple threads of this process !
         ++_ttStats.offered;
         auto& writeBuffer = _ttBufSend[_doubleBufferTTParity % 2];
         if (_ttCurPos < _ttBufSize) writeBuffer[_ttCurPos++] = {h, e};
         else {
            // full while the previous exchange is still in flight: one of the new entry and the entry at the cursor
            // is lost, keep the deeper one
            auto& slot = writeBuffer[_ttReplaceCursor];
            _ttReplaceCursor = (_ttReplaceCursor + 1) % _ttBufSize;
            if (e.d >= slot.e.d) slot = {h, e};
            ++_ttStats.dropped;
         }
         if (_ttCurPos == _ttBufSize) progressTT();
         _ttMutex.unlock();
      }
   }
}

void pollTT() {
   if (!moreThanOneProcess()) return;
   if (_ttMutex.try_lock()) {
      progressTT();
      _ttMutex.unlock();
   }
}

// Collective, between searches (no exchange in flight, under _ttMutex): every rank agrees on the next buffer size from
// the worst drop rate. Drops mean the exchanges take longer than filling the buffer (more processes, slower network):
// larger and fewer exchanges, at once. Several clean searches in a row mean the exchanges keep up: smaller buffers,
// entries reach the others sooner.
void adaptTTBufSize() {
   const Counter dropPermille = _ttStats.offered ? 1000 * _ttStats.dropped / _ttStats.offered : 0;
   array1d<Counter, 2> local  = {dropPermille, _ttStats.offered};
   array1d<Counter, 2> global = {0, 0};
   allReduceMax(local.data(), global.data(), 2, _commTT2);
   uint64_t size = _ttBufSize;
   if (global[0] > _ttDropGrowPermille) {
      size             = std::min(_ttBufSizeMax, 2 * _ttBufSize);
      _ttCleanSearches = 0;
   }
   else if (global[0] >= _ttDropShrinkPermille) _ttCleanSearches = 0;
   // a clean search must be long enough to have filled several buffers
   else if (global[1] >= 8 * _ttBufSize && ++_ttCleanSearches >= _ttCleanSearchesToShrink) {
      size             = std::max(_ttBufSizeMin, _ttBufSize / 2);
      _ttCleanSearches = 0;
   }
   if (size == _ttBufSize) return;
   Logging::LogIt(Logging::logInfo) << "TT exchange buffer " << _ttBufSize << " -> " << size << " entries (worst drop " << global[0] << " per mille)";
   _ttBufSize = size;
   _ttBufSend[0].assign(_ttBufSize, EntryHash{});
   _ttBufSend[1].assign(_ttBufSize, EntryHash{});
   _ttBufRecv.assign(worldSize * _ttBufSize, EntryHash{});
   _ttReplaceCursor = 0;
}

// get all rank to a common synchronous state at the end of search
void syncTT() { // only called from main thread
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Syncing TT";
   
   std::lock_guard<std::mutex> lock(_ttMutex);
   // agree on the transfer count before waiting: a rank waiting on a transfer the others have not posted yet
   // would never reach this reduction
   uint64_t globalNbTransfert = 0ull;
   allReduceMax(&_nbTTTransfert, &globalNbTransfert, 1, _commTT2);
   DEBUGCOUT("sync TT " + std::to_string(_nbTTTransfert) + " " + std::to_string(globalNbTransfert))
   const auto waitAndReceive = [] {
      checkError(MPI_Wait(&_requestTT, MPI_STATUS_IGNORE), "MPI_Wait in syncTT");
      if (!_ttReceived) receiveTT();
      _ttReceived = true;
   };
   waitAndReceive();
   // catch up with the ranks that sent more: the entries not sent yet, then empty buffers
   while (_nbTTTransfert < globalNbTransfert) {
      DEBUGCOUT("sync TT catchup")
      auto& sendBuffer = _ttBufSend[_doubleBufferTTParity % 2];
      std::fill(sendBuffer.begin() + static_cast<std::ptrdiff_t>(_ttCurPos), sendBuffer.end(), EntryHash{});
      _ttStats.sent += _ttCurPos;
      _ttCurPos = 0ull;
      asyncAllGather(sendBuffer.data(), _ttBufRecv.data(), _ttBufSize * sizeof(EntryHash), _requestTT, _commTT);
      ++_nbTTTransfert;
      _ttReceived = false;
      waitAndReceive();
   }

   DEBUGCOUT("sync TT final barrier")
   sync(_commTT2, "syncTT final");
   
   Logging::LogIt(Logging::logInfo) << "... ok";
   
   Logging::LogIt(Logging::logInfo) << "Rank " << rank << " TT exchange: offered " << _ttStats.offered << ", sent " << _ttStats.sent
                                    << ", dropped " << _ttStats.dropped << ", received "
                                    << _ttStats.received << ", applied " << _ttStats.applied;
   adaptTTBufSize();
   _ttStats = {};
   
   _nbTTTransfert = 0;
   _ttCurPos = 0;
   _requestTT = MPI_REQUEST_NULL;
   _ttReceived = true;
   _ttLastSend = Clock::now();
}
} // namespace Distributed

#else

namespace Distributed {
int worldSize = 1;
int rank      = 0;

DummyType _commTT         = 0;
DummyType _commTT2        = 0;
DummyType _commStat       = 0;
DummyType _commStat2      = 0;
DummyType _commInput      = 0;
DummyType _commMove       = 0;
DummyType _commStopFromR0 = 0;

DummyType _requestTT         = 0;
DummyType _requestStat       = 0;
DummyType _requestInput      = 0;
DummyType _requestMove       = 0;

DummyType _winStopFromR0 = 0;

Counter counter(Stats::StatId id) { return ThreadPool::instance().counter(id, true); }

} // namespace Distributed

#endif
