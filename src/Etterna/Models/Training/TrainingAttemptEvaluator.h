#ifndef TRAINING_ATTEMPT_EVALUATOR_H
#define TRAINING_ATTEMPT_EVALUATOR_H

#include "BenchmarkCatalog.h"
#include "TrainingTypes.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/* Measures one saved play of a benchmark chart for the hand or hands the chart
 * trains: accuracy overall and per half, hits and misses per column, timing
 * mean and deviation, combo breaks, the gap between the two fingers' timing
 * spread, the share of combo breaks per finger, order swaps between
 * neighbouring notes, and how much of the chart was played.
 *
 * A chart for both hands gives two attempts, the left hand on columns 0 and 1
 * and the right hand on columns 2 and 3. The attempts carry every measured
 * field of ScoreAttempt; the rules in TrainingModel.h fill the verdict fields.
 *
 * A play comes with its saved facts and, when it exists, its replay. Without a
 * replay only the saved accuracy and the completion are known, and the other
 * measured fields keep their defaults.
 *
 * This unit includes only the C++ standard library and the two Training and
 * Benchmark headers above. The measurement is a pure function of its input: no
 * global state, no locale, no clock. */
namespace Training {

/** Points of one tap for an offset from its note: the engine's accuracy
 * function. The first argument is the offset in seconds, the second the timing
 * scale of the judge (always 1 here). The result lies between
 * wife3MissPoints and wife3MaxPoints. */
using PointsFn = std::function<float(float offsetSeconds, float timingScale)>;

/** The best and the worst value of PointsFn. A hand's accuracy percent is its
 * points divided by wife3MaxPoints for every note. */
constexpr float wife3MaxPoints = 2.F;
constexpr float wife3MissPoints = -5.5F;

/** A press further from its note than this does not hit it. */
constexpr double replayHitWindowSeconds = 0.180;
/** A hit further from its note than this, in milliseconds, breaks the combo. */
constexpr double comboBreakWindowMs = 45.0;
/** Only plays at a rate within this of 1.0 count. */
constexpr double rateTolerance = 0.005;
/** Only plays at a judge scale of 0 or within this of 1.0 count. A scale of 0
 * means the save did not record one. */
constexpr double judgeScaleTolerance = 0.005;

/** What the save file holds about one play. Text is used as given; the caller
 * passes it without surrounding white space. */
struct PlayFacts
{
	std::string scoreKey;
	std::string chartKey;
	/** "YYYY-MM-DD HH:MM:SS". */
	std::string dateTime;
	/** The saved accuracy as a fraction of 1 (0.975 for 97.5 percent). */
	double wifeScore = 0.0;
	/** The rate the save file filed the play under. */
	double groupRate = 1.0;
	/** The play's own rate: the saved rate when it is above 0, else
	 * groupRate. */
	double rate = 1.0;
	/** 0 when the save recorded none. */
	double judgeScale = 1.0;
	bool valid = true;
	/** Grade text; a play graded "Failed" (any letter case) that has neither
	 * judged taps nor a replay counts as not played. */
	std::string grade;
	/** Number of judged taps over the whole chart, 0 when unknown. */
	int judgedTaps = 0;
	/** Set by the player or a later measurement; nothing sets it yet. */
	bool tensionFlagged = false;
};

/** One recorded key event of a replay. */
struct ReplayEvent
{
	/** 0 to 3. */
	int column = 0;
	/** A press claims a note; a release claims nothing. */
	bool isPress = true;
	/** Position in the song when the key went down or up. */
	double musicSeconds = 0.0;
	/** The chart note row the event was matched to. */
	int noteRow = 0;
	/** Offset from that note, in seconds. */
	double offsetSeconds = 0.0;
};

/** A note the replay lists as missed. */
struct ReplayMiss
{
	int column = 0;
	int noteRow = 0;
};

/** A recorded replay. Events keep the order they were recorded in. A replay
 * with no events is still a replay: every note then counts as missed. */
struct Replay
{
	std::vector<ReplayEvent> events;
	std::vector<ReplayMiss> misses;
};

/** Whether a play counts for progress: its group rate and its rate within
 * rateTolerance of 1.0, its judge scale 0 or within judgeScaleTolerance of
 * 1.0, a finite saved accuracy, and a score key. */
bool
isCountedPlay(const PlayFacts& facts);

/** The hands a chart is measured for: left then right for a chart for both
 * hands, right for a right-hand chart, otherwise left. */
std::vector<std::string_view>
handsForChart(std::string_view chartHand);

/** Measures one hand of one play. Any hand other than handRight measures the
 * left columns; the attempt keeps the name it was given. Does not check
 * isCountedPlay().
 *
 * A hit is a press within replayHitWindowSeconds of a chart note of the hand.
 * The first such press on a note and column claims it; later ones, releases,
 * and presses with a column outside 0 to 3 or a non-finite time or offset are
 * ignored, as are presses that match no note of the hand. A note nothing
 * claims is a miss. Hits score pointsFn(offset, 1); a miss scores
 * wife3MissPoints.
 *
 * Deviations are population deviations over the hits of a column. A column
 * with no hits has mean and deviation 0. fingerSpreadGapMs is the absolute
 * difference of the two columns' deviations, measured only when both columns
 * have notes. An order swap is a hit on a note alone in its row whose song
 * time is not after the previous such hit, which sat on an earlier row and
 * another column.
 *
 * The completion is judgedTaps over the chart's notes when both are positive,
 * else, with a replay, the share of the hand's notes the replay judged (hits
 * and listed misses), else 1, or 0 for a "Failed" grade.
 *
 * pointsFn must not be empty. */
ScoreAttempt
evaluateHandAttempt(const PlayFacts& facts,
					const Benchmark::Chart& chart,
					std::string_view hand,
					const std::optional<Replay>& replay,
					const PointsFn& pointsFn);

/** Measures every hand of a counted play, in handsForChart() order. A play
 * that isCountedPlay() rejects gives no attempts. */
std::vector<ScoreAttempt>
evaluatePlay(const PlayFacts& facts,
			 const Benchmark::Chart& chart,
			 const std::optional<Replay>& replay,
			 const PointsFn& pointsFn);

} // namespace Training

#endif
