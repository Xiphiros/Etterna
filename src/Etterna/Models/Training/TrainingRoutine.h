#ifndef TRAINING_ROUTINE_H
#define TRAINING_ROUTINE_H

#include "BenchmarkCatalog.h"
#include "CenterKeyHand.h"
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
 * hold, until the hand has a counted pass or a counted miss today; from then on
 * it is the chart of that pass or miss. A step carries what today's attempts
 * say about it.
 *
 * A routine is a selection of those steps in the order of the full routine.
 * Playing a chart from any routine counts exactly like playing it from the
 * full one: this unit only chooses and orders, it never changes the rules.
 *
 * Each key mode has its own steps and routines: four keys
 * (Benchmark::fourKeyModeId) and seven keys (Benchmark::sevenKeyModeId). A
 * seven-key step reads the progress entry and the chart of the player's
 * center-key setting. The functions that build, list or select steps take the
 * key mode and default to four keys; a key mode with no routines gives empty
 * lists.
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

/** The routine set ids: tap charts or long note charts. Callers may also pass
 * "longnote" as an alias for longNoteRoutineSetId. */
constexpr std::string_view tapRoutineSetId = "taps";
constexpr std::string_view longNoteRoutineSetId = "longnotes";

/** What a step shows today. Done, Missed and Played steps are settled: one
 * counted play of a step is enough for the routine to go on. An attempt the
 * rules ignore (another tempo, an incomplete play, a non-finite metric, or a
 * hand closed for the day) settles nothing. Exactly one step per routine is
 * Next while the routine has a step that is not settled. */
enum class StepState
{
	/** The step's hand has a counted pass today. */
	Done,
	/** No counted pass today, and a counted play of the step's hand today is a
	 * miss: the hand is closed for the day. */
	Missed,
	/** No pass and no miss today, and a counted play of the step's hand today
	 * did not pass. */
	Played,
	/** The first step of the routine that is not settled. */
	Next,
	/** Not settled and not the next step. */
	Queued,
};

/** The stable id of a state: "done", "missed", "played", "next" or "queued". */
auto
stepStateId(StepState state) -> std::string_view;

/** One chart to play. */
struct RoutineStep
{
	/** Position in the full routine, 0-based; kept when a routine selects the
	 * step. */
	int fullIndex = 0;
	/** The group of the step's pillar (for example "speed", "trills" or
	 * "releases"). */
	std::string group;
	std::string pillarId;
	/** handLeft, handRight, or handBoth for a pillar with one chart for both
	 * hands. */
	std::string hand;
	/** The tempo of the step's chart. It is workingBpm until the hand has a
	 * counted pass today, then the tempo of the chart of the latest one; with
	 * no pass but a counted miss today, the tempo of the chart of the miss. It
	 * is workingBpm when the catalog has no chart for the step. */
	int bpm = 0;
	/** The tempo the hand works at now: the hand's working tempo, or the slower
	 * hand's for a both-hands step (PillarSummary::unlockedWorkingBpm). It
	 * differs from bpm only when the step is done or missed and the hand's
	 * tempo has moved, up or down, since that pass or miss. */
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
	/** The accuracy in percent that makes a clean pass for the step's set. */
	double passGoalPercent = cleanPassWifeMin;
	/** An attempt on this chart exists from today. */
	bool playedToday = false;
	/** The hand has a counted pass today, on the step's chart; see
	 * buildDailySteps(). */
	bool passedToday = false;
	/** The hand has no counted pass today and a counted miss today; see
	 * buildDailySteps(). */
	bool missedToday = false;
	/** A counted play of the step's hand is from today, whatever its outcome.
	 * Rebuilding the states of a selection of steps reads it. */
	bool countedPlayToday = false;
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
	/** Steps that are done, missed or played today. */
	int settledCount = 0;
	/** Sum of the step durations, rounded to hundredths. */
	double totalSeconds = 0.0;
	/** Sum of the durations of the steps that are not settled, rounded to
	 * hundredths. */
	double remainingSeconds = 0.0;
	/** Index into the routine's own steps of the first one that is not settled;
	 * empty when every step is settled or the routine has no step. */
	std::optional<int> firstOpenIndex;
};

/** The steps of the full routine of a key mode, in order.
 *
 * Four keys, 17 steps: the group "speed" (trill, triples, double), then
 * "control" (paradiddle, bracket, anchor), then "twohands" (handoff, jumptrill,
 * twohandtrill, chordroll, chordjack). Inside a group the pillars keep that
 * order, and a pillar with a left and a right chart gives its left step before
 * its right one.
 *
 * Seven keys, 27 steps, in six groups: "trills" (trill7k, twohandtrill7k,
 * splitjumptrill7k), "anchors" (rotatinganchor7k, thumbanchor7k), "brackets"
 * (bracket7k, twohandbracket7k, bracketother7k), "chordjacks" (jackstays7k,
 * jackpairs7k, chordladder7k, threekeyslide7k, thumbblocks7k, pairsalone7k),
 * "rolls" (roll7k, rolleveryother7k, fullstair7k, chordroll7k) and
 * "handstrade" (jumphands7k, jumpouter7k, jumpstream7k), with the same rule
 * for the hands. A seven-key step reads the layout entry of its pillar for the
 * owner of the center key that centerKeyHand names (any text but "left" or
 * "right" reads as defaultCenterKeyHand), or the entry that names no owner
 * when the pillar has one, and takes the chart of that entry's owner.
 *
 * A key mode with no routines gives no steps. keyMode is a Benchmark::KeyMode
 * id. centerKeyHand is read in seven keys only.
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
 *
 * Without a counted pass, a counted miss of the hand today makes the step
 * Missed. The step is then the chart of the latest miss, wherever the hand's
 * working tempo has moved since, with the day's best accuracies taken from
 * today's attempts on that chart; workingBpm stays the hand's tempo now. With
 * no pass and no miss, a counted play of the hand today that did not pass makes
 * the step Played; it stays the chart of the working tempo. Whether a play is
 * counted, and whether it is a miss, is read from the attempt's verdict as for
 * a pass: an attempt the rules ignore (OffWorkingBpm, IncompleteIgnored,
 * NonFiniteIgnored, ClosedForDay) settles nothing, although playedToday is true
 * for it when it is on the step's chart. Without a pass, a miss or a counted
 * play, the step is the chart of the working tempo, played when an attempt on
 * that chart is from today, and not passed.
 *
 * A one-hand step looks at the attempts on the charts of its pillar and hand.
 * A both-hands step looks at one play at a time (attempts sharing a scoreKey):
 * a play with a left and a right attempt passes when both hands played it
 * cleanly and at least one of them at its working tempo; a hand whose working
 * tempo is above the chart's played it cleanly when its verdict says so. Any
 * other play passes when one of its attempts counts. An attempt with an empty
 * scoreKey passes on its own. The step is Missed when the attempt of either
 * hand of a play is a miss and no play passed, and Played when an attempt of
 * either hand is a counted play and no play passed or missed.
 *
 * A step offers the chart of the current version of its family. A counted
 * pass or miss of today on a chart of an earlier version is still the step's
 * pass or miss: that chart is the step's chart for the day, and the next day
 * the step offers the current version again.
 *
 * result is the output of evaluateAll(), so the verdicts are filled. Rebuild
 * the steps after every change of the result, the catalog, the play day, the
 * dayStartHour or, in seven keys, the center-key setting. The chart lookup
 * reads CatalogIndex::byOffer, so the catalog must come from indexCatalog(). */
auto
buildDailySteps(const EvaluationResult& result,
				const Benchmark::CatalogIndex& catalog,
				std::string_view playDay,
				int dayStartHour = 0,
				std::string_view keyMode = Benchmark::fourKeyModeId,
				std::string_view centerKeyHand = defaultCenterKeyHand,
				std::string_view set = tapRoutineSetId)
  -> std::vector<RoutineStep>;

/** The length of a chart's click track in seconds, rounded to hundredths: its
 * rows rounded up to whole bars, as ClickTrackSynth counts them, plus the
 * tail. A chart without a tempo, a layout or rows gives 0. A step's
 * durationSec is this value of the step's chart. */
auto
chartDurationSec(const Benchmark::Chart& chart) -> double;

/** The ids of the routines of a key mode and set, in the order a screen lists
 * them. Taps in four keys: "full", "speed", "control", "twohands", "left",
 * "right"; taps in seven keys: "full" and one routine per group. Long notes in
 * either key mode: "full", "releases", "holding", "legato", "inverse". An
 * unknown key mode or set has none. */
auto
routineIds(std::string_view keyMode = Benchmark::fourKeyModeId,
		   std::string_view set = tapRoutineSetId)
  -> std::vector<std::string_view>;

/** The steps of one routine, a selection of the full routine's steps in their
 * order, with the states worked out again inside the routine: its first step
 * that is not settled is Next. fullSteps are the steps of the same key mode
 * and set. An id the key mode and set do not have gives an empty list. */
auto
stepsOfRoutine(std::string_view id,
			   const std::vector<RoutineStep>& fullSteps,
			   std::string_view keyMode = Benchmark::fourKeyModeId,
			   std::string_view set = tapRoutineSetId)
  -> std::vector<RoutineStep>;

/** Counts and times of one routine; an id the key mode and set do not have
 * gives a summary with no steps. */
auto
summarizeRoutine(std::string_view id,
				 const std::vector<RoutineStep>& fullSteps,
				 std::string_view keyMode = Benchmark::fourKeyModeId,
				 std::string_view set = tapRoutineSetId) -> RoutineSummary;

/** The summary of every routine of the key mode and set, in routineIds()
 * order. */
auto
summarizeRoutines(const std::vector<RoutineStep>& fullSteps,
				  std::string_view keyMode = Benchmark::fourKeyModeId,
				  std::string_view set = tapRoutineSetId)
  -> std::vector<RoutineSummary>;

} // namespace Training

#endif
