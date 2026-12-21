#pragma once

#include "definition.hpp"
#include "logging.hpp"
#include "position.hpp"

/*!
 * Common tools for communication protocol (UCI and XBOARD)
 * Initialy made only for XBOARD
 * UCI shall be state less but is not totally here
 */
namespace COM {

enum Protocol : uint8_t { p_uci = 0, p_xboard, p_pretty };
extern Protocol protocol;

enum State : uint8_t { st_pondering = 0, st_analyzing, st_searching, st_none };
extern State state;

extern std::string       command; // see readLine, filled in COM, used in uci & xboard impl
extern RootPosition      position; // current analyzed position
extern DepthType         depth;

extern std::mutex mutexGUI;

struct GameInfo {
    struct GameStateInfo {
       Position p;
       Move lastMove; // the move that has been played to reach this position
       std::optional<ScoreType> searchScore;
    };
    
    std::vector<GameStateInfo> _gameStates;
    
    Position initialPos; ///@todo shall be RootPosition ??? This is the first position after a new game
    std::optional<ScoreType> initialSearchScore;

    void clear(const Position & initial);

    void append(const GameStateInfo & stateInfo);

    void replace(GameInfo&& updated);

    void setSearchScore(const Position& p, ScoreType score);

    [[nodiscard]] std::optional<ScoreType> getSearchScore(uint16_t halfmove) const;

    size_t size() const;

    [[nodiscard]] std::vector<Move> getMoves() const;

    [[nodiscard]] std::optional<Hash> getHash(uint16_t halfmove) const;

    [[nodiscard]] std::optional<Move> getMove(uint16_t halfmove) const;

    [[nodiscard]] std::optional<Position> getPosition(uint16_t halfmove) const;

    void write(std::ostream & os) const;
};

[[nodiscard]] GameInfo & GetGameInfo();

void init(const Protocol pr);

void readLine();

[[nodiscard]] bool makeMove(const Move m, const bool disp, const std::string & tag, const Move pondermove = INVALIDMOVE);

void stop();

void stopPonder();

// "wait" test command: blocks until the running search has ended and sent its move.
// Must be called without holding mutexGUI, which the search needs to send that move.
void waitSearchEnd();

// Under mutexGUI: true while a search has not answered the GUI yet. A search that already answered
// (state none) may still be finishing its driver, it is waited for so that the next command can start one.
[[nodiscard]] bool searchInProgress();

[[nodiscard]] bool receiveMoves(const Move bestmove, Move pondermove);

void thinkAsync(const State givenState);

[[nodiscard]] Move moveFromCOM(const std::string & mstr);

} // namespace COM

namespace Pretty{
inline void init() {
   Logging::ct = Logging::CT_pretty;
   Logging::LogIt(Logging::logInfo) << "Init pretty mode";
   COM::init(COM::p_pretty);
} 
}