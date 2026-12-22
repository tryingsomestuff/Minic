#include "option.hpp"

#include "com.hpp"
#include "dynamicConfig.hpp"
#include "logging.hpp"
#include "opponent.hpp"
#include "searcher.hpp"
#include "searchConfig.hpp"
#include "threading.hpp"
#include "uci.hpp"

#ifdef WITH_NNUE
#include "nnue.hpp"
#endif

namespace Options {

enum KeyType : uint8_t { k_bad = 0, k_bool, k_depth, k_int, k_score, k_ull, k_string };
enum WidgetType : uint8_t { w_check = 0, w_string, w_spin, w_combo, w_button, w_max };
struct KeyBase {
   template<typename T>
   KeyBase(
       KeyType            t,
       WidgetType         w,
       const std::string& k,
       T*                 v,
       const std::function<void(void)>& cb = [] {}):
       type(t), wtype(w), key(k), value(static_cast<void*>(v)) {
      callBack = cb;
   }
   template<typename T>
   KeyBase(
       KeyType             t,
       WidgetType          w,
       const std::string&  k,
       T*                  v,
       const T&            _vmin,
       const T&            _vmax,
       const std::function<void(void)>& cb = [] {}):
       type(t), wtype(w), key(k), value(static_cast<void*>(v)), vmin(_vmin), vmax(_vmax) {
      callBack = cb;
   }
   template<typename T>
   KeyBase(
       KeyType            t,
       WidgetType         w,
       const std::string& k,
       T*                 v,
       std::vector<std::string> vals,
       const std::function<void(void)>& cb = [] {}):
       type(t), wtype(w), key(k), value(static_cast<void*>(v)), values(vals) {
      callBack = cb;
   }
   KeyType     type;
   WidgetType  wtype;
   std::string key;
   void*       value;
   int         vmin = 0, vmax = 0; // assume int type is covering all the case (string excluded ...)
   std::vector<std::string> values; // only use for combo
   bool        hotPlug = false;
   std::function<void(void)> callBack;
};

std::vector<std::string> args;
std::vector<KeyBase>     _keys;

constexpr array1d<std::string_view, w_max> widgetXboardNames = {"check", "string", "spin", "combo", "button"};

KeyBase& GetKey(const std::string& key) {
   bool           keyFound = false;
   static int     dummy    = 0;
   static KeyBase badKey(k_bad, w_button, "bad_default_key", &dummy, 0, 0);
   KeyBase*       keyRef = &badKey;
   for (auto & e : _keys) {
      if (key == e.key) {
         keyRef   = &e;
         keyFound = true;
         break;
      }
   }
   if (!keyFound) Logging::LogIt(Logging::logWarn) << "Key not found " << key;
   return *keyRef;
}

int GetValue(const std::string& key) { // assume we can convert to int safely (not valid for string of course !)
   const KeyBase& k = GetKey(key);
   switch (k.type) {
      case k_bool:  return static_cast<int>(*static_cast<bool*>(k.value));
      case k_depth: return static_cast<int>(*static_cast<DepthType*>(k.value));
      case k_int:   return static_cast<int>(*static_cast<int*>(k.value));
      case k_score: return static_cast<int>(*static_cast<ScoreType*>(k.value));
      case k_ull:   return static_cast<int>(*static_cast<uint64_t*>(k.value));
      case k_string:
      case k_bad:
      default:      Logging::LogIt(Logging::logError) << "Bad key type"; return false;
   }
}

std::string GetValueString(const std::string& key) { // the one for string
   const KeyBase& k = GetKey(key);
   if (k.type != k_string) Logging::LogIt(Logging::logError) << "Bad key type (string expected)";
   return *static_cast<std::string*>(k.value);
}

template <typename Range, typename Value = typename Range::value_type>
std::string join(Range const& elements, const char *const delimiter) {
    std::ostringstream os;
    auto b = begin(elements);
    auto e = end(elements);

    os << delimiter;

    if (b != e) {
        std::copy(b, prev(e), std::ostream_iterator<Value>(os, delimiter));
        b = prev(e);
    }
    if (b != e) {
        os << *b;
    }

    return os.str();
}

std::string GetComboVar(const std::string& key) { // the one for string with combo
   const KeyBase& k = GetKey(key);
   if (k.wtype != w_combo) Logging::LogIt(Logging::logError) << "Bad key wtype (combo expected)";
   return join(k.values, " var ");
}

void displayOptionsDebug() {
   for (const auto & it : _keys)
      if (it.type == k_string)
         Logging::LogIt(Logging::logInfo) << "option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " " << GetValueString(it.key) << "\"";
      else if (it.type == k_bool)
         Logging::LogIt(Logging::logInfo) << "option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " "
                                          << (GetValue(it.key) ? "true" : "false") << "\"";
      else
         Logging::LogIt(Logging::logInfo) << "option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " " << GetValue(it.key) << " "
                                          << it.vmin << " " << it.vmax << "\"";
}

void displayOptionsXBoard() {
   for (const auto & it : _keys)
      if (it.type == k_string){
         if ( it.wtype == w_combo){
             ///@todo
         }
         else {
             Logging::LogIt(Logging::logGUI) << "feature option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " " << GetValueString(it.key)
                                             << "\"";
         }
      }
      else if (it.type == k_bool)
         Logging::LogIt(Logging::logGUI) << "feature option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " " << bool(GetValue(it.key))
                                         << "\"";
      else
         Logging::LogIt(Logging::logGUI) << "feature option=\"" << it.key << " -" << widgetXboardNames[it.wtype] << " " << GetValue(it.key)
                                         << " " << it.vmin << " " << it.vmax << "\"";
}

void displayOptionsUCI() {
   for (const auto & it : _keys)
      if (it.type == k_string){
         if ( it.wtype == w_combo){
            Logging::LogIt(Logging::logGUI) << "option name " << it.key << " type " << widgetXboardNames[it.wtype] << " default "
                                            << GetValueString(it.key) << GetComboVar(it.key);
         }
         else {
            Logging::LogIt(Logging::logGUI) << "option name " << it.key << " type " << widgetXboardNames[it.wtype] << " default "
                                            << GetValueString(it.key);
         }
      }
      else if (it.type == k_bool)
         Logging::LogIt(Logging::logGUI) << "option name " << it.key << " type " << widgetXboardNames[it.wtype] << " default "
                                         << (GetValue(it.key) ? "true" : "false");
      else
         Logging::LogIt(Logging::logGUI) << "option name " << it.key << " type " << widgetXboardNames[it.wtype] << " default "
                                         << GetValue(it.key) << " min " << it.vmin << " max " << it.vmax;
}

void displayOptionsSPSA() {
   for (const auto & it : _keys)
      if (it.type == k_string){
         Logging::LogIt(Logging::logGUI) << "Skipping string option " << it.key;
      }
      else if (it.type == k_bool)
         Logging::LogIt(Logging::logGUI) << "Skipping bool option " << it.key;      
      else{
         const KeyBase& k = GetKey(it.key);
         int curBest = GetValue(it.key);
         int spsaMin = std::max(it.vmin, static_cast<int>(curBest*0.5));
         int spsaMax = std::min(it.vmax, static_cast<int>(curBest*1.5));
         switch (k.type) {
            case k_depth: spsaMin = std::max(it.vmin, 0); spsaMax = std::min(it.vmax, 20); break;
            case k_int:   if(curBest==0) {spsaMin = std::max(it.vmin, -500); spsaMax = std::min(it.vmax, 500);} break;
            case k_score: if(curBest==0) {spsaMin = std::max(it.vmin, -500); spsaMax = std::min(it.vmax, 500);} break;
            case k_ull:   if(curBest==0) {spsaMin = std::max(it.vmin, -500); spsaMax = std::min(it.vmax, 500);} break;
            case k_string:
            case k_bool:
            case k_bad:
            default:      Logging::LogIt(Logging::logError) << "Bad key type";
         }
         if (curBest < 0) std::swap(spsaMin, spsaMax);
         Logging::LogIt(Logging::logGUI) << it.key << ", int, " << curBest << ", "
                                         << spsaMin << ", " 
                                         << spsaMax << ", " 
                                         << std::min(16, std::max(1, int(spsaMax-spsaMin)/20)) << ", "
                                         << "0.002";
      }
}

bool SetValue(const std::string& key, const std::string& val) {
   KeyBase& keyRef = GetKey(key);
   if (!keyRef.hotPlug && COM::searchInProgress()) {
      Logging::LogIt(Logging::logError) << "Cannot change " << key << " during a search";
      return false;
   }
   std::string value = val;
   if (keyRef.type == k_bool) {
      if (value == "0") value = "false";
      else if (value == "1")
         value = "true";
   }
   const auto setBoolean = [&](bool& target) {
      bool parsedValue = false;
      std::stringstream stream(value);
      if (!(stream >> std::boolalpha >> parsedValue)) {
         Logging::LogIt(Logging::logWarn) << "Rejected invalid boolean option " << key << "=" << val;
         return false;
      }
      stream >> std::ws;
      if (!stream.eof()) {
         Logging::LogIt(Logging::logWarn) << "Rejected invalid boolean option " << key << "=" << val;
         return false;
      }
      target = parsedValue;
      return true;
   };
   const auto setBoundedInteger = [&]<typename T>(T& target) {
      long long parsedValue = 0;
      std::stringstream stream(value);
      if (!(stream >> parsedValue)) {
         Logging::LogIt(Logging::logWarn) << "Rejected invalid integer option " << key << "=" << val;
         return false;
      }
      stream >> std::ws;
      if (!stream.eof()) {
         Logging::LogIt(Logging::logWarn) << "Rejected invalid integer option " << key << "=" << val;
         return false;
      }
      if (keyRef.type == k_ull && parsedValue < 0) {
         Logging::LogIt(Logging::logWarn) << "Rejected negative unsigned option " << key << "=" << parsedValue;
         return false;
      }
      if (parsedValue < keyRef.vmin || parsedValue > keyRef.vmax) {
         Logging::LogIt(Logging::logWarn) << "Rejected out-of-range option " << key << "=" << parsedValue
                                          << " (expected " << keyRef.vmin << ".." << keyRef.vmax << ")";
         return false;
      }
      target = static_cast<T>(parsedValue);
      return true;
   };
   switch (keyRef.type) {
      case k_bool:
         if (!setBoolean(*static_cast<bool*>(keyRef.value))) return false;
         break;
      case k_depth:
         if (!setBoundedInteger(*static_cast<DepthType*>(keyRef.value)))
            return false;
         break;
      case k_int:
         if (!setBoundedInteger(*static_cast<int*>(keyRef.value)))
            return false;
         break;
      case k_score:
         if (!setBoundedInteger(*static_cast<ScoreType*>(keyRef.value)))
            return false;
         break;
      case k_ull:
         if (!setBoundedInteger(*static_cast<uint64_t*>(keyRef.value)))
            return false;
         break;
      case k_string: *static_cast<std::string*>(keyRef.value) = value; break;
      case k_bad:
      default: Logging::LogIt(Logging::logError) << "Bad key type"; return false;
   }
   Logging::LogIt(Logging::logInfo) << "Option set " << key << "=" << value;
   if (keyRef.callBack) {
      Logging::LogIt(Logging::logInfo) << "Calling callback for option " << key << "=" << value;
      keyRef.callBack();
   }
   displayOptionsDebug();
   return true;
}

template<typename C>
void addOptions(C & coeff){
   for (size_t k = 0; k < coeff.N; ++k){
      _keys.emplace_back(k_depth, w_spin, coeff.getName(SearchConfig::CNT_minDepth,k), &coeff.minDepth[k]       , DepthType(0)     , DepthType(MAX_DEPTH)  );
      _keys.emplace_back(k_depth, w_spin, coeff.getName(SearchConfig::CNT_maxdepth,k), &coeff.maxDepth[k]       , DepthType(0)     , DepthType(MAX_DEPTH)  );
      _keys.emplace_back(k_score, w_spin, coeff.getName(SearchConfig::CNT_slopeD,k)  , &coeff.slopeDepth[k]     , ScoreType(-1500) , ScoreType(1500));
      _keys.emplace_back(k_score, w_spin, coeff.getName(SearchConfig::CNT_slopeGP,k) , &coeff.slopeGamePhase[k] , ScoreType(-1500) , ScoreType(1500));
      _keys.emplace_back(k_score, w_spin, coeff.getName(SearchConfig::CNT_init,k)    , &coeff.init[k]           , ScoreType(-1500) , ScoreType(1500));
   }
   for (size_t k = 0; k < coeff.M; ++k){
      _keys.emplace_back(k_score, w_spin, coeff.getName(SearchConfig::CNT_bonus,k)   , &coeff.bonus[k]          , ScoreType(-1500) , ScoreType(1500));
   }
}

void registerCOMOptions() { // options exposed to GUI

#ifdef WITH_SEARCH_TUNING
   addOptions(SearchConfig::staticNullMoveCoeff);
   addOptions(SearchConfig::razoringCoeff);
   addOptions(SearchConfig::threatCoeff);
   addOptions(SearchConfig::historyPruningCoeff);
   addOptions(SearchConfig::captureHistoryPruningCoeff);
   addOptions(SearchConfig::futilityPruningCoeff);
   addOptions(SearchConfig::failHighReductionCoeff);
#endif

   _keys.emplace_back(k_int,   w_spin,  "Level"                       , &DynamicConfig::level                          , (unsigned int)0  , (unsigned int)100);
   _keys.emplace_back(k_bool,  w_check, "nodesBasedLevel"             , &DynamicConfig::nodesBasedLevel                , false            , true);
   _keys.emplace_back(k_bool,  w_check, "UCI_LimitStrength"           , &DynamicConfig::limitStrength                  , false            , true);
   _keys.emplace_back(k_int,   w_spin,  "UCI_Elo"                     , &DynamicConfig::strength                       , (int)500         , (int)2800);
   _keys.emplace_back(k_int,   w_spin,  "Hash"                        , &DynamicConfig::ttSizeMb                       , (unsigned int)1  , (unsigned int)256000                , &TT::initTable);
   _keys.emplace_back(k_int,   w_spin,  "PawnHash"                    , &DynamicConfig::ttPawnSizeMb                   , (unsigned int)1  , (unsigned int)4096                  , &ThreadPool::initPawnTables);
   _keys.emplace_back(k_int,   w_spin,  "Threads"                     , &DynamicConfig::threads                        , (unsigned int)1  , (unsigned int)(MAX_THREADS-1)       , std::bind(&ThreadPool::setup, &ThreadPool::instance()));
   _keys.emplace_back(k_bool,  w_check, "UCI_Chess960"                , &DynamicConfig::FRC                            , false            , true);
   _keys.emplace_back(k_bool,  w_check, "Ponder"                      , &DynamicConfig::UCIPonder                      , false            , true);
   _keys.emplace_back(k_bool,  w_check, "MateFinder"                  , &DynamicConfig::mateFinder                     , false            , true);
   _keys.emplace_back(k_int,   w_spin,  "MultiPV"                     , &DynamicConfig::multiPV                        , (unsigned int)1  , (unsigned int)4);
   _keys.emplace_back(k_int,   w_spin,  "RandomOpen"                  , &DynamicConfig::randomOpen                     , (unsigned int)0  , (unsigned int)100);
   _keys.emplace_back(k_int,   w_spin,  "MinMoveOverHead"             , &DynamicConfig::moveOverHead                   , (unsigned int)10 , (unsigned int)1000);
   _keys.emplace_back(k_score, w_spin,  "Contempt"                    , &DynamicConfig::contempt                       , (ScoreType)-50   , (ScoreType)50);
   _keys.emplace_back(k_score, w_spin,  "ContemptMG"                  , &DynamicConfig::contemptMG                     , (ScoreType)-50   , (ScoreType)50);
   _keys.emplace_back(k_bool,  w_check, "Armageddon"                  , &DynamicConfig::armageddon                     , false            , true);
   _keys.emplace_back(k_bool,  w_check, "AntiChess"                   , &DynamicConfig::antichess                      , false            , true);
   _keys.emplace_back(k_bool,  w_check, "WDL_display"                 , &DynamicConfig::withWDL                        , false            , true);
   _keys.emplace_back(k_bool,  w_check, "bongCloud"                   , &DynamicConfig::bongCloud                      , false            , true);
   _keys.emplace_back(k_bool,  w_check, "anarchy"                     , &DynamicConfig::anarchy                        , false            , true);
   _keys.emplace_back(k_score, w_spin,  "badCapLimit"                 , &DynamicConfig::badCapLimit                    , (ScoreType)-1500 , (ScoreType)1500);

#ifdef WITH_SYZYGY
   _keys.emplace_back(k_string,w_string,"SyzygyPath"                  , &DynamicConfig::syzygyPath                                                                              , &SyzygyTb::initTB);
#endif

#ifdef WITH_NNUE
   _keys.emplace_back(k_string,w_string,"NNUEFile"                    , &DynamicConfig::NNUEFile                                                                                , &NNUEWrapper::init);
   _keys.emplace_back(k_bool,  w_check, "forceNNUE"                   , &DynamicConfig::forceNNUE                      , false            , true);
   _keys.emplace_back(k_int,   w_spin,  "NNUEScaling"                 , &DynamicConfig::NNUEScaling                    , (int)32          , (int)256);
   _keys.emplace_back(k_int,   w_spin,  "NNUEThreshold"               , &DynamicConfig::NNUEThreshold                  , (int)0           , (int)1500);
   _keys.emplace_back(k_int,   w_spin,  "NNUEThresholdEG"             , &DynamicConfig::NNUEThresholdEG                , (int)0           , (int)1500);
   _keys.emplace_back(k_int,   w_spin,  "NNUEThreshold2"              , &DynamicConfig::NNUEThreshold2                 , (int)0           , (int)1500);
   _keys.emplace_back(k_int,   w_spin,  "NNUEThreshold2EG"            , &DynamicConfig::NNUEThreshold2EG               , (int)0           , (int)1500);
#endif

#ifdef WITH_GENFILE
   _keys.emplace_back(k_bool,  w_check, "GenFen"                      , &DynamicConfig::genFen                         , false            , true);
   _keys.emplace_back(k_bool,  w_check, "PgnOut"                      , &DynamicConfig::pgnOut                         , false            , true);
   _keys.emplace_back(k_int,   w_spin,  "GenFenDepth"                 , &DynamicConfig::genFenDepth                    , (unsigned int)2  , (unsigned int)40);
   _keys.emplace_back(k_int,   w_spin,  "GenFenDepthEG"               , &DynamicConfig::genFenDepthEG                  , (unsigned int)2  , (unsigned int)40);
   _keys.emplace_back(k_int,   w_spin,  "RandomPly"                   , &DynamicConfig::randomPly                      , (unsigned int)0  , (unsigned int)40);
   //_keys.emplace_back(k_ull,   w_spin,  "MaxNodes"                    , &TimeMan::maxNodes                             , (uint64_t)0      , (uint64_t)100000000);
#endif

   _keys.emplace_back(k_int,   w_spin,  "StyleAttack"                 , &DynamicConfig::styleAttack                    , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StyleComplexity"             , &DynamicConfig::styleComplexity                , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StyleDevelopment"            , &DynamicConfig::styleDevelopment               , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StyleMaterial"               , &DynamicConfig::styleMaterial                  , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StyleMobility"               , &DynamicConfig::styleMobility                  , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StylePawnStruct"             , &DynamicConfig::stylePawnStruct                , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StylePositional"             , &DynamicConfig::stylePositional                , (int)0   , (int)100                                    , &EvalFeatures::callBack);
   _keys.emplace_back(k_int,   w_spin,  "StyleForwardness"            , &DynamicConfig::styleForwardness               , (int)0   , (int)100                                    , &EvalFeatures::callBack);

   _keys.emplace_back(k_string, w_string,"UCI_Opponent"               , &DynamicConfig::opponent                                                                                /*, &Opponent::init*/);
   _keys.emplace_back(k_int,    w_spin,  "UCI_RatingAdv"              , &DynamicConfig::ratingAdv                      , (int)-10000, (int)10000                                , &Opponent::ratingReceived);

   _keys.emplace_back(k_string, w_combo, "UCI_Variant"                , &DynamicConfig::chessvariant                   , std::vector<std::string>{ "chess", "antichess", "armageddon", "fischerandom"}  , &UCI::handleVariant);

#ifdef WITH_SEARCH_TUNING

   _keys.emplace_back(k_depth, w_spin, "aspirationMinDepth"                , &SearchConfig::aspirationMinDepth                  , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_score, w_spin, "aspirationInit"                    , &SearchConfig::aspirationInit                      , ScoreType(0)    , ScoreType(30)      );
   _keys.emplace_back(k_score, w_spin, "aspirationDepthInit"               , &SearchConfig::aspirationDepthInit                 , ScoreType(-150) , ScoreType(150)     );
   _keys.emplace_back(k_score, w_spin, "aspirationDepthCoef"               , &SearchConfig::aspirationDepthCoef                 , ScoreType(-10)  , ScoreType(10)      );

   _keys.emplace_back(k_score, w_spin, "qfutilityMargin0"                  , &SearchConfig::qfutilityMargin[0]                  , ScoreType(-200) , ScoreType(1500)    );
   _keys.emplace_back(k_score, w_spin, "qfutilityMargin1"                  , &SearchConfig::qfutilityMargin[1]                  , ScoreType(-200) , ScoreType(1500)    );

   _keys.emplace_back(k_depth, w_spin, "nullMoveMinDepth"                  , &SearchConfig::nullMoveMinDepth                    , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "nullMoveVerifDepth"                , &SearchConfig::nullMoveVerifDepth                  , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_score, w_spin, "nullMoveMargin"                    , &SearchConfig::nullMoveMargin                      , ScoreType(-500) , ScoreType(500)     );
   _keys.emplace_back(k_score, w_spin, "nullMoveReductionInit"             , &SearchConfig::nullMoveReductionInit               , ScoreType(1)    , ScoreType(10)      );
   _keys.emplace_back(k_score, w_spin, "nullMoveReductionDepthDivisor"     , &SearchConfig::nullMoveReductionDepthDivisor       , ScoreType(1)    , ScoreType(10)      );
   _keys.emplace_back(k_score, w_spin, "nullMoveDynamicDivisor"            , &SearchConfig::nullMoveDynamicDivisor              , ScoreType(1)    , ScoreType(1500)    );

   _keys.emplace_back(k_score, w_spin, "historyExtensionThreshold"         , &SearchConfig::historyExtensionThreshold           , ScoreType(1)    , ScoreType(1500)    );


   _keys.emplace_back(k_depth, w_spin, "CMHMaxDepth0"                      , &SearchConfig::CMHMaxDepth[0]                      , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "CMHMaxDepth1"                      , &SearchConfig::CMHMaxDepth[1]                      , DepthType(0)    , DepthType(30)      );
   for (size_t i = 0; i < SearchConfig::MAX_CMH_PLY; ++i) {
      _keys.emplace_back(k_int, w_spin, "CMHWeight" + std::to_string(i), &SearchConfig::CMHWeight[i], i == 0 ? 1 : 0, 16);
   }

#ifdef WITH_CORRECTION_HISTORY
   _keys.emplace_back(k_int,   w_spin, "CorrectionHistoryDepthCap"         , &SearchConfig::correctionHistoryDepthCap           , (int)1          , (int)64            );
   _keys.emplace_back(k_int,   w_spin, "CorrectionHistoryDepthScale"       , &SearchConfig::correctionHistoryDepthScale         , (int)1          , (int)64            );
#ifdef WITH_PAWN_CORRHIST
   _keys.emplace_back(k_int,   w_spin, "CorrectionHistoryMaxPawn"          , &SearchConfig::correctionHistoryMaxPawn            , (int)1          , (int)1024          );
#endif
#ifdef WITH_NONPAWN_CORRHIST
   _keys.emplace_back(k_int,   w_spin, "CorrectionHistoryMaxNonPawn"       , &SearchConfig::correctionHistoryMaxNonPawn         , (int)1          , (int)1024          );
#endif
#ifdef WITH_HORIZON_CORRHIST
   _keys.emplace_back(k_int,   w_spin, "CorrectionHistoryMaxHorizon"       , &SearchConfig::correctionHistoryMaxHorizon         , (int)1          , (int)1024          );
#endif
#endif // WITH_CORRECTION_HISTORY
   //_keys.emplace_back(k_score, w_spin, "randomAggressiveReductionFactor"   , &SearchConfig::randomAggressiveReductionFactor     , ScoreType(-10)  , ScoreType(10)      );

   _keys.emplace_back(k_depth, w_spin, "iidMinDepth"                       , &SearchConfig::iidMinDepth                         , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "iidMinDepth2"                      , &SearchConfig::iidMinDepth2                        , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "probCutMinDepth"                   , &SearchConfig::probCutMinDepth                     , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "probCutSearchDepthFactor"          , &SearchConfig::probCutSearchDepthFactor            , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_int  , w_spin, "probCutMaxMoves"                   , &SearchConfig::probCutMaxMoves                     , 0               , 30                 );
   _keys.emplace_back(k_score, w_spin, "probCutMargin"                     , &SearchConfig::probCutMargin                       , ScoreType(-500) , ScoreType(1500)    );
   _keys.emplace_back(k_score, w_spin, "probCutMarginSlope"                , &SearchConfig::probCutMarginSlope                  , ScoreType(-500) , ScoreType(1500)    );
   
   _keys.emplace_back(k_score, w_spin, "seeCaptureFactor"                  , &SearchConfig::seeCaptureFactor                    , ScoreType(0)    , ScoreType(1500)    );
   _keys.emplace_back(k_score, w_spin, "seeCaptureInit"                    , &SearchConfig::seeCaptureInit                      , ScoreType(-500) , ScoreType(500)     );
   _keys.emplace_back(k_score, w_spin, "seeCapDangerDivisor"               , &SearchConfig::seeCapDangerDivisor                 , ScoreType(1)    , ScoreType(32)      );
   _keys.emplace_back(k_score, w_spin, "seeQuietFactor"                    , &SearchConfig::seeQuietFactor                      , ScoreType(0)    , ScoreType(1500)    );
   _keys.emplace_back(k_score, w_spin, "seeQuietInit"                      , &SearchConfig::seeQuietInit                        , ScoreType(-500) , ScoreType(500)     );
   _keys.emplace_back(k_score, w_spin, "seeQuietDangerDivisor"             , &SearchConfig::seeQuietDangerDivisor               , ScoreType(1)    , ScoreType(32)      );
   _keys.emplace_back(k_score, w_spin, "seeQThreshold"                     , &SearchConfig::seeQThreshold                       , ScoreType(-200) , ScoreType(200)     );
   _keys.emplace_back(k_score, w_spin, "betaMarginDynamicHistory"          , &SearchConfig::betaMarginDynamicHistory            , ScoreType(0)    , ScoreType(1500)    );

   _keys.emplace_back(k_depth, w_spin, "lmrMinDepth"                       , &SearchConfig::lmrMinDepth                         , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "singularExtensionDepth"            , &SearchConfig::singularExtensionDepth              , DepthType(0)    , DepthType(30)      );
   _keys.emplace_back(k_depth, w_spin, "singularExtensionDepthMinus"       , &SearchConfig::singularExtensionDepthMinus         , DepthType(1)    , DepthType(30)      );
   
   _keys.emplace_back(k_int  , w_spin, "lmrCapHistoryFactor"               , &SearchConfig::lmrCapHistoryFactor                 , 1               , 64                 );

   _keys.emplace_back(k_score, w_spin, "dangerLimitPruning"                , &SearchConfig::dangerLimitPruning                  , ScoreType(0)    , ScoreType(65)      );
   _keys.emplace_back(k_score, w_spin, "dangerLimitForwardPruning"         , &SearchConfig::dangerLimitForwardPruning           , ScoreType(0)    , ScoreType(65)      );
   _keys.emplace_back(k_score, w_spin, "dangerLimitReduction"              , &SearchConfig::dangerLimitReduction                , ScoreType(0)    , ScoreType(65)      );
   _keys.emplace_back(k_score, w_spin, "dangerDivisor"                     , &SearchConfig::dangerDivisor                       , ScoreType(-50)  , ScoreType(256)     );

   _keys.emplace_back(k_score, w_spin, "failLowRootMargin"                 , &SearchConfig::failLowRootMargin                   , ScoreType(-200) , ScoreType(1500)    );
   _keys.emplace_back(k_score, w_spin, "CMHMargin"                         , &SearchConfig::CMHMargin                           , ScoreType(-2024), ScoreType(2048)    );
   _keys.emplace_back(k_score, w_spin, "deltaBadMargin"                    , &SearchConfig::deltaBadMargin                      , ScoreType(0)    , ScoreType(500)     );
   _keys.emplace_back(k_score, w_spin, "deltaBadSEEThreshold"              , &SearchConfig::deltaBadSEEThreshold                , ScoreType(-200) , ScoreType(200)     );
   _keys.emplace_back(k_score, w_spin, "deltaGoodMargin"                   , &SearchConfig::deltaGoodMargin                     , ScoreType(0)    , ScoreType(500)     );
   _keys.emplace_back(k_score, w_spin, "deltaGoodSEEThreshold"             , &SearchConfig::deltaGoodSEEThreshold               , ScoreType(0)    , ScoreType(1000)    );

   _keys.emplace_back(k_depth, w_spin, "iirMinDepth"                       , &SearchConfig::iirMinDepth                         , DepthType(1)    , DepthType(32)      );
   _keys.emplace_back(k_depth, w_spin, "iirReduction"                      , &SearchConfig::iirReduction                        , DepthType(0)    , DepthType(5)       );

   _keys.emplace_back(k_depth, w_spin, "ttAlphaCutDepth"                   , &SearchConfig::ttAlphaCutDepth                     , DepthType(1)    , DepthType(8)       );
   _keys.emplace_back(k_score, w_spin, "ttAlphaCutMargin"                  , &SearchConfig::ttAlphaCutMargin                    , ScoreType(0)    , ScoreType(1000)    );
   _keys.emplace_back(k_depth, w_spin, "ttBetaCutDepth"                    , &SearchConfig::ttBetaCutDepth                      , DepthType(1)    , DepthType(8)       );
   _keys.emplace_back(k_score, w_spin, "ttBetaCutMargin"                   , &SearchConfig::ttBetaCutMargin                     , ScoreType(0)    , ScoreType(1000)    );

   _keys.emplace_back(k_score, w_spin, "lazySortThreshold"                 , &SearchConfig::lazySortThreshold                   , ScoreType(-2048), ScoreType(2048)    );
   _keys.emplace_back(k_score, w_spin, "lazySortThresholdQS"               , &SearchConfig::lazySortThresholdQS                 , ScoreType(-2048), ScoreType(2048)    );

   _keys.emplace_back(k_int  , w_spin, "distributedTTBufSize"              , &SearchConfig::distributedTTBufSize                , 4               , 8192               );
   _keys.emplace_back(k_int  , w_spin, "distributedTTMinDepth"             , &SearchConfig::distributedTTMinDepth               , -2              , 20                 );
   _keys.emplace_back(k_int  , w_spin, "distributedTTFlushMs"              , &SearchConfig::distributedTTFlushMs                , 0               , 1000               );

   _keys.emplace_back(k_score, w_spin, "rootBestMoveBonus"                 , &SearchConfig::rootBestMoveBonus                   , ScoreType(0)    , ScoreType(20000)   );
   _keys.emplace_back(k_score, w_spin, "ttMoveBonus"                       , &SearchConfig::ttMoveBonus                         , ScoreType(0)    , ScoreType(20000)   );
   _keys.emplace_back(k_score, w_spin, "recaptureBonus"                    , &SearchConfig::recaptureBonus                      , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "killer0Bonus"                      , &SearchConfig::killer0Bonus                        , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "killer1Bonus"                      , &SearchConfig::killer1Bonus                        , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "previousPlyKiller0Bonus"           , &SearchConfig::previousPlyKiller0Bonus             , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "previousPlyKiller1Bonus"           , &SearchConfig::previousPlyKiller1Bonus             , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "counterMoveBonus"                  , &SearchConfig::counterMoveBonus                    , ScoreType(0)    , ScoreType(4096)    );
   _keys.emplace_back(k_score, w_spin, "threatEscapeBonus"                 , &SearchConfig::threatEscapeBonus                   , ScoreType(0)    , ScoreType(4096)    );

   _keys.emplace_back(k_int  , w_spin, "capPSTScoreDivisor"                , &SearchConfig::capPSTScoreDivisor                  , 1               , 16                 );
   _keys.emplace_back(k_int  , w_spin, "capMMLVAMultiplicator"             , &SearchConfig::capMMLVAMultiplicator               , 1               , 16                 );
   _keys.emplace_back(k_int  , w_spin, "capHistoryDivisor"                 , &SearchConfig::capHistoryDivisor                   , 1               , 16                 );

   _keys.emplace_back(k_int  , w_spin, "fromToHistoryDivisor"              , &SearchConfig::fromToHistoryDivisor                , 1               , 16                 );
   _keys.emplace_back(k_int  , w_spin, "pieceToHistoryDivisor"             , &SearchConfig::pieceToHistoryDivisor               , 1               , 16                 );
   _keys.emplace_back(k_int  , w_spin, "cmhHistoryDivisor"                 , &SearchConfig::cmhHistoryDivisor                   , 1               , 16                 );
   _keys.emplace_back(k_int  , w_spin, "PawnHistoryDivisor"                , &SearchConfig::pawnHistoryDivisor                  , 1               , 16                 );



   ///@todo more ...
#endif

#ifdef WITH_PIECE_TUNING
   _keys.emplace_back(k_score, w_spin, "PawnValueMG"   , &Values  [P_wp+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "PawnValueEG"   , &ValuesEG[P_wp+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "PawnValueGP"   , &ValuesGP[P_wp+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "PawnValueSEE"  , &ValuesSEE[P_wp+PieceShift] , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));

   _keys.emplace_back(k_score, w_spin, "KnightValueMG" , &Values  [P_wn+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "KnightValueEG" , &ValuesEG[P_wn+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "KnightValueGP" , &ValuesGP[P_wn+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "KnightValueSEE", &ValuesSEE[P_wn+PieceShift] , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));

   _keys.emplace_back(k_score, w_spin, "BishopValueMG" , &Values  [P_wb+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "BishopValueEG" , &ValuesEG[P_wb+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "BishopValueGP" , &ValuesGP[P_wb+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "BishopValueSEE", &ValuesSEE[P_wb+PieceShift] , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));

   _keys.emplace_back(k_score, w_spin, "RookValueMG"   , &Values  [P_wr+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "RookValueEG"   , &ValuesEG[P_wr+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "RookValueGP"   , &ValuesGP[P_wr+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "RookValueSEE"  , &ValuesSEE[P_wr+PieceShift] , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));

   _keys.emplace_back(k_score, w_spin, "QueenValueMG"  , &Values  [P_wq+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "QueenValueEG"  , &ValuesEG[P_wq+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "QueenValueGP"  , &ValuesGP[P_wq+PieceShift]  , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
   _keys.emplace_back(k_score, w_spin, "QueenValueSEE" , &ValuesSEE[P_wq+PieceShift] , ScoreType(0)    , ScoreType(2000)     ,  [](){SymetrizeValue(); MaterialHash::InitMaterialScore(false);}));
#endif

}

// load command line args in memory
void readOptions(int argc, char** argv) {
   for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
}

// get option from command line
void initOptions(int argc, char** argv) {
#define GETOPT(name, type)              Options::getOption<type>(DynamicConfig::name, #name);
#define GETOPTVAR(name, variable, type) Options::getOption<type>(DynamicConfig::variable, #name);

   registerCOMOptions();
   readOptions(argc, argv);

   GETOPT(minOutputLevel, int) // first to be read !
   GETOPT(debugMode, bool)
   GETOPT(disableTT, bool)
   GETOPT(debugFile, std::string)
   GETOPT(ttSizeMb, unsigned int)
   GETOPT(ttPawnSizeMb, unsigned int)
   GETOPT(contempt, ScoreType)
   GETOPT(FRC, bool)
   GETOPT(DFRC, bool)
   GETOPT(threads, unsigned int)
   GETOPT(mateFinder, bool)
   GETOPT(fullXboardOutput, bool)
   GETOPT(level, unsigned int)
   GETOPT(multiPV, unsigned int)
   GETOPT(randomOpen, unsigned int)
   GETOPT(limitStrength, bool)
   GETOPT(nodesBasedLevel, bool)
   GETOPT(strength, int)
   GETOPT(moveOverHead, unsigned int)
   GETOPT(armageddon, bool)
   GETOPT(antichess, bool)
   GETOPT(withWDL, bool)
   GETOPT(bongCloud, bool)
   GETOPT(anarchy, bool)
   Options::getOption<uint64_t>(TimeMan::maxNodes, "maxNodes");

#ifdef WITH_SYZYGY
   GETOPT(syzygyPath, std::string)
#endif

#ifdef WITH_NNUE
   GETOPT(NNUEFile, std::string)
   GETOPT(forceNNUE, bool)
   GETOPT(NNUEScaling, int)
   GETOPT(NNUEThreshold, int)
   GETOPT(NNUEThresholdEG, int)
   GETOPT(NNUEThreshold2, int)
   GETOPT(NNUEThreshold2EG, int)
#endif

#ifdef WITH_GENFILE
   GETOPT(genFen, bool)
   GETOPT(pgnOut, bool)
   GETOPT(genFenDepth, unsigned int)
   GETOPT(genFenDepthEG, unsigned int)
   GETOPT(randomPly, unsigned int)
#endif

   if (DynamicConfig::DFRC) DynamicConfig::FRC = true;
}

} // namespace Options
