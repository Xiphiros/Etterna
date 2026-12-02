#ifndef TRAINING_ROUTINE_H
#define TRAINING_ROUTINE_H

#include "BenchmarkCatalog.h"
#include "TrainingModel.h"
#include "TrainingTypes.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/* The player's daily steps: the benchmark charts to play today, one step
 * for each hand of a pillar with a left and a right chart and one step for a
 * pillar with a single chart for both hands, in a fixed order. A step is the
 * chart of the hand's working tempo, the tempo the progression rules currently
 * hold, until the hand has a counted pass today; from then on it is the chart
 * of that pass. A step carries what today's attempts say about it.
 *
 * A routine is a selection of those steps in the order of the full routine.
 * Playing a chart from any routine counts exactly like playing it from the
 * full one: this unit only chooses and orders, it never changes the rules.
 *
 * Ids are stable lowercase data. A screen translates them; this unit holds no
 * display text beyond the chart titles of the catalog.
 *
 * This unit includes only the C++ standard library and the Training and
 * Benchmark headers above. Every function is a pure function of its input: no
 * clock, no locale, no global state. */
namespace Training {

/** The id of the routine that holds every step. */
constexpr std::string_view fullRoutineId = "full";

/** What a step shows today. Exactly one step per routine is Next while the
 * routine has a step that is not done. */
enum class StepState
{
	/** The step's hand has a counted pass today. */
	Done,
	/** Attempted today without a pass, and not the next step. */
	Played,
	/** The first step of the routine that is not done, played or not. */
	Next,
	/** Not done, not the next step, and not attempted today. */
	Queued,
};

/** The stable id of a state: "done", "played", "next" or "queued". */
auto
stepStateId(StepState state) -> std::string_view;

/** One chart to play. */
struct RoutineStep
{
	/** Position in the full routine, 0-based; kept when a routine selects the
	 * step. */
	int fullIndex = 0;
	/** "speed", "control" or "twohands". */
	std::string group;
	std::string pillarId;
	/** handLeft, handRight, or handBoth for a pillar with one chart for both
	 * hands. */
	std::string hand;
	/** The tempo of the step's chart. It is workingBpm until the hand has a
	 * counted pass today, then the tempo of the chart of the latest one. It is
	 * workingBpm when the catalog has no chart for the step. */
	int bpm = 0;
	/** The tempo the hand works at now: the hand's working tempo, or the slower
	 * hand's for a both-hands step (PillarSummary::unlockedWorkingBpm). It
	 * differs from bpm only when the step is done at another tempo: the pass
	 * moved the hand up, or the hand moved down after it. */
	int workingBpm = 0;
	/** False when the catalog has no chart for this pillar, hand and tempo.
	 * The step is still listed, with an empty key and title, no duration, and
	 * nothing played. */
	bool chartFound = false;
	std::string chartKey;
	std::string title;
	/** Length of the chart in seconds, rounded to hundredths; 0 without a
	 * chart. */
	double durationSec = 0.0;
	/** The accuracy in percent that makes a clean pass (cleanPassWifeMin). */
	double passGoalPercent = cleanPassWifeMin;
	/** An attempt on this chart exists from today. */
	bool playedToday = false;
	/** The hand has a counted pass today, on the step's chart; see
	 * buildDailySteps(). */
	bool passedToday = false;
	/** The best overall accuracy of today's attempts with a finite value, per
	 * hand. A one-hand step fills only its own hand; a both-hands step fills
	 * both. Empty when there is none. */
	std::optional<double> bestWifeLeftToday;
	std::optional<double> bestWifeRightToday;
	StepState state = StepState::Queued;
};

/** Counts and times of one routine. */
struct RoutineSummary
{
	std::string id;
	int stepCount = 0;
	/** Steps passed today. */
	int doneCount = 0;
	/** Sum of the step durations, rounded to hundredths. */
	double totalSeconds = 0.0;
	/** Sum of the durations of the steps that are not done, rounded to
	 * hundredths. */
	double remainingSeconds = 0.0;
	/** Index into the routine's own steps of the first one that is not done;
	 * empty when every step is done or the routine has no step. */
	std::optional<int> firstOpenIndex;
};

/** The 15 steps of the full routine, in order: the group "speed" (trill,
 * triples, double), then "control" (paradiddle, bracket, anchor), then
 * "twohands" (handoff, jumptrill, twohandtrill). Inside a group the pillars
 * keep that order, and a pillar with a left and a right chart gives its left
 * step before its right one.
 *
 * A step's workingBpm is the working tempo of its hand; a both-hands step uses
 * the slower hand's, the tempo at which the pillar counts as unlocked.
 *
 * playDay is the current play day as "YYYY-MM-DD", which the caller takes from
 * playDayOf() on the current local date-time text with the same dayStartHour.
 * An attempt is from today when playDayOf(attempt.dateTime, dayStartHour)
 * equals it, the call the rules use for pass days. A dayStartHour of 0 counts
 * calendar days. A malformed playDay (anything but ten characters of digits
 * and dashes in that shape) gives steps with nothing played.
 *
 * Done for the day belongs to the hand, not to one chart. A pass counts when
 * the progression accepted it as a clean pass of the hand at the hand's
 * working tempo of that moment, which is what the attempt's verdict says; the
 * qualifiesPass flag alone is not read, because a clean play at another tempo
 * has it set too and counts for nothing. When the hand has a counted pass from
 * today, the step is the chart of the latest one: played and passed, with the
 * day's best accuracies taken from today's attempts on that chart. It stays
 * that chart when the pass moved the hand up and when the hand was moved down
 * later, and a later play of the hand today, passed or not, never reopens it;
 * only a later counted pass at another tempo changes which chart the step is.
 * Without a counted pass the step is the chart of the working tempo, played
 * when an attempt on that chart is from today, and not passed.
 *
 * A one-hand step looks at the attempts on the charts of its pillar and hand.
 * A both-hands step looks at one play at a time (attempts sharing a scoreKey):
 * a play with a left and a right attempt passes when both hands played it
 * cleanly and at least one of them at its working tempo; a hand whose working
 * tempo is above the chart's played it cleanly when its verdict says so. Any
 * other play passes when one of its attempts counts. An attempt with an empty
 * scoreKey passes on its own.
 *
 * result is the output of evaluateAll(), so the verdicts are filled. Rebuild
 * the steps after every change of the result, the catalog, the play day or the
 * dayStartHour. */
auto
buildDailySteps(const EvaluationResult& result,
				const Benchmark::CatalogIndex& catalog,
				std::string_view playDay,
				int dayStartHour = 0) -> std::vector<RoutineStep>;

/** The length of a chart's click track in seconds, rounded to hundredths: its
 * rows rounded up to whole bars, as ClickTrackSynth counts them, plus the
 * tail. A chart without a tempo, a layout or rows gives 0. A step's
 * durationSec is this value of the step's chart. */
auto
chartDurationSec(const Benchmark::Chart& chart) -> double;

/** The ids of the routines, in the order a screen lists them. */
auto
routineIds() -> std::vector<std::string_view>;

/** The steps of one routine, a selection of the full routine's steps in their
 * order, with the states worked out again inside the routine: its first step
 * that is not done is Next. An unknown id gives an empty list. */
auto
stepsOfRoutine(std::string_view id, const std::vector<RoutineStep>& fullSteps)
  -> std::vector<RoutineStep>;

/** Counts and times of one routine; an unknown id gives a summary with no
 * steps. */
auto
summarizeRoutine(std::string_view id, const std::vector<RoutineStep>& fullSteps)
  -> RoutineSummary;

/** The summary of every routine, in routineIds() order. */
auto
summarizeRoutines(const std::vector<RoutineStep>& fullSteps)
  -> std::vector<RoutineSummary>;

} // namespace Training

#endif
