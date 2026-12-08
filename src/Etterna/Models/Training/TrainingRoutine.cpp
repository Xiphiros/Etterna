#include "TrainingRoutine.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <span>
#include <string>
#include <utility>

namespace Training {

namespace {

constexpr std::string_view groupSpeed = "speed";
constexpr std::string_view groupControl = "control";
constexpr std::string_view groupTwoHands = "twohands";

// A chart's audio is its click track: whole bars of beatsPerBar beats, then
// tailBeats beats of tail. Both values must match the click track's defaults
// in ClickTrackSynth.h, or the durations stop matching the audio.
constexpr int beatsPerBar = 4;
constexpr int tailBeats = 2;

constexpr std::string_view groupTrills = "trills";
constexpr std::string_view groupAnchors = "anchors";
constexpr std::string_view groupBrackets = "brackets";
constexpr std::string_view groupChordJacks = "chordjacks";
constexpr std::string_view groupRolls = "rolls";
constexpr std::string_view groupHandsTrade = "handstrade";

constexpr std::string_view groupReleases = "releases";
constexpr std::string_view groupHolding = "holding";
constexpr std::string_view groupLegato = "legato";
constexpr std::string_view groupInverse = "inverse";

// The full routine of a key mode: pillars in play order. A pillar with a left
// and a right chart gives two steps, left first; a pillar with one chart for
// both hands gives one.
struct SlotDef
{
	std::string_view group;
	std::string_view pillar;
	bool bothHands;
};

constexpr std::array<SlotDef, 11> fourKeySlots = { {
  { groupSpeed, pillarTrill, false },
  { groupSpeed, pillarTriples, false },
  { groupSpeed, pillarDouble, false },
  { groupControl, pillarParadiddle, false },
  { groupControl, pillarBracket, false },
  { groupControl, pillarAnchor, false },
  { groupTwoHands, pillarHandoff, true },
  { groupTwoHands, pillarJumptrill, true },
  { groupTwoHands, pillarTwoHandTrill, true },
  { groupTwoHands, pillarChordRoll, true },
  { groupTwoHands, pillarChordJack, true },
} };

// Whether a pillar has a chart per hand is a property of its families, not of
// the layout entries it is rated through: pairsalone7k and jumphands7k have an
// entry per owner of the center key and one chart for both hands. A test
// compares every slot with the catalog's families.
constexpr std::array<SlotDef, 21> sevenKeySlots = { {
  { groupTrills, pillarTrill7k, false },
  { groupTrills, pillarTwoHandTrill7k, true },
  { groupTrills, pillarSplitJumptrill7k, true },
  { groupAnchors, pillarRotatingAnchor7k, false },
  { groupAnchors, pillarThumbAnchor7k, true },
  { groupBrackets, pillarBracket7k, false },
  { groupBrackets, pillarTwoHandBracket7k, true },
  { groupBrackets, pillarBracketOther7k, false },
  { groupChordJacks, pillarJackStays7k, false },
  { groupChordJacks, pillarJackPairs7k, false },
  { groupChordJacks, pillarChordLadder7k, true },
  { groupChordJacks, pillarThreeKeySlide7k, true },
  { groupChordJacks, pillarThumbBlocks7k, true },
  { groupChordJacks, pillarPairsAlone7k, true },
  { groupRolls, pillarRoll7k, true },
  { groupRolls, pillarRollEveryOther7k, true },
  { groupRolls, pillarFullStair7k, true },
  { groupRolls, pillarChordRoll7k, true },
  { groupHandsTrade, pillarJumpHands7k, true },
  { groupHandsTrade, pillarJumpOuter7k, true },
  { groupHandsTrade, pillarJumpStream7k, true },
} };

constexpr std::array<SlotDef, 28> fourKeyLongNoteSlots = { {
  { groupReleases, pillarRelease, false },
  { groupReleases, pillarLongChord, false },
  { groupReleases, pillarStaggeredRelease, false },
  { groupReleases, pillarStaggeredPress, false },
  { groupReleases, pillarStaggeredEnds, true },
  { groupHolding, pillarHoldAndTap, false },
  { groupHolding, pillarChordOneStays, false },
  { groupHolding, pillarHoldInsideHold, false },
  { groupHolding, pillarOuterKeysHeld, true },
  { groupHolding, pillarOneHandHolds, true },
  { groupLegato, pillarHoldAgain, false },
  { groupLegato, pillarTapIntoHold, false },
  { groupLegato, pillarTapAfterHold, false },
  { groupLegato, pillarHoldHandoff, false },
  { groupLegato, pillarTapOnRelease, false },
  { groupLegato, pillarOverlap, false },
  { groupLegato, pillarLineAcross, true },
  { groupInverse, pillarInverseTrill, false },
  { groupInverse, pillarInverseTwoHandTrill, true },
  { groupInverse, pillarInverseTriples, false },
  { groupInverse, pillarInverseDouble, false },
  { groupInverse, pillarInverseParadiddle, false },
  { groupInverse, pillarInverseAnchor, true },
  { groupInverse, pillarInverseBracket, false },
  { groupInverse, pillarInverseJumptrill, true },
  { groupInverse, pillarInverseChordRoll, true },
  { groupInverse, pillarInverseChordJack, true },
  { groupInverse, pillarInverseHandoff, true },
} };

constexpr std::array<SlotDef, 41> sevenKeyLongNoteSlots = { {
  { groupReleases, pillarRelease7k, false },
  { groupReleases, pillarLongChord7k, false },
  { groupReleases, pillarStaggeredRelease7k, false },
  { groupReleases, pillarStaggeredPress7k, false },
  { groupReleases, pillarStaggeredEnds7k, true },
  { groupHolding, pillarHoldAndTap7k, false },
  { groupHolding, pillarChordOneStays7k, false },
  { groupHolding, pillarHoldOneTrillTwo7k, false },
  { groupHolding, pillarHoldTwoTapOne7k, false },
  { groupHolding, pillarHoldInsideHold7k, false },
  { groupHolding, pillarOuterKeysHeld7k, true },
  { groupHolding, pillarOneHandHolds7k, true },
  { groupLegato, pillarHoldAgain7k, false },
  { groupLegato, pillarTapIntoHold7k, false },
  { groupLegato, pillarTapAfterHold7k, false },
  { groupLegato, pillarHoldHandoff7k, false },
  { groupLegato, pillarTapOnRelease7k, false },
  { groupLegato, pillarOverlap7k, false },
  { groupLegato, pillarOverlapRoll7k, false },
  { groupLegato, pillarLineAcross7k, true },
  { groupInverse, pillarInverseTrill7k, false },
  { groupInverse, pillarInverseTwoHandTrill7k, true },
  { groupInverse, pillarInverseSplitJumptrill7k, true },
  { groupInverse, pillarInverseRotatingAnchor7k, false },
  { groupInverse, pillarInverseThumbAnchor7k, true },
  { groupInverse, pillarInverseBracket7k, false },
  { groupInverse, pillarInverseTwoHandBracket7k, true },
  { groupInverse, pillarInverseBracketOther7k, false },
  { groupInverse, pillarInverseJackStays7k, false },
  { groupInverse, pillarInverseJackPairs7k, false },
  { groupInverse, pillarInverseChordLadder7k, true },
  { groupInverse, pillarInverseThreeKeySlide7k, true },
  { groupInverse, pillarInverseThumbBlocks7k, true },
  { groupInverse, pillarInversePairsAlone7k, true },
  { groupInverse, pillarInverseRoll7k, true },
  { groupInverse, pillarInverseRollEveryOther7k, true },
  { groupInverse, pillarInverseFullStair7k, true },
  { groupInverse, pillarInverseChordRoll7k, true },
  { groupInverse, pillarInverseJumpHands7k, true },
  { groupInverse, pillarInverseJumpOuter7k, true },
  { groupInverse, pillarInverseJumpStream7k, true },
} };

// The routines a player can start. A routine is the steps of the full routine
// of its key mode that match its group and hand, in the order of the full
// routine; an empty group or hand accepts every step. A new routine that is a
// plain filter of the steps is one more row here.
struct RoutineDef
{
	std::string_view id;
	std::string_view group;
	std::string_view hand;
};

constexpr std::array<RoutineDef, 6> fourKeyRoutines = { {
  { fullRoutineId, {}, {} },
  { "speed", groupSpeed, {} },
  { "control", groupControl, {} },
  { "twohands", groupTwoHands, {} },
  { "left", {}, handLeft },
  { "right", {}, handRight },
} };

constexpr std::array<RoutineDef, 7> sevenKeyRoutines = { {
  { fullRoutineId, {}, {} },
  { groupTrills, groupTrills, {} },
  { groupAnchors, groupAnchors, {} },
  { groupBrackets, groupBrackets, {} },
  { groupChordJacks, groupChordJacks, {} },
  { groupRolls, groupRolls, {} },
  { groupHandsTrade, groupHandsTrade, {} },
} };

constexpr std::array<RoutineDef, 5> longNoteRoutines = { {
  { fullRoutineId, {}, {} },
  { groupReleases, groupReleases, {} },
  { groupHolding, groupHolding, {} },
  { groupLegato, groupLegato, {} },
  { groupInverse, groupInverse, {} },
} };

enum class ProgressSource
{
	Pillars,
	LayoutPillars,
	UnratedPillars,
};

struct KeyModeRoutines
{
	std::string_view keyMode;
	std::string_view set;
	std::span<const SlotDef> slots;
	std::span<const RoutineDef> routines;
	ProgressSource source;
	RulesetEngine::Family scoring;
};

const std::array<KeyModeRoutines, 4> keyModeTable = { {
  { Benchmark::fourKeyModeId,
	tapRoutineSetId,
	fourKeySlots,
	fourKeyRoutines,
	ProgressSource::Pillars,
	RulesetEngine::Family::Wife3 },
  { Benchmark::sevenKeyModeId,
	tapRoutineSetId,
	sevenKeySlots,
	sevenKeyRoutines,
	ProgressSource::LayoutPillars,
	RulesetEngine::Family::Wife3 },
  { Benchmark::fourKeyModeId,
	longNoteRoutineSetId,
	fourKeyLongNoteSlots,
	longNoteRoutines,
	ProgressSource::UnratedPillars,
	RulesetEngine::Family::Wife3Ln },
  { Benchmark::sevenKeyModeId,
	longNoteRoutineSetId,
	sevenKeyLongNoteSlots,
	longNoteRoutines,
	ProgressSource::UnratedPillars,
	RulesetEngine::Family::Wife3Ln },
} };

auto
canonicalRoutineSet(std::string_view set) -> std::string_view
{
	if (set == "longnote") {
		return longNoteRoutineSetId;
	}
	return set;
}

auto
findKeyModeRoutines(std::string_view keyMode, std::string_view set)
  -> const KeyModeRoutines*
{
	const auto targetSet = canonicalRoutineSet(set);
	for (const KeyModeRoutines& mode : keyModeTable) {
		if (mode.keyMode == keyMode && mode.set == targetSet) {
			return &mode;
		}
	}
	return nullptr;
}

auto
findRoutine(const KeyModeRoutines& mode, std::string_view id)
  -> const RoutineDef*
{
	for (const RoutineDef& def : mode.routines) {
		if (def.id == id) {
			return &def;
		}
	}
	return nullptr;
}

auto
routineIncludes(const RoutineDef& def, const RoutineStep& step) -> bool
{
	return (def.group.empty() || step.group == def.group) &&
		   (def.hand.empty() || step.hand == def.hand);
}

// The progress entry a slot's pillar is read through under a center-key
// setting: its id, and the owner of the center key whose charts it plays. A
// four-key pillar is its own entry and names no owner. A seven-key pillar with
// an entry that names no owner is that entry, otherwise the entry of the
// setting's owner.
struct EntryRef
{
	std::string id;
	std::string_view owner;
};

auto
entryOf(const KeyModeRoutines& mode,
		std::string_view pillar,
		std::string_view setting) -> EntryRef
{
	if (mode.source == ProgressSource::LayoutPillars) {
		for (const LayoutPillarDef& def : layoutPillarDefs) {
			if (def.keyMode == mode.keyMode && def.pillarId == pillar &&
				(def.centerKeyHand.empty() || def.centerKeyHand == setting)) {
				return { layoutPillarId(def.pillarId, def.centerKeyHand),
						 def.centerKeyHand };
			}
		}
	} else if (mode.source == ProgressSource::UnratedPillars) {
		for (const UnratedPillarDef& def : unratedPillarDefs) {
			if (def.keyMode == mode.keyMode && def.pillarId == pillar &&
				(def.centerKeyHand.empty() || def.centerKeyHand == setting)) {
				return { layoutPillarId(def.pillarId, def.centerKeyHand),
						 def.centerKeyHand };
			}
		}
	}
	return { std::string(pillar), {} };
}

// The chart of a step is the one of its key mode, pillar, hand and owner.
struct StepScope
{
	std::string_view keyMode;
	std::string_view pillar;
	std::string_view hand;
	std::string_view owner;
};

// Rounds to hundredths. The product feeds a rounding, never an addition, so a
// fused multiply-add cannot change it.
auto
roundToHundredths(double v) -> double
{
	return std::round(v * 100.0) / 100.0;
}

auto
isDigit(char c) -> bool
{
	return c >= '0' && c <= '9';
}

// "YYYY-MM-DD": four digits, a dash, two digits, a dash, two digits.
auto
isLocalDate(std::string_view s) -> bool
{
	if (s.size() != 10) {
		return false;
	}
	for (std::size_t i = 0; i < s.size(); ++i) {
		const bool dash = i == 4 || i == 7;
		if (dash ? s[i] != '-' : !isDigit(s[i])) {
			return false;
		}
	}
	return true;
}

// True when the attempt belongs to the play day. The rules read an attempt's
// day through the same playDayOf() call, so an attempt that earns a pass day
// there also shows as played here.
auto
isDatedOn(const std::string& dateTime, std::string_view day, int dayStartHour)
  -> bool
{
	return playDayOf(dateTime, dayStartHour) == day;
}

// The chart a step offers to play: of the current version of its family. A
// chart of an earlier version is reached only through the key of a saved play.
auto
findChartFor(const Benchmark::CatalogIndex& catalog,
			 const StepScope& scope,
			 int bpm) -> const Benchmark::Chart*
{
	return Benchmark::findCurrentChart(
	  catalog, scope.keyMode, scope.pillar, scope.hand, scope.owner, bpm);
}

// The chart with this key when it belongs to the step: a chart of any version
// of the step's family, so a play of an earlier version still belongs to it.
auto
findChartOfStep(const Benchmark::CatalogIndex& catalog,
				const std::string& key,
				const StepScope& scope) -> const Benchmark::Chart*
{
	const Benchmark::Chart* chart = Benchmark::findChart(catalog, key);
	if (chart && chart->keyMode == scope.keyMode &&
		chart->pillarId == scope.pillar && chart->hand == scope.hand &&
		chart->centerKeyHand == scope.owner) {
		return chart;
	}
	return nullptr;
}

// True when the progression accepted the attempt as a clean pass of its hand at
// the hand's working tempo of that moment. qualifiesPass is not enough: the
// rules set it from the play's numbers alone, before they compare the chart's
// tempo with the hand's, so a clean play at another tempo has it set too. Each
// of these four verdicts is reached only after that comparison, a complete
// play and the demotion checks.
auto
isCountedPass(const ScoreAttempt& a) -> bool
{
	switch (a.verdict.kind) {
		case VerdictKind::CleanPassProgress:
		case VerdictKind::CleanPassAtMaxBpm:
		case VerdictKind::Advanced:
		case VerdictKind::CappedByOtherHand:
			return true;
		case VerdictKind::None:
		case VerdictKind::NonFiniteIgnored:
		case VerdictKind::OffWorkingBpm:
		case VerdictKind::IncompleteIgnored:
		case VerdictKind::Demoted:
		case VerdictKind::SoftFailWarning:
		case VerdictKind::NotPassed:
		case VerdictKind::ClosedForDay:
			return false;
	}
	return false;
}

// True when the progression counted the attempt as a miss of its hand, which
// closes the hand for the play day. The verdict decides, not the play's
// numbers: a failing play of a closed hand is ClosedForDay and is no miss.
auto
isMissAttempt(const ScoreAttempt& a) -> bool
{
	return a.verdict.kind == VerdictKind::Demoted ||
		   a.verdict.kind == VerdictKind::SoftFailWarning;
}

// True when the progression counted the attempt: a pass, a miss, or a play at
// the working tempo that was only not a pass. The attempts the rules ignore
// (another tempo, an incomplete play, non-finite metrics, a closed hand) are
// not counted, though playedToday is true for them on the step's chart.
auto
isCountedAttempt(const ScoreAttempt& a) -> bool
{
	switch (a.verdict.kind) {
		case VerdictKind::CleanPassProgress:
		case VerdictKind::CleanPassAtMaxBpm:
		case VerdictKind::Advanced:
		case VerdictKind::CappedByOtherHand:
		case VerdictKind::Demoted:
		case VerdictKind::SoftFailWarning:
		case VerdictKind::NotPassed:
			return true;
		case VerdictKind::None:
		case VerdictKind::NonFiniteIgnored:
		case VerdictKind::OffWorkingBpm:
		case VerdictKind::IncompleteIgnored:
		case VerdictKind::ClosedForDay:
			return false;
	}
	return false;
}

// A clean play of a chart below the hand's working tempo. In a both-hands play
// the chart is at the slower hand's tempo, so the faster hand plays it below
// its own and the rules leave it out of its pass days.
auto
isCleanPlayBelowWorkingBpm(const ScoreAttempt& a) -> bool
{
	return a.verdict.kind == VerdictKind::OffWorkingBpm &&
		   a.verdict.passCheck == PassCheck::CleanPass &&
		   a.bpm < a.verdict.workingBpm;
}

// One two-hand play: the attempts that share a scoreKey.
struct BothHandsPlay
{
	const Benchmark::Chart* chart = nullptr;
	// Position in the pillar's attempts of the play's last attempt.
	std::size_t lastIndex = 0;
	bool hasLeft = false;
	bool leftClean = false;
	bool leftCounted = false;
	bool hasRight = false;
	bool rightClean = false;
	bool rightCounted = false;
	bool otherCounted = false;
};

// A play with a left and a right attempt passes when both hands played it
// cleanly and at least one of them did so at its working tempo, which is then
// the pillar's unlocked tempo: the chart cannot be below both hands' tempos
// and still count. Any other play passes when one of its attempts counts.
auto
isPassingPlay(const BothHandsPlay& play) -> bool
{
	if (play.hasLeft && play.hasRight) {
		return play.leftClean && play.rightClean &&
			   (play.leftCounted || play.rightCounted);
	}
	return play.leftCounted || play.rightCounted || play.otherCounted;
}

// The chart of the latest counted pass of the step's hand today whose chart the
// catalog holds, or null when there is none. The attempts are in evaluation
// order, so the last one is the latest.
auto
latestPassedChartToday(const std::vector<ScoreAttempt>& attempts,
					   const Benchmark::CatalogIndex& catalog,
					   const StepScope& scope,
					   std::string_view today,
					   int dayStartHour) -> const Benchmark::Chart*
{
	if (today.empty()) {
		return nullptr;
	}

	const Benchmark::Chart* latest = nullptr;
	if (scope.hand != handBoth) {
		for (const ScoreAttempt& a : attempts) {
			if (!isCountedPass(a) ||
				!isDatedOn(a.dateTime, today, dayStartHour)) {
				continue;
			}
			if (const Benchmark::Chart* chart =
				  findChartOfStep(catalog, a.chartKey, scope)) {
				latest = chart;
			}
		}
		return latest;
	}

	std::map<std::string, BothHandsPlay> plays;
	std::size_t latestIndex = 0;
	for (std::size_t i = 0; i < attempts.size(); ++i) {
		const ScoreAttempt& a = attempts[i];
		if (!isDatedOn(a.dateTime, today, dayStartHour)) {
			continue;
		}
		const Benchmark::Chart* chart =
		  findChartOfStep(catalog, a.chartKey, scope);
		if (!chart) {
			continue;
		}
		if (a.scoreKey.empty()) {
			if (isCountedPass(a)) {
				latest = chart;
				latestIndex = i;
			}
			continue;
		}
		BothHandsPlay& play = plays[a.scoreKey];
		play.chart = chart;
		play.lastIndex = i;
		const bool counted = isCountedPass(a);
		const bool clean = counted || isCleanPlayBelowWorkingBpm(a);
		if (a.hand == handLeft) {
			play.hasLeft = true;
			play.leftClean = play.leftClean || clean;
			play.leftCounted = play.leftCounted || counted;
		} else if (a.hand == handRight) {
			play.hasRight = true;
			play.rightClean = play.rightClean || clean;
			play.rightCounted = play.rightCounted || counted;
		} else {
			play.otherCounted = play.otherCounted || counted;
		}
	}
	for (const auto& entry : plays) {
		const BothHandsPlay& play = entry.second;
		if (isPassingPlay(play) && (!latest || play.lastIndex >= latestIndex)) {
			latest = play.chart;
			latestIndex = play.lastIndex;
		}
	}
	return latest;
}

// The chart of the latest attempt of the step's hand from today that the
// predicate accepts, whose chart the catalog holds, or null when there is none.
// A both-hands step reads the attempts of either hand, each as its own attempt:
// a miss of one hand misses the step whatever the other hand did.
auto
latestChartTodayWhere(const std::vector<ScoreAttempt>& attempts,
					  const Benchmark::CatalogIndex& catalog,
					  const StepScope& scope,
					  std::string_view today,
					  int dayStartHour,
					  bool (*accepts)(const ScoreAttempt&))
  -> const Benchmark::Chart*
{
	if (today.empty()) {
		return nullptr;
	}
	const Benchmark::Chart* latest = nullptr;
	for (const ScoreAttempt& a : attempts) {
		if (!accepts(a) || !isDatedOn(a.dateTime, today, dayStartHour)) {
			continue;
		}
		if (const Benchmark::Chart* chart =
			  findChartOfStep(catalog, a.chartKey, scope)) {
			latest = chart;
		}
	}
	return latest;
}

// What today's attempts say about one chart, whether or not they passed.
struct TodayActivity
{
	bool played = false;
	std::optional<double> bestWifeLeft;
	std::optional<double> bestWifeRight;
};

void
keepBest(std::optional<double>& best, double wife)
{
	if (std::isfinite(wife) && (!best || wife > *best)) {
		best = wife;
	}
}

auto
todayActivityOfChart(const std::vector<ScoreAttempt>& attempts,
					 const std::string& chartKey,
					 std::string_view stepHand,
					 std::string_view today,
					 int dayStartHour) -> TodayActivity
{
	TodayActivity activity;
	if (today.empty() || chartKey.empty()) {
		return activity;
	}
	for (const ScoreAttempt& a : attempts) {
		if (a.chartKey != chartKey ||
			!isDatedOn(a.dateTime, today, dayStartHour)) {
			continue;
		}
		activity.played = true;
		if (stepHand != handBoth) {
			keepBest(stepHand == handRight ? activity.bestWifeRight
										   : activity.bestWifeLeft,
					 a.overallWife);
		} else if (a.hand == handLeft) {
			keepBest(activity.bestWifeLeft, a.overallWife);
		} else if (a.hand == handRight) {
			keepBest(activity.bestWifeRight, a.overallWife);
		}
	}
	return activity;
}

// A step is settled once a counted play of its hand is from today: a pass, a
// miss, or a play that was only not a pass. playedToday is not read, because an
// ignored play of the step's chart sets it too.
auto
isSettled(const RoutineStep& step) -> bool
{
	return step.passedToday || step.missedToday || step.countedPlayToday;
}

// The settled steps show what happened; the first step that is not settled is
// Next and the others are Queued.
void
assignStates(std::vector<RoutineStep>& steps)
{
	bool nextTaken = false;
	for (RoutineStep& step : steps) {
		if (step.passedToday) {
			step.state = StepState::Done;
		} else if (step.missedToday) {
			step.state = StepState::Missed;
		} else if (step.countedPlayToday) {
			step.state = StepState::Played;
		} else if (!nextTaken) {
			step.state = StepState::Next;
			nextTaken = true;
		} else {
			step.state = StepState::Queued;
		}
	}
}

} // namespace

auto
chartDurationSec(const Benchmark::Chart& chart) -> double
{
	if (chart.bpm <= 0 || !chart.layout || chart.layout->rows.empty()) {
		return 0.0;
	}
	const int rows = static_cast<int>(chart.layout->rows.size());
	const int bars = (rows + Benchmark::rowsPerBar - 1) / Benchmark::rowsPerBar;
	const double beatSec = 60.0 / static_cast<double>(chart.bpm);
	const double sec =
	  static_cast<double>(bars * beatsPerBar + tailBeats) * beatSec;
	return roundToHundredths(sec);
}

auto
stepStateId(StepState state) -> std::string_view
{
	switch (state) {
		case StepState::Done:
			return "done";
		case StepState::Missed:
			return "missed";
		case StepState::Played:
			return "played";
		case StepState::Next:
			return "next";
		case StepState::Queued:
			return "queued";
	}
	return "queued";
}

auto
buildDailySteps(const EvaluationResult& result,
				const Benchmark::CatalogIndex& catalog,
				std::string_view playDay,
				int dayStartHour,
				std::string_view keyMode,
				std::string_view centerKeyHand,
				std::string_view set) -> std::vector<RoutineStep>
{
	const KeyModeRoutines* mode = findKeyModeRoutines(keyMode, set);
	if (!mode) {
		return {};
	}
	const std::string setting = validCenterKeyHand(centerKeyHand);
	const std::string_view today =
	  isLocalDate(playDay) ? playDay : std::string_view();
	const std::vector<ScoreAttempt> noAttempts;
	const std::vector<PillarSummary>& summaries =
	  mode->source == ProgressSource::UnratedPillars  ? result.unratedPillars
	  : mode->source == ProgressSource::LayoutPillars ? result.layoutPillars
													  : result.pillars;
	const auto& attemptsById =
	  mode->source == ProgressSource::UnratedPillars  ? result.attemptsByUnrated
	  : mode->source == ProgressSource::LayoutPillars ? result.attemptsByLayout
													  : result.attemptsByPillar;
	const double passGoal = passThresholdsFor(mode->scoring).cleanPass;

	std::vector<RoutineStep> steps;
	const auto addStep = [&](const SlotDef& slot,
							 std::string_view hand,
							 int workingBpm,
							 const EntryRef& entry) {
		RoutineStep step;
		step.fullIndex = static_cast<int>(steps.size());
		step.group = std::string(slot.group);
		step.pillarId = std::string(slot.pillar);
		step.hand = std::string(hand);
		step.workingBpm = workingBpm;
		step.passGoalPercent = passGoal;

		const StepScope scope{ mode->keyMode, slot.pillar, hand, entry.owner };
		const auto list = attemptsById.find(entry.id);
		const std::vector<ScoreAttempt>& attempts =
		  list == attemptsById.end() ? noAttempts : list->second;

		// A counted pass today makes the step that pass's chart, wherever the
		// hand's working tempo has moved since.
		const Benchmark::Chart* chart =
		  latestPassedChartToday(attempts, catalog, scope, today, dayStartHour);
		step.passedToday = chart != nullptr;
		// Without a pass, a counted miss today makes the step that miss's
		// chart, wherever the hand's working tempo has moved since.
		if (!chart) {
			chart = latestChartTodayWhere(
			  attempts, catalog, scope, today, dayStartHour, isMissAttempt);
			step.missedToday = chart != nullptr;
		}
		step.countedPlayToday =
		  step.passedToday || step.missedToday ||
		  latestChartTodayWhere(
			attempts, catalog, scope, today, dayStartHour, isCountedAttempt) !=
			nullptr;
		if (!chart) {
			chart = findChartFor(catalog, scope, workingBpm);
		}
		step.bpm = chart ? chart->bpm : workingBpm;
		if (chart) {
			step.chartFound = true;
			step.chartKey = chart->chartKey;
			step.title = chart->title;
			step.durationSec = chartDurationSec(*chart);
		}

		const TodayActivity activity = todayActivityOfChart(
		  attempts, step.chartKey, hand, today, dayStartHour);
		step.playedToday = activity.played;
		step.bestWifeLeftToday = activity.bestWifeLeft;
		step.bestWifeRightToday = activity.bestWifeRight;
		steps.push_back(std::move(step));
	};

	for (const SlotDef& slot : mode->slots) {
		const EntryRef entry = entryOf(*mode, slot.pillar, setting);
		// A result without the entry is the starting state, as for an entry
		// without attempts.
		const PillarSummary* summary = nullptr;
		for (const PillarSummary& p : summaries) {
			if (p.id == entry.id) {
				summary = &p;
			}
		}
		if (slot.bothHands) {
			addStep(slot,
					handBoth,
					summary ? summary->unlockedWorkingBpm : minBpm,
					entry);
		} else {
			addStep(slot,
					handLeft,
					summary ? summary->left.workingBpm : minBpm,
					entry);
			addStep(slot,
					handRight,
					summary ? summary->right.workingBpm : minBpm,
					entry);
		}
	}
	assignStates(steps);
	return steps;
}

auto
routineIds(std::string_view keyMode, std::string_view set)
  -> std::vector<std::string_view>
{
	std::vector<std::string_view> ids;
	const KeyModeRoutines* mode = findKeyModeRoutines(keyMode, set);
	if (!mode) {
		return ids;
	}
	ids.reserve(mode->routines.size());
	for (const RoutineDef& def : mode->routines) {
		ids.push_back(def.id);
	}
	return ids;
}

auto
stepsOfRoutine(std::string_view id,
			   const std::vector<RoutineStep>& fullSteps,
			   std::string_view keyMode,
			   std::string_view set) -> std::vector<RoutineStep>
{
	std::vector<RoutineStep> steps;
	const KeyModeRoutines* mode = findKeyModeRoutines(keyMode, set);
	const RoutineDef* def = mode ? findRoutine(*mode, id) : nullptr;
	if (!def) {
		return steps;
	}
	for (const RoutineStep& step : fullSteps) {
		if (routineIncludes(*def, step)) {
			steps.push_back(step);
		}
	}
	assignStates(steps);
	return steps;
}

auto
summarizeRoutine(std::string_view id,
				 const std::vector<RoutineStep>& fullSteps,
				 std::string_view keyMode,
				 std::string_view set) -> RoutineSummary
{
	RoutineSummary summary;
	summary.id = std::string(id);
	const std::vector<RoutineStep> steps =
	  stepsOfRoutine(id, fullSteps, keyMode, set);
	summary.stepCount = static_cast<int>(steps.size());
	double total = 0.0;
	double remaining = 0.0;
	for (std::size_t i = 0; i < steps.size(); ++i) {
		total += steps[i].durationSec;
		if (steps[i].passedToday) {
			++summary.doneCount;
		}
		if (isSettled(steps[i])) {
			++summary.settledCount;
		} else {
			remaining += steps[i].durationSec;
			if (!summary.firstOpenIndex) {
				summary.firstOpenIndex = static_cast<int>(i);
			}
		}
	}
	summary.totalSeconds = roundToHundredths(total);
	summary.remainingSeconds = roundToHundredths(remaining);
	return summary;
}

auto
summarizeRoutines(const std::vector<RoutineStep>& fullSteps,
				  std::string_view keyMode,
				  std::string_view set) -> std::vector<RoutineSummary>
{
	std::vector<RoutineSummary> summaries;
	const KeyModeRoutines* mode = findKeyModeRoutines(keyMode, set);
	if (!mode) {
		return summaries;
	}
	summaries.reserve(mode->routines.size());
	for (const RoutineDef& def : mode->routines) {
		summaries.push_back(summarizeRoutine(def.id, fullSteps, keyMode, set));
	}
	return summaries;
}

} // namespace Training
