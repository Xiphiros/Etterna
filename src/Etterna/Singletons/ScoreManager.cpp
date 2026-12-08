#include "Etterna/Globals/global.h"
#include "Etterna/Models/Misc/GameConstantsAndTypes.h"
#include "Etterna/Models/HighScore/HighScore.h"
#include "Etterna/MinaCalc/MinaCalc.h"
#include "Etterna/Models/NoteData/NoteData.h"
#include "Etterna/Models/NoteData/NoteDataStructures.h"
#include "RageUtil/Misc/RageTimer.h"
#include "ScoreManager.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/FileTypes/XmlFile.h"
#include "arch/LoadingWindow/LoadingWindow.h"
#include "RageUtil/Misc/RageThreads.h"

#include <cmath>
#include <cstdint>
#include <numeric>
#include <algorithm>

#include "GameManager.h"
#include "GameState.h"
#include "Etterna/Models/Misc/PlayerOptions.h"
#include "Etterna/Models/Misc/TimingData.h"
#include "Etterna/Models/NoteData/NoteDataUtil.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/StepsAndStyles/Style.h"
#include "Etterna/Models/Training/BenchmarkKeySet.h"
#include "Etterna/MinaCalc/MinaCalcHelpers.h"

using std::lock_guard;
using std::mutex;

ScoreManager* SCOREMAN = nullptr;

ScoreManager::ScoreManager()
{
	tempscoreforonlinereplayviewing = nullptr;

	// Register with Lua.
	{
		auto* L = LUA->Get();
		lua_pushstring(L, "SCOREMAN");
		this->PushSelf(L);
		lua_settable(L, LUA_GLOBALSINDEX);
		LUA->Release(L);
	}
}

ScoreManager::~ScoreManager()
{
	// Unregister with Lua.
	LUA->UnsetGlobal("SCOREMAN");
}

inline auto
RateKeyToDisplayString(float rate) -> std::string
{
	auto rs = ssprintf("%.2f", rate);
	auto j = 1;
	if (rs.find_last_not_of('0') == rs.find('.')) {
		j = 2;
	}

	rs.erase(rs.find_last_not_of('0') + j, std::string::npos);
	rs.append("x");

	return rs;
}

ScoresAtRate::ScoresAtRate()
{
	bestGrade = Grade_Invalid;
	bestWifeScore = 0.F;
	invBestGrade = Grade_Invalid;
	invBestWifeScore = 0.F;
	scores.clear();
	PBptr = nullptr;
	noccPBptr = nullptr;
	invPBptr = nullptr;
	invNoccPBptr = nullptr;
}

auto
ScoresAtRate::AddScore(HighScore& hs) -> HighScore*
{
	const auto& key = hs.GetScoreKey();
	const bool isInv = hs.IsInverse();

	Grade& targetBestGrade = isInv ? invBestGrade : bestGrade;
	float& targetBestWife = isInv ? invBestWifeScore : bestWifeScore;
	HighScore*& targetPB = isInv ? invPBptr : PBptr;
	HighScore*& targetNoccPB = isInv ? invNoccPBptr : noccPBptr;

	targetBestGrade = std::min(hs.GetWifeGrade(), targetBestGrade);
	if (hs.GetWifeGrade() != Grade_Failed) {
		targetBestWife = PREFSMAN->m_bSortBySSRNorm
						   ? std::max(hs.GetSSRNormPercent(), targetBestWife)
						   : std::max(hs.GetWifeScore(), targetBestWife);
	}

	scores.emplace(key, hs);
	auto* const stored = &scores.find(key)->second;
	if ((targetPB == nullptr) ||
		targetPB->GetSSRNormPercent() < hs.GetSSRNormPercent()) {
		targetPB = stored;
	}

	if (static_cast<int>(hs.GetChordCohesion()) == 0) {
		if ((targetNoccPB == nullptr) ||
			targetNoccPB->GetSSRNormPercent() < hs.GetSSRNormPercent()) {
			targetNoccPB = stored;
		}
	}

	SCOREMAN->RegisterScore(stored);
	SCOREMAN->AddToKeyedIndex(stored);
	return stored;
}

auto
ScoresAtRate::GetSortedKeys() const -> const std::vector<std::string>
{
	// it is technically possible for 2 scores to have the same percent
	// use a multimap to support this
	std::multimap<float, std::string, std::greater<>> tmp{};
	std::vector<std::string> o{};
	if (PREFSMAN->m_bSortBySSRNorm) {
		for (const auto& i : scores) {
			tmp.emplace(i.second.GetSSRNormPercent(), i.first);
		}
	} else {
		for (const auto& i : scores) {
			tmp.emplace(i.second.GetWifeScore(), i.first);
		}
	}

	o.reserve(tmp.size());
	for (const auto& j : tmp) {
		o.emplace_back(j.second);
	}

	return o;
}

auto
ScoresAtRate::GetAllScores() -> const std::vector<HighScore*>
{
	std::vector<HighScore*> o;
	for (auto& i : scores) {
		o.emplace_back(&i.second);
	}

	/* upload the worst scores first and the best scores last so we catch any
	 * de-facto pbs that are created by actual pbs failing the upload checks for
	 * w.e reason */
	auto ssrcomp = [](HighScore* a, HighScore* b) {
		return (a->GetSSRNormPercent() < b->GetSSRNormPercent());
	};

	sort(o.begin(), o.end(), ssrcomp);

	return o;
}

void
ScoreManager::PurgeScores()
{
	TopSSRs.clear();
	TopSSRs.shrink_to_fit();

	AllScores.clear();
	AllScores.shrink_to_fit();

	ScoresByKey.clear();

	pscores.clear();
	m_inverseProfileRatings.clear();
	m_attemptedInverseMultiKeyRefresh.clear();
	m_rulesetEvalCache.clear();
	m_rulesetEvalCacheOrder.clear();
	InvalidatePackSummaryCache();
}

void
ScoreManager::PurgeProfileScores(const std::string& profileID)
{
	TopSSRs.clear();
	TopSSRs.shrink_to_fit();
	for (auto& score : AllProfileScores[profileID]) {
		{
			auto it = find(AllScores.begin(), AllScores.end(), score);
			if (it != AllScores.end()) {
				AllScores.erase(it);
			}
		}
		auto it = ScoresByKey.find(score->GetChartKey());
		if (it != ScoresByKey.end()) {
			ScoresByKey.erase(it);
		}
	}

	AllScores.shrink_to_fit();
	AllProfileScores[profileID].clear();
	AllProfileScores[profileID].shrink_to_fit();

	pscores[profileID].clear();
	m_inverseProfileRatings.erase(profileID);
	m_attemptedInverseMultiKeyRefresh.clear();
	m_rulesetEvalCache.clear();
	m_rulesetEvalCacheOrder.clear();
	TopSSRsForGame.clear();
	InvalidatePackSummaryCache();
}

ScoresForChart::ScoresForChart()
{
	bestGrade = Grade_Invalid;
	bestWifeScore = 0.F;
	invBestGrade = Grade_Invalid;
	invBestWifeScore = 0.F;
	ScoresByRate.clear();
}

auto
ScoresForChart::GetPBAt(float rate, bool isInverse) -> HighScore*
{
	const auto key = RateToKey(rate);
	auto it = ScoresByRate.find(key);
	if (it != ScoresByRate.end()) {
		return isInverse ? it->second.invPBptr : it->second.PBptr;
	}

	return nullptr;
}

auto
ScoresForChart::GetPBUpTo(float rate, bool isInverse) -> HighScore*
{
	const auto key = RateToKey(rate);
	for (auto& i : ScoresByRate) {
		if (i.first <= key) {
			HighScore* pb = isInverse ? i.second.invPBptr : i.second.PBptr;
			if (pb != nullptr) {
				return pb;
			}
		}
	}

	return nullptr;
}

auto
ScoresForChart::AddScore(HighScore& hs) -> HighScore*
{
	Grade& targetBestGrade = hs.IsInverse() ? invBestGrade : bestGrade;
	float& targetBestWife = hs.IsInverse() ? invBestWifeScore : bestWifeScore;
	targetBestGrade = std::min(hs.GetWifeGrade(), targetBestGrade);
	if (hs.GetWifeGrade() != Grade_Failed) {
		targetBestWife = PREFSMAN->m_bSortBySSRNorm
						   ? std::max(hs.GetSSRNormPercent(), targetBestWife)
						   : std::max(hs.GetWifeScore(), targetBestWife);
	}

	const auto rate = hs.GetMusicRate();
	const auto key = RateToKey(rate);
	auto* const hsPtr = ScoresByRate[key].AddScore(hs);
	// ok let's try this --lurker
	SetTopScores();
	hs.SetTopScore(hsPtr->GetTopScore());
	return hsPtr;
}

auto
ScoresForChart::GetPlayedRates() const -> const std::vector<float>
{
	std::vector<float> o;
	for (const auto& i : ScoresByRate) {
		o.emplace_back(KeyToRate(i.first));
	}

	return o;
}

auto
ScoresForChart::GetPlayedRateKeys() const -> const std::vector<int>
{
	std::vector<int> o;
	for (const auto& i : ScoresByRate) {
		o.emplace_back(i.first);
	}

	return o;
}

auto
ScoresForChart::GetPlayedRateDisplayStrings() const
  -> const std::vector<std::string>
{
	std::vector<std::string> o;
	for (const auto& rate : GetPlayedRates()) {
		o.emplace_back(RateKeyToDisplayString(rate));
	}

	return o;
}

// seems like this could be handled more elegantly by splitting operations up
// -mina
void
ScoresForChart::SetTopScores()
{
	// Clear stale top-score tags before ranking Standard and Inverse variants
	// independently.
	for (auto& ratePair : ScoresByRate) {
		for (auto& scorePair : ratePair.second.scores) {
			scorePair.second.SetTopScore(0);
		}
	}

	auto assignTopTwo = [this](bool isInverse) {
		std::vector<HighScore*> eligiblescores;
		for (auto& i : ScoresByRate) {
			HighScore* hs =
			  isInverse ? i.second.invNoccPBptr : i.second.noccPBptr;
			if ((hs != nullptr) &&
				(hs->GetSSRCalcVersion() == GetCalcVersion() ||
				 hs->HasMultiKeySSRs()) &&
				hs->GetEtternaValid() &&
				static_cast<int>(hs->GetChordCohesion()) == 0 &&
				hs->GetGrade() != Grade_Failed) {
				eligiblescores.emplace_back(hs);
			}
		}

		if (eligiblescores.size() < 2) {
			for (auto& i : ScoresByRate) {
				HighScore* hs = isInverse ? i.second.invPBptr : i.second.PBptr;
				if ((hs != nullptr) &&
					(hs->GetSSRCalcVersion() == GetCalcVersion() ||
					 hs->HasMultiKeySSRs()) &&
					hs->GetEtternaValid() &&
					static_cast<int>(hs->GetChordCohesion()) != 0 &&
					hs->GetGrade() != Grade_Failed) {
					eligiblescores.emplace_back(hs);
				}
			}
		}

		if (eligiblescores.empty()) {
			return;
		}
		if (eligiblescores.size() == 1) {
			eligiblescores[0]->SetTopScore(1);
			return;
		}

		auto ssrcomp = [](HighScore* a, HighScore* b) {
			const float av = a->HasMultiKeySSRs()
							   ? a->GetMultiKeySkillsetSSR(Skill_Overall)
							   : a->GetSkillsetSSR(Skill_Overall);
			const float bv = b->HasMultiKeySSRs()
							   ? b->GetMultiKeySkillsetSSR(Skill_Overall)
							   : b->GetSkillsetSSR(Skill_Overall);
			return av > bv;
		};

		sort(eligiblescores.begin(), eligiblescores.end(), ssrcomp);
		eligiblescores[0]->SetTopScore(1);
		eligiblescores[1]->SetTopScore(2);
	};

	assignTopTwo(false);
	assignTopTwo(true);
}

auto
ScoresForChart::GetTopScoresForUploading() -> const std::vector<HighScore*>
{
	std::vector<HighScore*> o{};
	for (auto& atRate : ScoresByRate) {

		HighScore* withReplay = nullptr;
		HighScore* withoutReplay = nullptr;

		// first, perfectly good scores
		// second, scores lacking eligibility
		// the idea is that at any score at all is provided
		auto comparison = [](HighScore* a, HighScore* b) {
			if (a->GetWifeVersion() > b->GetWifeVersion()) {
				return true;
			} else if (a->GetWifeVersion() < b->GetWifeVersion()) {
				return false;
			}
			if (a->GetChordCohesion() && !b->GetChordCohesion()) {
				return false;
			} else if (!a->GetChordCohesion() && b->GetChordCohesion()) {
				return true;
			}
			if (a->GetGrade() != Grade_Failed &&
				b->GetGrade() == Grade_Failed) {
				return true;
			} else if (a->GetGrade() == Grade_Failed &&
					   b->GetGrade() != Grade_Failed) {
				return false;
			}

			return a->GetSSRNormPercent() > b->GetSSRNormPercent();
		};

		// hhhhhhhhhhhhhhhhh
		std::vector<HighScore*> sortedScores{};
		for (auto& hh : atRate.second.scores) {
			sortedScores.push_back(&hh.second);
		}
		std::sort(sortedScores.begin(), sortedScores.end(), comparison);

		// take the "best" with and without a replay
		// basically the first elements in this list should be the best
		for (const auto& hs : sortedScores) {
			if (withReplay == nullptr && hs->GetReplay()->HasReplayData()) {
				withReplay = hs;
			} else if (withoutReplay == nullptr &&
					   !hs->GetReplay()->HasReplayData()) {
				withoutReplay = hs;
			}
		}

		if (withReplay != nullptr) {
			o.push_back(withReplay);
		} else if (withoutReplay != nullptr) {
			o.push_back(withoutReplay);
		}
	}
	return o;
}

auto
ScoresForChart::GetAllPBPtrs(bool includeInverse)
  -> const std::vector<HighScore*>
{
	std::vector<HighScore*> o;
	for (auto& i : ScoresByRate) {
		if (i.second.PBptr != nullptr) {
			o.emplace_back(i.second.PBptr);
		}
		if (includeInverse && i.second.invPBptr != nullptr) {
			o.emplace_back(i.second.invPBptr);
		}
	}

	return o;
}

auto
ScoresForChart::GetAllInversePBPtrs() -> const std::vector<HighScore*>
{
	std::vector<HighScore*> o;
	for (auto& i : ScoresByRate) {
		if (i.second.invPBptr != nullptr) {
			o.emplace_back(i.second.invPBptr);
		}
	}

	return o;
}

auto
ScoresForChart::GetAllScores() -> const std::vector<HighScore*>
{
	std::vector<HighScore*> o;
	for (auto& i : ScoresByRate) {
		for (const auto& s : i.second.GetAllScores()) {
			o.emplace_back(s);
		}
	}

	return o;
}

auto
ScoreManager::GetAllPBsPreferringReplays(const std::string& profileID)
  -> std::vector<HighScore*>
{
	// find the PB for every chart on every rate
	// if multiple scores are on a single rate, pick the best with a replay
	// if no replay is present, just pick the best
	// this is mostly just for InitialScoreSync
	// (this is also super slow)
	std::vector<HighScore*> o{};
	try {
		for (auto& scoresForChart : pscores.at(profileID)) {
			if (!SONGMAN->IsChartLoaded(scoresForChart.first)) {
				continue;
			}

			auto v = scoresForChart.second.GetTopScoresForUploading();
			o.insert(o.end(), v.begin(), v.end());
		}
	} catch (std::exception& e) {
		// can happen if profile doesnt exist
		Locator::getLogger()->error(
		  "Exception caught in GetAllPBsPreferringReplays, exiting early: {}",
		  e.what());
		return o;
	}
	return o;
}

// is there any reason for this to be nested and not just a single vector?
auto
ScoreManager::GetAllPBPtrs(const std::string& profileID)
  -> const std::vector<vector<HighScore*>>
{
	std::vector<vector<HighScore*>> vec;
	try {
		for (auto& i : pscores.at(profileID)) {
			if (!SONGMAN->IsChartLoaded(i.first)) {
				continue;
			}
			vec.emplace_back(i.second.GetAllPBPtrs());
		}
	} catch (std::exception& e) {
		// can happen if profile doesnt exist
		Locator::getLogger()->error(
		  "Exception caught in GetAllPBPtrs, exiting early: {}", e.what());
	}
	return vec;
}

auto
ScoreManager::GetChartPBAt(const std::string& ck,
						   float rate,
						   const std::string& profileID,
						   bool isInverse) -> HighScore*
{
	if (KeyHasScores(ck, profileID)) {
		return pscores.at(profileID).at(ck).GetPBAt(rate, isInverse);
	}

	return nullptr;
}

auto
ScoreManager::GetChartPBUpTo(const std::string& ck,
							 float rate,
							 const std::string& profileID,
							 bool isInverse) -> HighScore*
{
	if (KeyHasScores(ck, profileID)) {
		return pscores.at(profileID).at(ck).GetPBUpTo(rate, isInverse);
	}

	return nullptr;
}

void
ScoreManager::SetAllTopScores(const std::string& profileID)
{
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first)) {
			continue;
		}
		i.second.SetTopScores();
	}
}

auto
ScoresAtRate::HandleNoCCPB(HighScore& hs) -> bool
{
	if (static_cast<int>(hs.GetChordCohesion()) == 0) {
		HighScore*& targetNoccPB = hs.IsInverse() ? invNoccPBptr : noccPBptr;
		if (targetNoccPB == nullptr) {
			targetNoccPB = &hs;
			return true;
		}
		if (targetNoccPB->GetSSRNormPercent() < hs.GetSSRNormPercent()) {
			targetNoccPB = &hs;
			return true;
		}
	}

	return false;
}

void
ScoreManager::RecalculateSSRs(LoadingWindow* ld)
{
	RageTimer ld_timer;
	auto& scores = SCOREMAN->scorestorecalc;

	if (ld != nullptr) {
		ld->SetProgress(0);
		ld_timer.Touch();
		ld->SetIndeterminate(false);
		ld->SetTotalWork(scores.size());
		ld->SetText("\nUpdating Ratings for " + std::to_string(scores.size()) +
					" scores");
	}
	auto onePercent = std::max(static_cast<int>(scores.size() / 100 * 5), 1);

	mutex songVectorPtrMutex;
	std::vector<std::uintptr_t> currentlyLockedSongs;
	// This is meant to ensure mutual exclusion for a song
	class SongLock
	{
	  public:
		mutex& songVectorPtrMutex; // This mutex guards the vector
		std::vector<std::uintptr_t>&
		  currentlyLockedSongs; // Vector of currently locked songs
		std::uintptr_t song;	// The song for this lock
		SongLock(std::vector<std::uintptr_t>& vec, mutex& mut, std::uintptr_t k)
		  : songVectorPtrMutex(mut)
		  , currentlyLockedSongs(vec)
		  , song(k)
		{
			auto active = true;
			{
				lock_guard<mutex> lk(songVectorPtrMutex);
				active = find(currentlyLockedSongs.begin(),
							  currentlyLockedSongs.end(),
							  song) != currentlyLockedSongs.end();
				if (!active) {
					currentlyLockedSongs.emplace_back(song);
				}
			}
			while (active) {
				// TODO(Sam): Try to make this wake up from the destructor
				// (CondVar's maybe)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
				{
					lock_guard<mutex> lk(songVectorPtrMutex);
					active = find(currentlyLockedSongs.begin(),
								  currentlyLockedSongs.end(),
								  song) != currentlyLockedSongs.end();
					if (!active) {
						currentlyLockedSongs.emplace_back(song);
					}
				}
			}
		}
		~SongLock()
		{
			lock_guard<mutex> lk(songVectorPtrMutex);
			currentlyLockedSongs.erase(find(
			  currentlyLockedSongs.begin(), currentlyLockedSongs.end(), song));
		}
	};

	const std::function<void(
	  std::pair<vectorIt<HighScore*>, vectorIt<HighScore*>>, ThreadData*)>
	  callback =
		[&songVectorPtrMutex, &currentlyLockedSongs](
		  std::pair<vectorIt<HighScore*>, vectorIt<HighScore*>> workload,
		  ThreadData* data) {
			const auto per_thread_calc = std::make_unique<Calc>();
			per_thread_calc->loadparams = PREFSMAN->m_bAlwaysLoadCalcParams;

			auto* pair =
			  static_cast<std::pair<int, LoadingWindow*>*>(data->data);
			const auto onePercent = pair->first;
			auto* ld = pair->second;
			auto scoreIndex = 0;
			auto lastUpdate = 0;
			for (auto it = workload.first; it != workload.second; ++it) {
				auto* hs = *it;
				if ((ld != nullptr) && scoreIndex % onePercent == 0) {
					data->_progress += scoreIndex - lastUpdate;
					lastUpdate = scoreIndex;
					data->setUpdated(true);
				}
				++scoreIndex;

				auto ck = hs->GetChartKey();
				auto* steps = SONGMAN->GetStepsByChartkey(ck);

				// this _should_ be impossible since ischartloaded() checks
				// are required on all charts before getting here but just
				// in case...
				if (steps == nullptr) {
					continue;
				}

				SongLock lk(currentlyLockedSongs,
							songVectorPtrMutex,
							reinterpret_cast<std::uintptr_t>(steps->m_pSong));

				const auto ssrpercent = hs->GetSSRNormPercent();
				const auto musicrate = hs->GetMusicRate();

				// ghasgh we need to decompress to get maxpoints
				auto* td = steps->GetTimingData();
				NoteData nd;

				// try to normalize judgments
				// this function handles skip logic if not necessary
				hs->NormalizeJudgments();

				// rescore wife2 to wife3 for eligible scores
				auto remarried = false;
				auto ndLoaded = false;
				auto ndInverted = false;
				if (hs->GetWifeVersion() != 3 && !hs->GetChordCohesion() &&
					hs->HasReplayData()) {
					steps->GetNoteData(nd);
					ndLoaded = true;
					if (hs->IsInverse() && td != nullptr) {
						NoteDataUtil::Inverse(nd, *td);
						ndInverted = true;
					}
					const auto maxpoints = nd.WifeTotalScoreCalc(td);
					if (maxpoints <= 0) {
						continue;
					}
					remarried =
					  hs->RescoreToWife3(static_cast<float>(maxpoints));
				}

				// don't waste time on <= 0%s or > 100%s
				const bool isMultiKey = steps->IsMultiKeyRatedStepsType();
				if (isMultiKey && hs->GetMultiKeyCalcVersion() == 0 &&
					hs->GetSSRCalcVersion() == GetCalcVersion()) {
					hs->ResetSkillsets();
					hs->SetSSRCalcVersion(0);
				}

				if (ssrpercent <= 0.f || ssrpercent > 1.f) {
					if (ssrpercent > 1.f) {
						hs->SetSSRNormPercent(0.f);
						hs->SetWifeScore(0.f);
						hs->SetGrade(Grade_Failed);
					}
					hs->ResetSkillsets();
					hs->ResetMultiKeySkillsets();
					hs->SetMultiKeyCalcVersion(
					  isMultiKey ? Steps::kMultiKeyCalcVersion : 0);
					continue;
				}

				const bool needStockCalc =
				  steps->IsRecalcValid() &&
				  (remarried || hs->GetSSRCalcVersion() != GetCalcVersion() ||
				   (hs->IsInverse() && hs->GetEtternaValid() &&
					hs->GetGrade() != Grade_Failed &&
					hs->GetSkillsetSSR(Skill_Overall) <= 0.f));
				const bool needMultiKeyCalc =
				  isMultiKey &&
				  (remarried ||
				   hs->GetMultiKeyCalcVersion() !=
					 Steps::kMultiKeyCalcVersion ||
				   (hs->IsInverse() && hs->GetEtternaValid() &&
					hs->GetGrade() != Grade_Failed && !hs->HasMultiKeySSRs()));
				if (!steps->IsRecalcValid()) {
					hs->ResetSkillsets();
					if (isMultiKey) {
						hs->SetSSRCalcVersion(GetCalcVersion());
					}
				}
				if (!needStockCalc && !needMultiKeyCalc) {
					continue;
				}

				if (needStockCalc) {
					const std::vector<NoteInfo>* serializednd_ptr = nullptr;
					std::vector<NoteInfo> serializednd_local;
					if (!hs->IsInverse() &&
						!steps->serializenotedatacache.empty()) {
						serializednd_ptr = &(steps->serializenotedatacache);
					} else {
						if (!ndLoaded) {
							steps->GetNoteData(nd);
							ndLoaded = true;
						}
						if (hs->IsInverse() && !ndInverted && td != nullptr) {
							NoteDataUtil::Inverse(nd, *td);
							ndInverted = true;
						}
						serializednd_local = nd.SerializeNoteData2(td);
						serializednd_ptr = &serializednd_local;
					}

					const auto& serializednd = *serializednd_ptr;
					const unsigned columnCount =
					  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).iNumTracks;
					const auto ssrVals = MinaSDCalc(serializednd,
													musicrate,
													ssrpercent,
													columnCount,
													per_thread_calc.get());
					FOREACH_ENUM(Skillset, ss)
					{
						hs->SetSkillsetSSR(ss, ssrVals[ss]);
					}
					hs->SetSSRCalcVersion(GetCalcVersion());
				}

				if (needMultiKeyCalc) {
					if (!hs->GetEtternaValid() ||
						hs->GetGrade() == Grade_Failed) {
						hs->ResetMultiKeySkillsets();
					} else {
						const auto mkVals =
						  ComputeMultiKeyScoreSSRs(steps,
												   musicrate,
												   ssrpercent,
												   hs->GetGrade(),
												   hs->IsInverse());
						if (mkVals.size() >= NUM_Skillset &&
							mkVals[Skill_Overall] > 0.f) {
							FOREACH_ENUM(Skillset, ss)
							{
								hs->SetMultiKeySkillsetSSR(ss, mkVals[ss]);
							}
						} else {
							hs->ResetMultiKeySkillsets();
						}
					}
					hs->SetMultiKeyCalcVersion(Steps::kMultiKeyCalcVersion);
				}

				// we only want to upload scores that have been rescored to
				// wife3, not generic calc changes, since the site runs its
				// own calc anyway
				if (remarried) {

					// DISABLED CUZ WE DONT REALLY NEED AND MANUAL CAN SUFFICE
					// SCOREMAN->rescores.emplace(hs);
				}

				td->UnsetEtaner();
				nd.UnsetNerv();
				nd.UnsetSerializedNoteData();
				steps->Compress();

				/* Some scores were being incorrectly marked as ccon despite
				 * chord cohesion being disabled. Re-determine chord cohesion
				 * status from notecount, this should be robust as every score
				 * up to this point should be a fully completed pass. This will
				 * also allow us to mark files with 0 chords as being nocc
				 * (since it doesn't apply to them). */
				const auto totalstepsnotes =
				  steps->GetRadarValues()[RadarCategory_Notes];
				auto totalscorenotes = 0;
				totalscorenotes += hs->GetTapNoteScore(TNS_W1);
				totalscorenotes += hs->GetTapNoteScore(TNS_W2);
				totalscorenotes += hs->GetTapNoteScore(TNS_W3);
				totalscorenotes += hs->GetTapNoteScore(TNS_W4);
				totalscorenotes += hs->GetTapNoteScore(TNS_W5);
				totalscorenotes += hs->GetTapNoteScore(TNS_Miss);

				if (totalstepsnotes == totalscorenotes) {
					// the set function isn't inverted
					// but the get function is, this
					// sets bnochordcohesion to 1
					hs->SetChordCohesion(1);
				}
			}
		};
	auto onUpdate = [ld](int progress) {
		if (ld != nullptr) {
			ld->SetProgress(progress);
		}
	};

	parallelExecution<HighScore*>(
	  scores,
	  onUpdate,
	  callback,
	  static_cast<void*>(new std::pair<int, LoadingWindow*>(onePercent, ld)));

	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetActiveProfileStore()) {
			std::vector<RatingByScoreKeyRecord> batch;
			batch.reserve(scores.size());
			for (const auto* hs : scores) {
				if (hs == nullptr || hs->GetScoreKey().empty()) {
					continue;
				}
				auto ratings = ProfileManager::BuildRatingsForHighScore(*hs);
				for (auto& r : ratings) {
					batch.push_back(RatingByScoreKeyRecord{ hs->GetScoreKey(),
															std::move(r) });
				}
			}
			if (!batch.empty()) {
				store->EnqueueUpsertRatingsBatch(std::move(batch));
			}
		}
	}
	InvalidatePackSummaryCache();

	SCOREMAN->scorestorecalc.clear();
	SCOREMAN->scorestorecalc.shrink_to_fit();
}

void
ScoreManager::RecalculateSSRs(const std::string& profileID)
{
	const auto& scores = SCOREMAN->GetAllProfileScores(profileID);

	mutex songVectorPtrMutex;
	std::vector<std::uintptr_t> currentlyLockedSongs;
	// This is meant to ensure mutual exclusion for a song
	class SongLock
	{
	  public:
		mutex& songVectorPtrMutex; // This mutex guards the vector
		std::vector<std::uintptr_t>&
		  currentlyLockedSongs; // Vector of currently locked songs
		std::uintptr_t song;	// The song for this lock
		SongLock(std::vector<std::uintptr_t>& vec, mutex& mut, std::uintptr_t k)
		  : songVectorPtrMutex(mut)
		  , currentlyLockedSongs(vec)
		  , song(k)
		{
			auto active = true;
			{
				lock_guard<mutex> lk(songVectorPtrMutex);
				active = find(currentlyLockedSongs.begin(),
							  currentlyLockedSongs.end(),
							  song) != currentlyLockedSongs.end();
				if (!active) {
					currentlyLockedSongs.push_back(song);
				}
			}
			while (active) {
				// TODO(Sam): Try to make this wake up from the destructor
				// (CondVar's maybe)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
				{
					lock_guard<mutex> lk(songVectorPtrMutex);
					active = find(currentlyLockedSongs.begin(),
								  currentlyLockedSongs.end(),
								  song) != currentlyLockedSongs.end();
					if (!active) {
						currentlyLockedSongs.push_back(song);
					}
				}
			}
		}
		~SongLock()
		{
			lock_guard<mutex> lk(songVectorPtrMutex);
			currentlyLockedSongs.erase(find(
			  currentlyLockedSongs.begin(), currentlyLockedSongs.end(), song));
		}
	};

	const std::function<void(
	  std::pair<vectorIt<HighScore*>, vectorIt<HighScore*>>, ThreadData*)>
	  callback =
		[&songVectorPtrMutex, &currentlyLockedSongs](
		  std::pair<vectorIt<HighScore*>, vectorIt<HighScore*>> workload,
		  ThreadData* data) {
			const auto per_thread_calc = std::make_unique<Calc>();
			per_thread_calc->loadparams = PREFSMAN->m_bAlwaysLoadCalcParams;

			auto scoreIndex = 0;
			for (auto it = workload.first; it != workload.second; ++it) {
				auto* hs = *it;
				++scoreIndex;

				auto ck = hs->GetChartKey();
				auto* steps = SONGMAN->GetStepsByChartkey(ck);

				// check for unloaded steps
				if (steps == nullptr) {
					continue;
				}

				const auto ssrpercent = hs->GetSSRNormPercent();
				const bool isMultiKey = steps->IsMultiKeyRatedStepsType();

				if (isMultiKey && hs->GetMultiKeyCalcVersion() == 0 &&
					hs->GetSSRCalcVersion() == GetCalcVersion()) {
					hs->ResetSkillsets();
					hs->SetSSRCalcVersion(0);
				}

				// don't waste time on <= 0%s
				if (ssrpercent <= 0.f || ssrpercent > 1.f) {
					hs->ResetSkillsets();
					hs->ResetMultiKeySkillsets();
					hs->SetMultiKeyCalcVersion(
					  isMultiKey ? Steps::kMultiKeyCalcVersion : 0);
					continue;
				}
				SongLock lk(currentlyLockedSongs,
							songVectorPtrMutex,
							reinterpret_cast<std::uintptr_t>(steps->m_pSong));

				const auto musicrate = hs->GetMusicRate();

				auto* td = steps->GetTimingData();
				NoteData nd;
				if (steps->IsRecalcValid()) {
					steps->GetNoteData(nd);
					if (hs->IsInverse() && td != nullptr) {
						NoteDataUtil::Inverse(nd, *td);
					}
					auto serializednd = nd.SerializeNoteData2(td);
					const unsigned columnCount =
					  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).iNumTracks;
					const auto ssrVals = MinaSDCalc(serializednd,
													musicrate,
													ssrpercent,
													columnCount,
													per_thread_calc.get());
					FOREACH_ENUM(Skillset, ss)
					{
						hs->SetSkillsetSSR(ss, ssrVals[ss]);
					}
					hs->SetSSRCalcVersion(GetCalcVersion());
				} else {
					hs->ResetSkillsets();
					if (isMultiKey) {
						hs->SetSSRCalcVersion(GetCalcVersion());
					}
				}

				if (isMultiKey) {
					if (!hs->GetEtternaValid() ||
						hs->GetGrade() == Grade_Failed) {
						hs->ResetMultiKeySkillsets();
					} else {
						const auto mkVals =
						  ComputeMultiKeyScoreSSRs(steps,
												   musicrate,
												   ssrpercent,
												   hs->GetGrade(),
												   hs->IsInverse());
						if (mkVals.size() >= NUM_Skillset &&
							mkVals[Skill_Overall] > 0.f) {
							FOREACH_ENUM(Skillset, ss)
							{
								hs->SetMultiKeySkillsetSSR(ss, mkVals[ss]);
							}
						} else {
							hs->ResetMultiKeySkillsets();
						}
					}
					hs->SetMultiKeyCalcVersion(Steps::kMultiKeyCalcVersion);
				}

				td->UnsetEtaner();
				nd.UnsetNerv();
				nd.UnsetSerializedNoteData();
				steps->Compress();
			}
		};

	parallelExecution<HighScore*>(scores, callback);

	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetProfileStore(profileID)) {
			std::vector<RatingByScoreKeyRecord> batch;
			batch.reserve(scores.size());
			for (const auto* hs : scores) {
				if (hs == nullptr || hs->GetScoreKey().empty()) {
					continue;
				}
				auto ratings = ProfileManager::BuildRatingsForHighScore(*hs);
				for (auto& r : ratings) {
					batch.push_back(RatingByScoreKeyRecord{ hs->GetScoreKey(),
															std::move(r) });
				}
			}
			if (!batch.empty()) {
				store->EnqueueUpsertRatingsBatch(std::move(batch));
			}
		}
	}
	InvalidatePackSummaryCache();
}

auto
ScoreManager::ComputeMultiKeyScoreSSRs(Steps* steps,
									   float musicrate,
									   float ssrpercent,
									   Grade grade,
									   bool isInverse) -> std::vector<float>
{
	if (steps == nullptr || !steps->IsMultiKeyRatedStepsType() ||
		grade == Grade_Failed || ssrpercent <= 0.0f) {
		return std::vector<float>(NUM_Skillset, 0.0f);
	}
	auto compute =
	  [](auto* s, float rate, float pct, bool inv) -> std::vector<float> {
		if (inv) {
			if constexpr (requires {
							  s->ComputeMultiKeySSRsForMods(
								rate, pct, std::string("Inverse"));
						  }) {
				return s->ComputeMultiKeySSRsForMods(
				  rate, pct, std::string("Inverse"));
			}
		}
		if (!s->HasMultiKeyCache()) {
			s->ComputeMultiKeyCache();
		}
		return s->ComputeMultiKeySSRs(rate, pct);
	};
	return compute(steps, musicrate, ssrpercent, isInverse);
}

void
ScoreManager::RefreshMultiKeySSRs(const std::string& profileID)
{
	auto profIt = AllProfileScores.find(profileID);
	if (profIt == AllProfileScores.end()) {
		return;
	}
	std::vector<const HighScore*> changedScores;
	for (auto* hs : profIt->second) {
		if (hs == nullptr) {
			continue;
		}
		auto* steps = SONGMAN->GetStepsByChartkey(hs->GetChartKey());
		if (steps == nullptr || !steps->IsMultiKeyRatedStepsType()) {
			continue;
		}
		const float ssrpercent = hs->GetSSRNormPercent();
		const bool eligible = hs->GetEtternaValid() && ssrpercent > 0.0f &&
							  ssrpercent <= 1.0f &&
							  hs->GetGrade() != Grade_Failed;
		const bool versionCurrent =
		  hs->GetMultiKeyCalcVersion() == Steps::kMultiKeyCalcVersion;
		const bool needsUpgradedInverse =
		  eligible && hs->IsInverse() && !hs->HasMultiKeySSRs() &&
		  m_attemptedInverseMultiKeyRefresh.count(hs->GetScoreKey()) == 0U;
		if (versionCurrent && !needsUpgradedInverse) {
			continue;
		}
		if (hs->GetMultiKeyCalcVersion() == 0 &&
			hs->GetSSRCalcVersion() == GetCalcVersion()) {
			hs->ResetSkillsets();
			hs->SetSSRCalcVersion(0);
		}
		if (!eligible) {
			hs->ResetMultiKeySkillsets();
			hs->SetMultiKeyCalcVersion(Steps::kMultiKeyCalcVersion);
			continue;
		}
		if (hs->IsInverse() && !hs->GetScoreKey().empty()) {
			m_attemptedInverseMultiKeyRefresh.insert(hs->GetScoreKey());
		}
		const auto ssrVals = ComputeMultiKeyScoreSSRs(steps,
													  hs->GetMusicRate(),
													  ssrpercent,
													  hs->GetGrade(),
													  hs->IsInverse());
		if (ssrVals.size() >= NUM_Skillset && ssrVals[Skill_Overall] > 0.0f) {
			FOREACH_ENUM(Skillset, ss)
			{
				hs->SetMultiKeySkillsetSSR(ss, ssrVals[ss]);
			}
		} else {
			hs->ResetMultiKeySkillsets();
		}
		hs->SetMultiKeyCalcVersion(Steps::kMultiKeyCalcVersion);
		changedScores.push_back(hs);
	}

	if (changedScores.empty()) {
		return;
	}

	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetProfileStore(profileID)) {
			std::vector<RatingByScoreKeyRecord> batch;
			batch.reserve(changedScores.size());
			for (const auto* hs : changedScores) {
				if (hs == nullptr || hs->GetScoreKey().empty() ||
					!hs->HasMultiKeySSRs()) {
					continue;
				}
				auto* steps = SONGMAN->GetStepsByChartkey(hs->GetChartKey());
				auto ratings =
				  ProfileManager::BuildRatingsForHighScore(*hs, steps);
				for (auto& r : ratings) {
					if (r.calcFamily != "minacalc") {
						batch.push_back(RatingByScoreKeyRecord{
						  hs->GetScoreKey(), std::move(r) });
					}
				}
			}
			if (!batch.empty()) {
				store->EnqueueUpsertRatingsBatch(std::move(batch));
			}
		}
	}
	InvalidatePackSummaryCache();
}

void
ScoreManager::UnInvalidateAllScores(const std::string& profileID)
{
	for (auto& i : pscores[profileID]) {
		for (const auto& s : i.second.GetAllScores()) {
			const bool wasInvalid = !s->GetEtternaValid();
			s->SetEtternaValid(true);
			if (wasInvalid && !s->HasMultiKeySSRs()) {
				s->SetMultiKeyCalcVersion(0);
				m_attemptedInverseMultiKeyRefresh.erase(s->GetScoreKey());
			}
		}
	}
}

void
ScoreManager::CalcPlayerRating(float& prating,
							   float* pskillsets,
							   const std::string& profileID)
{
	RefreshMultiKeySSRs(profileID);
	SetAllTopScores(profileID);

	std::vector<float> skillz;
	FOREACH_ENUM(Skillset, ss)
	{
		// skip overall ss
		if (ss == Skill_Overall) {
			continue;
		}

		std::vector<float> ssrs = SortTopSSRPtrs(ss, profileID, true);
		pskillsets[ss] =
		  aggregate_skill(ssrs, 0.1L, (float)1.05, 0.0, (float)10.24);
		CLAMP(pskillsets[ss], 0.F, 100.F);
		skillz.push_back(pskillsets[ss]);
	}

	// player overall by aggregation
	// prating = aggregate_skill(skillz, 0.1L, (float)1.125, 0.0, (float)10.24);
	// player overall by average
	prating = std::reduce(skillz.begin(), skillz.end()) /
			  static_cast<float>(skillz.size());
	pskillsets[Skill_Overall] = prating;

	// Compute and cache the 4K +Inv rating track independently of Standard.
	auto& invProfile = m_inverseProfileRatings[profileID];
	std::vector<float> invSkillz;
	FOREACH_ENUM(Skillset, ss)
	{
		if (ss == Skill_Overall) {
			continue;
		}
		std::vector<float> invSsrs = CollectInverse4KSSRs(ss, profileID);
		invProfile.m_fInversePlayerSkillsets[ss] =
		  invSsrs.empty()
			? 0.F
			: aggregate_skill(invSsrs, 0.1L, (float)1.05, 0.0, (float)10.24);
		CLAMP(invProfile.m_fInversePlayerSkillsets[ss], 0.F, 100.F);
		invSkillz.push_back(invProfile.m_fInversePlayerSkillsets[ss]);
	}
	invProfile.m_fInversePlayerRating =
	  invSkillz.empty() ? 0.F
						: (std::reduce(invSkillz.begin(), invSkillz.end()) /
						   static_cast<float>(invSkillz.size()));
	invProfile.m_fInversePlayerSkillsets[Skill_Overall] =
	  invProfile.m_fInversePlayerRating;
}

auto
ScoreManager::GetInversePlayerRating(const std::string& profileID) const
  -> float
{
	const auto it = m_inverseProfileRatings.find(profileID);
	return it != m_inverseProfileRatings.end()
			 ? it->second.m_fInversePlayerRating
			 : 0.F;
}

auto
ScoreManager::GetInversePlayerSkillsetRating(Skillset ss,
											 const std::string& profileID) const
  -> float
{
	if (ss < 0 || ss >= NUM_Skillset) {
		return 0.F;
	}
	const auto it = m_inverseProfileRatings.find(profileID);
	return it != m_inverseProfileRatings.end()
			 ? it->second.m_fInversePlayerSkillsets[ss]
			 : 0.F;
}

auto
ScoreManager::CollectInverse4KSSRs(Skillset ss, const std::string& profileID)
  -> std::vector<float>
{
	std::vector<float> o;
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first) ||
			Benchmark::IsBenchmarkChart(i.first)) {
			continue;
		}
		for (const auto& hs : i.second.GetAllInversePBPtrs()) {
			if (hs == nullptr || !hs->IsInverse())
				continue;
			if (hs->GetSSRCalcVersion() != GetCalcVersion())
				continue;
			if (!hs->GetEtternaValid())
				continue;
			if (static_cast<int>(hs->GetChordCohesion()) == 1)
				continue;
			if (hs->GetTopScore() == 0)
				continue;
			if (SONGMAN->GetStepsByChartkey(hs->GetChartKey())->m_StepsType !=
				StepsType_dance_single)
				continue;
			o.emplace_back(hs->GetSkillsetSSR(ss));
		}
	}
	sort(o.begin(), o.end());
	return o;
}

std::vector<float>
ScoreManager::SortTopSSRPtrs(Skillset ss,
							 const std::string& profileID,
							 bool getSSRs)
{
	std::vector<float> o;
	TopSSRs.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first)) {
			continue;
		}
		// Benchmark charts are practice drills whose ratings are not
		// comparable with songs; they stay out of the rating and the lists.
		if (Benchmark::IsBenchmarkChart(i.first)) {
			continue;
		}
		for (const auto& hs : i.second.GetAllPBPtrs()) {
			if (hs == nullptr || hs->IsInverse())
				continue;
			TopSSRs.emplace_back(hs);

			if (getSSRs) {
				if (hs->GetSSRCalcVersion() != GetCalcVersion())
					continue;
				if (!hs->GetEtternaValid())
					continue;
				if (static_cast<int>(hs->GetChordCohesion()) == 1)
					continue;
				if (hs->GetTopScore() == 0)
					continue;
				if (SONGMAN->GetStepsByChartkey(hs->GetChartKey())
					  ->m_StepsType != StepsType_dance_single)
					continue;
				o.emplace_back(hs->GetSkillsetSSR(ss));
			}
		}
	}

	auto ssrcomp = [&ss](HighScore* a, HighScore* b) {
		const float av = a->HasMultiKeySSRs() ? a->GetMultiKeySkillsetSSR(ss)
											  : a->GetSkillsetSSR(ss);
		const float bv = b->HasMultiKeySSRs() ? b->GetMultiKeySkillsetSSR(ss)
											  : b->GetSkillsetSSR(ss);
		return av > bv;
	};

	sort(TopSSRs.begin(), TopSSRs.end(), ssrcomp);
	if (getSSRs)
		sort(o.begin(), o.end());
	return o;
}

std::map<DateTime, std::vector<float>>
ScoreManager::GetPlayerRatingOverTime(const std::string& profileID)
{
	// returns DateTimes mapped to skillset ratings
	std::map<DateTime, std::vector<float>> ssrsByDate;

	SortTopSSRPtrsForGame(Skill_Overall, profileID);
	std::vector<HighScore*> scoresByDate = TopSSRsForGame;
	auto datecomp = [](HighScore* a, HighScore* b) {
		return a->GetDateTime() > b->GetDateTime();
	};
	sort(scoresByDate.begin(), scoresByDate.end(), datecomp);
	std::vector<DateTime> dates;
	std::set<DateTime> dates_used;
	for (auto& s : scoresByDate) {
		auto d = s->GetDateTime();
		d.StripTime();
		if (dates_used.count(d) == 0u) {
			dates_used.insert(d);
			dates.push_back(d);
		}
	}
	auto sortdates = [](DateTime a, DateTime b) { return a < b; };
	sort(dates.begin(), dates.end(), sortdates);

	const std::function<void(std::pair<vectorIt<DateTime>, vectorIt<DateTime>>,
							 ThreadData*)>
	  callback = [&ssrsByDate, &scoresByDate](
				   std::pair<vectorIt<DateTime>, vectorIt<DateTime>> workload,
				   ThreadData* data) {
		  for (auto it = workload.first; it != workload.second; it++) {
			  auto date = *it;

			  // ssrsInUse[x] = <all ssrs for this skillset>
			  std::vector<std::vector<float>> ssrsInUse;
			  ssrsInUse.resize(NUM_Skillset);
			  for (auto& s : scoresByDate) {
				  if (s->GetDateTime() <= date) {
					  FOREACH_ENUM(Skillset, ss)
					  {
						  ssrsInUse[ss].push_back(
							s->HasMultiKeySSRs() ? s->GetMultiKeySkillsetSSR(ss)
												 : s->GetSkillsetSSR(ss));
					  }
				  }
			  }

			  std::vector<float> skillz;
			  skillz.resize(NUM_Skillset);
			  FOREACH_ENUM(Skillset, ss)
			  {
				  // skip overall ss
				  if (ss == Skill_Overall) {
					  continue;
				  }

				  std::vector<float> ssrs = ssrsInUse[ss];
				  skillz[ss] =
					aggregate_skill(ssrs, 0.1L, (float)1.05, 0.0, (float)10.24);
				  CLAMP(skillz[ss], 0.F, 100.F);
			  }
			  // player overall by aggregation
			  // skillz[Skill_Overall] =
			  // aggregate_skill(skillz, 0.1L, (float)1.125, 0.0, (float)10.24);
			  // player overall by average
			  skillz[Skill_Overall] =
				std::reduce(skillz.begin(), skillz.end()) /
				static_cast<float>(NUM_Skillset - 1);

			  ssrsByDate.emplace(date, skillz);
		  }
	  };
	parallelExecution<DateTime>(dates, callback);
	return ssrsByDate;
}

void
ScoreManager::SortTopSSRPtrsForGame(Skillset ss,
									const std::string& profileID,
									bool isInverse)
{
	TopSSRsForGame.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first) ||
			!SONGMAN->GetStepsByChartkey(i.first)->IsPlayableForCurrentGame()) {
			continue;
		}
		// Benchmark charts are practice drills whose ratings are not
		// comparable with songs; they stay out of the rating and the lists.
		if (Benchmark::IsBenchmarkChart(i.first)) {
			continue;
		}
		const auto pbPtrs =
		  isInverse ? i.second.GetAllInversePBPtrs() : i.second.GetAllPBPtrs();
		for (const auto& hs : pbPtrs) {
			if (hs != nullptr && hs->IsInverse() == isInverse) {
				TopSSRsForGame.emplace_back(hs);
			}
		}
	}

	auto ssrcomp = [&ss](HighScore* a, HighScore* b) {
		const float av = a->HasMultiKeySSRs() ? a->GetMultiKeySkillsetSSR(ss)
											  : a->GetSkillsetSSR(ss);
		const float bv = b->HasMultiKeySSRs() ? b->GetMultiKeySkillsetSSR(ss)
											  : b->GetSkillsetSSR(ss);
		return av > bv;
	};

	sort(TopSSRsForGame.begin(), TopSSRsForGame.end(), ssrcomp);
}

void
ScoreManager::SortTopSSRPtrsByPercent(const std::string& profileID)
{
	TopSSRs.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first) ||
			!SONGMAN->GetStepsByChartkey(i.first)->IsPlayableForCurrentGame()) {
			continue;
		}
		// Benchmark charts are practice drills whose ratings are not
		// comparable with songs; they stay out of the rating and the lists.
		if (Benchmark::IsBenchmarkChart(i.first)) {
			continue;
		}
		for (const auto& hs : i.second.GetAllPBPtrs()) {
			if (hs == nullptr || hs->IsInverse())
				continue;
			TopSSRs.emplace_back(hs);
		}
	}

	auto percentcomp = [](HighScore* a, HighScore* b) {
		return (a->GetSSRNormPercent() > b->GetSSRNormPercent());
	};

	sort(TopSSRs.begin(), TopSSRs.end(), percentcomp);
}

void
ScoreManager::SortTopSSRPtrsByPercentForGame(const std::string& profileID)
{
	TopSSRsForGame.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first) ||
			!SONGMAN->GetStepsByChartkey(i.first)->IsPlayableForCurrentGame()) {
			continue;
		}
		// Benchmark charts are practice drills whose ratings are not
		// comparable with songs; they stay out of the rating and the lists.
		if (Benchmark::IsBenchmarkChart(i.first)) {
			continue;
		}
		for (const auto& hs : i.second.GetAllPBPtrs()) {
			TopSSRsForGame.emplace_back(hs);
		}
	}

	auto percentcomp = [](HighScore* a, HighScore* b) {
		return (a->GetSSRNormPercent() > b->GetSSRNormPercent());
	};

	sort(TopSSRsForGame.begin(), TopSSRsForGame.end(), percentcomp);
}

auto
ScoreManager::GetTopSSRHighScore(unsigned int rank, int ss) -> HighScore*
{
	if (ss >= 0 && ss < NUM_Skillset && rank < TopSSRs.size()) {
		return TopSSRs[rank];
	}

	return nullptr;
}

auto
ScoreManager::GetTopSSRHighScoreForGame(unsigned int rank, int ss) -> HighScore*
{
	if (ss >= 0 && ss < NUM_Skillset && rank < TopSSRsForGame.size()) {
		return TopSSRsForGame[rank];
	}

	return nullptr;
}

void
ScoreManager::SortRecentScores(const std::string& profileID)
{
	TopSSRs.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first)) {
			continue;
		}
		for (const auto& hs : i.second.GetAllScores()) {
			TopSSRs.emplace_back(hs);
		}
	}

	auto datecomp = [](HighScore* a, HighScore* b) {
		return (a->GetDateTime() > b->GetDateTime());
	};

	sort(TopSSRs.begin(), TopSSRs.end(), datecomp);
}

void
ScoreManager::SortRecentScoresForGame(const std::string& profileID)
{
	TopSSRsForGame.clear();
	for (auto& i : pscores[profileID]) {
		if (!SONGMAN->IsChartLoaded(i.first) ||
			!SONGMAN->GetStepsByChartkey(i.first)->IsPlayableForCurrentGame()) {
			continue;
		}
		for (const auto& hs : i.second.GetAllScores()) {
			TopSSRsForGame.emplace_back(hs);
		}
	}

	auto datecomp = [](HighScore* a, HighScore* b) {
		return (a->GetDateTime() > b->GetDateTime());
	};

	sort(TopSSRsForGame.begin(), TopSSRsForGame.end(), datecomp);
}

auto
ScoreManager::GetRecentScore(const int rank) -> HighScore*
{
	if (rank >= 0 && rank < static_cast<int>(TopSSRs.size())) {
		return TopSSRs[rank];
	}

	return nullptr;
}

auto
ScoreManager::GetRecentScoreForGame(const int rank) -> HighScore*
{
	if (rank >= 0 && rank < static_cast<int>(TopSSRsForGame.size())) {
		return TopSSRsForGame[rank];
	}

	return nullptr;
}

void
ScoreManager::ImportScore(const HighScore& hs_, const std::string& profileID)
{
	auto hs = hs_;
	RegisterScoreInProfile(pscores[profileID][hs.GetChartKey()].AddScore(hs),
						   profileID);
	InvalidatePackSummaryCache();
}

void
ScoreManager::RegisterScoreInProfile(HighScore* hs_,
									 const std::string& profileID)
{
	AllProfileScores[profileID].emplace_back(hs_);
}

std::vector<Skillset>
ScoreManager::GetTopPlayedSkillsets(const std::string& profileID)
{
	std::vector<Skillset> output;
	auto playcounts = GetPlaycountPerSkillset(profileID);
	std::vector<std::pair<Skillset, int>> sortedcounts;
	for (size_t i = 0; i < playcounts.size(); i++) {
		// i+1 because skipping Overall which should be 0
		sortedcounts.emplace_back(static_cast<Skillset>(i + 1), playcounts[i]);
	}
	std::sort(sortedcounts.begin(),
			  sortedcounts.end(),
			  [](auto& a, auto& b) -> bool { return a.second > b.second; });
	for (auto& x : sortedcounts) {
		output.push_back(x.first);
	}
	return output;
}

std::vector<int>
ScoreManager::GetPlaycountPerSkillset(const std::string& profileID)
{
	std::vector<int> counts;
	counts.resize(NUM_Skillset);

	// get relevant msd for each score and count the highest relevant
	for (auto& s : AllProfileScores[profileID]) {
		auto* c = SONGMAN->GetStepsByChartkey(s->GetChartKey());
		if (c == nullptr)
			continue;

		auto ss = c->SortSkillsetsAtRate(s->GetMusicRate(), false);
		counts[ss[0].first]++;
	}
	return counts;
}

// Write scores to xml
auto
ScoresAtRate::CreateNode(const int& rate) const -> XNode*
{
	auto* o = new XNode("ScoresAt");
	auto saved = 0;

	// prune out sufficiently low scores
	for (const auto& i : scores) {
		if (i.second.GetWifeScore() > SCOREMAN->minpercent) {
			o->AppendChild(i.second.CreateEttNode());
			saved++;
		}
	}

	if (o->ChildrenEmpty()) {
		return o;
	}

	const auto rs = ssprintf("%.3f", static_cast<float>(rate) / 10000.F);
	const HighScore* xmlPB = PBptr != nullptr ? PBptr : invPBptr;
	const HighScore* xmlNoccPB = PBptr != nullptr ? noccPBptr : invNoccPBptr;
	const Grade xmlBestGrade =
	  bestGrade != Grade_Invalid ? bestGrade : invBestGrade;
	if (xmlPB != nullptr) {
		o->AppendAttr("PBKey", xmlPB->GetScoreKey());
		if (xmlNoccPB != nullptr &&
			xmlPB->GetScoreKey() != xmlNoccPB->GetScoreKey()) {
			o->AppendAttr("noccPBKey", xmlNoccPB->GetScoreKey());
		}
	}

	o->AppendAttr("BestGrade", GradeToString(xmlBestGrade));
	o->AppendAttr("Rate", rs);

	return o;
}

auto
ScoresForChart::CreateNode(const std::string& ck) const -> XNode*
{
	auto loot = ch;
	loot.FromKey(ck); // needs to be here (or somewhere along the line,
					  // maybe not exactly here) -mina
	auto* o = loot.CreateNode(false);

	for (const auto& i : ScoresByRate) {
		auto* const node = i.second.CreateNode(i.first);
		if (!node->ChildrenEmpty()) {
			o->AppendChild(node);
		} else {
			delete node;
		}
	}
	return o;
}

auto
ScoreManager::CreateNode(const std::string& profileID) const -> XNode*
{
	auto* o = new XNode("PlayerScores");
	for (const auto& ch : pscores.find(profileID)->second) {
		auto* const node = ch.second.CreateNode(ch.first);
		if (!node->ChildrenEmpty()) {
			o->AppendChild(node);
		} else {
			delete node;
		}
	}

	return o;
}

// Read scores from xml
void
ScoresAtRate::LoadFromNode(const XNode* node,
						   const std::string& ck,
						   const float& rate,
						   const std::string& profileID)
{
	std::string sk;
	FOREACH_CONST_Child(node, p)
	{
		const auto success = p->GetAttrValue("Key", sk);
		if (!success) {
			Locator::getLogger()->fatal(
			  "MISSING SCOREKEY FOR CHARTKEY {} ON RATE {} THIS IS VERY BAD",
			  ck,
			  rate);
		}

		// Fill in stuff for the highscores
		auto& hs = scores[sk];
		hs.SetChartKey(ck);
		hs.SetScoreKey(sk);
		hs.SetMusicRate(rate);
		hs.LoadFromEttNode(p);

		const auto negbpmrecalc =
		  !hs.GetEtternaValid() && hs.GetGrade() == Grade_Failed &&
		  SONGMAN->IsChartLoaded(ck) &&
		  SONGMAN->GetStepsByChartkey(ck)->GetTimingData()->HasWarps() &&
		  GetGradeFromPercent(hs.GetSSRNormPercent()) <= Grade_Tier12;
		if (negbpmrecalc) {
			// the point is to rescore formerly-invalidated negbpm files
			// which were force-failed and force-invalidated
			hs.SetGrade(GetGradeFromPercent(hs.GetSSRNormPercent()));
			hs.SetEtternaValid(1);
			hs.SetWifeVersion(0);
			Locator::getLogger()->info("Identified negbpm score to revalidate "
									   "- CK {} SK {} - SSR% {:.4f}",
									   ck,
									   sk,
									   hs.GetSSRNormPercent());
		}

		// Retroactively upgrade saved Inverse scores whose only invalidating
		// modifier was Inverse so they enter the +Inv rating track.
		bool upgradedInverse = false;
		if (hs.IsInverse() && !hs.GetEtternaValid()) {
			PlayerOptions po;
			po.Init();
			po.SetForReplay(true);
			po.FromString(hs.GetModifiers());
			bool disallowed = po.ContainsTransformOrTurn() || po.m_bPractice ||
							  hs.GetGrade() == Grade_Failed ||
							  hs.GetWifeScore() < 0.1F;
			if (!disallowed) {
				const auto* loadedStepsForMod =
				  (SONGMAN != nullptr && SONGMAN->IsChartLoaded(ck))
					? SONGMAN->GetStepsByChartkey(ck)
					: nullptr;
				if (loadedStepsForMod != nullptr) {
					const auto& rv = loadedStepsForMod->GetRadarValues();
					if (po.m_bTransforms[PlayerOptions::TRANSFORM_NOMINES] &&
						rv[RadarCategory_Mines] > 0) {
						disallowed = true;
					}
					if ((po.m_bTransforms[PlayerOptions::TRANSFORM_NOHOLDS] ||
						 po.m_bTransforms[PlayerOptions::TRANSFORM_NOROLLS]) &&
						(rv[RadarCategory_Holds] > 0 ||
						 rv[RadarCategory_Rolls] > 0)) {
						disallowed = true;
					}
				} else if (po.m_bTransforms[PlayerOptions::TRANSFORM_NOMINES] ||
						   po.m_bTransforms[PlayerOptions::TRANSFORM_NOHOLDS] ||
						   po.m_bTransforms[PlayerOptions::TRANSFORM_NOROLLS]) {
					disallowed = true;
				}
			}
			int totalTaps = 0;
			for (int tns = TNS_Miss; tns < NUM_TapNoteScore; ++tns) {
				totalTaps += hs.GetTapNoteScore(static_cast<TapNoteScore>(tns));
			}
			if (totalTaps > 0 && totalTaps < 200 && totalTaps != 4) {
				disallowed = true;
			}
			if (!disallowed) {
				hs.SetEtternaValid(true);
				if (!hs.HasMultiKeySSRs()) {
					hs.SetMultiKeyCalcVersion(0);
				}
				upgradedInverse = true;
			}
		}

		// Partition PBs and best grades between Standard and Inverse variants.
		const bool isInv = hs.IsInverse();
		HighScore*& targetPB = isInv ? invPBptr : PBptr;
		Grade& targetBestGrade = isInv ? invBestGrade : bestGrade;
		float& targetBestWife = isInv ? invBestWifeScore : bestWifeScore;
		if (targetPB == nullptr ||
			targetPB->GetSSRNormPercent() < hs.GetSSRNormPercent()) {
			targetPB = &scores.find(sk)->second;
		}

		HandleNoCCPB(hs);

		targetBestGrade = std::min(hs.GetWifeGrade(), targetBestGrade);
		if (hs.GetWifeGrade() != Grade_Failed) {
			targetBestWife =
			  PREFSMAN->m_bSortBySSRNorm
				? std::max(hs.GetSSRNormPercent(), targetBestWife)
				: std::max(hs.GetWifeScore(), targetBestWife);
		}

		// Very awkward, need to figure this out better so there isn't
		// unnecessary redundancy between loading and adding
		SCOREMAN->RegisterScore(&scores.find(sk)->second);
		SCOREMAN->AddToKeyedIndex(&scores.find(sk)->second);
		SCOREMAN->RegisterScoreInProfile(&scores.find(sk)->second, profileID);

		/*  technically there is one scenario in which we can rescore to a
		 * new wifeversion but not need to recalculate the ssr, which is if
		 * the rescored wife% is identical to the previous one, this is
		 * unlikely enough that we can just run them in the same loop. we
		 * also must rescore all scores rather than just pbs because top
		 * score rankings may in fact shift post-rescore, this will be taken
		 * care of by calcplayerrating which will be called after
		 * recalculatessrs */

		const auto oldcalc = hs.GetSSRCalcVersion() != GetCalcVersion();
		const auto* loadedSteps = SONGMAN->IsChartLoaded(ck)
									? SONGMAN->GetStepsByChartkey(ck)
									: nullptr;
		const auto needsMultiKeyCleanup =
		  loadedSteps != nullptr && loadedSteps->IsMultiKeyRatedStepsType() &&
		  hs.GetMultiKeyCalcVersion() == 0 &&
		  hs.GetSSRCalcVersion() == GetCalcVersion();
		const auto needsMultiKeyCalc =
		  loadedSteps != nullptr && loadedSteps->IsMultiKeyRatedStepsType() &&
		  hs.GetGrade() != Grade_Failed && hs.GetEtternaValid() &&
		  (hs.GetMultiKeyCalcVersion() != Steps::kMultiKeyCalcVersion ||
		   (hs.IsInverse() && !hs.HasMultiKeySSRs()));
		// don't include cc check here, we want cc scores to filter into the
		// recalc, just not the rescore
		const auto getremarried =
		  hs.GetWifeVersion() != 3 && hs.HasReplayData();

		// check to see if a file does not have normalized judgments
		// this will pile up but only for cases of large amounts of scores
		// missing replay data
		const auto notnormalized =
		  hs.IsEmptyNormalized() &&
		  (hs.HasReplayData() || hs.GetJudgeScale() == 1.F);

		// oops (adding this to the recalc list will reset the score to 0)
		const auto broke =
		  hs.GetSSRNormPercent() > 1.F || hs.GetWifeScore() > 1.F;

		// for debugging replay stuff. probably never uncomment this.
		/*
		if (SONGMAN->IsChartLoaded(ck) && hs.HasReplayData()) {
			if (hs.GetWifeGrade() != Grade_Failed) {
				hs.GetReplay()->VerifyInputDataAndReplayData();
				hs.GetReplay()->VerifyGeneratedInputDataMatchesReplayData();
			}
		}
		*/

		/* technically we don't need to have charts loaded to rescore to
		 * wife3, however trying to do this might be quite a bit of work (it
		 * would require making a new lambda loop) and while it would be
		 * nice to have at some point it's not worth it just at this moment,
		 * and while it sort of makes sense from a user convenience aspect
		 * to allow this, it definitely does not make sense from a clarity
		 * or consistency perspective */
		if ((oldcalc || getremarried || notnormalized || broke ||
			 negbpmrecalc || upgradedInverse || needsMultiKeyCleanup ||
			 needsMultiKeyCalc) &&
			SONGMAN->IsChartLoaded(ck)) {
			SCOREMAN->scorestorecalc.emplace_back(&hs);
		}
	}
}

void
ScoresForChart::LoadFromNode(const XNode* node,
							 const std::string& ck,
							 const std::string& profileID)
{
	std::string rs;

	if (node->GetName() == "Chart") {
		ch.LoadFromNode(node);
	}

	if (node->GetName() == "ChartScores") {
		node->GetAttrValue("Key", rs);
		ch.key = rs;
		node->GetAttrValue("Song", ch.lastsong);
		node->GetAttrValue("Pack", ch.lastpack);
	}

	FOREACH_CONST_Child(node, p)
	{
		ASSERT(p->GetName() == "ScoresAt");
		p->GetAttrValue("Rate", rs);
		auto rate = 10 * StringToInt(rs.substr(0, 1) + rs.substr(2, 4));
		ScoresByRate[rate].LoadFromNode(p, ck, KeyToRate(rate), profileID);
		bestGrade = std::min(ScoresByRate[rate].bestGrade, bestGrade);

		bestWifeScore =
		  std::max(ScoresByRate[rate].bestWifeScore, bestWifeScore);
		invBestGrade = std::min(ScoresByRate[rate].invBestGrade, invBestGrade);
		invBestWifeScore =
		  std::max(ScoresByRate[rate].invBestWifeScore, invBestWifeScore);
	}
}

void
ScoreManager::LoadFromNode(const XNode* node, const std::string& profileID)
{
	FOREACH_CONST_Child(node, p)
	{
		// ASSERT(p->GetName() == "Chart");
		std::string tmp;
		p->GetAttrValue("Key", tmp);
		const auto ck = tmp;
		pscores[profileID][ck].LoadFromNode(p, ck, profileID);
	}
	InvalidatePackSummaryCache();
}

auto
ScoresForChart::GetScoresAtRate(const int& rate) -> ScoresAtRate*
{
	auto it = ScoresByRate.find(rate);
	if (it != ScoresByRate.end()) {
		return &it->second;
	}
	return nullptr;
}

auto
ScoreManager::GetScoresForChart(const std::string& ck,
								const std::string& profileID) -> ScoresForChart*
{
	auto it = (pscores[profileID]).find(ck);
	if (it != (pscores[profileID]).end()) {
		return &it->second;
	}
	return nullptr;
}

auto
ScoreManager::EvaluateScoreRuleset(HighScore* hs,
								   const RulesetEngine::RulesetSpec& spec,
								   Steps* steps) const
  -> RulesetEngine::EvaluationResult
{
	if (hs == nullptr) {
		RulesetEngine::EvaluationResult invalid;
		invalid.valid = false;
		invalid.metadata = RulesetEngine::DescribeRuleset(spec, -1.0);
		return invalid;
	}
	const std::string rulesetId = ProfileManager::FormatRulesetId(spec);
	const double keyGlobalOffset =
	  (hs->replay != nullptr && hs->replay->GetReplayType() == ReplayType_Input)
		? static_cast<double>(hs->replay->GetGlobalOffset())
		: (PREFSMAN != nullptr
			 ? static_cast<double>(PREFSMAN->m_fGlobalOffsetSeconds.Get())
			 : 0.0);
	const int64_t globalOffsetUs =
	  std::isfinite(keyGlobalOffset)
		? static_cast<int64_t>(std::llround(keyGlobalOffset * 1000000.0))
		: 0;
	const bool canCache = !hs->GetScoreKey().empty();
	RulesetEvalCacheKey cacheKey;
	if (canCache) {
		cacheKey =
		  RulesetEvalCacheKey{ hs->GetScoreKey(), rulesetId, globalOffsetUs };
		auto cacheIt = m_rulesetEvalCache.find(cacheKey);
		if (cacheIt != m_rulesetEvalCache.end()) {
			m_rulesetEvalCacheOrder.splice(m_rulesetEvalCacheOrder.begin(),
										   m_rulesetEvalCacheOrder,
										   cacheIt->second.second);
			return cacheIt->second.first;
		}
	}
	auto storeCache = [&](const RulesetEngine::EvaluationResult& evalResult) {
		if (!canCache || (!evalResult.valid && steps == nullptr)) {
			return;
		}
		auto existing = m_rulesetEvalCache.find(cacheKey);
		if (existing != m_rulesetEvalCache.end()) {
			existing->second.first = evalResult;
			m_rulesetEvalCacheOrder.splice(m_rulesetEvalCacheOrder.begin(),
										   m_rulesetEvalCacheOrder,
										   existing->second.second);
			return;
		}
		if (m_rulesetEvalCache.size() >= kRulesetEvalCacheCapacity &&
			!m_rulesetEvalCacheOrder.empty()) {
			m_rulesetEvalCache.erase(m_rulesetEvalCacheOrder.back());
			m_rulesetEvalCacheOrder.pop_back();
		}
		m_rulesetEvalCacheOrder.push_front(cacheKey);
		m_rulesetEvalCache.emplace(
		  cacheKey,
		  std::make_pair(evalResult, m_rulesetEvalCacheOrder.begin()));
	};
	if (steps == nullptr && SONGMAN != nullptr) {
		steps = SONGMAN->GetStepsByChartkey(hs->GetChartKey());
	}
	double chartOd = -1.0;
	if (steps != nullptr) {
		if (steps->GetOsuOD() < 0.0f) {
			steps->EnsureOsuODFromFile();
		}
		chartOd = static_cast<double>(steps->GetOsuOD());
	}
	double musicRate = static_cast<double>(hs->GetMusicRate());
	if (musicRate <= 0.0) {
		musicRate = 1.0;
	}

	const bool hadLoadedReplay =
	  (hs->replay != nullptr &&
	   hs->replay->GetReplayType() != ReplayType_Invalid);
	auto unloadIfNeeded = [&]() {
		if (!hadLoadedReplay) {
			hs->UnloadReplayData();
		}
	};

	RulesetEngine::EvaluationResult result;
	result.valid = false;
	result.metadata = RulesetEngine::DescribeRuleset(spec, chartOd);

	const double hsScale = static_cast<double>(hs->GetJudgeScale());
	const bool nativeJ4 =
	  !std::isfinite(hsScale) || hsScale <= 0.0 ||
	  std::fabs(hsScale - RulesetEngine::Wife3TimingScale(4)) <= 0.005;
	ProfileStore* activeStore =
	  (PROFILEMAN != nullptr && (rulesetId != "wife3:j4" || !nativeJ4))
		? PROFILEMAN->GetActiveProfileStore()
		: nullptr;

	Replay* replay = hs->GetReplay();
	if (replay != nullptr) {
		if (replay->GetReplayType() == ReplayType_Invalid) {
			replay->LoadReplayData();
		}
		const auto& inputData = replay->GetInputDataVector();
		if (!inputData.empty() && steps != nullptr) {
			TimingData* td = steps->GetTimingData();
			if (td != nullptr) {
				NoteData nd = steps->GetNoteData();
				const Style* style =
				  GAMEMAN != nullptr
					? GAMEMAN->GetStyleForStepsType(steps->m_StepsType)
					: nullptr;
				if (style != nullptr) {
					NoteData ndo;
					style->GetTransformedNoteDataForStyle(PLAYER_1, nd, ndo);
					nd = ndo;
					PlayerOptions po;
					po.Init();
					po.SetForReplay(true);
					po.FromString(hs->GetModifiers());
					const int seed = hs->GetStageSeed();
					const int savedSeed =
					  GAMESTATE != nullptr ? GAMESTATE->m_iStageSeed : 0;
					if (seed == 0) {
						po.m_bTurns[PlayerOptions::TURN_SHUFFLE] = false;
						po.m_bTurns[PlayerOptions::TURN_SOFT_SHUFFLE] = false;
						po.m_bTurns[PlayerOptions::TURN_SUPER_SHUFFLE] = false;
						po.m_bTurns[PlayerOptions::TURN_HRAN_SHUFFLE] = false;
					} else if (GAMESTATE != nullptr) {
						GAMESTATE->m_iStageSeed = seed;
					}
					NoteDataUtil::TransformNoteData(
					  nd, *td, po, style->m_StepsType);
					if (GAMESTATE != nullptr) {
						GAMESTATE->m_iStageSeed = savedSeed;
					}
				}
				const auto notes = GameState::ExtractRulesetNotesForReplay(
				  nd,
				  td,
				  musicRate,
				  static_cast<double>(replay->GetSongOffset()),
				  static_cast<double>(replay->GetGlobalOffset()));
				std::vector<RulesetEngine::InputSample> samples;
				samples.reserve(inputData.size());
				for (const auto& ev : inputData) {
					if (ev.column < 0) {
						continue;
					}
					samples.push_back(RulesetEngine::InputSample{
					  ev.column,
					  static_cast<double>(ev.songPositionSeconds),
					  ev.is_press });
				}
				result = RulesetEngine::EvaluateReplay(
				  notes, samples, musicRate, chartOd, spec);
				if (result.valid && activeStore != nullptr &&
					!hs->GetScoreKey().empty()) {
					activeStore->EnqueueUpsertEvaluation(
					  hs->GetScoreKey(),
					  ProfileManager::BuildEvaluationFromRulesetResult(
						result,
						spec,
						"input_data",
						hs->GetWifeGrade() == Grade_Failed));
				}
				storeCache(result);
				unloadIfNeeded();
				return result;
			}
		}

		if (replay->GetOffsetVector().empty()) {
			replay->GeneratePrimitiveVectors();
		}
		const auto& rawOffsets = replay->GetOffsetVector();
		if (!rawOffsets.empty()) {
			const auto& noteTypes = replay->GetTapNoteTypeVector();
			const bool hasTypes = (noteTypes.size() == rawOffsets.size());
			std::vector<double> offsets;
			offsets.reserve(rawOffsets.size());
			for (size_t i = 0; i < rawOffsets.size(); ++i) {
				if (hasTypes && noteTypes[i] == TapNoteType_Mine) {
					continue;
				}
				offsets.push_back(static_cast<double>(rawOffsets[i]));
			}
			const int32_t holdsDropped = hs->GetHoldNoteScore(HNS_LetGo) +
										 hs->GetHoldNoteScore(HNS_Missed);
			const int32_t holdsHeld = hs->GetHoldNoteScore(HNS_Held);
			const int32_t minesHit = hs->GetTapNoteScore(TNS_HitMine);
			result = RulesetEngine::EvaluateTapOffsetsFallback(offsets,
															   holdsDropped,
															   holdsHeld,
															   minesHit,
															   musicRate,
															   chartOd,
															   spec);
			if (result.valid && activeStore != nullptr &&
				!hs->GetScoreKey().empty()) {
				activeStore->EnqueueUpsertEvaluation(
				  hs->GetScoreKey(),
				  ProfileManager::BuildEvaluationFromRulesetResult(
					result,
					spec,
					"tap_offsets",
					hs->GetWifeGrade() == Grade_Failed));
			}
		}
	}

	if (!result.valid && activeStore != nullptr && !hs->GetScoreKey().empty() &&
		(!spec.auto_od || chartOd >= 0.0)) {
		if (const auto cached = activeStore->QueryCachedEvaluation(
			  hs->GetScoreKey(), rulesetId)) {
			result.valid = true;
			result.source = cached->source;
			result.has_timed_ln =
			  (cached->source == "input_data" || cached->source == "live");
			result.accuracy = cached->accuracy * 100.0;
			result.grade = cached->grade;
			result.counts = { cached->tW1, cached->tW2, cached->tW3,
							  cached->tW4, cached->tW5, cached->tMiss };
			result.hold_drops = cached->hLetGo;
			result.mines_hit = cached->minesHit;
			result.max_combo = cached->maxCombo;
			result.combo_breaks = cached->comboBreaks;
			result.mean_ms = cached->meanMs.value_or(0.0);
			result.sd_ms = cached->sdMs.value_or(0.0);
		}
	}

	storeCache(result);
	unloadIfNeeded();
	return result;
}

#include "Etterna/Models/Lua/LuaBinding.h"
#include <unordered_set>

namespace {

auto
LampRank(const std::string& lamp) -> int
{
	if (lamp == "pfc") {
		return 5;
	}
	if (lamp == "fc") {
		return 4;
	}
	if (lamp == "sdcb") {
		return 3;
	}
	if (lamp == "clear") {
		return 2;
	}
	if (lamp == "fail") {
		return 1;
	}
	return 0;
}

auto
ResolveStepsSrAtRate(const Steps* steps, float rate) -> double
{
	if (steps == nullptr) {
		return 0.0;
	}
	if (steps->IsMultiKeyRatedStepsType()) {
		if (steps->HasMultiKeyCache()) {
			return static_cast<double>(
			  steps->InterpolateMultiKeyRatings(rate).overall);
		}
		return 0.0;
	}
	return static_cast<double>(steps->GetMSD(rate, Skill_Overall));
}

void
PushPackSummaryEntry(lua_State* L, const ScoreManager::PackSummaryEntry& e)
{
	lua_newtable(L);
	LuaHelpers::Push(L, e.pack);
	lua_setfield(L, -2, "pack");
	lua_pushinteger(L, e.songCount);
	lua_setfield(L, -2, "songCount");
	lua_pushinteger(L, e.playedCount);
	lua_setfield(L, -2, "playedCount");
	lua_pushinteger(L, e.clearedCount);
	lua_setfield(L, -2, "clearedCount");
	lua_pushinteger(L, e.fcCount);
	lua_setfield(L, -2, "fcCount");
	lua_pushnumber(L, e.averageSr);
	lua_setfield(L, -2, "averageSr");
}

} // namespace

auto
ScoreManager::PushDailyActivityToLua(lua_State* L,
									 int weeks,
									 const std::string& stepsType,
									 const std::string& profileID) const -> int
{
	DailyActivityReport report;
	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetProfileStore(profileID)) {
			report = store->QueryDailyActivity(weeks, stepsType);
		} else {
			ProfileStore emptyStore;
			report = emptyStore.QueryDailyActivity(weeks, stepsType);
		}
	}

	lua_newtable(L);
	lua_pushinteger(L, report.weeks);
	lua_setfield(L, -2, "weeks");
	LuaHelpers::Push(L, report.startDate);
	lua_setfield(L, -2, "startDate");
	LuaHelpers::Push(L, report.endDate);
	lua_setfield(L, -2, "endDate");
	lua_pushinteger(L, report.totalPlays);
	lua_setfield(L, -2, "totalPlays");
	lua_pushinteger(L, report.activeDays);
	lua_setfield(L, -2, "activeDays");
	lua_pushnumber(L, report.activeSeconds);
	lua_setfield(L, -2, "activeSeconds");
	lua_pushnumber(L, static_cast<double>(report.totalNotes));
	lua_setfield(L, -2, "totalNotes");
	lua_pushinteger(L, report.currentStreak);
	lua_setfield(L, -2, "currentStreak");
	lua_pushinteger(L, report.longestStreak);
	lua_setfield(L, -2, "longestStreak");
	lua_pushinteger(L, report.maxDailyPlays);
	lua_setfield(L, -2, "maxDailyPlays");

	lua_createtable(L, static_cast<int>(report.days.size()), 0);
	for (size_t i = 0; i < report.days.size(); ++i) {
		const auto& d = report.days[i];
		lua_newtable(L);
		LuaHelpers::Push(L, d.date);
		lua_setfield(L, -2, "date");
		lua_pushinteger(L, d.playCount);
		lua_setfield(L, -2, "playCount");
		lua_pushnumber(L, d.activeSeconds);
		lua_setfield(L, -2, "activeSeconds");
		lua_pushnumber(L, static_cast<double>(d.totalNotes));
		lua_setfield(L, -2, "totalNotes");
		lua_pushinteger(L, d.pbCount);
		lua_setfield(L, -2, "pbCount");
		lua_rawseti(L, -2, static_cast<int>(i + 1));
	}
	lua_setfield(L, -2, "days");
	return 1;
}

auto
ScoreManager::PushRecentPBsToLua(lua_State* L,
								 int limit,
								 const std::string& stepsType,
								 const std::string& rulesetId,
								 const std::string& profileID) const -> int
{
	std::vector<RecentPBEntry> entries;
	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetProfileStore(profileID)) {
			entries = store->QueryRecentPBs(limit, stepsType, rulesetId);
		}
	}

	lua_createtable(L, static_cast<int>(entries.size()), 0);
	for (size_t i = 0; i < entries.size(); ++i) {
		const auto& e = entries[i];
		Song* song =
		  SONGMAN != nullptr ? SONGMAN->GetSongByChartkey(e.chartKey) : nullptr;
		Steps* steps = SONGMAN != nullptr
						 ? SONGMAN->GetStepsByChartkey(e.chartKey)
						 : nullptr;

		lua_newtable(L);
		LuaHelpers::Push(L, e.scoreKey);
		lua_setfield(L, -2, "scoreKey");
		LuaHelpers::Push(L, e.chartKey);
		lua_setfield(L, -2, "chartKey");
		LuaHelpers::Push(L, e.stepsType);
		lua_setfield(L, -2, "stepsType");
		lua_pushnumber(L, static_cast<double>(e.ratePermille) / 1000.0);
		lua_setfield(L, -2, "rate");
		lua_pushnumber(L, e.wifeScore);
		lua_setfield(L, -2, "wifeScore");
		lua_pushnumber(L, e.ssrNormPercent);
		lua_setfield(L, -2, "ssrNormPercent");
		LuaHelpers::Push(L, e.rulesetId);
		lua_setfield(L, -2, "rulesetId");
		lua_pushnumber(L, e.rulesetScore);
		lua_setfield(L, -2, "rulesetScore");
		LuaHelpers::Push(L, e.grade);
		lua_setfield(L, -2, "grade");
		LuaHelpers::Push(L, e.lamp);
		lua_setfield(L, -2, "lamp");
		lua_pushnumber(L, e.overallSsr);
		lua_setfield(L, -2, "overallSsr");
		LuaHelpers::Push(L, e.calcFamily);
		lua_setfield(L, -2, "calcFamily");
		lua_pushinteger(L, e.maxCombo);
		lua_setfield(L, -2, "maxCombo");
		lua_pushinteger(L, e.comboBreaks);
		lua_setfield(L, -2, "comboBreaks");
		lua_pushboolean(L, e.hasInputData ? 1 : 0);
		lua_setfield(L, -2, "hasInputData");
		LuaHelpers::Push(L, e.playedAt);
		lua_setfield(L, -2, "playedAt");
		lua_pushnumber(L, static_cast<double>(e.playedEpoch));
		lua_setfield(L, -2, "playedEpoch");

		const bool hasSong = (song != nullptr);
		lua_pushboolean(L, hasSong ? 1 : 0);
		lua_setfield(L, -2, "hasSong");
		LuaHelpers::Push(L,
						 hasSong ? song->GetDisplayMainTitle() : std::string());
		lua_setfield(L, -2, "title");
		LuaHelpers::Push(L,
						 hasSong ? song->GetDisplaySubTitle() : std::string());
		lua_setfield(L, -2, "subtitle");
		LuaHelpers::Push(L, hasSong ? song->GetDisplayArtist() : std::string());
		lua_setfield(L, -2, "artist");
		LuaHelpers::Push(L, hasSong ? song->m_sGroupName : std::string());
		lua_setfield(L, -2, "pack");
		if (steps != nullptr) {
			LuaHelpers::Push(L, steps->GetDifficulty());
		} else {
			LuaHelpers::Push(L, std::string());
		}
		lua_setfield(L, -2, "difficulty");
		lua_pushinteger(L, steps != nullptr ? steps->GetMeter() : 0);
		lua_setfield(L, -2, "meter");
		LuaHelpers::Push(L,
						 (hasSong && song->HasBackground())
						   ? song->GetBackgroundPath()
						   : std::string());
		lua_setfield(L, -2, "backgroundPath");
		LuaHelpers::Push(L,
						 (hasSong && song->HasBanner()) ? song->GetBannerPath()
														: std::string());
		lua_setfield(L, -2, "bannerPath");
		LuaHelpers::Push(L,
						 (hasSong && song->HasJacket()) ? song->GetJacketPath()
														: std::string());
		lua_setfield(L, -2, "jacketPath");

		if (song != nullptr) {
			song->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		lua_setfield(L, -2, "song");
		if (steps != nullptr) {
			steps->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		lua_setfield(L, -2, "steps");
		auto skIt = ScoresByKey.find(e.scoreKey);
		if (skIt != ScoresByKey.end() && skIt->second != nullptr) {
			skIt->second->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		lua_setfield(L, -2, "score");

		lua_rawseti(L, -2, static_cast<int>(i + 1));
	}
	return 1;
}

auto
ScoreManager::PushJumpBackInSongsToLua(lua_State* L,
									   int limit,
									   const std::string& stepsType,
									   const std::string& profileID) const
  -> int
{
	const int clampedLimit = std::clamp(limit, 1, 24);
	const std::string normSt =
	  ProfileStore::NormalizeStepsTypeFilter(stepsType);
	std::vector<JumpBackInCandidate> candidates;
	if (PROFILEMAN != nullptr) {
		if (auto* store = PROFILEMAN->GetProfileStore(profileID)) {
			candidates = store->QueryJumpBackInCandidates(clampedLimit, normSt);
		}
	}

	lua_newtable(L);
	if (SONGMAN == nullptr || GAMEMAN == nullptr) {
		return 1;
	}

	std::unordered_set<std::string> seenSongDirs;
	int outIdx = 0;
	for (const auto& c : candidates) {
		if (outIdx >= clampedLimit) {
			break;
		}
		Song* song = SONGMAN->GetSongByChartkey(c.chartKey);
		Steps* steps = SONGMAN->GetStepsByChartkey(c.chartKey);
		if (song == nullptr || steps == nullptr) {
			continue;
		}
		const std::string stName =
		  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).szName;
		if (!normSt.empty() && stName != normSt) {
			continue;
		}
		const std::string& songDir = song->GetSongDir();
		if (!seenSongDirs.insert(songDir).second) {
			continue;
		}

		lua_newtable(L);
		LuaHelpers::Push(L, c.chartKey);
		lua_setfield(L, -2, "chartKey");
		LuaHelpers::Push(L, songDir);
		lua_setfield(L, -2, "songDir");
		LuaHelpers::Push(L, song->GetDisplayMainTitle());
		lua_setfield(L, -2, "title");
		LuaHelpers::Push(L, song->GetDisplayArtist());
		lua_setfield(L, -2, "artist");
		LuaHelpers::Push(L, song->m_sGroupName);
		lua_setfield(L, -2, "pack");
		LuaHelpers::Push(L, stName);
		lua_setfield(L, -2, "stepsType");
		LuaHelpers::Push(L, steps->GetDifficulty());
		lua_setfield(L, -2, "difficulty");
		lua_pushnumber(L, ResolveStepsSrAtRate(steps, 1.0f));
		lua_setfield(L, -2, "sr");
		lua_pushnumber(L, c.bestScore);
		lua_setfield(L, -2, "bestScore");
		LuaHelpers::Push(L, c.bestGrade);
		lua_setfield(L, -2, "bestGrade");
		LuaHelpers::Push(L, c.lamp);
		lua_setfield(L, -2, "lamp");
		lua_pushboolean(L, c.isFavorite ? 1 : 0);
		lua_setfield(L, -2, "isFavorite");
		lua_pushinteger(L, c.playCount);
		lua_setfield(L, -2, "playCount");
		LuaHelpers::Push(L, c.lastPlayedAt);
		lua_setfield(L, -2, "lastPlayedAt");
		lua_pushnumber(L, static_cast<double>(c.lastPlayedEpoch));
		lua_setfield(L, -2, "lastPlayedEpoch");
		LuaHelpers::Push(
		  L, song->HasBackground() ? song->GetBackgroundPath() : std::string());
		lua_setfield(L, -2, "backgroundPath");
		LuaHelpers::Push(
		  L, song->HasBanner() ? song->GetBannerPath() : std::string());
		lua_setfield(L, -2, "bannerPath");
		LuaHelpers::Push(
		  L, song->HasJacket() ? song->GetJacketPath() : std::string());
		lua_setfield(L, -2, "jacketPath");
		song->PushSelf(L);
		lua_setfield(L, -2, "song");
		steps->PushSelf(L);
		lua_setfield(L, -2, "steps");

		lua_rawseti(L, -2, ++outIdx);
	}
	return 1;
}

auto
ScoreManager::PushWheelSongSummaryToLua(lua_State* L,
										const Song* song,
										const std::string& stepsType,
										float rate,
										const std::string& profileID) const
  -> int
{
	Grade bestGrade = Grade_Invalid;
	double bestScore = 0.0;
	std::string bestLamp = "none";
	int bestLampRank = 0;
	int playCount = 0;
	bool isFavorite = false;
	bool isPermaMirror = false;
	bool hasGoal = false;
	bool allGoalsComplete = false;
	std::string bestStepsType;
	Difficulty bestDifficulty = Difficulty_Invalid;
	double srAtRate = 0.0;
	int chartCount = 0;

	if (song != nullptr && GAMEMAN != nullptr) {
		const std::string normSt =
		  ProfileStore::NormalizeStepsTypeFilter(stepsType);
		const Profile* profile = nullptr;
		if (PROFILEMAN != nullptr) {
			profile = profileID.empty()
						? PROFILEMAN->GetProfile(PLAYER_1)
						: PROFILEMAN->GetLocalProfile(Basename(profileID));
			if (profile == nullptr) {
				profile = PROFILEMAN->GetProfile(PLAYER_1);
			}
		}
		const auto profScoresIt = pscores.find(profileID);
		bool anyUnachievedGoal = false;
		bool hasPlayedWinner = false;
		double highestUnplayedSr = -1.0;

		for (const auto* steps : song->GetAllSteps()) {
			if (steps == nullptr) {
				continue;
			}
			const std::string stName =
			  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).szName;
			if (!normSt.empty() && stName != normSt) {
				continue;
			}
			++chartCount;
			const std::string& ck = steps->GetChartKey();
			const double sr = ResolveStepsSrAtRate(steps, rate);
			if (sr > srAtRate) {
				srAtRate = sr;
			}
			if (!hasPlayedWinner && sr > highestUnplayedSr) {
				highestUnplayedSr = sr;
				bestStepsType = stName;
				bestDifficulty = steps->GetDifficulty();
			}

			if (profile != nullptr) {
				if (profile->FavoritedCharts.count(ck) != 0U) {
					isFavorite = true;
				}
				if (profile->PermaMirrorCharts.count(ck) != 0U) {
					isPermaMirror = true;
				}
				auto goalIt = profile->goalmap.find(ck);
				if (goalIt != profile->goalmap.end() &&
					!goalIt->second.goals.empty()) {
					hasGoal = true;
					for (const auto& sg : goalIt->second.goals) {
						if (!sg.achieved) {
							anyUnachievedGoal = true;
						}
					}
				}
			}

			if (profScoresIt == pscores.end()) {
				continue;
			}
			auto chartIt = profScoresIt->second.find(ck);
			if (chartIt == profScoresIt->second.end()) {
				continue;
			}
			const auto& sfc = chartIt->second;
			for (const auto& ratePair : sfc.ScoresByRate) {
				for (const auto& skPair : ratePair.second.scores) {
					const HighScore& hs = skPair.second;
					++playCount;
					const Grade g = hs.GetWifeGrade();
					const double sc = static_cast<double>(
					  PREFSMAN->m_bSortBySSRNorm ? hs.GetSSRNormPercent()
												 : hs.GetWifeScore());
					const bool better = !hasPlayedWinner || g < bestGrade ||
										(g == bestGrade && sc > bestScore);
					if (better) {
						hasPlayedWinner = true;
						bestGrade = g;
						if (g != Grade_Failed && sc > bestScore) {
							bestScore = sc;
						}
						bestStepsType = stName;
						bestDifficulty = steps->GetDifficulty();
					} else if (g != Grade_Failed && sc > bestScore) {
						bestScore = sc;
					}
					const int w1 = hs.GetTapNoteScore(TNS_W1);
					const int w2 = hs.GetTapNoteScore(TNS_W2);
					const int w3 = hs.GetTapNoteScore(TNS_W3);
					const int w4 = hs.GetTapNoteScore(TNS_W4);
					const int w5 = hs.GetTapNoteScore(TNS_W5);
					const int miss = hs.GetTapNoteScore(TNS_Miss);
					const std::string lamp =
					  ProfileStore::ComputeLamp("Grade_" + GradeToString(g),
												w1,
												w2,
												w3,
												w4,
												w5,
												miss,
												w4 + w5 + miss);
					const int rank = LampRank(lamp);
					if (rank > bestLampRank) {
						bestLampRank = rank;
						bestLamp = lamp;
					}
				}
			}
		}
		allGoalsComplete = hasGoal && !anyUnachievedGoal;
	}

	lua_newtable(L);
	LuaHelpers::Push(L, bestGrade);
	lua_setfield(L, -2, "bestGrade");
	lua_pushnumber(L, bestScore);
	lua_setfield(L, -2, "bestScore");
	LuaHelpers::Push(L, bestLamp);
	lua_setfield(L, -2, "lamp");
	lua_pushinteger(L, playCount);
	lua_setfield(L, -2, "playCount");
	lua_pushboolean(L, isFavorite ? 1 : 0);
	lua_setfield(L, -2, "isFavorite");
	lua_pushboolean(L, isPermaMirror ? 1 : 0);
	lua_setfield(L, -2, "isPermaMirror");
	lua_pushboolean(L, hasGoal ? 1 : 0);
	lua_setfield(L, -2, "hasGoal");
	lua_pushboolean(L, allGoalsComplete ? 1 : 0);
	lua_setfield(L, -2, "allGoalsComplete");
	LuaHelpers::Push(L, bestStepsType);
	lua_setfield(L, -2, "bestStepsType");
	if (bestDifficulty != Difficulty_Invalid) {
		LuaHelpers::Push(L, bestDifficulty);
	} else {
		LuaHelpers::Push(L, std::string());
	}
	lua_setfield(L, -2, "bestDifficulty");
	lua_pushnumber(L, srAtRate);
	lua_setfield(L, -2, "srAtRate");
	lua_pushinteger(L, chartCount);
	lua_setfield(L, -2, "chartCount");
	return 1;
}

auto
ScoreManager::GetOrBuildPackSummaries(const std::string& profileID,
									  const std::string& normStepsType) const
  -> const std::unordered_map<std::string, PackSummaryEntry>&
{
	const std::string cacheKey = profileID + "\x1f" + normStepsType;
	auto cacheIt = m_packSummaryCache.find(cacheKey);
	if (cacheIt != m_packSummaryCache.end()) {
		return cacheIt->second;
	}

	auto& summaries = m_packSummaryCache[cacheKey];
	if (SONGMAN == nullptr || GAMEMAN == nullptr) {
		return summaries;
	}

	const auto profScoresIt = pscores.find(profileID);
	for (const auto& packName : SONGMAN->GetSongGroupNames()) {
		PackSummaryEntry entry;
		entry.pack = packName;
		double srSum = 0.0;
		int srCount = 0;

		for (const auto* song : SONGMAN->GetSongs(packName)) {
			if (song == nullptr) {
				continue;
			}
			bool hasMatchingSteps = false;
			bool songPlayed = false;
			bool songCleared = false;
			bool songFc = false;
			double songBestSr = 0.0;

			for (const auto* steps : song->GetAllSteps()) {
				if (steps == nullptr) {
					continue;
				}
				if (!normStepsType.empty()) {
					const char* stName =
					  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).szName;
					if (normStepsType != stName) {
						continue;
					}
				}
				hasMatchingSteps = true;
				const double sr = ResolveStepsSrAtRate(steps, 1.0f);
				if (sr > songBestSr) {
					songBestSr = sr;
				}
				if (profScoresIt == pscores.end()) {
					continue;
				}
				auto chartIt = profScoresIt->second.find(steps->GetChartKey());
				if (chartIt == profScoresIt->second.end()) {
					continue;
				}
				songPlayed = true;
				const auto& sfc = chartIt->second;
				if ((sfc.bestGrade != Grade_Invalid &&
					 sfc.bestGrade < Grade_Failed) ||
					(sfc.invBestGrade != Grade_Invalid &&
					 sfc.invBestGrade < Grade_Failed)) {
					songCleared = true;
				}
				if (!songFc) {
					for (const auto& rp : sfc.ScoresByRate) {
						for (const auto& sp : rp.second.scores) {
							const HighScore& hs = sp.second;
							if (hs.GetWifeGrade() == Grade_Failed) {
								continue;
							}
							const int cb = hs.GetTapNoteScore(TNS_W4) +
										   hs.GetTapNoteScore(TNS_W5) +
										   hs.GetTapNoteScore(TNS_Miss);
							const int hits = hs.GetTapNoteScore(TNS_W1) +
											 hs.GetTapNoteScore(TNS_W2) +
											 hs.GetTapNoteScore(TNS_W3);
							if (cb == 0 && hits > 0) {
								songFc = true;
								break;
							}
						}
						if (songFc) {
							break;
						}
					}
				}
			}

			if (!hasMatchingSteps) {
				continue;
			}
			++entry.songCount;
			if (songPlayed) {
				++entry.playedCount;
			}
			if (songCleared) {
				++entry.clearedCount;
			}
			if (songFc) {
				++entry.fcCount;
			}
			if (songBestSr > 0.0) {
				srSum += songBestSr;
				++srCount;
			}
		}

		entry.averageSr = (srCount > 0) ? (srSum / srCount) : 0.0;
		summaries.emplace(packName, std::move(entry));
	}
	return summaries;
}

auto
ScoreManager::PushPackSummaryToLua(lua_State* L,
								   const std::string& packName,
								   const std::string& stepsType,
								   const std::string& profileID) const -> int
{
	const std::string normSt =
	  ProfileStore::NormalizeStepsTypeFilter(stepsType);
	const auto& summaries = GetOrBuildPackSummaries(profileID, normSt);
	auto it = summaries.find(packName);
	if (it != summaries.end()) {
		PushPackSummaryEntry(L, it->second);
	} else {
		PackSummaryEntry empty;
		empty.pack = packName;
		PushPackSummaryEntry(L, empty);
	}
	return 1;
}

auto
ScoreManager::PushAllPackSummariesToLua(lua_State* L,
										const std::string& stepsType,
										const std::string& profileID) const
  -> int
{
	const std::string normSt =
	  ProfileStore::NormalizeStepsTypeFilter(stepsType);
	const auto& summaries = GetOrBuildPackSummaries(profileID, normSt);
	lua_createtable(L, 0, static_cast<int>(summaries.size()));
	for (const auto& kv : summaries) {
		LuaHelpers::Push(L, kv.first);
		PushPackSummaryEntry(L, kv.second);
		lua_rawset(L, -3);
	}
	return 1;
}

class LunaScoresAtRate : public Luna<ScoresAtRate>
{
  public:
	static auto GetScores(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		auto keys = p->GetSortedKeys();
		for (size_t i = 0; i < keys.size(); ++i) {
			auto& wot = p->scores[keys[i]];
			wot.PushSelf(L);
			lua_rawseti(L, -2, i + 1);
		}

		return 1;
	}

	LunaScoresAtRate() { ADD_METHOD(GetScores); }
};

LUA_REGISTER_CLASS(ScoresAtRate)

class LunaScoresForChart : public Luna<ScoresForChart>
{
  public:
	LunaScoresForChart() = default;
};

LUA_REGISTER_CLASS(ScoresForChart)

class LunaScoreManager : public Luna<ScoreManager>
{
  public:
	static auto GetScoresByKey(T* p, lua_State* L) -> int
	{
		const std::string& ck = SArg(1);
		auto* scores = p->GetScoresForChart(ck);

		if (scores != nullptr) {
			lua_newtable(L);
			auto ratekeys = scores->GetPlayedRateKeys();
			auto ratedisplay = scores->GetPlayedRateDisplayStrings();
			for (size_t i = 0; i < ratekeys.size(); ++i) {
				LuaHelpers::Push(L, ratedisplay[i]);
				scores->GetScoresAtRate(ratekeys[i])->PushSelf(L);
				lua_rawset(L, -3);
			}

			return 1;
		}

		lua_pushnil(L);
		return 1;
	}

	static auto SortSSRs(T* p, lua_State* L) -> int
	{
		p->SortTopSSRPtrs(Enum::Check<Skillset>(L, 1));
		return 1;
	}

	static auto SortSSRsForGame(T* p, lua_State* L) -> int
	{
		const int argc = lua_gettop(L);
		const bool isInverse =
		  (argc >= 2) && lua_isboolean(L, 2) && (lua_toboolean(L, 2) != 0);
		const auto ss = Enum::Check<Skillset>(L, 1);
		p->SortTopSSRPtrsForGame(ss, ActiveProfileId(), isInverse);
		return 0;
	}
	static auto SortSSRsByPercentForGame(T* p, lua_State* L) -> int
	{
		p->SortTopSSRPtrsByPercentForGame();
		return 0;
	}
	static auto SortSSRsByPercent(T* p, lua_State* L) -> int
	{
		p->SortTopSSRPtrsByPercent();
		return 0;
	}

	static auto GetTopSSRHighScore(T* p, lua_State* L) -> int
	{
		auto* ths =
		  p->GetTopSSRHighScore(IArg(1) - 1, Enum::Check<Skillset>(L, 2));
		if (ths != nullptr) {
			ths->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto GetTopSSRHighScoreForGame(T* p, lua_State* L) -> int
	{
		auto* ths = p->GetTopSSRHighScoreForGame(IArg(1) - 1,
												 Enum::Check<Skillset>(L, 2));
		if (ths != nullptr) {
			ths->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto SortRecentScores(T* p, lua_State* L) -> int
	{
		p->SortRecentScores();
		return 0;
	}

	static auto SortRecentScoresForGame(T* p, lua_State* L) -> int
	{
		p->SortRecentScoresForGame();
		return 0;
	}

	static auto GetRecentScore(T* p, lua_State* L) -> int
	{
		auto* ths = p->GetRecentScore(IArg(1) - 1);
		if (ths != nullptr) {
			ths->PushSelf(L);
		} else {
			lua_pushnil(L);
		}

		return 1;
	}

	static auto GetRecentScoreForGame(T* p, lua_State* L) -> int
	{
		auto* ths = p->GetRecentScoreForGame(IArg(1) - 1);
		if (ths != nullptr) {
			ths->PushSelf(L);
		} else {
			lua_pushnil(L);
		}

		return 1;
	}

	static auto GetMostRecentScore(T* p, lua_State* L) -> int
	{
		// this _should_ always be viable if only called from eval
		auto* last = p->GetMostRecentScore();
		if (last == nullptr)
			lua_pushnil(L);
		else
			last->PushSelf(L);
		return 1;
	}

	static auto GetTotalNumberOfScores(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetAllProfileScores().size());
		return 1;
	}

	static auto GetTopPlayedSkillsets(T* p, lua_State* L) -> int
	{
		auto* profile = Luna<Profile>::check(L, 1);
		auto& s = profile->m_sProfileID;
		// expecting a profile ID here
		auto v = p->GetTopPlayedSkillsets(s);
		LuaHelpers::CreateTableFromArray(v, L);

		return 1;
	}

	static auto GetPlaycountPerSkillset(T* p, lua_State* L) -> int
	{
		auto* profile = Luna<Profile>::check(L, 1);
		auto& s = profile->m_sProfileID;
		// each index in the resulting vector here is essentially equal to
		// Skillset except it is offset by 1: position 0 is Stream (at the time
		// of writing) Overall is nowhere to be found because that doesn't make
		// sense. expecting a profile ID here
		auto v = p->GetPlaycountPerSkillset(s);
		LuaHelpers::CreateTableFromArray(v, L);

		return 1;
	}

	static auto GetScoresThisSession(T* p, lua_State* L) -> int
	{
		auto v = p->GetScoresThisSession();
		LuaHelpers::CreateTableFromArray(v, L);
		return 1;
	}

	static auto GetNumScoresThisSession(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNumScoresThisSession());
		return 1;
	}

	static auto GetPlayerRatingOverTime(T* p, lua_State* L) -> int
	{
		auto ssrsByDate = p->GetPlayerRatingOverTime();
		lua_newtable(L);
		for (auto ssrAtDate : ssrsByDate) {
			lua_pushstring(L, ssrAtDate.first.GetString().c_str());
			LuaHelpers::CreateTableFromArray(ssrAtDate.second, L);
			lua_rawset(L, -3);
		}

		return 1;
	}

	static auto EvaluateScoreRuleset(T* p, lua_State* L) -> int
	{
		if (lua_gettop(L) < 1 || lua_isnil(L, 1)) {
			RulesetEngine::EvaluationResult invalid;
			invalid.valid = false;
			GameState::PushEvaluationResultToLua(L, invalid);
			lua_pushinteger(L, invalid.max_combo);
			lua_setfield(L, -2, "maxCombo");
			lua_pushinteger(L, invalid.combo_breaks);
			lua_setfield(L, -2, "comboBreaks");
			return 1;
		}
		auto* hs = Luna<HighScore>::check(L, 1);
		const auto defaults = GAMESTATE != nullptr
								? GAMESTATE->GetActiveRulesetSpec()
								: RulesetEngine::RulesetSpec{};
		const auto spec = GameState::ParseRulesetSpecFromLua(L, 2, defaults);
		Steps* steps = nullptr;
		if (lua_gettop(L) >= 3 && !lua_isnil(L, 3)) {
			steps = Luna<Steps>::check(L, 3);
		}
		const auto res = p->EvaluateScoreRuleset(hs, spec, steps);
		GameState::PushEvaluationResultToLua(L, res);
		lua_pushinteger(L, res.max_combo);
		lua_setfield(L, -2, "maxCombo");
		lua_pushinteger(L, res.combo_breaks);
		lua_setfield(L, -2, "comboBreaks");
		return 1;
	}

	static auto ActiveProfileId() -> std::string
	{
		if (PROFILEMAN != nullptr) {
			if (const auto* prof = PROFILEMAN->GetProfile(PLAYER_1)) {
				return prof->m_sProfileID;
			}
		}
		return "";
	}

	static auto GetDailyActivity(T* p, lua_State* L) -> int
	{
		const int weeks = !lua_isnoneornil(L, 1) ? IArg(1) : 26;
		const std::string stepsType =
		  !lua_isnoneornil(L, 2) ? SArg(2) : std::string();
		return p->PushDailyActivityToLua(
		  L, weeks, stepsType, ActiveProfileId());
	}

	static auto GetRecentPBs(T* p, lua_State* L) -> int
	{
		const int limit = !lua_isnoneornil(L, 1) ? IArg(1) : 12;
		const std::string stepsType =
		  !lua_isnoneornil(L, 2) ? SArg(2) : std::string();
		const std::string rulesetId =
		  !lua_isnoneornil(L, 3) ? SArg(3) : std::string("wife3:j4");
		return p->PushRecentPBsToLua(
		  L, limit, stepsType, rulesetId, ActiveProfileId());
	}

	static auto GetJumpBackInSongs(T* p, lua_State* L) -> int
	{
		const int limit = !lua_isnoneornil(L, 1) ? IArg(1) : 6;
		const std::string stepsType =
		  !lua_isnoneornil(L, 2) ? SArg(2) : std::string();
		return p->PushJumpBackInSongsToLua(
		  L, limit, stepsType, ActiveProfileId());
	}

	static auto GetWheelSongSummary(T* p, lua_State* L) -> int
	{
		const Song* song =
		  !lua_isnoneornil(L, 1) ? Luna<Song>::check(L, 1) : nullptr;
		const std::string stepsType =
		  !lua_isnoneornil(L, 2) ? SArg(2) : std::string();
		const float rate = !lua_isnoneornil(L, 3) ? FArg(3) : 1.0f;
		return p->PushWheelSongSummaryToLua(
		  L, song, stepsType, rate, ActiveProfileId());
	}

	static auto GetPackSummary(T* p, lua_State* L) -> int
	{
		const std::string packName =
		  !lua_isnoneornil(L, 1) ? SArg(1) : std::string();
		const std::string stepsType =
		  !lua_isnoneornil(L, 2) ? SArg(2) : std::string();
		return p->PushPackSummaryToLua(
		  L, packName, stepsType, ActiveProfileId());
	}

	static auto GetChartPBAt(T* p, lua_State* L) -> int
	{
		const std::string ck = SArg(1);
		const float rate = FArg(2);
		const bool isInverse =
		  !lua_isnoneornil(L, 3) && (lua_toboolean(L, 3) != 0);
		auto* hs = p->GetChartPBAt(ck, rate, ActiveProfileId(), isInverse);
		if (hs != nullptr) {
			hs->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto GetChartPBUpTo(T* p, lua_State* L) -> int
	{
		const std::string ck = SArg(1);
		const float rate = FArg(2);
		const bool isInverse =
		  !lua_isnoneornil(L, 3) && (lua_toboolean(L, 3) != 0);
		auto* hs = p->GetChartPBUpTo(ck, rate, ActiveProfileId(), isInverse);
		if (hs != nullptr) {
			hs->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto GetBestGradeFor(T* p, lua_State* L) -> int
	{
		const std::string ck = SArg(1);
		const bool isInverse =
		  !lua_isnoneornil(L, 2) && (lua_toboolean(L, 2) != 0);
		LuaHelpers::Push(L,
						 p->GetBestGradeFor(ck, ActiveProfileId(), isInverse));
		return 1;
	}

	static auto GetBestWifeScoreFor(T* p, lua_State* L) -> int
	{
		const std::string ck = SArg(1);
		const bool isInverse =
		  !lua_isnoneornil(L, 2) && (lua_toboolean(L, 2) != 0);
		lua_pushnumber(
		  L, p->GetBestWifeScoreFor(ck, ActiveProfileId(), isInverse));
		return 1;
	}

	static auto GetInversePlayerRating(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetInversePlayerRating(ActiveProfileId()));
		return 1;
	}

	static auto GetInversePlayerSkillsetRating(T* p, lua_State* L) -> int
	{
		const auto ss = Enum::Check<Skillset>(L, 1);
		lua_pushnumber(
		  L, p->GetInversePlayerSkillsetRating(ss, ActiveProfileId()));
		return 1;
	}

	static auto GetAllPackSummaries(T* p, lua_State* L) -> int
	{
		const std::string stepsType =
		  !lua_isnoneornil(L, 1) ? SArg(1) : std::string();
		return p->PushAllPackSummariesToLua(L, stepsType, ActiveProfileId());
	}

	DEFINE_METHOD(GetTempReplayScore, tempscoreforonlinereplayviewing);
	LunaScoreManager()
	{
		ADD_METHOD(GetScoresByKey);
		ADD_METHOD(SortSSRs);
		ADD_METHOD(SortSSRsForGame);
		ADD_METHOD(SortSSRsByPercentForGame);
		ADD_METHOD(SortSSRsByPercent);
		ADD_METHOD(GetTopSSRHighScore);
		ADD_METHOD(GetTopSSRHighScoreForGame);
		ADD_METHOD(SortRecentScores);
		ADD_METHOD(SortRecentScoresForGame);
		ADD_METHOD(GetRecentScore);
		ADD_METHOD(GetRecentScoreForGame);
		ADD_METHOD(GetMostRecentScore);
		ADD_METHOD(GetTempReplayScore);
		ADD_METHOD(GetTotalNumberOfScores);
		ADD_METHOD(GetTopPlayedSkillsets);
		ADD_METHOD(GetPlaycountPerSkillset);
		ADD_METHOD(GetScoresThisSession);
		ADD_METHOD(GetNumScoresThisSession);
		ADD_METHOD(GetPlayerRatingOverTime);
		ADD_METHOD(EvaluateScoreRuleset);
		ADD_METHOD(GetDailyActivity);
		ADD_METHOD(GetRecentPBs);
		ADD_METHOD(GetJumpBackInSongs);
		ADD_METHOD(GetWheelSongSummary);
		ADD_METHOD(GetPackSummary);
		ADD_METHOD(GetAllPackSummaries);
		ADD_METHOD(GetChartPBAt);
		ADD_METHOD(GetChartPBUpTo);
		ADD_METHOD(GetBestGradeFor);
		ADD_METHOD(GetBestWifeScoreFor);
		ADD_METHOD(GetInversePlayerRating);
		ADD_METHOD(GetInversePlayerSkillsetRating);
	}
};

// put this here because didnt want to include lua in MinaCalc
LuaFunction(GetCalcVersion, GetCalcVersion()) LUA_REGISTER_CLASS(ScoreManager)
