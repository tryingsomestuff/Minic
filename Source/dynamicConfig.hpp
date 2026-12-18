#pragma once

#include "definition.hpp"

/*!
 * Things that are widely used
 * with values that can be varying due to
 * GUI or CLI interaction
 */
namespace DynamicConfig {
extern bool         mateFinder; // stop the search as soon as a mate is found, without depth limit
extern int          goMate;     // N of the UCI "go mate N" command for the current search, 0 otherwise
// mate-finder mode only changes the stop criterion and the depth limit, never the search itself
[[nodiscard]] inline bool mateFinderMode() { return mateFinder || goMate > 0; }
extern bool         disableTT;
extern unsigned int ttSizeMb;
extern unsigned int ttPawnSizeMb;
extern bool         fullXboardOutput;
extern bool         debugMode; // activate output in a file (see debugFile)
extern int          minOutputLevel; // minimum output level
extern std::string  debugFile;
extern unsigned int level;
extern unsigned int randomOpen;
extern unsigned int threads;
extern std::string  syzygyPath;
extern bool         FRC;
extern bool         DFRC;
extern bool         UCIPonder;
extern unsigned int multiPV;
extern ScoreType    contempt;
extern ScoreType    contemptMG;
extern bool         limitStrength;
extern int          strength;
extern bool         nodesBasedLevel;
extern bool         useNNUE;
extern bool         forceNNUE;
extern std::string  NNUEFile;
extern int          NNUEScaling;
extern int          NNUEThreshold;
extern int          NNUEThresholdEG;
extern int          NNUEThreshold2;
extern int          NNUEThreshold2EG;
extern bool         genFen;
extern bool         pgnOut;
extern unsigned int genFenDepth;
extern unsigned int genFenDepthEG;
extern unsigned int randomPly;
extern unsigned int moveOverHead;
extern bool         armageddon;
extern bool         antichess; ///@todo not yet fully implemented due to king capture
extern bool         withWDL;
extern bool         bongCloud;
extern bool         anarchy;
extern ScoreType    badCapLimit;
// handles chess variants
inline bool isKingMandatory(){ return !antichess;}

extern std::string  chessvariant;

extern std::string opponent;
extern int         ratingAdv;
extern bool        ratingAdvReceived;
extern double      ratingFactor;

extern int styleComplexity;
extern int styleMaterial;
extern int stylePositional;
extern int styleDevelopment;
extern int styleMobility;
extern int styleAttack;
extern int stylePawnStruct;
extern int styleForwardness;

extern bool stylized;

} // namespace DynamicConfig
