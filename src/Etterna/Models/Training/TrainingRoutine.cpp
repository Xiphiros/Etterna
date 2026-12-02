#include "TrainingRoutine.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <map>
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

// The full routine: pillars in play order. A pillar with a left and a right
// chart gives two steps, left first; a pillar with one chart for both hands
// gives one.
struct SlotDef
{
	std::string_view group;
	std::string_view pillar;
	bool bothHands;
};

constexpr std::array<SlotDef, 9> slotTable = { {
  { groupSpeed, pillarTrill, false },
  { groupSpeed, pillarTriples, false },
  { groupSpeed, pillarDouble, false },
  { groupControl, pillarParadiddle, false },
  { groupControl, pillarBracket, false },
  { groupControl, pillarAnchor, false },
  { groupTwoHands, pillarHandoff, true },
  { groupTwoHands, pillarJumptrill, true },
  { groupTwoHands, pillarTwoHandTrill, true },
} };

// The routines a player can start. A routine is the steps of the full routine
// that its filter accepts, in the order of the full routine, so adding a
// routine that is a plain filter of the steps is one more row here.
using StepFilter = bool (*)(const RoutineStep&);

struct RoutineDef
{
	std::string_view id;
	StepFilter includes;
};

const std::array<RoutineDef, 6> routineTable = { {
  { fullRoutineId, [](const RoutineStep&) { return true; } },
  { "speed", [](const RoutineStep& s) { return s.group == groupSpeed; } },
  { "control", [](const RoutineStep& s) { return s.group == groupControl; } },
  { "twohands", [](const RoutineStep& s) { return s.group == groupTwoHands; } },
  { "left", [](const RoutineStep& s) { return s.hand == handLeft; } },
  { "right", [](const RoutineStep& s) { return s.hand == handRight; } },
} };

auto
findRoutine(std::string_view id) -> const RoutineDef*
{
	for (const RoutineDef& def : routineTable) {
		if (def.id == id) {
			return &def;
		}
	}
	return nullptr;
}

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

// Byte length of the Unicode white-space character that starts s, or 0. The
// date text of an attempt is trimmed with the full Unicode White_Space set in
// UTF-8, as the contract of ScoreAttempt::dateTime in TrainingTypes.h says, so
// a day is read the same way here as by the progression rules. The set is
// spelled out because the C library's answer depends on the locale.
auto
leadingSpaceLength(std::string_view s) -> std::size_t
{
	if (s.empty()) {
		return 0;
	}
	const auto at = [&](std::size_t i) -> unsigned char {
		return i < s.size() ? static_cast<unsigned char>(s[i]) : 0;
	};
	const unsigned char b0 = at(0);
	if (b0 == ' ' || (b0 >= '\t' && b0 <= '\r')) {
		return 1;
	}
	if (b0 == 0xC2) {
		return (at(1) == 0x85 || at(1) == 0xA0) ? 2 : 0;
	}
	if (b0 == 0xE1) {
		return (at(1) == 0x9A && at(2) == 0x80) ? 3 : 0;
	}
	if (b0 == 0xE2) {
		if (at(1) == 0x80) {
			const unsigned char b2 = at(2);
			const bool space = (b2 >= 0x80 && b2 <= 0x8A) || b2 == 0xA8 ||
							   b2 == 0xA9 || b2 == 0xAF;
			return space ? 3 : 0;
		}
		return (at(1) == 0x81 && at(2) == 0x9F) ? 3 : 0;
	}
	if (b0 == 0xE3) {
		return (at(1) == 0x80 && at(2) == 0x80) ? 3 : 0;
	}
	return 0;
}

// Byte length of the white-space character that ends s, or 0.
auto
trailingSpaceLength(std::string_view s) -> std::size_t
{
	for (std::size_t len = 1; len <= 3 && len <= s.size(); ++len) {
		if (leadingSpaceLength(s.substr(s.size() - len)) == len) {
			return len;
		}
	}
	return 0;
}

auto
trimSpace(std::string_view s) -> std::string_view
{
	while (const std::size_t n = leadingSpaceLength(s)) {
		s.remove_prefix(n);
	}
	while (const std::size_t n = trailingSpaceLength(s)) {
		s.remove_suffix(n);
	}
	return s;
}

// True when the attempt's date text, trimmed of white space at both ends,
// starts with the local day.
auto
isDatedOn(const std::string& dateTime, std::string_view day) -> bool
{
	const std::string_view text = trimSpace(dateTime);
	return text.size() >= day.size() && text.substr(0, day.size()) == day;
}

// The length of a chart's click track in seconds: its rows rounded up to whole
// bars, as ClickTrackSynth counts them, plus the tail. A chart without a layout
// or rows is listed with no duration.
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
findChartFor(const Benchmark::CatalogIndex& catalog,
			 std::string_view pillar,
			 std::string_view hand,
			 int bpm) -> const Benchmark::Chart*
{
	for (const Benchmark::Chart& chart : catalog.charts) {
		if (chart.pillarId == pillar && chart.hand == hand &&
			chart.bpm == bpm) {
			return &chart;
		}
	}
	return nullptr;
}

// What today's attempts say about one chart.
struct TodayStatus
{
	bool played = false;
	bool passed = false;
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

// One two-hand play: the attempts that share a scoreKey.
struct BothHandsPlay
{
	bool hasLeft = false;
	bool leftPass = false;
	bool hasRight = false;
	bool rightPass = false;
	bool otherPass = false;
};

auto
todayStatusOfChart(const std::vector<ScoreAttempt>& attempts,
				   const std::string& chartKey,
				   std::string_view stepHand,
				   std::string_view today) -> TodayStatus
{
	TodayStatus status;
	if (today.empty() || chartKey.empty()) {
		return status;
	}

	if (stepHand != handBoth) {
		for (const ScoreAttempt& a : attempts) {
			if (a.chartKey != chartKey || !isDatedOn(a.dateTime, today)) {
				continue;
			}
			status.played = true;
			if (a.qualifiesPass) {
				status.passed = true;
			}
			keepBest(stepHand == handRight ? status.bestWifeRight
										   : status.bestWifeLeft,
					 a.overallWife);
		}
		return status;
	}

	std::map<std::string, BothHandsPlay> plays;
	for (const ScoreAttempt& a : attempts) {
		if (a.chartKey != chartKey || !isDatedOn(a.dateTime, today)) {
			continue;
		}
		status.played = true;
		if (a.hand == handLeft) {
			keepBest(status.bestWifeLeft, a.overallWife);
		} else if (a.hand == handRight) {
			keepBest(status.bestWifeRight, a.overallWife);
		}
		if (a.scoreKey.empty()) {
			if (a.qualifiesPass) {
				status.passed = true;
			}
			continue;
		}
		BothHandsPlay& play = plays[a.scoreKey];
		if (a.hand == handLeft) {
			play.hasLeft = true;
			play.leftPass = play.leftPass || a.qualifiesPass;
		} else if (a.hand == handRight) {
			play.hasRight = true;
			play.rightPass = play.rightPass || a.qualifiesPass;
		} else {
			play.otherPass = play.otherPass || a.qualifiesPass;
		}
	}
	for (const auto& entry : plays) {
		const BothHandsPlay& play = entry.second;
		if (play.hasLeft && play.hasRight) {
			if (play.leftPass && play.rightPass) {
				status.passed = true;
			}
		} else if (play.leftPass || play.rightPass || play.otherPass) {
			status.passed = true;
		}
	}
	return status;
}

// The first step that is not done is Next, whether or not it was played; the
// steps after it are Played or Queued.
void
assignStates(std::vector<RoutineStep>& steps)
{
	bool nextTaken = false;
	for (RoutineStep& step : steps) {
		if (step.passedToday) {
			step.state = StepState::Done;
		} else if (!nextTaken) {
			step.state = StepState::Next;
			nextTaken = true;
		} else if (step.playedToday) {
			step.state = StepState::Played;
		} else {
			step.state = StepState::Queued;
		}
	}
}

} // namespace

auto
stepStateId(StepState state) -> std::string_view
{
	switch (state) {
		case StepState::Done:
			return "done";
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
				std::string_view localDate) -> std::vector<RoutineStep>
{
	const std::string_view today =
	  isLocalDate(localDate) ? localDate : std::string_view();
	const std::vector<ScoreAttempt> noAttempts;

	std::vector<RoutineStep> steps;
	const auto addStep =
	  [&](const SlotDef& slot, std::string_view hand, int bpm) {
		  RoutineStep step;
		  step.fullIndex = static_cast<int>(steps.size());
		  step.group = std::string(slot.group);
		  step.pillarId = std::string(slot.pillar);
		  step.hand = std::string(hand);
		  step.bpm = bpm;

		  const Benchmark::Chart* chart =
			findChartFor(catalog, slot.pillar, hand, bpm);
		  if (chart) {
			  step.chartFound = true;
			  step.chartKey = chart->chartKey;
			  step.title = chart->title;
			  step.durationSec = chartDurationSec(*chart);
		  }

		  const auto list =
			result.attemptsByPillar.find(std::string(slot.pillar));
		  const TodayStatus status = todayStatusOfChart(
			list == result.attemptsByPillar.end() ? noAttempts : list->second,
			step.chartKey,
			hand,
			today);
		  step.playedToday = status.played;
		  step.passedToday = status.passed;
		  step.bestWifeLeftToday = status.bestWifeLeft;
		  step.bestWifeRightToday = status.bestWifeRight;
		  steps.push_back(std::move(step));
	  };

	for (const SlotDef& slot : slotTable) {
		// A result without the pillar is the starting state, as for a pillar
		// without attempts.
		const PillarSummary* summary = nullptr;
		for (const PillarSummary& p : result.pillars) {
			if (p.id == slot.pillar) {
				summary = &p;
			}
		}
		if (slot.bothHands) {
			addStep(
			  slot, handBoth, summary ? summary->unlockedWorkingBpm : minBpm);
		} else {
			addStep(
			  slot, handLeft, summary ? summary->left.workingBpm : minBpm);
			addStep(
			  slot, handRight, summary ? summary->right.workingBpm : minBpm);
		}
	}
	assignStates(steps);
	return steps;
}

auto
routineIds() -> std::vector<std::string_view>
{
	std::vector<std::string_view> ids;
	ids.reserve(routineTable.size());
	for (const RoutineDef& def : routineTable) {
		ids.push_back(def.id);
	}
	return ids;
}

auto
stepsOfRoutine(std::string_view id, const std::vector<RoutineStep>& fullSteps)
  -> std::vector<RoutineStep>
{
	std::vector<RoutineStep> steps;
	const RoutineDef* def = findRoutine(id);
	if (!def) {
		return steps;
	}
	for (const RoutineStep& step : fullSteps) {
		if (def->includes(step)) {
			steps.push_back(step);
		}
	}
	assignStates(steps);
	return steps;
}

auto
summarizeRoutine(std::string_view id, const std::vector<RoutineStep>& fullSteps)
  -> RoutineSummary
{
	RoutineSummary summary;
	summary.id = std::string(id);
	const std::vector<RoutineStep> steps = stepsOfRoutine(id, fullSteps);
	summary.stepCount = static_cast<int>(steps.size());
	double total = 0.0;
	double remaining = 0.0;
	for (std::size_t i = 0; i < steps.size(); ++i) {
		total += steps[i].durationSec;
		if (steps[i].passedToday) {
			++summary.doneCount;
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
summarizeRoutines(const std::vector<RoutineStep>& fullSteps)
  -> std::vector<RoutineSummary>
{
	std::vector<RoutineSummary> summaries;
	summaries.reserve(routineTable.size());
	for (const RoutineDef& def : routineTable) {
		summaries.push_back(summarizeRoutine(def.id, fullSteps));
	}
	return summaries;
}

} // namespace Training
