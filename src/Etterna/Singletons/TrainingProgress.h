#ifndef TRAINING_PROGRESS_H
#define TRAINING_PROGRESS_H

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingAttemptEvaluator.h"
#include "Etterna/Models/Training/TrainingModel.h"

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

struct HighScore;

namespace Training {

/** The saved facts of one score, as the evaluator asks for them: each number is
 * the double read from the text the save file holds for the engine's float, so
 * a score measured in memory right after a play equals the same score after a
 * restart.
 *
 * groupRate is the rate of the score's group in ScoreManager, as
 * ScoresForChart::KeyToRate gives it; it is written with three decimals, as the
 * Rate attribute of a group is. The play's own rate is the score's music rate
 * when it is above 0, else the group's. The grade is the text CreateEttNode
 * writes, the grade of the wife score ("Failed" for a failed play). judgedTaps
 * is the sum of the W1 to W5 and Miss counts. A non-finite WifeScore or
 * JudgeScale gives 0, as the profile loader reads its text. A non-finite music
 * rate is ignored and the group's rate is used.
 *
 * The save writes no Rate for a single score, so after a restart the score's
 * own rate is its group's. A rate that is not a whole number of thousandths can
 * therefore differ between a score in memory and the same score after a
 * restart; both stay within the evaluator's tolerance of 1.0 unless the rate
 * sits at its edge. */
auto
playFactsFromScore(const HighScore& score, float groupRate) -> PlayFacts;

/** The input data of a score as the evaluator's replay, or std::nullopt when
 * the play has no input data on disk or in memory, or only an older replay
 * format, which has no song positions. Numbers are the doubles read from the
 * text the engine writes for each float. Events and misses are the base fields
 * of the engine's Replay, not the reprioritized ones.
 *
 * Replay data that was not in memory before the call is released again before
 * returning; data that was in memory, such as the replay a results screen
 * shows, stays loaded. Main thread only: the replay manager's reference counts
 * are not locked.
 *
 * A replay is input data when the engine's Replay reports ReplayType_Input,
 * which means its input events are not empty. An input data file is never
 * written without events, so an empty list means no input data. An in-memory
 * replay whose input events were generated from an older format by the engine
 * also reports ReplayType_Input and cannot be told apart from recorded data. */
auto
replayFromScore(HighScore& score) -> std::optional<Replay>;

} // namespace Training

/** @brief The player's benchmark progress, measured from the profile's saved
 * scores.
 *
 * A rebuild queues every saved score of one profile on a chart of the catalog
 * and measures them a time budget at a time, so loading hundreds of replays
 * does not stall a frame. When the queue is empty the attempts are evaluated
 * and the result is published. A finalized play is measured on its own and
 * refreshes the result at once. Every number goes through the saved-text
 * conversions of Training, so the state right after a play equals the state the
 * same scores give after a restart.
 *
 * Everything here runs on the main thread: replays are reference-counted in an
 * unlocked map and the score maps change on the main thread. */
class TrainingProgress
{
  public:
	TrainingProgress();
	~TrainingProgress();

	TrainingProgress(const TrainingProgress&) = delete;
	auto operator=(const TrainingProgress&) -> TrainingProgress& = delete;

	/** Discards what is measured and published, binds the profile id and a copy
	 * of the catalog, and queues every saved score of the profile on a catalog
	 * chart. Returns false, after logging an ERR_TRAINING_* code, when the
	 * score manager is not there or the profile id is empty; the object is then
	 * left exactly as it was before the call. The result stays unavailable
	 * until StepRebuild empties the queue. */
	auto StartRebuild(const std::string& profileId,
					  const Benchmark::CatalogIndex& catalog) -> bool;

	/** Measures queued scores until budgetSeconds are spent, and at least one
	 * score per call. A score that is gone from the score manager when its turn
	 * comes counts as done and is skipped. Returns true when the queue is
	 * empty, which publishes the result the moment it empties; it returns true
	 * without work when no rebuild is running. */
	auto StepRebuild(double budgetSeconds) -> bool;

	/** Measures one newly finalized score of the bound profile on a benchmark
	 * chart, now and from the score itself. While a rebuild runs the
	 * measurement is kept for the rebuild's publication, and a queued entry for
	 * the same score is dropped; otherwise the result is refreshed at once. A
	 * score key already measured counts once. A score whose wife score is not
	 * above ScoreManager::minpercent, NaN included, is not measured, because
	 * the save leaves it out. Returns true when the score was accepted, false
	 * when no profile is bound (logged), or the score has no key or a
	 * non-finite rate, or is not on a catalog chart.
	 *
	 * The score's replay pointer must be valid for the call. A HighScore copied
	 * after its replay handle was taken shares the pointer without a count of
	 * its own; the score the score manager stores is such a copy of the
	 * finished play (ScoreManager::AddScore), so its pointer is valid only
	 * while the count the finished play took is held. Replay data already in
	 * memory is measured as it is, so a caller that wants the measurement of
	 * the saved file calls this after the replay file is written and before
	 * anything rewrites the events in memory. */
	auto AddFinalizedScore(HighScore& score) -> bool;

	/** Forgets everything, including the bound profile, for when the profile is
	 * unloaded. The revision changes when a result was published. */
	void Reset();

	[[nodiscard]] auto HasResult() const -> bool { return m_bHasResult; }
	[[nodiscard]] auto IsRebuilding() const -> bool { return m_bRebuilding; }
	/** Scores handled so far and scores known in total, for a progress
	 * display. */
	[[nodiscard]] auto GetScoresDone() const -> int { return m_ScoresDone; }
	[[nodiscard]] auto GetScoresTotal() const -> int;
	/** Empty until HasResult(). */
	[[nodiscard]] auto GetResult() const -> const Training::EvaluationResult&
	{
		return m_Result;
	}
	/** Changes whenever the published result changes, so a screen knows when to
	 * repaint. */
	[[nodiscard]] auto GetRevision() const -> std::uint32_t
	{
		return m_Revision;
	}

  private:
	/** The queue holds values, never pointers into the score maps, which change
	 * between steps. */
	struct QueuedScore
	{
		std::string chartKey;
		/** ScoresForChart's rate key: the rate times 10000. */
		int rateKey = 0;
		std::string scoreKey;
	};

	void ClearMeasurements();
	void MeasureQueued(const QueuedScore& queued);
	auto MeasureScore(HighScore& score, float groupRate) const
	  -> std::vector<Training::ScoreAttempt>;
	void Store(const std::string& scoreKey,
			   std::vector<Training::ScoreAttempt> attempts);
	void Publish();

	std::string m_ProfileId;
	Benchmark::CatalogIndex m_Catalog;
	bool m_bBound = false;
	bool m_bRebuilding = false;

	std::deque<QueuedScore> m_Queue;
	/** Every score key queued or measured since the bind. */
	std::unordered_set<std::string> m_Seen;
	/** The attempts per score key, which a second measurement replaces. */
	std::map<std::string, std::vector<Training::ScoreAttempt>> m_Attempts;
	int m_ScoresDone = 0;

	bool m_bHasResult = false;
	Training::EvaluationResult m_Result;
	std::uint32_t m_Revision = 0;
};

#endif
