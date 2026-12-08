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
#include <string_view>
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

/** The input data of a score as the evaluator's replay, read only from the
 * input data file on disk through a private engine replay, as a restart reads
 * it. The score's own replay handle and the replay manager's reference counts
 * are not touched. Returns std::nullopt when there is no input data file or the
 * file has only an older format. Main thread only: the file reader writes and
 * removes a temporary file named after the score key. */
auto
replayFromSavedFile(const HighScore& score) -> std::optional<Replay>;

/** True when the chart holds a long note: a note of its layout with a length.
 * Such a chart is identified by a key that also counts the lengths, and a play
 * of it is judged on its releases. A chart without a layout holds none. */
auto
chartHoldsLongNotes(const Benchmark::Chart& chart) -> bool;

/** True when the saved modifier text of a play holds a modifier that changes
 * which notes the player hits: any turn (mirror included, which swaps the
 * hands), invert, and any transform that inserts, removes or moves taps or
 * turns taps into holds. Such a play is not a play of the chart as written.
 * The text is read as the engine reads the modifiers of a saved score; speed,
 * appearance and similar modifiers do not count.
 *
 * holdsLongNotes says whether the chart of the play holds long notes
 * (chartHoldsLongNotes()). On a chart of taps, the transforms that only remove
 * or retype holds, rolls, mines, lifts or fakes do not count: they change
 * nothing there. On a chart with long notes, No Holds (every long note becomes
 * a tap) and Hold Rolls (every long note becomes a roll, which scores without a
 * release of its own) count too; No Rolls and No Mines do not, because the
 * chart holds no rolls and no mines, and Lifts and Fakes likewise. */
auto
modifiersChangeNotes(const std::string& modifiers, bool holdsLongNotes) -> bool;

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
 * same scores give after a restart. The two offsets of a replay are the
 * exception: they are the replay's floats as the engine's own re-judgment
 * takes them; the replay file keeps them as six-decimal text, so after a
 * restart they can differ in their last digits, as they do for the engine's
 * re-judgment.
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

	/** Discards what is measured and published, binds the profile id, a copy
	 * of the catalog, the hour at which the profile's play day starts
	 * (clamped to 0..23) and the center-key hand the saved plays are measured
	 * with (anything but "left" or "right" reads as the default), and queues
	 * every saved score of the profile on a catalog chart. Returns false,
	 * after logging an ERR_TRAINING_* code, when the score manager is not there
	 * or the profile id is empty; the object is then left exactly as it was
	 * before the call. The result stays unavailable until StepRebuild empties
	 * the queue. The center-key hand decides which hand plays the center
	 * column of a both-hands seven-key chart, so a saved play can be measured
	 * again only by a new rebuild. */
	auto StartRebuild(const std::string& profileId,
					  const Benchmark::CatalogIndex& catalog,
					  int dayStartHour,
					  std::string_view centerKeyHand) -> bool;

	/** Sets the hour at which a play day starts, clamped to 0..23. A published
	 * result is evaluated again from the attempts already measured, without
	 * reading any score or replay, and the revision changes. While a rebuild
	 * runs or no result exists, only the hour is stored; the rebuild's result
	 * uses it. Returns true when the revision changed. */
	auto SetDayStartHour(int dayStartHour) -> bool;

	/** Measures queued scores until budgetSeconds are spent, and at least one
	 * score per call. A score that is gone from the score manager when its turn
	 * comes counts as done and is skipped. Returns true when the queue is
	 * empty, which publishes the result the moment it empties; it returns true
	 * without work when no rebuild is running. */
	auto StepRebuild(double budgetSeconds) -> bool;

	/** Measures one newly finalized score of the bound profile on a benchmark
	 * chart, now. While a rebuild runs the measurement is kept for the
	 * rebuild's publication, and a queued entry for the same score is dropped;
	 * otherwise the result is refreshed at once. A score key already measured
	 * counts once. A score whose wife score is not above
	 * ScoreManager::minpercent, NaN included, is not measured, because the save
	 * leaves it out. Returns true when the score was accepted, false when no
	 * profile is bound (logged), or the score has no key or a non-finite rate,
	 * or is not on a catalog chart.
	 *
	 * The input data is read from the file on disk (replayFromSavedFile), never
	 * from the score's replay handle, so the caller calls this after the file
	 * is written and the measurement equals the one a restart makes. The
	 * score's replay pointer is not used, so a copy that shares the finished
	 * play's handle is valid here. */
	auto AddFinalizedScore(HighScore& score) -> bool;

	/** Forgets everything, including the bound profile, the day start hour
	 * (back to Training::defaultDayStartHour) and the center-key hand (back to
	 * Training::defaultCenterKeyHand), for when the profile is unloaded. The
	 * revision changes when a result was published. */
	void Reset();

	/** The hour at which a play day starts that the published result, and the
	 * next one, are evaluated with. */
	[[nodiscard]] auto GetDayStartHour() const -> int
	{
		return m_iDayStartHour;
	}

	/** The center-key hand, "left" or "right", the saved plays are measured
	 * with: the one of the last successful StartRebuild, or
	 * Training::defaultCenterKeyHand before one and after Reset. */
	[[nodiscard]] auto GetCenterKeyHand() const -> const std::string&
	{
		return m_sCenterKeyHand;
	}

	[[nodiscard]] auto HasResult() const -> bool { return m_bHasResult; }
	[[nodiscard]] auto IsRebuilding() const -> bool { return m_bRebuilding; }
	/** Scores handled so far and scores known in total, for a progress
	 * display. */
	[[nodiscard]] auto GetScoresDone() const -> int { return m_ScoresDone; }
	[[nodiscard]] auto GetScoresTotal() const -> int;
	/** Empty until HasResult(). Returns the published result for trackId (an
	 * unknown id reads as Training::defaultTrackId). */
	[[nodiscard]] auto GetResult(
	  std::string_view trackId = Training::defaultTrackId) const
	  -> const Training::EvaluationResult&;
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

	/** Where the input data of a measured score comes from. */
	enum class ReplaySource
	{
		/** The score's replay handle, which may already hold the data. */
		ScoreHandle,
		/** The input data file only. */
		SavedFile,
	};

	void ClearMeasurements();
	void MeasureQueued(const QueuedScore& queued);
	auto MeasureScore(HighScore& score,
					  float groupRate,
					  ReplaySource source) const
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

	int m_iDayStartHour = Training::defaultDayStartHour;
	std::string m_sCenterKeyHand{ Training::defaultCenterKeyHand };

	bool m_bHasResult = false;
	std::map<std::string, Training::EvaluationResult> m_ResultsByTrack;
	std::uint32_t m_Revision = 0;
};

#endif
