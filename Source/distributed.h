#pragma once

#include "definition.hpp"
#include "stats.hpp"
#include "transposition.hpp"

#ifdef WITH_MPI

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-function-type"
#pragma GCC diagnostic ignored "-Wcast-qual"
#include "mpi.h"
#pragma GCC diagnostic pop

//#define DEBUG_DISTRIBUTED
#ifdef DEBUG_DISTRIBUTED
#define DEBUGCOUT(x) Logging::LogIt(Logging::logDebug) << rank << " " << (x);
#else
#define DEBUGCOUT(x)
#endif

#include "logging.hpp"

/**
 * There is not much to do to use distributed memory the same way as we use
 * concurrent threads and the TT in the lazy SMP shared memory approach.
 * The TT being lock-free, it can be asynchronously updated by all process.
 *
 * Other things to do are :
 *  - ensure only main process is reading input from stdin and broadcast command to other process (see void readLine())
 *  - ensure stats are reduced and main process can display and use them (this is done by two-sided comm, see void syncStat() and others)
 *  - ensure stop flag from master process is forwarded to other process (this is done using one-sided comm, look for masterStopFlag boolean)
 *
 * To do so, because a process search tree will diverge (we want them to !), async comm are requiered.
 * So we try to send new data as soon as previous ones are received everywhere required.
 *
 * When WITH_MPI is not defined, everything in here does nothing so that implementation for
 * distributed memory is not intrusive too much inside the code base.
 *
 */

namespace Distributed {

extern int         worldSize;
extern int         rank;
extern std::string name;

extern MPI_Comm _commTT;
extern MPI_Comm _commTT2;
extern MPI_Comm _commStat;
extern MPI_Comm _commStat2;
extern MPI_Comm _commInput;
extern MPI_Comm _commMove;
extern MPI_Comm _commStopFromR0;

extern MPI_Request _requestTT;
extern MPI_Request _requestStat;
extern MPI_Request _requestInput;
extern MPI_Request _requestMove;
//extern MPI_Request _requestStopFromR0;

extern MPI_Win _winStopFromR0;

void init();
void lateInit();
// rank 0 publishes whether its search is stopped, the other ranks pull it (one-sided, see _winStopFromR0)
void setStopFromR0(bool stop);
[[nodiscard]] bool stopFromR0();
void finalize();
[[noreturn]] void abortAll(int code); // fatal error: kill every rank (MPI_Abort), not collective unlike finalize()
bool isMainProcess();
bool moreThanOneProcess();
void sync(MPI_Comm& com, const std::string& msg = "");

struct EntryHash {
   Hash      h = nullHash;
   TT::Entry e;
};
// sent as raw bytes (MPI_CHAR, sizeof(EntryHash) per entry)
static_assert(std::is_trivially_copyable_v<EntryHash>);

template<typename T> struct TraitMpiType {};
// cannot be constexpr because involves static_cast in MPI types
template<> struct TraitMpiType<bool>      { static const MPI_Datatype type;};
template<> struct TraitMpiType<char>      { static const MPI_Datatype type;};
template<> struct TraitMpiType<Counter>   { static const MPI_Datatype type;};
template<> struct TraitMpiType<EntryHash> { static const MPI_Datatype type;}; // WARNING : size must be adapted *sizeof(EntryHash)
template<> struct TraitMpiType<Move>      { static const MPI_Datatype type;};

void checkError(int err, const std::string& context = "");

/*
template<typename T> FORCE_FINLINE void bcast(T* v, int n, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Bcast(v, n, TraitMpiType<T>::type, 0, com));
}
*/

// from rank 0 to others
template<typename T> FORCE_FINLINE void asyncBcast(T* v, int n, MPI_Request& req, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Ibcast(v, n, TraitMpiType<T>::type, 0, com, &req));
}

/*
template<typename T> FORCE_FINLINE void allReduceSum(T* local, T* global, int n, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Allreduce(local, global, n, TraitMpiType<T>::type, MPI_SUM, com));
}
*/

template<typename T> FORCE_FINLINE void allReduceMax(T* local, T* global, int n, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Allreduce(local, global, n, TraitMpiType<T>::type, MPI_MAX, com));
}


template<typename T> FORCE_FINLINE void asyncAllReduceSum(T* local, T* global, int n, MPI_Request& req, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Iallreduce(local, global, n, TraitMpiType<T>::type, MPI_SUM, com, &req));
}

/*
FORCE_FINLINE void winFence(MPI_Win& window, const std::string & msg = "") {
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Window fence... " + msg;
   checkError(MPI_Win_fence(0, window));
   Logging::LogIt(Logging::logInfo) << "... ok";
}
*/

/*
template<typename T> FORCE_FINLINE void put(T* ptr, int n, MPI_Win& window, int target) {
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Window put... ";
   checkError(MPI_Win_lock(MPI_LOCK_SHARED, source, 0, window));
   checkError(MPI_Put(ptr, n, TraitMpiType<T>::type, target, MPI_Aint(0), n, TraitMpiType<T>::type, window));
   checkError(MPI_Win_unlock(source, window));
   Logging::LogIt(Logging::logInfo) << "... ok";
}
*/

/*
template<typename T> FORCE_FINLINE void rput(T* ptr, int n, MPI_Win& window, int target, MPI_Request & req) {
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Window put... ";
   checkError(MPI_Win_lock(MPI_LOCK_SHARED, source, 0, window));
   checkError(MPI_Rput(ptr, n, TraitMpiType<T>::type, target, MPI_Aint(0), n, TraitMpiType<T>::type, window, &req));
   checkError(MPI_Win_unlock(source, window));
   Logging::LogIt(Logging::logInfo) << "... ok";
}
*/

template<typename T> FORCE_FINLINE void get(T* ptr, int n, MPI_Win& window, int source) {
   if (!moreThanOneProcess()) return;
   //Logging::LogIt(Logging::logInfo) << "Window get... ";
   checkError(MPI_Win_lock(MPI_LOCK_SHARED, source, 0, window));
   checkError(MPI_Get(ptr, n, TraitMpiType<T>::type, source, MPI_Aint(0), n, TraitMpiType<T>::type, window));
   // Flush to ensure RMA operation completes before unlock
   // This guarantees data consistency across different MPI implementations
   checkError(MPI_Win_flush(source, window));
   checkError(MPI_Win_unlock(source, window));
   //Logging::LogIt(Logging::logInfo) << "... ok";
}

/*
template<typename T> FORCE_FINLINE void rget(T* ptr, int n, MPI_Win& window, int source, MPI_Request & req) {
   if (!moreThanOneProcess()) return;
   Logging::LogIt(Logging::logInfo) << "Window get... ";
   checkError(MPI_Win_lock(MPI_LOCK_SHARED, source, 0, window));
   checkError(MPI_Rget(ptr, n, TraitMpiType<T>::type, source, MPI_Aint(0), n, TraitMpiType<T>::type, window, &req));
   checkError(MPI_Win_unlock(source, window));
   Logging::LogIt(Logging::logInfo) << "... ok";
}
*/

/*
template<typename T> FORCE_FINLINE void putMainToAll(T* ptr, int n, MPI_Win& window) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Win_lock_all(0, window));
   for (int r = 1; r < worldSize; ++r) { put(ptr, n, window, r); }
   //checkError(MPI_Win_flush_all(window));
   checkError(MPI_Win_unlock_all(window));
}
*/

template<typename T> FORCE_FINLINE void asyncAllGather(T* inptr, T* outptr, int n, MPI_Request& req, MPI_Comm& com) {
   if (!moreThanOneProcess()) return;
   checkError(MPI_Iallgather(inptr, n, TraitMpiType<T>::type, outptr, n, TraitMpiType<T>::type, com, &req));
}

void waitRequest(MPI_Request& req);

void    initStat();
void    sendStat();
void    pollStat();
void    syncStat();
void    showStat();
Counter counter(Stats::StatId id);

void setEntry(const Hash h, const TT::Entry& e);
void syncTT();

} // namespace Distributed

#else // ! WITH_MPI
namespace Distributed {

extern int worldSize;
extern int rank;

using DummyType = int;
extern DummyType _commTT;
extern DummyType _commTT2;
extern DummyType _commStat;
extern DummyType _commStat2;
extern DummyType _commInput;
extern DummyType _commMove;
extern DummyType _commStopFromR0;

extern DummyType _requestTT;
extern DummyType _requestStat;
extern DummyType _requestInput;
extern DummyType _requestMove;
//extern DummyType _requestStopFromR0;

extern DummyType _winStopFromR0;

FORCE_FINLINE void checkError(int, const std::string& = "") {}

FORCE_FINLINE void init() {}
FORCE_FINLINE void lateInit() {}
FORCE_FINLINE void setStopFromR0(bool) {}
[[nodiscard]] FORCE_FINLINE bool stopFromR0() { return false; }
FORCE_FINLINE void finalize() {}
[[noreturn]] FORCE_FINLINE void abortAll(int code) { std::_Exit(code); }

[[nodiscard]] FORCE_FINLINE bool isMainProcess() { return true; }
[[nodiscard]] FORCE_FINLINE bool moreThanOneProcess() { return false; }

FORCE_FINLINE void sync(DummyType &, const std::string &) {}

template<typename T> FORCE_FINLINE void asyncBcast(T *, int, DummyType &, DummyType &) {}

template<typename T> FORCE_FINLINE void putMainToAll(T *, int, DummyType &) {}

template<typename T> FORCE_FINLINE void get(T *, int, DummyType &, int, DummyType &) {}
template<typename T> FORCE_FINLINE void get(T *, int, DummyType &, int) {}

//template<typename T> FORCE_FINLINE void put(T *, int, DummyType &, int, DummyType &) {}

FORCE_FINLINE void waitRequest(DummyType &) {}

//FORCE_FINLINE void winFence(DummyType &, const std::string & ) {}
//FORCE_FINLINE void winFence(DummyType & ) {}

FORCE_FINLINE void initStat() {}
FORCE_FINLINE void sendStat() {}
FORCE_FINLINE void pollStat() {}
FORCE_FINLINE void syncStat() {}
FORCE_FINLINE void showStat() {}

[[nodiscard]] Counter counter(Stats::StatId id);

FORCE_FINLINE void setEntry(const Hash, const TT::Entry &) {}
FORCE_FINLINE void syncTT() {}

} // namespace Distributed
#endif
