#ifndef TRAINING_ATTEMPT_EVALUATOR_H
#define TRAINING_ATTEMPT_EVALUATOR_H

#include "BenchmarkCatalog.h"
#include "CenterKeyHand.h"
#include "TrainingTypes.h"

#include <functional>
#include <limits>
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
 * A chart for both hands gives two attempts. A hand plays the columns its
 * hand has in the chart's key mode (Benchmark::KeyMode): in four-key the left
 * hand columns 0 and 1 and the right hand columns 2 and 3. A key mode with a
 * center column gives that column to one hand, see centerKeyOwner(). The
 * attempts carry every measured field of ScoreAttempt that applies; the rules
 * in TrainingModel.h fill the verdict fields. An attempt also carries the
 * chart family's center-key hand (ScoreAttempt::centerKeyHand), empty for a
 * family that names none, which the rules use to pick its layout entry.
 *
 * Accuracy overall and per half, the hits and misses of every column, timing
 * mean and deviation, combo breaks and the completion are measured for every
 * key mode. The three per-finger measures (finger spread gap, largest
 * combo-break share of a finger and order swaps) are defined for a hand with
 * exactly two columns, so a four-key attempt carries them and an attempt of a
 * hand with another number of columns does not: its
 * ScoreAttempt::hasFingerMeasures is false and the three fields stay 0.
 *
 * A play comes with its saved facts and, when it exists, its replay. Without a
 * replay only the saved accuracy and the completion are known, and the other
 * measured fields keep their defaults.
 *
 * A chart of a family that scores with timed releases
 * (Benchmark::Chart::scoring is Wife3Ln) has its accuracy overall and per half
 * judged by the standalone ruleset engine instead of from presses alone, see
 * evaluateHandAttempt().
 *
 * This unit includes only the C++ standard library, the Training and Benchmark
 * headers above and the ruleset engine, which it calls and which has to be
 * linked with it. The measurement is a pure function of its input: no global
 * state, no locale, no clock. */
namespace Training {

/** Points of one tap for an offset from its note: the engine's accuracy
 * function. The first argument is the offset in seconds, the second the timing
 * scale of the attempt's track. The result lies between wife3MissPoints and
 * wife3MaxPoints. */
using PointsFn = std::function<float(float offsetSeconds, float timingScale)>;

/** The best and the worst value of PointsFn. A hand's accuracy percent is its
 * points divided by wife3MaxPoints for every note. */
constexpr float wife3MaxPoints = 2.F;
constexpr float wife3MissPoints = -5.5F;

/** The offset of a benchmark chart's first beat from the start of its music, in
 * seconds: the value the chart file is written with (#OFFSET). A play of a
 * chart that scores with timed releases places its notes against this. */
constexpr double chartBeatZeroOffsetSeconds = 0.0;

/** A press further from its note than this does not hit it. */
constexpr double replayHitWindowSeconds = 0.180;
/** A hit further from its note than this, in milliseconds, breaks the combo. */
constexpr double comboBreakWindowMs = 45.0;
/** Only plays at a rate within this of 1.0 count. */
constexpr double rateTolerance = 0.005;

/** What the save file holds about one play. Text is used as given; the caller
 * passes it without surrounding white space.
 *
 * Numbers are the values the save files hold as text, read as double. The
 * engine keeps them as float, also after a profile load, and writes them with
 * printf "%f" (six decimals), so the caller formats each float that way and
 * parses the text as a double; a float passed directly measures differently.
 * Columns are 0-based, 0 to the last column of the chart's key mode (3 in
 * four-key); in four-key columns 0 and 1 are the left hand. */
struct PlayFacts
{
	std::string scoreKey;
	std::string chartKey;
	/** "YYYY-MM-DD HH:MM:SS", as the save file's DateTime. */
	std::string dateTime;
	/** The WifeScore the save file holds, a fraction of 1 (0.975 for 97.5
	 * percent). */
	double wifeScore = 0.0;
	/** The rate of the group the play is filed under: the Rate attribute of
	 * its ScoresAt node, three decimals. */
	double groupRate = 1.0;
	/** The play's own rate: the Rate the score holds when it is above 0, else
	 * groupRate. */
	double rate = 1.0;
	/** The JudgeScale the score holds; 0 when the save recorded none. */
	double judgeScale = 1.0;
	/** Whether the engine marked the score valid (EtternaValid). */
	bool valid = true;
	/** The Grade text as the save file holds it, such as "Tier04" or
	 * "Failed". A play graded "Failed" (any letter case) that has neither
	 * judged taps nor a replay counts as not played. */
	std::string grade;
	/** The sum of the W1 to W5 and Miss counts of TapNoteScores, over the whole
	 * chart; mines, checkpoints and holds are not counted. 0 when unknown. */
	int judgedTaps = 0;
	/** Set by the player or a later measurement; nothing sets it yet. */
	bool tensionFlagged = false;
};

/** One recorded key event of a replay, as an InputDataEvent. Numbers follow
 * the rule of PlayFacts: the engine writes them with std::to_string, six
 * decimals, so the caller passes the double parsed from that text. */
struct ReplayEvent
{
	/** InputDataEvent::column, 0 to the last column of the key mode. */
	int column = 0;
	/** InputDataEvent::is_press. A press claims a note; a release claims
	 * nothing. */
	bool isPress = true;
	/** InputDataEvent::songPositionSeconds, in seconds. */
	double musicSeconds = 0.0;
	/** InputDataEvent::nearestTapNoterow, in engine note rows (192 per
	 * measure). */
	int noteRow = 0;
	/** InputDataEvent::offsetFromNearest, in seconds, with the engine's
	 * sign. */
	double offsetSeconds = 0.0;
};

/** A note the replay lists as missed: a MissReplayResult, track and row. */
struct ReplayMiss
{
	/** MissReplayResult::track, 0 to the last column of the key mode. */
	int column = 0;
	/** MissReplayResult::row, in engine note rows. */
	int noteRow = 0;
};

/** The input data of one play: its InputDataEvent list and its
 * MissReplayResult list. Events keep the order they were recorded in. A replay
 * with no events is still a replay: every note then counts as missed.
 *
 * A play without input data, or with only an older replay format that has no
 * song positions, is passed as std::nullopt, not as an empty Replay. */
struct Replay
{
	std::vector<ReplayEvent> events;
	std::vector<ReplayMiss> misses;
	/** The song offset the play was recorded with, in seconds: the engine
	 * replay's song offset. NaN when it is not known, which reads as
	 * chartBeatZeroOffsetSeconds, the chart's own. */
	double songOffsetSeconds = std::numeric_limits<double>::quiet_NaN();
	/** The player's global offset the play was recorded with, in seconds: the
	 * engine replay's global offset. NaN or 0 when it is not known, which both
	 * read as no global offset. */
	double globalOffsetSeconds = 0.0;
};

/** Whether a play counts for progress: its group rate and its rate within
 * rateTolerance of 1.0, a finite saved accuracy, and a non-empty score key. */
auto
isCountedPlay(const PlayFacts& facts) -> bool;

/** The hands a chart is measured for: left then right for a chart for both
 * hands, right for a right-hand chart, otherwise left. */
auto
handsForChart(std::string_view chartHand) -> std::vector<std::string_view>;

/** The hand that presses the key mode's center key in this chart, "left" or
 * "right". A chart of a family that names a center-key hand is played with the
 * center key on that hand, whatever the player's setting is now, because the
 * chart's notes are what was played. A chart of a family that does not name
 * one gives the center key to the hand of the setting, read through
 * validCenterKeyHand(), so an empty or unknown text means the default. */
auto
centerKeyOwner(const Benchmark::Chart& chart,
			   std::string_view playerCenterKeyHand) -> std::string;

/** The columns a hand plays in this chart, lower first: the hand's columns in
 * the chart's key mode, plus the key mode's center column when
 * centerKeyOwner() is that hand. Any hand other than handRight is the left
 * hand. A four-key mode has no center column, so the setting has no effect
 * there. Empty when the catalog does not know the chart's key mode. */
auto
handColumns(const Benchmark::Chart& chart,
			std::string_view hand,
			std::string_view playerCenterKeyHand) -> std::vector<int>;

/** Measures one hand of one play. Any hand other than handRight measures the
 * left columns; the attempt keeps the name it was given. Does not check
 * isCountedPlay().
 *
 * The notes of the hand are those on handColumns(). A chart whose key mode the
 * catalog does not know has no columns, so its attempt carries the saved
 * accuracy and the completion only.
 *
 * A hit is a press within replayHitWindowSeconds of a chart note of the hand.
 * The first such press on a note and column claims it; later ones, releases,
 * and presses with a column outside the key mode or a non-finite time or
 * offset are ignored, as are presses that match no note of the hand. A note
 * nothing claims is a miss. Hits score pointsFn(offset, track.judgeScale); a
 * miss scores wife3MissPoints. A chart without a layout has no notes, so its
 * attempt carries the saved accuracy and the completion only.
 *
 * Deviations are population deviations over the hits of a column. A column
 * with no hits has mean and deviation 0. The attempt's columns cover every
 * column of the key mode; those the hand does not play stay at their zero
 * values. For a hand with exactly two columns, fingerSpreadGapMs is the
 * absolute difference of the two columns' deviations, measured only when both
 * columns have notes, and an order swap is a hit on a note alone in its row
 * whose song time is not after the previous such hit, which sat on an earlier
 * row and another column. For a hand with another number of columns these
 * finger measures are not computed and hasFingerMeasures is false.
 *
 * The completion is judgedTaps over the chart's notes when both are positive,
 * else, with a replay, the share of the hand's notes the replay judged (hits
 * and listed misses), else 1, or 0 for a "Failed" grade.
 *
 * A chart that scores with timed releases (Wife3Ln) takes its three accuracy
 * percents, overall and per half, from RulesetEngine::EvaluateReplay with the
 * scoring of trainingPlayScoring(chart.scoring, track.judge) and the play's
 * rate; pointsFn is not used for them. The hand's notes enter the engine once
 * each, a long note as a head with its tail, on the clock of the replay: the
 * note row over 48 rows per beat at the chart's tempo, counted from the first
 * beat, plus the shift the engine gives the notes of a saved play, which is
 * (chartBeatZeroOffsetSeconds - Replay::songOffsetSeconds) - rate *
 * Replay::globalOffsetSeconds, with the fallbacks named on those fields. The
 * engine scales its windows by the rate; the row times are not. The hand's
 * press and release events enter as they were recorded, unshifted. Each half is
 * judged on its own notes and the events of its stretch of the play (the cut
 * between two halves lies half way through the rest between them, which has to
 * be wider than twice the reach of a judgment, see halvesSeparable()), and the
 * overall percent is the points of both halves over their maximum together, so
 * the three percents agree. A half with no notes scores 0. Everything else
 * measured here (column metrics, finger measures, order swaps, completion, hits
 * per half) keeps being measured from presses, a long note's head counting as
 * its press.
 *
 * A play of such a chart that cannot be judged with timed releases has no
 * trustworthy percent: its overall and half percents are NaN, which the rules
 * ignore (neither a pass nor a demotion). That is a play without a replay, one
 * whose replay holds no release event of any key, and one of a chart whose
 * halves cannot be separated. A hand with no events of its own in a replay that
 * holds releases is judged, with every note missed. A chart of any other
 * scoring family is measured as described above, unchanged.
 *
 * playerCenterKeyHand is the player's setting, see centerKeyOwner().
 * pointsFn must not be empty. */
/** Measures one hand of one play for the given scoring track. Any hand other
 * than handRight measures the left columns; the attempt keeps the name it was
 * given. Does not check isCountedPlay().
 *
 * For osu! Lazer charts with a replay, each hit scores lazerTapWeight() under
 * lazerTapWindowsMs(track.od, track.windowScale) and each miss scores 0, so
 * accuracy percent is points / (noteCount * kLazerMaxPoints) * 100. For Wife3
 * charts with a replay, hits score pointsFn(offset, 1.0) and misses score
 * wife3MissPoints. For Wife3Ln charts, RulesetEngine::EvaluateReplay judges
 * heads and timed releases. Without a replay, only saved accuracy and
 * completion are known.
 *
 * playerCenterKeyHand is the player's setting, see centerKeyOwner().
 * trackId selects one shipped track (unknown ids read as defaultTrackId). */
auto
evaluateHandAttempt(const PlayFacts& facts,
					const Benchmark::Chart& chart,
					std::string_view hand,
					const std::optional<Replay>& replay,
					const PointsFn& pointsFn,
					std::string_view playerCenterKeyHand = defaultCenterKeyHand,
					std::string_view trackId = defaultTrackId) -> ScoreAttempt;

/** Whether the halves of the chart can be judged apart when its plays are
 * scored with timed releases at this rate: at every change of half the rest
 * between the end of the earlier notes and the head that starts the other half
 * is wider than twice the longest time an event can lie from the note it is
 * judged against, 1.5 hit windows for a release after its tail and one for a
 * press before its head, scaled by the rate. A long note that spans the change
 * leaves no rest. Any hand of the chart is separable when the whole chart is.
 * True for a chart without a layout, which has no halves to separate; false for
 * a chart with a layout and no usable tempo. */
auto
halvesSeparable(const Benchmark::Chart& chart, double rate = 1.0) -> bool;

/** Measures every hand of a counted play, in handsForChart() order. A play
 * that isCountedPlay() rejects gives no attempts. Neither does a play of a
 * chart whose key mode the catalog does not know. For a non-timed-release
 * chart with a replay, each hand is evaluated across all shipped tracks in
 * Training::tracks; without a replay, attempts are emitted for defaultTrackId
 * only using the saved accuracy. */
auto
evaluatePlay(const PlayFacts& facts,
			 const Benchmark::Chart& chart,
			 const std::optional<Replay>& replay,
			 const PointsFn& pointsFn,
			 std::string_view playerCenterKeyHand = defaultCenterKeyHand)
  -> std::vector<ScoreAttempt>;

} // namespace Training

#endif
