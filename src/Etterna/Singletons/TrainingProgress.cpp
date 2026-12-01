#include "Etterna/Globals/global.h"
#include "TrainingProgress.h"

#include "Core/Services/Locator.hpp"
#include "Etterna/Models/HighScore/HighScore.h"
#include "Etterna/Models/Misc/Grade.h"
#include "Etterna/Models/Training/SavedNumberText.h"
#include "Etterna/Singletons/ScoreManager.h"
#include "RageUtil/Utils/RageUtil.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <utility>

namespace {

void
LogError(const char* code, const std::string& detail)
{
	Locator::getLogger()->error("{} {}", code, detail);
}

/** The engine's accuracy function: the offset is in seconds. */
auto
EnginePoints(float offsetSeconds, float timingScale) -> float
{
	return wife3(offsetSeconds, timingScale);
}

/** A float of the score XML as the profile loader reads it back: its
 * StringToFloat turns the text of a NaN or an infinity into 0. */
auto
SavedXmlSixDecimals(float value) -> double
{
	return std::isfinite(value) ? Training::savedSixDecimals(value) : 0.0;
}

} // namespace

namespace Training {

auto
playFactsFromScore(const HighScore& score, float groupRate) -> PlayFacts
{
	PlayFacts facts;
	facts.scoreKey = score.GetScoreKey();
	facts.chartKey = score.GetChartKey();
	facts.dateTime = score.GetDateTime().GetString();
	facts.wifeScore = SavedXmlSixDecimals(score.GetWifeScore());
	facts.groupRate = savedThreeDecimals(groupRate);
	// After a restart the score's rate is its group's, which is always finite;
	// a non-finite rate in memory takes the same value.
	const auto ownRate = score.GetMusicRate();
	facts.rate = std::isfinite(ownRate) && ownRate > 0.F
				   ? savedSixDecimals(ownRate)
				   : facts.groupRate;
	facts.judgeScale = SavedXmlSixDecimals(score.GetJudgeScale());
	facts.valid = score.GetEtternaValid();
	// CreateEttNode writes the grade of the wife score, not the stored grade.
	facts.grade = GradeToString(score.GetWifeGrade());
	const std::array<TapNoteScore, 6> judgments = { TNS_W1, TNS_W2, TNS_W3,
													TNS_W4, TNS_W5, TNS_Miss };
	for (const auto judgment : judgments) {
		facts.judgedTaps += score.GetTapNoteScore(judgment);
	}
	return facts;
}

auto
replayFromScore(HighScore& score) -> std::optional<Replay>
{
	const auto hadHandle = score.replay != nullptr;
	// Never null. The handle is taken before the load state is read, so data
	// another holder keeps under the same score key counts as in memory.
	auto* engineReplay = score.GetReplay();
	const auto wasLoaded = engineReplay->GetReplayType() != ReplayType_Invalid;

	std::optional<Replay> replay;
	try {
		if (engineReplay->GetReplayType() != ReplayType_Input) {
			// LoadReplayData tries the input data file first and never
			// generates input data from an older format.
			score.LoadReplayData();
		}
		if (engineReplay->GetReplayType() == ReplayType_Input) {
			const auto& inputs = engineReplay->GetInputDataVector();
			const auto& misses = engineReplay->GetMissReplayDataVector();
			Replay built;
			built.events.reserve(inputs.size());
			for (const auto& input : inputs) {
				ReplayEvent event;
				event.column = input.column;
				event.isPress = input.is_press;
				event.musicSeconds =
				  savedSixDecimals(input.songPositionSeconds);
				event.noteRow = input.nearestTapNoterow;
				event.offsetSeconds = savedSixDecimals(input.offsetFromNearest);
				built.events.push_back(event);
			}
			built.misses.reserve(misses.size());
			for (const auto& miss : misses) {
				built.misses.push_back(ReplayMiss{ miss.track, miss.row });
			}
			replay = std::move(built);
		}
	} catch (const std::exception& e) {
		LogError("ERR_TRAINING_REPLAY_LOAD",
				 score.GetScoreKey() + ": " + e.what());
		replay.reset();
	}

	// Data that was not in memory is cleared first, so a handle shared with
	// another holder does not keep it either. The handle is released only when
	// this call took it.
	if (!wasLoaded) {
		engineReplay->Unload();
	}
	if (!hadHandle) {
		score.UnloadReplayData();
	}
	return replay;
}

} // namespace Training

TrainingProgress::TrainingProgress() = default;
TrainingProgress::~TrainingProgress() = default;

auto
TrainingProgress::GetScoresTotal() const -> int
{
	return static_cast<int>(m_Seen.size());
}

void
TrainingProgress::ClearMeasurements()
{
	m_Queue.clear();
	m_Seen.clear();
	m_Attempts.clear();
	m_ScoresDone = 0;
	if (m_bHasResult) {
		++m_Revision;
	}
	m_bHasResult = false;
	m_Result = Training::EvaluationResult{};
}

void
TrainingProgress::Reset()
{
	ClearMeasurements();
	m_ProfileId.clear();
	m_Catalog = Benchmark::CatalogIndex{};
	m_bBound = false;
	m_bRebuilding = false;
}

auto
TrainingProgress::StartRebuild(const std::string& profileId,
							   const Benchmark::CatalogIndex& catalog) -> bool
{
	if (SCOREMAN == nullptr || profileId.empty()) {
		LogError("ERR_TRAINING_PROGRESS_NOT_READY", profileId);
		return false;
	}
	ClearMeasurements();
	m_ProfileId = profileId;
	m_Catalog = catalog;
	m_bBound = true;
	m_bRebuilding = true;

	std::vector<std::string> scoreKeys;
	for (const auto& chart : m_Catalog.charts) {
		if (chart.chartKey.empty() ||
			!SCOREMAN->KeyHasScores(chart.chartKey, m_ProfileId)) {
			continue;
		}
		const auto* group =
		  SCOREMAN->GetScoresForChart(chart.chartKey, m_ProfileId);
		if (group == nullptr) {
			continue;
		}
		for (const auto& [rateKey, atRate] : group->ScoresByRate) {
			scoreKeys.clear();
			for (const auto& entry : atRate.scores) {
				scoreKeys.push_back(entry.first);
			}
			// The map has no order; sorting keeps the queue, and so the
			// progress display, the same from run to run.
			std::sort(scoreKeys.begin(), scoreKeys.end());
			for (const auto& scoreKey : scoreKeys) {
				if (m_Seen.insert(scoreKey).second) {
					m_Queue.push_back(
					  QueuedScore{ chart.chartKey, rateKey, scoreKey });
				}
			}
		}
	}
	return true;
}

auto
TrainingProgress::MeasureScore(HighScore& score, float groupRate) const
  -> std::vector<Training::ScoreAttempt>
{
	const auto* chart = Benchmark::findChart(m_Catalog, score.GetChartKey());
	if (chart == nullptr) {
		return {};
	}
	// The save writes a score only when its wife score is above the minimum
	// percent (ScoresAtRate::CreateNode, the same float comparison), so any
	// other score, a NaN one included, is gone after a restart.
	if (SCOREMAN == nullptr || !(score.GetWifeScore() > SCOREMAN->minpercent)) {
		return {};
	}
	try {
		const auto facts = Training::playFactsFromScore(score, groupRate);
		// A play the evaluator rejects needs no replay, so its data is never
		// loaded.
		if (!Training::isCountedPlay(facts)) {
			return {};
		}
		const auto replay = Training::replayFromScore(score);
		return Training::evaluatePlay(facts, *chart, replay, EnginePoints);
	} catch (const std::exception& e) {
		LogError("ERR_TRAINING_PROGRESS_MEASURE",
				 score.GetScoreKey() + ": " + e.what());
		return {};
	}
}

void
TrainingProgress::MeasureQueued(const QueuedScore& queued)
{
	// Each level is looked up again: the score maps change between steps.
	if (SCOREMAN == nullptr ||
		!SCOREMAN->KeyHasScores(queued.chartKey, m_ProfileId)) {
		return;
	}
	auto* group = SCOREMAN->GetScoresForChart(queued.chartKey, m_ProfileId);
	if (group == nullptr) {
		return;
	}
	auto* atRate = group->GetScoresAtRate(queued.rateKey);
	if (atRate == nullptr) {
		return;
	}
	const auto found = atRate->scores.find(queued.scoreKey);
	if (found == atRate->scores.end()) {
		return;
	}
	Store(
	  queued.scoreKey,
	  MeasureScore(found->second, ScoresForChart::KeyToRate(queued.rateKey)));
}

void
TrainingProgress::Store(const std::string& scoreKey,
						std::vector<Training::ScoreAttempt> attempts)
{
	if (attempts.empty()) {
		m_Attempts.erase(scoreKey);
		return;
	}
	m_Attempts[scoreKey] = std::move(attempts);
}

void
TrainingProgress::Publish()
{
	std::vector<Training::ScoreAttempt> all;
	for (const auto& entry : m_Attempts) {
		all.insert(all.end(), entry.second.begin(), entry.second.end());
	}
	m_Result = Training::evaluateAll(std::move(all));
	m_bHasResult = true;
	++m_Revision;
}

auto
TrainingProgress::StepRebuild(double budgetSeconds) -> bool
{
	if (!m_bRebuilding) {
		return true;
	}
	const auto start = std::chrono::steady_clock::now();
	while (!m_Queue.empty()) {
		const auto queued = std::move(m_Queue.front());
		m_Queue.pop_front();
		MeasureQueued(queued);
		++m_ScoresDone;
		const auto spent = std::chrono::duration<double>(
							 std::chrono::steady_clock::now() - start)
							 .count();
		// Written so that a NaN budget also ends the step.
		if (!(spent < budgetSeconds)) {
			break;
		}
	}
	if (!m_Queue.empty()) {
		return false;
	}
	Publish();
	m_bRebuilding = false;
	return true;
}

auto
TrainingProgress::AddFinalizedScore(HighScore& score) -> bool
{
	if (!m_bBound) {
		LogError("ERR_TRAINING_PROGRESS_NOT_STARTED", score.GetScoreKey());
		return false;
	}
	const auto& scoreKey = score.GetScoreKey();
	// lround of a non-finite rate has no defined result.
	if (scoreKey.empty() || !std::isfinite(score.GetMusicRate()) ||
		Benchmark::findChart(m_Catalog, score.GetChartKey()) == nullptr) {
		return false;
	}
	// The group is the one ScoresForChart::AddScore files the score under.
	const auto rateKey = ScoresForChart::RateToKey(score.GetMusicRate());

	if (m_bRebuilding) {
		// Measured from the score itself, so a score the score manager has not
		// filed yet is not lost; the rebuild's Publish includes it. An entry
		// already queued for the key is dropped so the score is measured once.
		auto handled = m_Seen.insert(scoreKey).second;
		const auto queued = std::find_if(m_Queue.begin(),
										 m_Queue.end(),
										 [&scoreKey](const QueuedScore& entry) {
											 return entry.scoreKey == scoreKey;
										 });
		if (queued != m_Queue.end()) {
			m_Queue.erase(queued);
			handled = true;
		}
		if (handled) {
			++m_ScoresDone;
			Store(scoreKey,
				  MeasureScore(score, ScoresForChart::KeyToRate(rateKey)));
		}
		return true;
	}

	if (m_Seen.insert(scoreKey).second) {
		++m_ScoresDone;
	}
	const auto hadAttempts = m_Attempts.count(scoreKey) > 0;
	auto attempts = MeasureScore(score, ScoresForChart::KeyToRate(rateKey));
	// A rejected play changes nothing, so the published result stays as it is.
	if (attempts.empty() && !hadAttempts) {
		return true;
	}
	Store(scoreKey, std::move(attempts));
	Publish();
	return true;
}
