#ifndef ScoreManager_H
#define ScoreManager_H

#include "Etterna/Models/Misc/GameConstantsAndTypes.h"
#include "Etterna/Models/Misc/Grade.h"
#include "PrefsManager.h"
#include "SongManager.h"
#include "ProfileManager.h"
#include "Etterna/RulesetEngine/RulesetEngine.h"

#include <cstdint>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

// Scores for a specific rate for a specific chart
struct ScoresAtRate
{
  public:
	ScoresAtRate();

	HighScore* PBptr;
	HighScore* noccPBptr;
	HighScore* invPBptr = nullptr;
	HighScore* invNoccPBptr = nullptr;

	// -technically- your pb could be a fail grade so use "bestgrade" -mina
	Grade bestGrade;
	float bestWifeScore = 0.F;
	Grade invBestGrade = Grade_Invalid;
	float invBestWifeScore = 0.F;

	auto AddScore(HighScore& hs) -> HighScore*;

	[[nodiscard]] auto GetSortedKeys() const -> const std::vector<std::string>;
	void PushSelf(lua_State* L);

	auto HandleNoCCPB(HighScore& hs) -> bool;

	[[nodiscard]] auto CreateNode(const int& rate) const -> XNode*;
	void LoadFromNode(const XNode* node,
					  const std::string& ck,
					  const float& rate,
					  const std::string& profileID);

	auto GetAllScores() -> const std::vector<HighScore*>;
	std::unordered_map<std::string, HighScore> scores;
};

// All scores for a specific chart
struct ScoresForChart
{
  public:
	ScoresForChart();

	Grade bestGrade = Grade_Invalid; // best grade for any rate
	float bestWifeScore = 0.F;
	Grade invBestGrade = Grade_Invalid;
	float invBestWifeScore = 0.F;

	auto GetPBAt(float rate, bool isInverse = false) -> HighScore*;
	auto GetPBUpTo(float rate, bool isInverse = false) -> HighScore*;
	auto GetAllPBPtrs(bool includeInverse = false)
	  -> const std::vector<HighScore*>;
	auto GetAllInversePBPtrs() -> const std::vector<HighScore*>;

	auto AddScore(HighScore& hs) -> HighScore*;

	[[nodiscard]] auto GetPlayedRates() const -> const std::vector<float>;
	[[nodiscard]] auto GetPlayedRateKeys() const -> const std::vector<int>;
	[[nodiscard]] auto GetPlayedRateDisplayStrings() const
	  -> const std::vector<std::string>;

	void PushSelf(lua_State* L);

	Chart ch;

	auto GetScoresAtRate(const int& rate) -> ScoresAtRate*;
	auto GetAllScores() -> const std::vector<HighScore*>;
	[[nodiscard]] auto CreateNode(const std::string& ck) const -> XNode*;
	void LoadFromNode(const XNode* node,
					  const std::string& ck,
					  const std::string& profileID);

	auto operator[](const int rate) -> ScoresAtRate
	{
		return ScoresByRate.at(rate);
	}

	// Sets rate indepdendent topscore tags inside highscores. 1 = best. 2 =
	// 2nd. 0 = the rest. -mina
	void SetTopScores();
	auto GetTopScoresForUploading() -> const std::vector<HighScore*>;

	[[nodiscard]] auto GetNumScores() const -> int
	{
		return ScoresByRate.size();
	}

	/* It makes sense internally to have the map keys sorted highest rate to
	lowest however my experience in lua is that it tends to be more friendly
	to approach things in the reverse -mina */
	std::map<int, ScoresAtRate, std::greater<>> ScoresByRate;

	[[nodiscard]] static auto RateToKey(float rate) -> int
	{
		return lround(rate * 10000.F);
	}

	[[nodiscard]] static auto KeyToRate(int key) -> float
	{
		return static_cast<float>(key) / 10000.F;
	}
};

class ScoreManager
{
  public:
	ScoreManager();
	~ScoreManager();

	auto GetAllPBPtrs(const std::string& profileID =
						PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID)
	  -> const std::vector<vector<HighScore*>>;
	auto GetAllPBsPreferringReplays(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID)
	  -> std::vector<HighScore*>;

	auto GetChartPBAt(const std::string& ck,
					  float rate,
					  const std::string& profileID =
						PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
					  bool isInverse = false) -> HighScore*;

	// technically "up to and including rate: x" but that's a mouthful -mina
	// HighScore* GetChartPBUpTo(const std::string& ck, float& rate);
	auto GetChartPBUpTo(const std::string& ck,
						float rate,
						const std::string& profileID =
						  PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
						bool isInverse = false) -> HighScore*;

	[[nodiscard]] auto GetBestGradeFor(
	  const std::string& ck,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
	  bool isInverse = false) const -> Grade
	{
		if (KeyHasScores(ck, profileID)) {
			const auto& sfc = pscores.at(profileID).at(ck);
			return isInverse ? sfc.invBestGrade : sfc.bestGrade;
		}

		return Grade_Invalid;
	}

	[[nodiscard]] auto GetBestWifeScoreFor(
	  const std::string& ck,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
	  bool isInverse = false) const -> float
	{
		if (KeyHasScores(ck, profileID)) {
			const auto& sfc = pscores.at(profileID).at(ck);
			return isInverse ? sfc.invBestWifeScore : sfc.bestWifeScore;
		}

		return 0.F;
	}

	// for scores achieved during this session
	// now returns top score status because i'm bad at coding --lurker
	auto AddScore(const HighScore& hs_,
				  const std::string& profileID =
					PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID) -> int
	{
		HighScore hs = hs_;
		HighScore* h = pscores[profileID][hs.GetChartKey()].AddScore(hs);
		RegisterScoreThisSession(h);
		RegisterScoreInProfile(h, profileID);
		InvalidatePackSummaryCache();
		return hs.GetTopScore();
	}

	void ImportScore(const HighScore& hs_,
					 const std::string& profileID =
					   PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);

	// don't save scores under this percentage
	const float minpercent = PREFSMAN->m_fMinPercentToSaveScores;

	// Player Rating and SSR functions
	std::vector<float> SortTopSSRPtrs(
	  Skillset ss,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
	  bool getSSRs = false);
	std::map<DateTime, std::vector<float>> GetPlayerRatingOverTime(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	void SortTopSSRPtrsForGame(
	  Skillset ss,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID,
	  bool isInverse = false);
	void RecalculateSSRs(LoadingWindow* ld);
	void RecalculateSSRs(const std::string& profileID);
	void RefreshMultiKeySSRs(const std::string& profileID);
	static auto ComputeMultiKeyScoreSSRs(Steps* steps,
										 float musicrate,
										 float ssrpercent,
										 Grade grade,
										 bool isInverse = false)
	  -> std::vector<float>;
	void UnInvalidateAllScores(const std::string& profileID);
	void CalcPlayerRating(float& prating,
						  float* pskillsets,
						  const std::string& profileID);
	[[nodiscard]] auto GetInversePlayerRating(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID) const -> float;
	[[nodiscard]] auto GetInversePlayerSkillsetRating(
	  Skillset ss,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID) const -> float;

	auto GetTopSSRValue(unsigned int rank, int ss) -> float;

	void SortTopSSRPtrsByPercent(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	void SortTopSSRPtrsByPercentForGame(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	auto GetTopSSRHighScore(unsigned int rank, int ss) -> HighScore*;
	auto GetTopSSRHighScoreForGame(unsigned int rank, int ss) -> HighScore*;
	auto GetRecentScore(int rank) -> HighScore*;
	auto GetRecentScoreForGame(int rank) -> HighScore*;
	void SortRecentScores(const std::string& profileID =
							PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	void SortRecentScoresForGame(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);

	[[nodiscard]] auto KeyHasScores(
	  const std::string& ck,
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID) const -> bool
	{
		return pscores.count(profileID) == 1 &&
			   pscores.at(profileID).count(ck) == 1;
	}
	[[nodiscard]] auto HasAnyScores() const -> bool
	{
		return !AllScores.empty();
	}

	[[nodiscard]] auto CreateNode(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID) const -> XNode*;
	void LoadFromNode(const XNode* node,
					  const std::string& profileID =
						PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);

	auto GetScoresForChart(const std::string& ck,
						   const std::string& profileID =
							 PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID)
	  -> ScoresForChart*;
	auto GetSortedKeys() -> const std::vector<std::string>;

	void PushSelf(lua_State* L);
	auto GetMostRecentScore() -> HighScore*
	{
		if (camefromreplay) {
			ASSERT_M(tempscoreforonlinereplayviewing != nullptr,
					 "Temp score for Replay & Practice viewing was empty.");
			return tempscoreforonlinereplayviewing;
		}
		// Allow Lua to receive null HS here
		if (AllScores.empty())
			return nullptr;
		return AllScores.back();
	}
	void PutScoreAtTheTop(const std::string& scorekey)
	{
		auto score = ScoresByKey[scorekey];
		std::swap(score, AllScores.back());
	}
	auto GetAllScores() -> const std::vector<HighScore*>& { return AllScores; }
	auto GetScoresByKey() -> const std::unordered_map<std::string, HighScore*>&
	{
		return ScoresByKey;
	}
	auto GetAllProfileScores(const std::string& profileID =
							   PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID)
	  -> const std::vector<HighScore*>&
	{
		return AllProfileScores[profileID];
	}
	void RegisterScore(HighScore* hs) { AllScores.emplace_back(hs); }
	void AddToKeyedIndex(HighScore* hs)
	{
		ScoresByKey.emplace(hs->GetScoreKey(), hs);
	}
	void RegisterScoreInProfile(HighScore* hs_, const std::string& profileID);

	// return all skillsets ordered by number of plays
	std::vector<Skillset> GetTopPlayedSkillsets(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);

	std::vector<int> GetPlaycountPerSkillset(
	  const std::string& profileID =
		PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);

	void SetAllTopScores(const std::string& profileID =
						   PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	void PurgeScores();
	auto GetProfileScores(const std::string& profileID =
							PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID)
	  -> std::unordered_map<std::string, ScoresForChart>*
	{
		return &(pscores[profileID]);
	};

	void PurgeProfileScores(const std::string& profileID =
							  PROFILEMAN->GetProfile(PLAYER_1)->m_sProfileID);
	void UnloadAllReplayData()
	{
		for (auto& s : AllScores) {
			if (s->replay != nullptr &&
				s->replay->GetReplayType() != ReplayType_Invalid)
				s->UnloadReplayData();
		}
	}
	bool camefromreplay = false;
	HighScore* tempscoreforonlinereplayviewing;
	std::vector<HighScore*> scorestorecalc;

	// probably can avoid copying strings if we're sure it's safe
	std::set<HighScore*> rescores;

	auto GetNumScoresThisSession() -> int { return scoresThisSession.size(); }
	auto GetScoresThisSession() -> std::vector<HighScore*>
	{
		return scoresThisSession;
	}
	void RegisterScoreThisSession(HighScore* hs)
	{
		scoresThisSession.push_back(hs);
	}

	[[nodiscard]] auto EvaluateScoreRuleset(
	  HighScore* hs,
	  const RulesetEngine::RulesetSpec& spec,
	  Steps* steps = nullptr) const -> RulesetEngine::EvaluationResult;

	struct PackSummaryEntry
	{
		std::string pack;
		int songCount = 0;
		int playedCount = 0;
		int clearedCount = 0;
		int fcCount = 0;
		double averageSr = 0.0;
	};

	void InvalidatePackSummaryCache() const { m_packSummaryCache.clear(); }

	auto PushDailyActivityToLua(lua_State* L,
								int weeks,
								const std::string& stepsType,
								const std::string& profileID) const -> int;
	auto PushRecentPBsToLua(lua_State* L,
							int limit,
							const std::string& stepsType,
							const std::string& rulesetId,
							const std::string& profileID) const -> int;
	auto PushJumpBackInSongsToLua(lua_State* L,
								  int limit,
								  const std::string& stepsType,
								  const std::string& profileID) const -> int;
	auto PushWheelSongSummaryToLua(lua_State* L,
								   const Song* song,
								   const std::string& stepsType,
								   float rate,
								   const std::string& profileID) const -> int;
	auto PushPackSummaryToLua(lua_State* L,
							  const std::string& packName,
							  const std::string& stepsType,
							  const std::string& profileID) const -> int;
	auto PushAllPackSummariesToLua(lua_State* L,
								   const std::string& stepsType,
								   const std::string& profileID) const -> int;

  private:
	struct InverseProfileRating
	{
		float m_fInversePlayerRating = 0.F;
		float m_fInversePlayerSkillsets[NUM_Skillset]{};
	};

	struct RulesetEvalCacheKey
	{
		std::string scoreKey;
		std::string rulesetId;
		int64_t globalOffsetUs = 0;

		auto operator==(const RulesetEvalCacheKey& other) const -> bool
		{
			return globalOffsetUs == other.globalOffsetUs &&
				   scoreKey == other.scoreKey && rulesetId == other.rulesetId;
		}
	};

	struct RulesetEvalCacheKeyHash
	{
		auto operator()(const RulesetEvalCacheKey& k) const noexcept -> size_t
		{
			size_t h = std::hash<std::string>{}(k.scoreKey);
			h ^= std::hash<std::string>{}(k.rulesetId) +
				 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			h ^= std::hash<int64_t>{}(k.globalOffsetUs) +
				 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			return h;
		}
	};

	static constexpr size_t kRulesetEvalCacheCapacity = 8192;

	auto CollectInverse4KSSRs(Skillset ss, const std::string& profileID)
	  -> std::vector<float>;

	auto GetOrBuildPackSummaries(const std::string& profileID,
								 const std::string& normStepsType) const
	  -> const std::unordered_map<std::string, PackSummaryEntry>&;

	std::unordered_map<std::string, InverseProfileRating>
	  m_inverseProfileRatings;
	std::unordered_set<std::string> m_attemptedInverseMultiKeyRefresh;

	mutable std::list<RulesetEvalCacheKey> m_rulesetEvalCacheOrder;
	mutable std::unordered_map<
	  RulesetEvalCacheKey,
	  std::pair<RulesetEngine::EvaluationResult,
				std::list<RulesetEvalCacheKey>::iterator>,
	  RulesetEvalCacheKeyHash>
	  m_rulesetEvalCache;

	mutable std::unordered_map<
	  std::string,
	  std::unordered_map<std::string, PackSummaryEntry>>
	  m_packSummaryCache;

	std::unordered_map<std::string,
					   std::unordered_map<std::string, ScoresForChart>>
	  pscores; // Profile scores

	// Instead of storing pointers for each skillset just reshuffle the same set
	// of pointers it's inexpensive and not called often
	std::vector<HighScore*> TopSSRs;
	std::vector<HighScore*> TopSSRsForGame;
	std::vector<HighScore*> AllScores;
	std::unordered_map<std::string, std::vector<HighScore*>> AllProfileScores;

	// pointers in a keyed index (by scorekey, in case it's not immediately
	// obvious)
	std::unordered_map<std::string, HighScore*> ScoresByKey;

	// a more thought out (not really) replacement for STATSMAN played stage
	// stats note: scoresThisSession is NOT meant to reset on profile load
	// (design choice)
	std::vector<HighScore*> scoresThisSession;
};

extern ScoreManager* SCOREMAN;

#endif
