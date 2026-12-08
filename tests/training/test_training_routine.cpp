// sources: src/Etterna/Models/Training/TrainingRoutine.cpp
// sources: src/Etterna/Models/Training/TrainingModel.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the daily steps: the 17 four-key steps and the 27
// seven-key steps with their order, the routines that select them, the
// durations, what today's attempts make of a step, the chart a step offers
// across versions of a family, and fixed scenarios over eleven of the
// four-key steps with reference results pinned in this file. Run from the
// repository root.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingRoutine.h"
#include "Etterna/Models/Training/TrainingModel.h"
#include "sha1_for_tests.h"

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace Training;

namespace {

int failures = 0;

void
check(bool ok, const std::string& what)
{
	if (!ok) {
		++failures;
		std::printf("FAIL: %s\n", what.c_str());
	}
}

template<typename A, typename B>
void
checkEqual(const A& got, const B& want, const std::string& what)
{
	if (!(got == want)) {
		++failures;
		std::ostringstream out;
		out << "FAIL: " << what << ": got [" << got << "] want [" << want
			<< "]";
		std::printf("%s\n", out.str().c_str());
	}
}

// Bit-exact comparison, so a last-bit rounding difference fails.
void
checkBits(double got, double want, const std::string& what)
{
	if (std::memcmp(&got, &want, sizeof got) != 0) {
		++failures;
		std::printf(
		  "FAIL: %s: got [%.17g] want [%.17g]\n", what.c_str(), got, want);
	}
}

auto
join(const std::vector<std::string>& items) -> std::string
{
	std::string out;
	for (const std::string& item : items) {
		out += out.empty() ? item : "," + item;
	}
	return out;
}

auto
joinInts(const std::vector<int>& items) -> std::string
{
	std::vector<std::string> text;
	for (int item : items) {
		text.push_back(std::to_string(item));
	}
	return join(text);
}

auto
sformat(const char* format, ...) -> std::string
{
	char buf[512];
	std::va_list args;
	va_start(args, format);
	std::vsnprintf(buf, sizeof buf, format, args);
	va_end(args);
	return buf;
}

const double qnan = std::numeric_limits<double>::quiet_NaN();

// The number of steps of the four-key full routine.
constexpr std::size_t fullStepCount = 17;
// The number of steps of the seven-key full routine.
constexpr std::size_t sevenKeyStepCount = 27;

// The catalog of every benchmark chart, built once, with the time each part of
// the first build took.
struct BuiltCatalog
{
	Benchmark::CatalogIndex index;
	double buildMs = 0.0;
	double indexMs = 0.0;
};

auto
builtCatalog() -> const BuiltCatalog&
{
	static const BuiltCatalog built = [] {
		using Clock = std::chrono::steady_clock;
		BuiltCatalog out;
		const auto start = Clock::now();
		std::vector<Benchmark::Chart> charts = Benchmark::buildCatalog(
		  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
		const auto afterBuild = Clock::now();
		out.index = Benchmark::indexCatalog(std::move(charts));
		const auto afterIndex = Clock::now();
		out.buildMs =
		  std::chrono::duration<double, std::milli>(afterBuild - start).count();
		out.indexMs =
		  std::chrono::duration<double, std::milli>(afterIndex - afterBuild)
			.count();
		return out;
	}();
	return built;
}

auto
catalog() -> const Benchmark::CatalogIndex&
{
	return builtCatalog().index;
}

// True when the catalog's families of a pillar play one chart for both hands.
auto
isBothHandsPillar(std::string_view pillar) -> bool
{
	for (const Benchmark::FamilyDef& family : Benchmark::families()) {
		if (family.pillarId == pillar) {
			return family.hand == handBoth;
		}
	}
	return false;
}

// The chart key of a pillar's chart for a hand at a tempo, of the current
// version of its family and, for a pillar with a chart per owner of the center
// key, of the family of that owner; a pillar with one chart for both hands has
// the chart under the hand "both".
auto
keyOf(std::string_view pillar,
	  std::string_view hand,
	  int bpm,
	  std::string_view owner = {}) -> std::string
{
	const std::string_view chartHand =
	  isBothHandsPillar(pillar) ? handBoth : hand;
	for (const Benchmark::Chart& chart : catalog().charts) {
		if (chart.current && chart.pillarId == pillar &&
			chart.hand == chartHand && chart.bpm == bpm &&
			chart.centerKeyHand == owner) {
			return chart.chartKey;
		}
	}
	return std::string();
}

// The chart key of an earlier or later version of a four-key family.
auto
keyOfVersion(std::string_view pillar,
			 std::string_view hand,
			 int bpm,
			 int version) -> std::string
{
	const std::string_view chartHand =
	  isBothHandsPillar(pillar) ? handBoth : hand;
	for (const Benchmark::Chart& chart : catalog().charts) {
		if (chart.pillarId == pillar && chart.hand == chartHand &&
			chart.bpm == bpm && chart.version == version) {
			return chart.chartKey;
		}
	}
	return std::string();
}

// One attempt of a hand on the chart of its pillar. The pass flag and the
// verdict are set directly, as the rules would have left them for a play at the
// hand's working tempo: a clean pass is a counted pass, anything else is not.
// A result built with evaluateAll() overwrites both.
auto
attempt(std::string_view pillar,
		std::string_view hand,
		int bpm,
		const std::string& dateTime,
		const std::string& scoreKey,
		double wife,
		bool pass) -> ScoreAttempt
{
	ScoreAttempt a;
	a.scoreKey = scoreKey;
	a.chartKey = keyOf(pillar, hand, bpm);
	a.pillarId = std::string(pillar);
	a.hand = std::string(hand);
	a.bpm = bpm;
	a.dateTime = dateTime;
	a.overallWife = wife;
	a.xmlWife = wife;
	a.etternaValid = true;
	a.grade = "Tier03";
	a.completion = 1.0;
	a.hasReplay = true;
	a.half1.half = 1;
	a.half1.wifePercent = wife;
	a.half2.half = 2;
	a.half2.wifePercent = wife;
	a.qualifiesPass = pass;
	a.verdict.kind =
	  pass ? VerdictKind::CleanPassProgress : VerdictKind::NotPassed;
	return a;
}

// A result where every pillar is at the starting state and has no attempts.
auto
freshResult() -> EvaluationResult
{
	return evaluateAll({});
}

auto
summaryOf(EvaluationResult& r, std::string_view pillar) -> PillarSummary&
{
	for (PillarSummary& p : r.pillars) {
		if (p.id == pillar) {
			return p;
		}
	}
	check(false, "pillar not found: " + std::string(pillar));
	return r.pillars.front();
}

auto
stateIds(const std::vector<RoutineStep>& steps) -> std::string
{
	std::vector<std::string> ids;
	for (const RoutineStep& step : steps) {
		ids.emplace_back(stepStateId(step.state));
	}
	return join(ids);
}

auto
fullIndexes(const std::vector<RoutineStep>& steps) -> std::string
{
	std::vector<int> indexes;
	for (const RoutineStep& step : steps) {
		indexes.push_back(step.fullIndex);
	}
	return joinInts(indexes);
}

constexpr const char* today = "2026-03-15";

// ---------------------------------------------------------------------------
// The steps and the routines.

// The four-key steps spelled out: group, pillar, hand.
struct StepWant
{
	const char* group;
	const char* pillar;
	const char* hand;
};

const StepWant fullOrder[] = {
	{ "speed", "trill", "left" },
	{ "speed", "trill", "right" },
	{ "speed", "triples", "left" },
	{ "speed", "triples", "right" },
	{ "speed", "double", "left" },
	{ "speed", "double", "right" },
	{ "control", "paradiddle", "left" },
	{ "control", "paradiddle", "right" },
	{ "control", "bracket", "left" },
	{ "control", "bracket", "right" },
	{ "control", "anchor", "left" },
	{ "control", "anchor", "right" },
	{ "twohands", "handoff", "both" },
	{ "twohands", "jumptrill", "both" },
	{ "twohands", "twohandtrill", "both" },
	{ "twohands", "chordroll", "both" },
	{ "twohands", "chordjack", "both" },
};

void
testFreshPlayer()
{
	const std::vector<RoutineStep> steps =
	  buildDailySteps(freshResult(), catalog(), today);
	checkEqual(steps.size(), fullStepCount, "step count");
	if (steps.size() != fullStepCount) {
		return;
	}
	for (std::size_t i = 0; i < steps.size(); ++i) {
		const RoutineStep& s = steps[i];
		const std::string what = sformat("fresh step %zu", i);
		checkEqual(s.fullIndex, static_cast<int>(i), what + " index");
		checkEqual(s.group, std::string(fullOrder[i].group), what + " group");
		checkEqual(
		  s.pillarId, std::string(fullOrder[i].pillar), what + " pillar");
		checkEqual(s.hand, std::string(fullOrder[i].hand), what + " hand");
		checkEqual(s.bpm, 60, what + " tempo");
		check(s.chartFound, what + " has a chart");
		check(!s.chartKey.empty() && s.chartKey[0] == 'X', what + " chart key");
		check(!s.title.empty(), what + " title");
		check(s.durationSec > 0.0, what + " duration");
		checkBits(s.passGoalPercent, 97.0, what + " pass goal");
		check(!s.playedToday && !s.passedToday, what + " nothing played");
		check(!s.bestWifeLeftToday && !s.bestWifeRightToday,
			  what + " no best accuracy");
		checkEqual(std::string(stepStateId(s.state)),
				   std::string(i == 0 ? "next" : "queued"),
				   what + " state");
	}
	checkEqual(
	  steps[0].title, std::string("Left Trill 060 BPM"), "first title");
	checkEqual(steps[14].title,
			   std::string("Two-Hand Trills V2 060 BPM"),
			   "the two-hand trill step offers the second version");
	checkEqual(steps[13].title,
			   std::string("Jumptrills V2 060 BPM"),
			   "the jumptrill step offers the second version");
	checkBits(steps[0].passGoalPercent,
			  cleanPassWifeMin,
			  "the pass goal is the clean-pass threshold");

	// Every step names a chart of the catalog for its own pillar, hand and
	// tempo.
	for (const RoutineStep& s : steps) {
		check(s.chartKey == keyOf(s.pillarId, s.hand, s.bpm),
			  "step " + std::to_string(s.fullIndex) + " chart key");
	}
	checkEqual(std::string(stepStateId(StepState::Done)),
			   std::string("done"),
			   "state id done");
	checkEqual(std::string(stepStateId(StepState::Played)),
			   std::string("played"),
			   "state id played");
}

void
testRoutineMemberships()
{
	const std::vector<RoutineStep> full =
	  buildDailySteps(freshResult(), catalog(), today);

	std::vector<std::string> ids;
	for (std::string_view id : routineIds()) {
		ids.emplace_back(id);
	}
	checkEqual(
	  join(ids), std::string("full,speed,control,twohands,left,right"), "ids");

	struct Want
	{
		const char* id;
		const char* indexes;
	};
	const Want wants[] = {
		{ "full", "0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16" },
		{ "speed", "0,1,2,3,4,5" },
		{ "control", "6,7,8,9,10,11" },
		{ "twohands", "12,13,14,15,16" },
		{ "left", "0,2,4,6,8,10" },
		{ "right", "1,3,5,7,9,11" },
	};
	for (const Want& w : wants) {
		const std::vector<RoutineStep> steps = stepsOfRoutine(w.id, full);
		checkEqual(fullIndexes(steps),
				   std::string(w.indexes),
				   std::string("routine ") + w.id + " members");
		// Every selected step is the step of the full routine.
		for (const RoutineStep& s : steps) {
			const RoutineStep& fullStep =
			  full[static_cast<std::size_t>(s.fullIndex)];
			check(s.pillarId == fullStep.pillarId && s.hand == fullStep.hand &&
					s.chartKey == fullStep.chartKey && s.bpm == fullStep.bpm,
				  std::string("routine ") + w.id + " keeps step " +
					std::to_string(s.fullIndex));
		}
	}

	// The members of the hand routines are the one-hand pillars only.
	for (const RoutineStep& s : stepsOfRoutine("left", full)) {
		check(s.hand == "left" && !isBothHandsPillar(s.pillarId),
			  "left routine holds left-hand steps only");
	}
	for (const RoutineStep& s : stepsOfRoutine("twohands", full)) {
		check(s.hand == "both", "twohands holds both-hands steps only");
	}

	// Every pillar of the rules is in the full routine exactly once.
	for (std::string_view id : pillarIds) {
		int count = 0;
		for (const RoutineStep& s : full) {
			count += s.pillarId == id ? 1 : 0;
		}
		checkEqual(count,
				   isBothHandsPillar(id) ? 1 : 2,
				   "steps of pillar " + std::string(id));
	}

	// The long note pillars have no routine slot: the routines keep their
	// seventeen steps of the eleven rated four-key pillars.
	checkEqual(full.size(), fullStepCount, "routine step count");
	for (const UnratedPillarDef& def : unratedPillarDefs) {
		for (const RoutineStep& s : full) {
			check(s.pillarId != def.pillarId,
				  "no step names the unrated pillar " +
					std::string(def.pillarId));
		}
	}

	// The slots agree with the catalog: a pillar has charts for both hands
	// exactly when its chart is the hand "both".
	for (const RoutineStep& s : full) {
		bool hasFamily = false;
		for (const Benchmark::FamilyDef& family : Benchmark::families()) {
			hasFamily = hasFamily || (family.pillarId == s.pillarId &&
									  family.hand == s.hand);
		}
		check(hasFamily,
			  "step " + std::to_string(s.fullIndex) + " has a catalog family");
	}

	checkEqual(stepsOfRoutine("nope", full).size(),
			   static_cast<std::size_t>(0),
			   "an unknown routine is empty");
	checkEqual(stepsOfRoutine("", full).size(),
			   static_cast<std::size_t>(0),
			   "an empty id is an unknown routine");
	checkEqual(stepsOfRoutine("Full", full).size(),
			   static_cast<std::size_t>(0),
			   "ids are lowercase and exact");
	checkEqual(stepsOfRoutine("full", {}).size(),
			   static_cast<std::size_t>(0),
			   "a routine of no steps is empty");
	const RoutineSummary none = summarizeRoutine("nope", full);
	check(none.stepCount == 0 && none.doneCount == 0 && !none.firstOpenIndex,
		  "an unknown routine has an empty summary");
	checkBits(none.totalSeconds, 0.0, "unknown routine total");
}

// ---------------------------------------------------------------------------
// Durations: (bars * 4 + 2) beats at the chart's tempo, to hundredths.

void
testDurations()
{
	EvaluationResult r = freshResult();
	// Left trill: 66 bars, so 266 beats; at 60 BPM that is 266 s and at 65 BPM
	// 266 * 60 / 65 = 245.538... s.
	summaryOf(r, pillarTrill).left.workingBpm = 65;
	// Handoff: 68 bars, so 274 beats; at 300 BPM 274 * 60 / 300 = 54.8 s.
	summaryOf(r, pillarHandoff).unlockedWorkingBpm = 300;
	// Triples: 67 bars, so 270 beats; at 70 BPM 270 * 60 / 70 = 231.428... s.
	summaryOf(r, pillarTriples).right.workingBpm = 70;
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkBits(steps[0].durationSec, 245.54, "left trill at 65 BPM");
	checkBits(steps[1].durationSec, 266.0, "right trill at 60 BPM");
	checkBits(steps[3].durationSec, 231.43, "right triples at 70 BPM");
	checkBits(steps[12].durationSec, 54.8, "handoff at 300 BPM");
	// The second version of the jumptrill: 1 bar of lead-in, 12 sections of 5
	// bars and 11 bars of rest, so 72 bars and 290 beats.
	checkBits(steps[13].durationSec, 290.0, "jumptrill at 60 BPM");
	// The second version of the two-hand trill: 1 + 16 * 4 + 15 = 80 bars, 322
	// beats.
	checkBits(steps[14].durationSec, 322.0, "two-hand trill at 60 BPM");
	// Chord roll: 1 + 2 * 32 + 1 = 66 bars, 266 beats. Chordjack: 1 + 8 * 8 +
	// 7 = 72 bars, 290 beats.
	checkBits(steps[15].durationSec, 266.0, "chord roll at 60 BPM");
	checkBits(steps[16].durationSec, 290.0, "chordjack at 60 BPM");

	// A chart reports the same length on its own as its routine step does.
	const Benchmark::CatalogIndex& all = catalog();
	for (const std::size_t i :
		 { std::size_t{ 0 }, std::size_t{ 3 }, std::size_t{ 12 } }) {
		const auto found = all.byKey.find(steps[i].chartKey);
		check(found != all.byKey.end(), "the step's chart is in the catalog");
		if (found != all.byKey.end()) {
			checkBits(chartDurationSec(all.charts[found->second]),
					  steps[i].durationSec,
					  "a chart's own length equals its step's");
		}
	}
	// One input missing at a time, so each guard is tested on its own.
	if (!all.charts.empty()) {
		Benchmark::Chart noTempo = all.charts[0];
		noTempo.bpm = 0;
		checkBits(chartDurationSec(noTempo),
				  0.0,
				  "a chart without a tempo has no length");
		Benchmark::Chart noLayout = all.charts[0];
		noLayout.layout = nullptr;
		checkBits(chartDurationSec(noLayout),
				  0.0,
				  "a chart without a layout has no length");
		Benchmark::Chart noRows = all.charts[0];
		noRows.layout = std::make_shared<const Benchmark::Layout>();
		checkBits(
		  chartDurationSec(noRows), 0.0, "a chart without rows has no length");
	}

	// The totals of a fresh player, summed from the hand-computed charts:
	// 2 * (266 + 270 + 266 + 266 + 138 + 134) + 274 + 290 + 322 + 266 + 290.
	const std::vector<RoutineStep> fresh =
	  buildDailySteps(freshResult(), catalog(), today);
	const RoutineSummary full = summarizeRoutine("full", fresh);
	checkBits(full.totalSeconds, 4122.0, "full routine total");
	checkBits(full.remainingSeconds, 4122.0, "full routine remaining");
	const RoutineSummary two = summarizeRoutine("twohands", fresh);
	checkBits(two.totalSeconds, 1442.0, "twohands total");
	checkEqual(two.stepCount, 5, "twohands step count");
	checkEqual(two.doneCount, 0, "twohands done");
	check(two.firstOpenIndex && *two.firstOpenIndex == 0,
		  "twohands first open");
	checkBits(
	  summarizeRoutine("speed", fresh).totalSeconds, 1604.0, "speed total");

	// Fractional step durations: the speed routine at left trill 65, right
	// trill 60, left triples 60, right triples 70 and both double hands at 90
	// BPM. Double is 266 beats, so at 90 BPM 266 * 60 / 90 = 177.333... s,
	// which is 177.33 s. The steps are 245.54 + 266 + 270 + 231.43 + 177.33 +
	// 177.33 = 1367.63 s. Summed as binary doubles in that order the result is
	// 1367.6299999999999, so the summary must round it back to the hundredth.
	summaryOf(r, pillarDouble).left.workingBpm = 90;
	summaryOf(r, pillarDouble).right.workingBpm = 90;
	const std::vector<RoutineStep> fractional =
	  buildDailySteps(r, catalog(), today);
	const RoutineSummary speed = summarizeRoutine("speed", fractional);
	checkBits(speed.totalSeconds, 1367.63, "speed total with fractions");
	checkBits(
	  speed.remainingSeconds, 1367.63, "speed remaining with fractions");
}

// ---------------------------------------------------------------------------
// The tempo of a both-hands step is the slower hand's.

// A play of the handoff chart that fast-tracks one hand at the starting
// tempo.
void
testBothHandsStepUsesTheSlowerHand()
{
	for (int leftFirst = 0; leftFirst < 2; ++leftFirst) {
		const std::string_view hand = leftFirst ? handLeft : handRight;
		ScoreAttempt a = attempt(
		  pillarHandoff, hand, 60, "2026-03-15 10:00:00", "P1", 99.0, false);
		const EvaluationResult r = evaluateAll({ a });
		const PillarSummary* p = nullptr;
		for (const PillarSummary& s : r.pillars) {
			if (s.id == pillarHandoff) {
				p = &s;
			}
		}
		if (!p) {
			check(false, "handoff summary missing");
			return;
		}
		const std::string what =
		  std::string("handoff after ") + std::string(hand) + " advanced";
		checkEqual(std::max(p->left.workingBpm, p->right.workingBpm),
				   65,
				   what + ": one hand is at 65");
		checkEqual(p->unlockedWorkingBpm, 60, what + ": unlocked is 60");

		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		checkEqual(steps[12].bpm, 60, what + ": the step uses the slower hand");
		checkEqual(steps[12].workingBpm,
				   60,
				   what + ": the working tempo is the slower hand's");
		checkEqual(steps[12].chartKey,
				   keyOf(pillarHandoff, handBoth, 60),
				   what + ": the step's chart");
		// The unlocked tempo, and so the working chart, moves only when the
		// slower hand advances, so the step stays on the 60 chart here.
	}

	// With both hands at different tempos the one-hand pillars use each
	// hand's own tempo.
	EvaluationResult r = freshResult();
	summaryOf(r, pillarTrill).left.workingBpm = 80;
	summaryOf(r, pillarTrill).right.workingBpm = 75;
	summaryOf(r, pillarJumptrill).left.workingBpm = 90;
	summaryOf(r, pillarJumptrill).right.workingBpm = 85;
	summaryOf(r, pillarJumptrill).unlockedWorkingBpm = 85;
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkEqual(steps[0].bpm, 80, "left trill uses the left hand's tempo");
	checkEqual(steps[1].bpm, 75, "right trill uses the right hand's tempo");
	checkEqual(steps[13].bpm, 85, "jumptrill uses the unlocked tempo");
	checkEqual(steps[0].workingBpm, 80, "left trill working tempo");
	checkEqual(steps[1].workingBpm, 75, "right trill working tempo");
	checkEqual(steps[13].workingBpm, 85, "jumptrill working tempo");
	checkEqual(steps[13].chartKey,
			   keyOf(pillarJumptrill, handBoth, 85),
			   "jumptrill chart at 85");
}

// ---------------------------------------------------------------------------
// A day with plays.

void
testMixedDay()
{
	EvaluationResult r = freshResult();
	auto add = [&](const ScoreAttempt& a) {
		r.attemptsByPillar[a.pillarId].push_back(a);
	};
	const std::string morning = "2026-03-15 09:00:00";
	const std::string noon = "2026-03-15 12:00:00";

	// Left trill: tried today, not passed. A counted play settles the step.
	add(attempt(pillarTrill, handLeft, 60, morning, "T1", 96.2, false));
	// Right trill: a failed and a passed play today.
	add(attempt(pillarTrill, handRight, 60, morning, "T2", 98.1, false));
	add(attempt(pillarTrill, handRight, 60, noon, "T3", 97.5, true));
	// Left triples: passed yesterday, which does not count today.
	add(attempt(
	  pillarTriples, handLeft, 60, "2026-03-14 23:59:59", "Y1", 99.0, true));
	// Right triples: a non-finite accuracy counts as played, with no best, and
	// settles nothing because the rules ignore it.
	ScoreAttempt nonFinite =
	  attempt(pillarTriples, handRight, 60, noon, "N1", qnan, false);
	nonFinite.verdict.kind = VerdictKind::NonFiniteIgnored;
	add(nonFinite);
	// Left double: tried today, not passed.
	add(attempt(pillarDouble, handLeft, 60, noon, "D1", 95.0, false));
	// Handoff: one play with a left pass and a right fail, then one play where
	// both hands pass.
	add(attempt(pillarHandoff, handLeft, 60, morning, "H1", 98.0, true));
	add(attempt(pillarHandoff, handRight, 60, morning, "H1", 94.0, false));
	add(attempt(pillarHandoff, handLeft, 60, noon, "H2", 97.2, true));
	add(attempt(pillarHandoff, handRight, 60, noon, "H2", 97.9, true));
	// Jumptrill: a play with a left attempt only, which passes.
	add(attempt(pillarJumptrill, handLeft, 60, noon, "J1", 97.4, true));
	// Two-hand trill: an attempt with no score key passes on its own.
	add(attempt(pillarTwoHandTrill, handRight, 60, noon, "", 97.6, true));

	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkEqual(
	  stateIds(steps),
	  std::string("played,done,next,queued,played,queued,queued,queued,"
				  "queued,queued,queued,queued,done,done,done,queued,"
				  "queued"),
	  "mixed day states");
	if (steps.size() != fullStepCount) {
		return;
	}
	check(steps[0].playedToday && !steps[0].passedToday, "left trill played");
	check(steps[1].playedToday && steps[1].passedToday, "right trill passed");
	check(!steps[2].playedToday && !steps[2].passedToday,
		  "yesterday's pass does not count");
	check(steps[3].playedToday && !steps[3].passedToday,
		  "a non-finite play is played");
	check(steps[12].playedToday && steps[12].passedToday, "handoff passed");
	check(steps[13].playedToday && steps[13].passedToday, "jumptrill passed");
	check(steps[14].playedToday && steps[14].passedToday,
		  "two-hand trill passed");

	check(steps[0].bestWifeLeftToday && !steps[0].bestWifeRightToday,
		  "left trill fills only the left best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 96.2, "left trill best");
	}
	check(steps[1].bestWifeRightToday && !steps[1].bestWifeLeftToday,
		  "right trill fills only the right best");
	if (steps[1].bestWifeRightToday) {
		checkBits(*steps[1].bestWifeRightToday,
				  98.1,
				  "right trill best is the highest");
	}
	check(!steps[3].bestWifeRightToday, "no best from a non-finite accuracy");
	check(steps[12].bestWifeLeftToday && steps[12].bestWifeRightToday,
		  "handoff fills both bests");
	if (steps[12].bestWifeLeftToday && steps[12].bestWifeRightToday) {
		checkBits(*steps[12].bestWifeLeftToday, 98.0, "handoff left best");
		checkBits(*steps[12].bestWifeRightToday, 97.9, "handoff right best");
	}

	// Only today's date text counts: a day later nothing is played.
	const std::vector<RoutineStep> next =
	  buildDailySteps(r, catalog(), "2026-03-16");
	checkEqual(stateIds(next),
			   std::string("next,queued,queued,queued,queued,queued,queued,"
						   "queued,queued,queued,queued,queued,queued,queued,"
						   "queued,queued,queued"),
			   "the next day starts over");

	// The summaries.
	const RoutineSummary full = summarizeRoutine("full", steps);
	checkEqual(full.stepCount, 17, "full step count");
	checkEqual(full.doneCount, 4, "full done");
	checkEqual(full.settledCount, 6, "full settled");
	check(full.firstOpenIndex && *full.firstOpenIndex == 2, "full first open");
	checkBits(full.totalSeconds, 4122.0, "full total");
	// The settled steps are left trill (266), right trill (266), left double
	// (266) and the three both-hands steps (274 + 290 + 322).
	checkBits(full.remainingSeconds, 2438.0, "full remaining");

	// The chord roll and the chordjack are not played: they stay open after the
	// three steps that are done.
	const RoutineSummary two = summarizeRoutine("twohands", steps);
	checkEqual(two.doneCount, 3, "twohands done");
	check(two.firstOpenIndex && *two.firstOpenIndex == 3,
		  "twohands first open is the chord roll");
	checkBits(two.remainingSeconds, 556.0, "twohands remaining");
	checkEqual(stateIds(stepsOfRoutine("twohands", steps)),
			   std::string("done,done,done,next,queued"),
			   "twohands states");

	// The right-hand routine's next step is its own first open step.
	const std::vector<RoutineStep> right = stepsOfRoutine("right", steps);
	checkEqual(stateIds(right),
			   std::string("done,next,queued,queued,queued,queued"),
			   "right routine states");
	const RoutineSummary rightSummary = summarizeRoutine("right", steps);
	check(rightSummary.firstOpenIndex && *rightSummary.firstOpenIndex == 1,
		  "right routine first open");
	checkEqual(rightSummary.doneCount, 1, "right routine done");

	// The left-hand routine's first step was played but not passed, which
	// settles it; the next one is the first left step with no counted play.
	checkEqual(stateIds(stepsOfRoutine("left", steps)),
			   std::string("played,next,played,queued,queued,queued"),
			   "left routine states");

	// All summaries, in the order of the ids.
	const std::vector<RoutineSummary> all = summarizeRoutines(steps);
	checkEqual(all.size(), routineIds().size(), "one summary per routine");
	if (all.size() == routineIds().size()) {
		for (std::size_t i = 0; i < all.size(); ++i) {
			checkEqual(all[i].id, std::string(routineIds()[i]), "summary id");
		}
	}
}

// The both-hands pass rule over the shapes a day's plays take: both hands in
// one play, one hand only, another hand name, no score key, and two plays
// whose passing hands must not combine.
void
testBothHandsPassRules()
{
	const std::string at = "2026-03-15 10:00:00";
	struct Case
	{
		const char* name;
		std::vector<ScoreAttempt> attempts;
		bool played;
		bool passed;
	};
	const auto a =
	  [&](std::string_view hand, const std::string& key, bool pass) {
		  return attempt(pillarHandoff, hand, 60, at, key, 97.5, pass);
	  };
	const std::vector<Case> cases = {
		{ "both hands pass",
		  { a(handLeft, "K", true), a(handRight, "K", true) },
		  true,
		  true },
		{ "left passes, right fails",
		  { a(handLeft, "K", true), a(handRight, "K", false) },
		  true,
		  false },
		{ "right passes, left fails",
		  { a(handLeft, "K", false), a(handRight, "K", true) },
		  true,
		  false },
		{ "only a left attempt, passing",
		  { a(handLeft, "K", true) },
		  true,
		  true },
		{ "only a right attempt, failing",
		  { a(handRight, "K", false) },
		  true,
		  false },
		{ "another hand name, passing",
		  { a(handBoth, "K", true) },
		  true,
		  true },
		{ "no key, passing", { a(handLeft, "", true) }, true, true },
		{ "no key, failing", { a(handLeft, "", false) }, true, false },
		{ "two one-hand plays, each passing",
		  { a(handLeft, "K1", true), a(handRight, "K2", true) },
		  true,
		  true },
		{ "left, right and another hand in one play, left and right pass",
		  { a(handLeft, "K", true),
			a(handRight, "K", true),
			a(handBoth, "K", false) },
		  true,
		  true },
		{ "left, right and another hand in one play, only right and the other "
		  "pass",
		  { a(handLeft, "K", false),
			a(handRight, "K", true),
			a(handBoth, "K", true) },
		  true,
		  false },
		{ "two plays, left of the first and right of the second fail",
		  { a(handLeft, "K1", true),
			a(handRight, "K1", false),
			a(handLeft, "K2", false),
			a(handRight, "K2", true) },
		  true,
		  false },
		{ "no attempts", {}, false, false },
	};
	for (const Case& c : cases) {
		EvaluationResult r = freshResult();
		r.attemptsByPillar[std::string(pillarHandoff)] = c.attempts;
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		const std::string what = std::string("handoff: ") + c.name;
		checkEqual(steps[12].playedToday, c.played, what + " played");
		checkEqual(steps[12].passedToday, c.passed, what + " passed");
	}
}

// When a hand advances during the day, its step stays the chart that was
// passed, done, and reports the new tempo as the hand's working tempo.
void
testTempoChangeDuringTheDay()
{
	ScoreAttempt left = attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "A1", 99.0, false);
	ScoreAttempt right = attempt(
	  pillarTrill, handRight, 60, "2026-03-15 09:30:00", "A2", 97.5, false);
	const EvaluationResult r = evaluateAll({ left, right });
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	if (steps.size() != fullStepCount) {
		check(false, "tempo change: expected the full routine");
		return;
	}
	// Left fast-tracked from 60 to 65 with its pass, so its step is the 60
	// chart that was passed and its working tempo is 65.
	checkEqual(steps[0].bpm, 60, "advanced hand's step tempo");
	checkEqual(steps[0].workingBpm, 65, "advanced hand's working tempo");
	checkEqual(steps[0].chartKey,
			   std::string("Xe33810dd5f57fc54c8087e85e9c75a04b9425688"),
			   "advanced hand's chart");
	checkEqual(steps[0].title,
			   std::string("Left Trill 060 BPM"),
			   "advanced hand's title");
	checkBits(steps[0].durationSec, 266.0, "advanced hand's duration");
	check(steps[0].playedToday && steps[0].passedToday,
		  "the passed chart is played and passed");
	checkEqual(std::string(stepStateId(steps[0].state)),
			   std::string("done"),
			   "the advanced step is done");
	check(steps[0].bestWifeLeftToday && !steps[0].bestWifeRightToday,
		  "the passed chart fills the left best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 99.0, "the passed chart's best");
	}
	// Right passed at 60 and stays at 60, so its step is done at 60.
	check(steps[1].bpm == 60 && steps[1].workingBpm == 60 &&
			steps[1].passedToday,
		  "unchanged hand is done");
	checkEqual(steps[1].chartKey,
			   std::string("X40fa8823b836255edd73f4525333bf05dc211993"),
			   "right trill chart");
	checkEqual(stateIds(steps).substr(0, 21),
			   std::string("done,done,next,queued"),
			   "tempo change states");
}

void
testMalformedLocalDate()
{
	EvaluationResult r = freshResult();
	r.attemptsByPillar[std::string(pillarTrill)].push_back(attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "T", 99.0, true));

	const std::vector<RoutineStep> good = buildDailySteps(r, catalog(), today);
	check(good[0].passedToday, "a well-formed date finds the pass");

	const char* malformed[] = { "",
								"2026-3-15",
								"2026-03-15 ",
								" 2026-03-15",
								"2026/03/15",
								"20260315",
								"today",
								"2026-03-1x",
								"2026-03-15 09:00:00",
								"2026-03" };
	for (const char* date : malformed) {
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), date);
		checkEqual(steps.size(),
				   fullStepCount,
				   std::string("steps for date [") + date + "]");
		bool anyPlayed = false;
		for (const RoutineStep& s : steps) {
			anyPlayed = anyPlayed || s.playedToday || s.passedToday;
		}
		check(!anyPlayed,
			  std::string("nothing played for date [") + date + "]");
		checkEqual(stateIds(steps).substr(0, 11),
				   std::string("next,queued"),
				   std::string("states for date [") + date + "]");
	}
}

// Attempts on the anchor steps, which are the last one-hand steps of the
// full routine.
void
testAnchorSteps()
{
	EvaluationResult r = freshResult();
	r.attemptsByPillar[std::string(pillarAnchor)].push_back(attempt(
	  pillarAnchor, handLeft, 60, "2026-03-15 09:00:00", "A1", 96.2, false));
	r.attemptsByPillar[std::string(pillarAnchor)].push_back(attempt(
	  pillarAnchor, handRight, 60, "2026-03-15 09:10:00", "A2", 97.6, true));
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkEqual(stateIds(steps),
			   std::string("next,queued,queued,queued,queued,queued,queued,"
						   "queued,queued,queued,played,done,queued,queued,"
						   "queued,queued,queued"),
			   "anchor states");
	if (steps.size() != fullStepCount) {
		return;
	}
	check(steps[10].playedToday && !steps[10].passedToday,
		  "left anchor played, not passed");
	check(steps[11].playedToday && steps[11].passedToday, "right anchor done");
	check(steps[10].bestWifeLeftToday && !steps[10].bestWifeRightToday,
		  "left anchor fills only the left best");
	check(steps[11].bestWifeRightToday && !steps[11].bestWifeLeftToday,
		  "right anchor fills only the right best");
	if (steps[10].bestWifeLeftToday) {
		checkBits(*steps[10].bestWifeLeftToday, 96.2, "left anchor best");
	}
	if (steps[11].bestWifeRightToday) {
		checkBits(*steps[11].bestWifeRightToday, 97.6, "right anchor best");
	}

	// Control is paradiddle 2 * 266, bracket 2 * 138 and anchor 2 * 134, so
	// 1076 s; the played left anchor and the done right anchor take 134 s each
	// off what remains.
	const RoutineSummary control = summarizeRoutine("control", steps);
	checkEqual(stateIds(stepsOfRoutine("control", steps)),
			   std::string("next,queued,queued,queued,played,done"),
			   "control states with the anchors");
	checkEqual(control.doneCount, 1, "control done");
	checkBits(control.totalSeconds, 1076.0, "control total");
	checkBits(control.remainingSeconds, 808.0, "control remaining");
}

// The chart keys, titles and durations of the two anchor steps and the
// jumptrill step at the starting tempo, as literals from
// benchmark_keys_added.tsv and benchmark_keys_appended.tsv. The jumptrill step
// offers the second version of its family.
void
testLiteralChartsOfLaterPillars()
{
	const std::vector<RoutineStep> steps =
	  buildDailySteps(freshResult(), catalog(), today);
	if (steps.size() != fullStepCount) {
		check(false, "literal charts: expected the full routine");
		return;
	}
	struct Want
	{
		int step;
		const char* key;
		const char* title;
		double duration;
	};
	const Want wants[] = {
		{ 10,
		  "Xaaddb544f2d59e604d4c08250d21b255f46f8915",
		  "Left Anchors 060 BPM",
		  134.0 },
		{ 11,
		  "Xbf53291c9bf2f26c4e78f8d28de193b862c37377",
		  "Right Anchors 060 BPM",
		  134.0 },
		{ 13,
		  "Xaf7790991476dc1cacccf98e0d497961daff7233",
		  "Jumptrills V2 060 BPM",
		  290.0 },
	};
	for (const Want& w : wants) {
		const RoutineStep& s = steps[static_cast<std::size_t>(w.step)];
		const std::string at = "literal step " + std::to_string(w.step);
		checkEqual(s.chartKey, std::string(w.key), at + " chart key");
		checkEqual(s.title, std::string(w.title), at + " title");
		checkBits(s.durationSec, w.duration, at + " duration");
	}
}

// A hand that is back at a tempo it passed earlier the same day: the step is
// the chart of the latest pass, which is the higher tempo here, and the hand's
// working tempo is the lower one. The best comes from the passed chart only.
void
testReturnToAnEarlierTempo()
{
	EvaluationResult r = freshResult();
	summaryOf(r, pillarTrill).left.workingBpm = 60;
	auto& list = r.attemptsByPillar[std::string(pillarTrill)];
	list.push_back(attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 08:00:00", "R0", 97.5, true));
	list.push_back(attempt(
	  pillarTrill, handLeft, 65, "2026-03-15 09:00:00", "R1", 99.0, true));
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	if (steps.size() != fullStepCount) {
		check(false, "return to a tempo: expected the full routine");
		return;
	}
	checkEqual(steps[0].bpm, 65, "the step is the chart of the latest pass");
	checkEqual(steps[0].workingBpm, 60, "the hand works at the lower tempo");
	checkEqual(steps[0].chartKey,
			   keyOf(pillarTrill, handLeft, 65),
			   "the chart of the later pass");
	check(steps[0].playedToday && steps[0].passedToday,
		  "the pass at the higher tempo shows");
	checkEqual(stateIds(steps).substr(0, 16),
			   std::string("done,next,queued"),
			   "states after a return to a tempo");
	check(steps[0].bestWifeLeftToday.has_value(), "the step has a best");
	checkBits(steps[0].bestWifeLeftToday.value_or(qnan),
			  99.0,
			  "the best ignores the lower tempo's chart");

	// With the passes the other way round, the later pass is the lower tempo
	// and is the step.
	EvaluationResult back = freshResult();
	summaryOf(back, pillarTrill).left.workingBpm = 60;
	auto& backList = back.attemptsByPillar[std::string(pillarTrill)];
	backList.push_back(attempt(
	  pillarTrill, handLeft, 65, "2026-03-15 08:00:00", "R1", 99.0, true));
	backList.push_back(attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "R0", 97.5, true));
	const std::vector<RoutineStep> backSteps =
	  buildDailySteps(back, catalog(), today);
	if (backSteps.size() != fullStepCount) {
		check(false, "return to a tempo, reversed: expected the full routine");
		return;
	}
	checkEqual(backSteps[0].bpm, 60, "the later pass is the lower tempo");
	check(backSteps[0].bestWifeLeftToday.has_value(),
		  "the reversed step has a best");
	checkBits(backSteps[0].bestWifeLeftToday.value_or(qnan),
			  97.5,
			  "the best is the lower chart's own");
}

// The progression rules trim white space from both ends of an attempt's date
// text before reading its day, so padded text counts for the day in the steps
// as well. Each result is built through evaluateAll, which also counts the
// attempt for the rules.
void
testPaddedDateText()
{
	const std::string stamp = "2026-03-15 09:30:00";
	const std::string padded[] = {
		"  " + stamp,
		stamp + "  ",
		"\t" + stamp + "\n",
		std::string("\xC2\xA0") + stamp + std::string("\xE3\x80\x80"),
	};
	for (const std::string& text : padded) {
		const std::string what =
		  "padded date text of " + std::to_string(text.size()) + " bytes";
		const ScoreAttempt a =
		  attempt(pillarTrill, handRight, 60, text, "P1", 97.5, false);
		EvaluationResult r = evaluateAll({ a });
		const PillarSummary& trill = summaryOf(r, pillarTrill);
		checkEqual(trill.right.passDaysAtWorking.size(),
				   static_cast<std::size_t>(1),
				   what + ": the rules count a pass day");
		if (!trill.right.passDaysAtWorking.empty()) {
			checkEqual(trill.right.passDaysAtWorking[0],
					   std::string("2026-03-15"),
					   what + ": the pass day");
		}
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		if (steps.size() != fullStepCount) {
			check(false, what + ": expected the full routine");
			continue;
		}
		check(steps[1].playedToday && steps[1].passedToday,
			  what + ": the step is played and passed");
		checkEqual(steps[1].bpm, 60, what + ": the tempo stays");
		checkEqual(std::string(stepStateId(steps[1].state)),
				   std::string("done"),
				   what + ": the step is done");
	}
}

// With a day that starts at 4 o'clock, a play after midnight belongs to the
// evening before, and an hour of 0 counts calendar days. The result is built
// with the same hour, as the caller does.
void
testPlayDayStartHour()
{
	const ScoreAttempt afterMidnight = attempt(
	  pillarTrill, handRight, 60, "2026-03-16 01:00:00", "D1", 97.5, false);
	const ScoreAttempt beforeStart = attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 03:00:00", "D2", 97.5, false);
	const ScoreAttempt atStart = attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 04:00:00", "D3", 97.5, false);

	// Hour 4: the play after midnight is from today (2026-03-15), the one at
	// 03:00 of the same calendar date is from the day before.
	const EvaluationResult r4 = evaluateAll({ afterMidnight, beforeStart }, 4);
	std::vector<RoutineStep> steps = buildDailySteps(r4, catalog(), today, 4);
	if (steps.size() != fullStepCount) {
		check(false, "start hour 4: expected the full routine");
		return;
	}
	check(steps[1].playedToday && steps[1].passedToday,
		  "start hour 4: 01:00 of the next date is today");
	check(!steps[0].playedToday && !steps[0].passedToday,
		  "start hour 4: 03:00 is not today");
	steps = buildDailySteps(r4, catalog(), "2026-03-14", 4);
	check(steps[0].playedToday && steps[0].passedToday,
		  "start hour 4: 03:00 is the day before");
	check(!steps[1].playedToday, "start hour 4: 01:00 is not the day before");

	// The start hour itself belongs to the new day.
	const EvaluationResult rStart = evaluateAll({ atStart }, 4);
	steps = buildDailySteps(rStart, catalog(), today, 4);
	check(steps[0].playedToday, "start hour 4: 04:00 is today");

	// Hour 0: calendar days.
	const EvaluationResult r0 = evaluateAll({ afterMidnight, beforeStart });
	steps = buildDailySteps(r0, catalog(), today);
	check(!steps[1].playedToday,
		  "start hour 0: 01:00 of the next date is not today");
	check(steps[0].playedToday && steps[0].passedToday,
		  "start hour 0: 03:00 is today");
	steps = buildDailySteps(r0, catalog(), today, 0);
	check(!steps[1].playedToday && steps[0].playedToday,
		  "start hour 0 given explicitly matches the default");

	// An out-of-range hour is clamped, never an error: 99 acts as 23, so 04:00
	// is the day before; -1 acts as 0, so 04:00 is its own calendar date.
	steps = buildDailySteps(rStart, catalog(), "2026-03-14", 99);
	check(steps[0].playedToday, "start hour 99 is clamped to 23");
	steps = buildDailySteps(rStart, catalog(), today, -1);
	check(steps[0].playedToday, "start hour -1 is clamped to 0");
}

// A step whose chart is not in the catalog stays in the list.
void
testCatalogWithoutAChart()
{
	// Without the current jumptrill chart at the starting tempo. The chart of
	// the first version stays: a step never falls back to it.
	std::vector<Benchmark::Chart> charts = catalog().charts;
	for (std::size_t i = 0; i < charts.size(); ++i) {
		if (charts[i].current && charts[i].pillarId == pillarJumptrill &&
			charts[i].bpm == 60) {
			charts.erase(charts.begin() + static_cast<std::ptrdiff_t>(i));
			break;
		}
	}
	const Benchmark::CatalogIndex partial = Benchmark::indexCatalog(charts);

	EvaluationResult r = freshResult();
	// An attempt on the missing chart's real key does not make the step played:
	// the step has no key.
	ScoreAttempt a = attempt(
	  pillarJumptrill, handLeft, 60, "2026-03-15 10:00:00", "J", 99.0, true);
	r.attemptsByPillar[std::string(pillarJumptrill)].push_back(a);

	const std::vector<RoutineStep> steps = buildDailySteps(r, partial, today);
	checkEqual(steps.size(), fullStepCount, "steps with a missing chart");
	if (steps.size() != fullStepCount) {
		return;
	}
	const RoutineStep& missing = steps[13];
	check(!missing.chartFound, "the missing chart is flagged");
	check(missing.chartKey.empty() && missing.title.empty(), "no key or title");
	checkBits(missing.durationSec, 0.0, "no duration");
	check(!missing.playedToday && !missing.passedToday,
		  "nothing played on a missing chart");
	checkEqual(
	  missing.pillarId, std::string("jumptrill"), "missing step pillar");
	checkEqual(missing.hand, std::string("both"), "missing step hand");
	checkEqual(missing.bpm, 60, "missing step tempo");
	checkEqual(missing.fullIndex, 13, "missing step index");
	int found = 0;
	for (const RoutineStep& s : steps) {
		found += s.chartFound ? 1 : 0;
	}
	checkEqual(found, 16, "the other steps have charts");
	checkEqual(stateIds(steps),
			   std::string("next,queued,queued,queued,queued,queued,queued,"
						   "queued,queued,queued,queued,queued,queued,queued,"
						   "queued,queued,queued"),
			   "states with a missing chart");

	// A step without a chart is not done, so it stays open in its routine.
	// Handoff 274 s, two-hand trill 322 s, chord roll 266 s and chordjack 290 s
	// remain; the missing chart adds nothing.
	const RoutineSummary two = summarizeRoutine("twohands", steps);
	checkEqual(two.stepCount, 5, "twohands count with a missing chart");
	checkEqual(two.doneCount, 0, "the step without a chart is not done");
	checkBits(two.totalSeconds, 1152.0, "total leaves out the missing chart");
	checkBits(
	  two.remainingSeconds, 1152.0, "remaining leaves out the missing chart");
	checkEqual(stateIds(stepsOfRoutine("twohands", steps)),
			   std::string("next,queued,queued,queued,queued"),
			   "the step without a chart is queued");

	// An empty catalog lists every step, none with a chart.
	const std::vector<RoutineStep> bare =
	  buildDailySteps(r, Benchmark::CatalogIndex(), today);
	checkEqual(bare.size(), fullStepCount, "steps with an empty catalog");
	for (const RoutineStep& s : bare) {
		check(!s.chartFound && s.chartKey.empty() && !s.playedToday,
			  "empty catalog step " + std::to_string(s.fullIndex));
	}
}

// ---------------------------------------------------------------------------
// Fixed scenarios over eleven steps, with reference results pinned in this
// file. The steps they cover are the full-routine steps 0 to 9 and 12.

struct GoldSlot
{
	int step;
	const char* pillar;
	const char* hand;
	int bpm;
	const char* key;
	bool played;
	bool passed;
	double duration;
};

void
checkGold(const std::vector<RoutineStep>& steps,
		  const GoldSlot (&gold)[11],
		  int completed,
		  int passed,
		  double total,
		  const std::string& what)
{
	if (steps.size() != fullStepCount) {
		check(false, what + ": expected the full routine");
		return;
	}
	int playedCount = 0;
	int passedCount = 0;
	double sum = 0.0;
	for (const GoldSlot& g : gold) {
		const RoutineStep& s = steps[static_cast<std::size_t>(g.step)];
		const std::string at = what + " step " + std::to_string(g.step);
		checkEqual(s.pillarId, std::string(g.pillar), at + " pillar");
		checkEqual(s.hand, std::string(g.hand), at + " hand");
		checkEqual(s.bpm, g.bpm, at + " tempo");
		checkEqual(s.chartKey, std::string(g.key), at + " chart key");
		checkEqual(s.playedToday, g.played, at + " played");
		checkEqual(s.passedToday, g.passed, at + " passed");
		checkBits(s.durationSec, g.duration, at + " duration");
		playedCount += s.playedToday ? 1 : 0;
		passedCount += s.passedToday ? 1 : 0;
		sum += s.durationSec;
	}
	checkEqual(playedCount, completed, what + " played count");
	checkEqual(passedCount, passed, what + " passed count");
	checkBits(std::round(sum * 100.0) / 100.0, total, what + " total");
}

// The working tempos differ per pillar and hand, and the both-hands pillar
// takes its unlocked tempo.
void
testScenarioStepsAtDifferentTempos()
{
	EvaluationResult r = freshResult();
	const int tempos[6][2] = { { 95, 90 }, { 85, 80 },	 { 75, 70 },
							   { 65, 60 }, { 100, 105 }, { 115, 110 } };
	for (std::size_t i = 0; i < 6; ++i) {
		r.pillars[i].left.workingBpm = tempos[i][0];
		r.pillars[i].right.workingBpm = tempos[i][1];
	}
	r.pillars[5].unlockedWorkingBpm = 110;
	const GoldSlot gold[11] = {
		{ 0,
		  "trill",
		  "left",
		  95,
		  "X073822e967fa5a03dfc7c478d5f596d7dc7684d3",
		  false,
		  false,
		  168 },
		{ 1,
		  "trill",
		  "right",
		  90,
		  "X1b90d9eb9b1e4829ac12fe28b89faf26b0636b4a",
		  false,
		  false,
		  177.33000000000001 },
		{ 2,
		  "triples",
		  "left",
		  85,
		  "X83d516e199789053f5945185dce8fa866306a4e9",
		  false,
		  false,
		  190.59 },
		{ 3,
		  "triples",
		  "right",
		  80,
		  "Xd07135b01c61d319b325b10123b212dc2127f407",
		  false,
		  false,
		  202.5 },
		{ 4,
		  "double",
		  "left",
		  75,
		  "X2e9e77f5a7c2e03a9cd48f72786abcfb2679071c",
		  false,
		  false,
		  212.80000000000001 },
		{ 5,
		  "double",
		  "right",
		  70,
		  "X9faafe7ed519a4f9428827dc2d961cab8ef10f0e",
		  false,
		  false,
		  228 },
		{ 6,
		  "paradiddle",
		  "left",
		  65,
		  "X42451904ffb71abcf4c3183d496dd25e7875e5f7",
		  false,
		  false,
		  245.53999999999999 },
		{ 7,
		  "paradiddle",
		  "right",
		  60,
		  "Xecaf0cf332927ede89809ab1e3dbb192c871d893",
		  false,
		  false,
		  266 },
		{ 8,
		  "bracket",
		  "left",
		  100,
		  "X1eb500b17ecdc2b5bfaab8c0a2b6bba218f15fd8",
		  false,
		  false,
		  82.799999999999997 },
		{ 9,
		  "bracket",
		  "right",
		  105,
		  "Xfc6d26bb284e04c80cbeaee8bbd577bda97424d2",
		  false,
		  false,
		  78.859999999999999 },
		{ 12,
		  "handoff",
		  "both",
		  110,
		  "X6179115e3ea216bd58d5f87a2352d09336084d1d",
		  false,
		  false,
		  149.44999999999999 },
	};
	const std::vector<RoutineStep> steps =
	  buildDailySteps(r, catalog(), "2026-11-27");
	checkGold(steps, gold, 0, 0, 2001.8699999999999, "tempos");
	for (const RoutineStep& s : steps) {
		checkEqual(s.workingBpm,
				   s.bpm,
				   "tempos: step " + std::to_string(s.fullIndex) +
					 " works at its chart's tempo");
	}
}

// Yesterday's pass does not count; a failed play is played; a play of the
// both-hands chart passes only when both hands pass.
void
testScenarioStepsToday()
{
	EvaluationResult r = freshResult();
	const std::string day = "2026-11-27";
	r.attemptsByPillar[std::string(pillarTrill)] = {
		attempt(
		  pillarTrill, handLeft, 60, "2026-11-26 23:59:59", "S_YEST", 99, true),
		attempt(pillarTrill,
				handLeft,
				60,
				"2026-11-27 09:00:00",
				"S_L_FAIL",
				96,
				false),
		attempt(pillarTrill,
				handRight,
				60,
				"2026-11-27 09:05:00",
				"S_R_PASS",
				98,
				true),
	};
	r.attemptsByPillar[std::string(pillarHandoff)] = {
		attempt(pillarHandoff,
				handLeft,
				60,
				"2026-11-27 09:10:00",
				"S_HO_1",
				98,
				true),
		attempt(pillarHandoff,
				handRight,
				60,
				"2026-11-27 09:10:00",
				"S_HO_1",
				95,
				false),
	};
	const GoldSlot first[11] = {
		{ 0,
		  "trill",
		  "left",
		  60,
		  "Xe33810dd5f57fc54c8087e85e9c75a04b9425688",
		  true,
		  false,
		  266 },
		{ 1,
		  "trill",
		  "right",
		  60,
		  "X40fa8823b836255edd73f4525333bf05dc211993",
		  true,
		  true,
		  266 },
		{ 2,
		  "triples",
		  "left",
		  60,
		  "X0e154a3249ea3e6fb18383182c5526f294ae7609",
		  false,
		  false,
		  270 },
		{ 3,
		  "triples",
		  "right",
		  60,
		  "X71344accb0f0a8eec5a33d7f32542420bd7ba740",
		  false,
		  false,
		  270 },
		{ 4,
		  "double",
		  "left",
		  60,
		  "X4f546c7c35b6ea48fc08e937539b696f5d743029",
		  false,
		  false,
		  266 },
		{ 5,
		  "double",
		  "right",
		  60,
		  "X11deb4850c9d014faae69a3b0abb61feee79665f",
		  false,
		  false,
		  266 },
		{ 6,
		  "paradiddle",
		  "left",
		  60,
		  "X7b36a50623d2804485f3fcc9ac77354809ba9321",
		  false,
		  false,
		  266 },
		{ 7,
		  "paradiddle",
		  "right",
		  60,
		  "Xecaf0cf332927ede89809ab1e3dbb192c871d893",
		  false,
		  false,
		  266 },
		{ 8,
		  "bracket",
		  "left",
		  60,
		  "Xae037147a83f638b5a9f5a7a51c2faf004dc855e",
		  false,
		  false,
		  138 },
		{ 9,
		  "bracket",
		  "right",
		  60,
		  "Xa2babdd790957b6b35383579e6f1c1dded6f26c9",
		  false,
		  false,
		  138 },
		{ 12,
		  "handoff",
		  "both",
		  60,
		  "X364d7fe25ac27ab1b4cb727e36b78b9108437f41",
		  true,
		  false,
		  274 },
	};
	checkGold(buildDailySteps(r, catalog(), day),
			  first,
			  3,
			  1,
			  2686,
			  "day, one hand of the both-hands play");

	// A second play where both hands pass.
	r.attemptsByPillar[std::string(pillarHandoff)].push_back(attempt(
	  pillarHandoff, handLeft, 60, "2026-11-27 09:20:00", "S_HO_2", 98, true));
	r.attemptsByPillar[std::string(pillarHandoff)].push_back(
	  attempt(pillarHandoff,
			  handRight,
			  60,
			  "2026-11-27 09:20:00",
			  "S_HO_2",
			  97.5,
			  true));
	GoldSlot second[11];
	for (std::size_t i = 0; i < 11; ++i) {
		second[i] = first[i];
	}
	second[10].passed = true;
	checkGold(buildDailySteps(r, catalog(), day),
			  second,
			  3,
			  2,
			  2686,
			  "day, both hands pass");

	// The next day nothing is played.
	GoldSlot nextDay[11];
	for (std::size_t i = 0; i < 11; ++i) {
		nextDay[i] = first[i];
		nextDay[i].played = false;
		nextDay[i].passed = false;
	}
	checkGold(buildDailySteps(r, catalog(), "2026-11-28"),
			  nextDay,
			  0,
			  0,
			  2686,
			  "next day");
}

// The tempo change of a day: the advanced hand's step is the chart it passed,
// done, and the hand's working tempo is the new one.
void
testScenarioStepsAfterAnAdvance()
{
	ScoreAttempt left = attempt(
	  pillarTrill, handLeft, 60, "2026-11-27 09:00:00", "A1", 99.0, false);
	ScoreAttempt right = attempt(
	  pillarTrill, handRight, 60, "2026-11-27 09:30:00", "A2", 97.5, false);
	const EvaluationResult r = evaluateAll({ left, right });
	const GoldSlot gold[11] = {
		{ 0,
		  "trill",
		  "left",
		  60,
		  "Xe33810dd5f57fc54c8087e85e9c75a04b9425688",
		  true,
		  true,
		  266 },
		{ 1,
		  "trill",
		  "right",
		  60,
		  "X40fa8823b836255edd73f4525333bf05dc211993",
		  true,
		  true,
		  266 },
		{ 2,
		  "triples",
		  "left",
		  60,
		  "X0e154a3249ea3e6fb18383182c5526f294ae7609",
		  false,
		  false,
		  270 },
		{ 3,
		  "triples",
		  "right",
		  60,
		  "X71344accb0f0a8eec5a33d7f32542420bd7ba740",
		  false,
		  false,
		  270 },
		{ 4,
		  "double",
		  "left",
		  60,
		  "X4f546c7c35b6ea48fc08e937539b696f5d743029",
		  false,
		  false,
		  266 },
		{ 5,
		  "double",
		  "right",
		  60,
		  "X11deb4850c9d014faae69a3b0abb61feee79665f",
		  false,
		  false,
		  266 },
		{ 6,
		  "paradiddle",
		  "left",
		  60,
		  "X7b36a50623d2804485f3fcc9ac77354809ba9321",
		  false,
		  false,
		  266 },
		{ 7,
		  "paradiddle",
		  "right",
		  60,
		  "Xecaf0cf332927ede89809ab1e3dbb192c871d893",
		  false,
		  false,
		  266 },
		{ 8,
		  "bracket",
		  "left",
		  60,
		  "Xae037147a83f638b5a9f5a7a51c2faf004dc855e",
		  false,
		  false,
		  138 },
		{ 9,
		  "bracket",
		  "right",
		  60,
		  "Xa2babdd790957b6b35383579e6f1c1dded6f26c9",
		  false,
		  false,
		  138 },
		{ 12,
		  "handoff",
		  "both",
		  60,
		  "X364d7fe25ac27ab1b4cb727e36b78b9108437f41",
		  false,
		  false,
		  274 },
	};
	const std::vector<RoutineStep> steps =
	  buildDailySteps(r, catalog(), "2026-11-27");
	checkGold(steps, gold, 2, 2, 2686, "advance");
	if (steps.size() == fullStepCount) {
		checkEqual(
		  steps[0].workingBpm, 65, "advance: left trill working tempo");
		checkEqual(
		  steps[1].workingBpm, 60, "advance: right trill working tempo");
	}

	// The next play day the left trill step is the chart of the new tempo, and
	// nothing is played.
	const std::vector<RoutineStep> nextDay =
	  buildDailySteps(r, catalog(), "2026-11-28");
	if (nextDay.size() == fullStepCount) {
		checkEqual(nextDay[0].bpm, 65, "next day: left trill tempo");
		checkEqual(nextDay[0].chartKey,
				   std::string("X53b4fb00d05bf57cb9a52c90401bf55658c609d0"),
				   "next day: left trill chart");
		check(!nextDay[0].playedToday && !nextDay[0].passedToday,
			  "next day: left trill is not played");
	}
}

// ---------------------------------------------------------------------------
// A step whose hand has a counted pass today is done for the day. Every result
// below goes through evaluateAll, so the verdicts are the rules' own.

auto
verdictOf(const EvaluationResult& r,
		  std::string_view pillar,
		  const std::string& scoreKey,
		  std::string_view hand) -> VerdictKind
{
	const auto it = r.attemptsByPillar.find(std::string(pillar));
	if (it != r.attemptsByPillar.end()) {
		for (const ScoreAttempt& a : it->second) {
			if (a.scoreKey == scoreKey && a.hand == hand) {
				return a.verdict.kind;
			}
		}
	}
	return VerdictKind::None;
}

// What a step must show: its chart's tempo, the hand's working tempo and what
// today's attempts made of it.
void
checkStep(const std::vector<RoutineStep>& steps,
		  std::size_t index,
		  std::string_view pillar,
		  std::string_view hand,
		  int chartBpm,
		  int workingBpm,
		  bool played,
		  bool passed,
		  const std::string& what)
{
	if (index >= steps.size()) {
		check(false, what + ": no such step");
		return;
	}
	const RoutineStep& s = steps[index];
	checkEqual(s.bpm, chartBpm, what + " chart tempo");
	checkEqual(s.workingBpm, workingBpm, what + " working tempo");
	checkEqual(s.chartKey, keyOf(pillar, hand, chartBpm), what + " chart key");
	checkEqual(s.playedToday, played, what + " played");
	checkEqual(s.passedToday, passed, what + " passed");
}

auto
startsWith(const std::string& text, const std::string& prefix) -> bool
{
	return text.compare(0, prefix.size(), prefix) == 0;
}

// "done,next" followed by 15 queued steps: a day where only the first step is
// done.
auto
firstStepDoneStates() -> std::string
{
	return "done,next," + join(std::vector<std::string>(15, "queued"));
}

// One very clean play (99) passes and moves the hand up at once. The step
// keeps the chart that was played; the next open step is the following one.
void
testPassThatMovesTheHandUp()
{
	const EvaluationResult r = evaluateAll({ attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "M1", 99.0, false) });
	check(verdictOf(r, pillarTrill, "M1", handLeft) == VerdictKind::Advanced,
		  "very clean play: the rules advance the hand");
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkStep(
	  steps, 0, pillarTrill, handLeft, 60, 65, true, true, "very clean");
	if (steps.size() != fullStepCount) {
		check(false, "very clean: expected the full routine");
		return;
	}
	checkEqual(steps[0].title, std::string("Left Trill 060 BPM"), "title");
	checkBits(steps[0].durationSec, 266.0, "very clean duration");
	check(steps[0].bestWifeLeftToday && !steps[0].bestWifeRightToday,
		  "very clean fills the left best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 99.0, "very clean best");
	}
	checkEqual(stateIds(steps), firstStepDoneStates(), "very clean states");
	checkStep(
	  steps, 1, pillarTrill, handRight, 60, 60, false, false, "right trill");

	const RoutineSummary full = summarizeRoutine("full", steps);
	checkEqual(full.doneCount, 1, "very clean full done");
	checkBits(full.totalSeconds, 4122.0, "very clean full total");
	checkBits(full.remainingSeconds, 3856.0, "very clean full remaining");
	check(full.firstOpenIndex && *full.firstOpenIndex == 1,
		  "very clean full first open");

	const RoutineSummary speed = summarizeRoutine("speed", steps);
	checkEqual(speed.doneCount, 1, "very clean speed done");
	checkBits(speed.remainingSeconds, 1338.0, "very clean speed remaining");
	check(speed.firstOpenIndex && *speed.firstOpenIndex == 1,
		  "very clean speed first open");

	// The left routine holds the steps 0, 2, 4, 6, 8 and 10: 266 + 270 + 266 +
	// 266 + 138 + 134 = 1340 s, and the done step takes 266 s off.
	const RoutineSummary left = summarizeRoutine("left", steps);
	checkEqual(left.doneCount, 1, "very clean left done");
	checkBits(left.remainingSeconds, 1074.0, "very clean left remaining");
	check(left.firstOpenIndex && *left.firstOpenIndex == 1,
		  "very clean left first open");
	checkEqual(stateIds(stepsOfRoutine("left", steps)),
			   std::string("done,next,queued,queued,queued,queued"),
			   "very clean left states");

	// The right routine has no done step, so its first step is still next.
	const RoutineSummary right = summarizeRoutine("right", steps);
	checkEqual(right.doneCount, 0, "very clean right done");
	check(right.firstOpenIndex && *right.firstOpenIndex == 0,
		  "very clean right first open");
	checkEqual(stateIds(stepsOfRoutine("right", steps)),
			   std::string("next,queued,queued,queued,queued,queued"),
			   "very clean right states");
}

// The second pass day moves the hand up with a clean play that is not very
// clean (97.5). Yesterday's play at the same chart is not today's.
void
testLastNeededPassDayMovesTheHandUp()
{
	const EvaluationResult r = evaluateAll(
	  { attempt(
		  pillarTrill, handLeft, 60, "2026-03-14 10:00:00", "L1", 97.5, false),
		attempt(pillarTrill,
				handLeft,
				60,
				"2026-03-15 10:00:00",
				"L2",
				97.5,
				false) });
	check(verdictOf(r, pillarTrill, "L1", handLeft) ==
			VerdictKind::CleanPassProgress,
		  "pass day: the first day does not advance");
	check(verdictOf(r, pillarTrill, "L2", handLeft) == VerdictKind::Advanced,
		  "pass day: the second day advances");
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkStep(steps, 0, pillarTrill, handLeft, 60, 65, true, true, "pass day");
	if (steps.size() != fullStepCount) {
		check(false, "pass day: expected the full routine");
		return;
	}
	check(steps[0].bestWifeLeftToday.has_value(), "pass day has a best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 97.5, "pass day best");
	}
	checkEqual(stateIds(steps), firstStepDoneStates(), "pass day states");
	const RoutineSummary full = summarizeRoutine("full", steps);
	checkEqual(full.doneCount, 1, "pass day full done");
	checkBits(full.remainingSeconds, 3856.0, "pass day full remaining");
	check(full.firstOpenIndex && *full.firstOpenIndex == 1,
		  "pass day full first open");

	// The day after, the step is the chart of the new tempo.
	const std::vector<RoutineStep> next =
	  buildDailySteps(r, catalog(), "2026-03-16");
	checkStep(next, 0, pillarTrill, handLeft, 65, 65, false, false, "next day");
}

// A pass that leaves the hand where it is: done at the working tempo.
void
testPassThatDoesNotMoveTheHand()
{
	const EvaluationResult r = evaluateAll({ attempt(
	  pillarTrill, handRight, 60, "2026-03-15 09:00:00", "S1", 97.5, false) });
	check(verdictOf(r, pillarTrill, "S1", handRight) ==
			VerdictKind::CleanPassProgress,
		  "plain pass: the hand stays");
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkStep(steps, 1, pillarTrill, handRight, 60, 60, true, true, "plain");
	checkStep(steps, 0, pillarTrill, handLeft, 60, 60, false, false, "left");
	check(startsWith(stateIds(steps), "next,done,queued,queued"),
		  "plain pass states");
}

// After a pass moved the hand up, a play at the new tempo that does not pass
// leaves the step done at the passed chart; a pass at the new tempo makes the
// step that later chart.
void
testPlaysAfterAPassThatMovedTheHandUp()
{
	const ScoreAttempt first = attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "U1", 99.0, false);
	const ScoreAttempt failed = attempt(
	  pillarTrill, handLeft, 65, "2026-03-15 10:00:00", "U2", 96.0, false);
	const ScoreAttempt second = attempt(
	  pillarTrill, handLeft, 65, "2026-03-15 11:00:00", "U3", 97.5, false);

	const EvaluationResult afterFail = evaluateAll({ first, failed });
	check(verdictOf(afterFail, pillarTrill, "U2", handLeft) ==
			VerdictKind::NotPassed,
		  "after a pass: the play at the new tempo does not pass");
	const std::vector<RoutineStep> failedSteps =
	  buildDailySteps(afterFail, catalog(), today);
	checkStep(
	  failedSteps, 0, pillarTrill, handLeft, 60, 65, true, true, "after fail");
	if (failedSteps.empty()) {
		check(false, "after fail: no steps");
		return;
	}
	check(failedSteps[0].bestWifeLeftToday.has_value(),
		  "after fail has a best");
	checkBits(failedSteps[0].bestWifeLeftToday.value_or(qnan),
			  99.0,
			  "after fail: the best is the passed chart's");

	const EvaluationResult afterPass = evaluateAll({ first, failed, second });
	check(verdictOf(afterPass, pillarTrill, "U3", handLeft) ==
			VerdictKind::CleanPassProgress,
		  "after a pass: the second pass is counted");
	const std::vector<RoutineStep> passSteps =
	  buildDailySteps(afterPass, catalog(), today);
	checkStep(
	  passSteps, 0, pillarTrill, handLeft, 65, 65, true, true, "second pass");
	if (!passSteps.empty()) {
		checkEqual(passSteps[0].chartKey,
				   std::string("X53b4fb00d05bf57cb9a52c90401bf55658c609d0"),
				   "second pass chart");
		check(passSteps[0].bestWifeLeftToday.has_value(),
			  "second pass has a best");
		checkBits(passSteps[0].bestWifeLeftToday.value_or(qnan),
				  97.5,
				  "second pass best is from the 65 chart only");
		checkEqual(std::string(stepStateId(passSteps[0].state)),
				   std::string("done"),
				   "second pass state");
	}
}

// A pass at a tempo followed by a move down the same day: the step is still the
// chart that was passed, and the hand works at the lower tempo.
void
testPassFollowedByAMoveDown()
{
	// Yesterday both hands reach 65 and the left hand reaches 70.
	const std::vector<ScoreAttempt> days = {
		attempt(
		  pillarTrill, handRight, 60, "2026-03-14 08:00:00", "D1", 99.0, false),
		attempt(
		  pillarTrill, handLeft, 60, "2026-03-14 09:00:00", "D2", 99.0, false),
		attempt(
		  pillarTrill, handLeft, 65, "2026-03-14 10:00:00", "D3", 99.0, false),
	};
	std::vector<ScoreAttempt> attempts = days;
	attempts.push_back(attempt(
	  pillarTrill, handLeft, 70, "2026-03-15 09:00:00", "D4", 97.5, false));
	attempts.push_back(attempt(
	  pillarTrill, handLeft, 70, "2026-03-15 10:00:00", "D5", 90.0, false));
	const EvaluationResult r = evaluateAll(attempts);
	check(verdictOf(r, pillarTrill, "D4", handLeft) ==
			VerdictKind::CleanPassProgress,
		  "move down: the pass at 70 is counted");
	check(verdictOf(r, pillarTrill, "D5", handLeft) == VerdictKind::Demoted,
		  "move down: the later play demotes");
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	// The play at 90.0 fails hard and is not below 90.0: two steps, 70 to 60.
	checkStep(steps, 0, pillarTrill, handLeft, 70, 60, true, true, "move down");
	if (steps.size() != fullStepCount) {
		check(false, "move down: expected the full routine");
		return;
	}
	check(steps[0].bestWifeLeftToday.has_value(), "move down has a best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 97.5, "move down best");
	}
	checkStep(steps,
			  1,
			  pillarTrill,
			  handRight,
			  65,
			  65,
			  false,
			  false,
			  "move down right");
	checkEqual(stateIds(steps), firstStepDoneStates(), "move down states");

	// The next play day the step is the chart of the working tempo.
	checkStep(buildDailySteps(r, catalog(), "2026-03-16"),
			  0,
			  pillarTrill,
			  handLeft,
			  60,
			  60,
			  false,
			  false,
			  "move down next day");
}

// Played without a pass: the chart of the working tempo, played and not done.
void
testPlayedWithoutAPass()
{
	const EvaluationResult r = evaluateAll({ attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "W1", 96.0, false) });
	check(verdictOf(r, pillarTrill, "W1", handLeft) == VerdictKind::NotPassed,
		  "no pass: the rules do not pass the play");
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkStep(steps, 0, pillarTrill, handLeft, 60, 60, true, false, "no pass");
	// A counted play that is not a pass settles the step, so the next step is
	// the one after it.
	check(startsWith(stateIds(steps), "played,next,queued,queued"),
		  "no pass states");
	check(steps[0].bestWifeLeftToday.has_value(), "no pass has a best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 96.0, "no pass best");
	}
}

// A clean play at a tempo that is not the hand's working tempo counts for
// nothing, although the rules set its qualifiesPass flag.
void
testCleanPlayAtAnotherTempoCountsForNothing()
{
	const ScoreAttempt yesterday = attempt(
	  pillarTrill, handLeft, 60, "2026-03-14 09:00:00", "O0", 99.0, false);
	for (const int tempo : { 60, 70 }) {
		const std::string what = "off tempo " + std::to_string(tempo);
		const EvaluationResult r = evaluateAll({ yesterday,
												 attempt(pillarTrill,
														 handLeft,
														 tempo,
														 "2026-03-15 09:00:00",
														 "O1",
														 97.5,
														 false) });
		check(verdictOf(r, pillarTrill, "O1", handLeft) ==
				VerdictKind::OffWorkingBpm,
			  what + ": the rules leave the play out");
		bool flagged = false;
		for (const ScoreAttempt& a :
			 r.attemptsByPillar.at(std::string(pillarTrill))) {
			if (a.scoreKey == "O1") {
				flagged = a.qualifiesPass;
			}
		}
		check(flagged, what + ": the pass flag is still set");
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		checkStep(steps, 0, pillarTrill, handLeft, 65, 65, false, false, what);
		check(startsWith(stateIds(steps), "next,queued,queued"),
			  what + " states");
	}

	// The play at 60 is on the chart the hand is moved down to later the same
	// day, and it settles nothing. The step is the chart of the miss at 65
	// instead, although the hand now works at 60.
	const EvaluationResult down = evaluateAll(
	  { yesterday,
		attempt(
		  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "O1", 97.5, false),
		attempt(pillarTrill,
				handLeft,
				65,
				"2026-03-15 10:00:00",
				"O2",
				90.0,
				false) });
	check(verdictOf(down, pillarTrill, "O2", handLeft) == VerdictKind::Demoted,
		  "off tempo then demoted: the hand moves down");
	checkStep(buildDailySteps(down, catalog(), today),
			  0,
			  pillarTrill,
			  handLeft,
			  65,
			  60,
			  true,
			  false,
			  "off tempo then demoted");
}

// A pass before the day start hour belongs to the previous play day. The same
// attempt is on two different days with two start hours.
void
testNextPlayDayAndStartHour()
{
	const ScoreAttempt lateNight = attempt(
	  pillarTrill, handLeft, 60, "2026-03-16 02:00:00", "N1", 99.0, false);

	const EvaluationResult r4 = evaluateAll({ lateNight }, 4);
	checkStep(buildDailySteps(r4, catalog(), "2026-03-15", 4),
			  0,
			  pillarTrill,
			  handLeft,
			  60,
			  65,
			  true,
			  true,
			  "hour 4, the evening before");
	checkStep(buildDailySteps(r4, catalog(), "2026-03-16", 4),
			  0,
			  pillarTrill,
			  handLeft,
			  65,
			  65,
			  false,
			  false,
			  "hour 4, the next date");

	const EvaluationResult r0 = evaluateAll({ lateNight }, 0);
	checkStep(buildDailySteps(r0, catalog(), "2026-03-16", 0),
			  0,
			  pillarTrill,
			  handLeft,
			  60,
			  65,
			  true,
			  true,
			  "hour 0, the calendar date");
	checkStep(buildDailySteps(r0, catalog(), "2026-03-15", 0),
			  0,
			  pillarTrill,
			  handLeft,
			  65,
			  65,
			  false,
			  false,
			  "hour 0, the date before");
}

// The both-hands step: the same rule over plays that have a left and a right
// attempt.
void
testBothHandsStepIsDoneByItsPass()
{
	const std::string at = "2026-03-15 09:00:00";
	const auto play =
	  [&](int bpm, const std::string& key, double leftWife, double rightWife) {
		  return std::vector<ScoreAttempt>{
			  attempt(pillarHandoff, handLeft, bpm, at, key, leftWife, false),
			  attempt(pillarHandoff, handRight, bpm, at, key, rightWife, false),
		  };
	  };

	// One hand moves up, the unlocked tempo stays.
	{
		const EvaluationResult r = evaluateAll(play(60, "B1", 99.0, 97.5));
		check(verdictOf(r, pillarHandoff, "B1", handLeft) ==
				VerdictKind::Advanced,
			  "both hands, one moves: the left hand advances");
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		checkStep(
		  steps, 12, pillarHandoff, handBoth, 60, 60, true, true, "one");
		if (steps.size() == fullStepCount) {
			check(steps[12].bestWifeLeftToday && steps[12].bestWifeRightToday,
				  "one moves: both bests");
			if (steps[12].bestWifeLeftToday && steps[12].bestWifeRightToday) {
				checkBits(*steps[12].bestWifeLeftToday, 99.0, "one: left best");
				checkBits(
				  *steps[12].bestWifeRightToday, 97.5, "one: right best");
			}
		}
	}

	// Both hands move up, so the unlocked tempo moves.
	{
		const EvaluationResult r = evaluateAll(play(60, "B2", 99.0, 99.0));
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		checkStep(
		  steps, 12, pillarHandoff, handBoth, 60, 65, true, true, "both");
		checkEqual(stateIds(steps),
				   "next," + join(std::vector<std::string>(11, "queued")) +
					 ",done,queued,queued,queued,queued",
				   "both move: states");
		const RoutineSummary two = summarizeRoutine("twohands", steps);
		checkEqual(two.doneCount, 1, "both move: twohands done");
		check(two.firstOpenIndex && *two.firstOpenIndex == 1,
			  "both move: twohands first open");
		checkEqual(stateIds(stepsOfRoutine("twohands", steps)),
				   std::string("done,next,queued,queued,queued"),
				   "both move: twohands states");
		// The day after, the step is the chart of the new unlocked tempo.
		checkStep(buildDailySteps(r, catalog(), "2026-03-16"),
				  12,
				  pillarHandoff,
				  handBoth,
				  65,
				  65,
				  false,
				  false,
				  "both move, next day");
	}

	// The left hand is ahead (65, the right hand at 60): the play at 60 is at
	// the unlocked tempo, the faster hand plays it below its own tempo, and the
	// step is done.
	const ScoreAttempt leftAhead = attempt(
	  pillarHandoff, handLeft, 60, "2026-03-14 09:00:00", "B0", 99.0, false);
	{
		std::vector<ScoreAttempt> attempts = { leftAhead };
		for (const ScoreAttempt& a : play(60, "B3", 97.5, 97.5)) {
			attempts.push_back(a);
		}
		const EvaluationResult r = evaluateAll(attempts);
		check(verdictOf(r, pillarHandoff, "B3", handLeft) ==
				VerdictKind::OffWorkingBpm,
			  "left ahead: the left play is below its tempo");
		check(verdictOf(r, pillarHandoff, "B3", handRight) ==
				VerdictKind::CleanPassProgress,
			  "left ahead: the right play is counted");
		checkStep(buildDailySteps(r, catalog(), today),
				  12,
				  pillarHandoff,
				  handBoth,
				  60,
				  60,
				  true,
				  true,
				  "left ahead");
	}

	// The same state, a play at 65: the right hand is below the chart, so the
	// play is not at the unlocked tempo and the step stays open at 60.
	{
		std::vector<ScoreAttempt> attempts = { leftAhead };
		for (const ScoreAttempt& a : play(65, "B4", 97.5, 97.5)) {
			attempts.push_back(a);
		}
		const EvaluationResult r = evaluateAll(attempts);
		check(verdictOf(r, pillarHandoff, "B4", handLeft) ==
				VerdictKind::CleanPassProgress,
			  "left ahead, 65 chart: the left play is counted");
		check(verdictOf(r, pillarHandoff, "B4", handRight) ==
				VerdictKind::OffWorkingBpm,
			  "left ahead, 65 chart: the right play is above its tempo");
		checkStep(buildDailySteps(r, catalog(), today),
				  12,
				  pillarHandoff,
				  handBoth,
				  60,
				  60,
				  false,
				  false,
				  "left ahead, 65 chart");
	}

	// Both hands at 65: a play at 60 is below both tempos and counts for
	// nothing.
	{
		std::vector<ScoreAttempt> attempts = {
			attempt(pillarHandoff,
					handLeft,
					60,
					"2026-03-14 09:00:00",
					"B5",
					99.0,
					false),
			attempt(pillarHandoff,
					handRight,
					60,
					"2026-03-14 09:00:00",
					"B5",
					99.0,
					false),
		};
		for (const ScoreAttempt& a : play(60, "B6", 97.5, 97.5)) {
			attempts.push_back(a);
		}
		const EvaluationResult r = evaluateAll(attempts);
		check(verdictOf(r, pillarHandoff, "B6", handLeft) ==
				VerdictKind::OffWorkingBpm,
			  "both ahead: the left play is below its tempo");
		check(verdictOf(r, pillarHandoff, "B6", handRight) ==
				VerdictKind::OffWorkingBpm,
			  "both ahead: the right play is below its tempo");
		checkStep(buildDailySteps(r, catalog(), today),
				  12,
				  pillarHandoff,
				  handBoth,
				  65,
				  65,
				  false,
				  false,
				  "both ahead");
	}
}

// A clean pass that earns an advance the other hand holds back is still a
// counted pass: the step is done at the played chart. When the other hand later
// catches up, the held hand moves up and the done step keeps its chart.
void
testPassHeldBackByTheOtherHand()
{
	// Yesterday the left hand reaches 65 while the right hand stays at 60.
	const ScoreAttempt lead = attempt(
	  pillarTrill, handLeft, 60, "2026-03-14 09:00:00", "C0", 99.0, false);
	const ScoreAttempt held = attempt(
	  pillarTrill, handLeft, 65, "2026-03-15 09:00:00", "C1", 99.0, false);

	const EvaluationResult capped = evaluateAll({ lead, held });
	check(verdictOf(capped, pillarTrill, "C1", handLeft) ==
			VerdictKind::CappedByOtherHand,
		  "held back: the advance waits for the other hand");
	checkStep(buildDailySteps(capped, catalog(), today),
			  0,
			  pillarTrill,
			  handLeft,
			  65,
			  65,
			  true,
			  true,
			  "held back");

	// The right hand passes at 60 and moves to 65, which frees the left hand:
	// it moves to 70 after its pass.
	const ScoreAttempt catchUp = attempt(
	  pillarTrill, handRight, 60, "2026-03-15 10:00:00", "C2", 99.0, false);
	const EvaluationResult freed = evaluateAll({ lead, held, catchUp });
	check(verdictOf(freed, pillarTrill, "C2", handRight) ==
			VerdictKind::Advanced,
		  "freed: the right hand advances");
	const std::vector<RoutineStep> steps =
	  buildDailySteps(freed, catalog(), today);
	checkStep(
	  steps, 0, pillarTrill, handLeft, 65, 70, true, true, "freed left");
	checkStep(
	  steps, 1, pillarTrill, handRight, 60, 65, true, true, "freed right");
	checkEqual(startsWith(stateIds(steps), "done,done,next,queued"),
			   true,
			   "freed states");
}

// A pass at the top tempo is a counted pass.
void
testPassAtTheTopTempo()
{
	// Both hands climb from 60 to 300 yesterday, one very clean play for each
	// hand and step.
	std::vector<ScoreAttempt> attempts;
	for (int i = 0; i < 48; ++i) {
		const int bpm = 60 + 5 * i;
		attempts.push_back(attempt(pillarTrill,
								   handLeft,
								   bpm,
								   sformat("2026-03-14 10:%02d:00", i),
								   sformat("T%dL", i),
								   99.0,
								   false));
		attempts.push_back(attempt(pillarTrill,
								   handRight,
								   bpm,
								   sformat("2026-03-14 10:%02d:30", i),
								   sformat("T%dR", i),
								   99.0,
								   false));
	}
	attempts.push_back(attempt(
	  pillarTrill, handLeft, 300, "2026-03-15 09:00:00", "TOP", 97.5, false));
	const EvaluationResult r = evaluateAll(attempts);
	check(verdictOf(r, pillarTrill, "TOP", handLeft) ==
			VerdictKind::CleanPassAtMaxBpm,
		  "top tempo: the rules count a pass at the top");
	checkStep(buildDailySteps(r, catalog(), today),
			  0,
			  pillarTrill,
			  handLeft,
			  300,
			  300,
			  true,
			  true,
			  "top tempo");
}

// The left hand works at 65 and the right hand at 60. A play of the both-hands
// chart at 60 where the left hand scores below the clean floor and the right
// hand passes and moves up does not pass: the step stays open because one hand
// did not play it cleanly, and it now shows the chart of the new unlocked
// tempo.
void
testBothHandsPlayWhereOneHandIsNotClean()
{
	const ScoreAttempt lead = attempt(
	  pillarHandoff, handLeft, 60, "2026-03-14 09:00:00", "G0", 99.0, false);
	const ScoreAttempt left = attempt(
	  pillarHandoff, handLeft, 60, "2026-03-15 09:00:00", "G1", 96.0, false);
	const ScoreAttempt right = attempt(
	  pillarHandoff, handRight, 60, "2026-03-15 09:00:00", "G1", 99.0, false);
	const EvaluationResult r = evaluateAll({ lead, left, right });
	check(verdictOf(r, pillarHandoff, "G1", handLeft) ==
			VerdictKind::OffWorkingBpm,
		  "one hand not clean: the left play is below its tempo");
	check(verdictOf(r, pillarHandoff, "G1", handRight) == VerdictKind::Advanced,
		  "one hand not clean: the right hand advances");
	checkStep(buildDailySteps(r, catalog(), today),
			  12,
			  pillarHandoff,
			  handBoth,
			  65,
			  65,
			  false,
			  false,
			  "one hand not clean");
}

// Every shorter routine shows the step values of the full routine, and counts
// its own done steps.
void
testRoutinesShowTheFullRoutinesSteps()
{
	const EvaluationResult r = evaluateAll(
	  { attempt(
		  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "R1", 99.0, false),
		attempt(
		  pillarTrill, handRight, 60, "2026-03-15 09:10:00", "R2", 96.0, false),
		attempt(pillarAnchor,
				handRight,
				60,
				"2026-03-15 09:20:00",
				"R3",
				97.5,
				false),
		attempt(pillarHandoff,
				handLeft,
				60,
				"2026-03-15 09:30:00",
				"R4",
				99.0,
				false),
		attempt(pillarHandoff,
				handRight,
				60,
				"2026-03-15 09:30:00",
				"R4",
				99.0,
				false) });
	const std::vector<RoutineStep> full = buildDailySteps(r, catalog(), today);
	if (full.size() != fullStepCount) {
		check(false, "routines: expected the full routine");
		return;
	}
	checkStep(full, 0, pillarTrill, handLeft, 60, 65, true, true, "routines 0");
	checkStep(
	  full, 1, pillarTrill, handRight, 60, 60, true, false, "routines 1");
	checkStep(
	  full, 11, pillarAnchor, handRight, 60, 60, true, true, "routines 11");
	checkStep(
	  full, 12, pillarHandoff, handBoth, 60, 65, true, true, "routines 12");

	for (std::string_view id : routineIds()) {
		const std::string what = "routine " + std::string(id);
		for (const RoutineStep& s : stepsOfRoutine(id, full)) {
			const RoutineStep& f = full[static_cast<std::size_t>(s.fullIndex)];
			const std::string at =
			  what + " step " + std::to_string(s.fullIndex);
			checkEqual(s.group, f.group, at + " group");
			checkEqual(s.pillarId, f.pillarId, at + " pillar");
			checkEqual(s.hand, f.hand, at + " hand");
			checkEqual(s.bpm, f.bpm, at + " chart tempo");
			checkEqual(s.workingBpm, f.workingBpm, at + " working tempo");
			checkEqual(s.chartFound, f.chartFound, at + " chart found");
			checkEqual(s.chartKey, f.chartKey, at + " chart key");
			checkEqual(s.title, f.title, at + " title");
			checkBits(s.durationSec, f.durationSec, at + " duration");
			checkEqual(s.playedToday, f.playedToday, at + " played");
			checkEqual(s.passedToday, f.passedToday, at + " passed");
			check(s.bestWifeLeftToday == f.bestWifeLeftToday &&
					s.bestWifeRightToday == f.bestWifeRightToday,
				  at + " bests");
		}
	}

	// The done steps are 0 (left trill), 11 (right anchor) and 12 (handoff).
	checkEqual(summarizeRoutine("full", full).doneCount, 3, "full done");
	checkEqual(summarizeRoutine("speed", full).doneCount, 1, "speed done");
	checkEqual(summarizeRoutine("control", full).doneCount, 1, "control done");
	checkEqual(
	  summarizeRoutine("twohands", full).doneCount, 1, "twohands done");
	checkEqual(summarizeRoutine("left", full).doneCount, 1, "left done");
	checkEqual(summarizeRoutine("right", full).doneCount, 1, "right done");

	// The first open step of each routine, in its own index: the played right
	// trill is settled, so the full routine and the speed routine open at the
	// left triples, the control routine at its first step, the twohands routine
	// at the jumptrill, the left routine at the left triples and the right
	// routine at the right triples.
	const struct
	{
		const char* id;
		int firstOpen;
	} opens[] = { { "full", 2 },	 { "speed", 2 }, { "control", 0 },
				  { "twohands", 1 }, { "left", 1 },	 { "right", 1 } };
	for (const auto& want : opens) {
		const RoutineSummary s = summarizeRoutine(want.id, full);
		check(s.firstOpenIndex && *s.firstOpenIndex == want.firstOpen,
			  std::string("first open of ") + want.id);
	}
	checkEqual(stateIds(stepsOfRoutine("right", full)),
			   std::string("played,next,queued,queued,queued,done"),
			   "right routine states");
	checkEqual(stateIds(stepsOfRoutine("twohands", full)),
			   std::string("done,next,queued,queued,queued"),
			   "twohands routine states");
}

// ---------------------------------------------------------------------------
// One counted play of a step settles it: a pass, a miss, or a play that was
// only not a pass.

// The ids of the step states are distinct and stable text.
void
testStepStateIds()
{
	checkEqual(std::string(stepStateId(StepState::Done)), "done", "done id");
	checkEqual(
	  std::string(stepStateId(StepState::Missed)), "missed", "missed id");
	checkEqual(
	  std::string(stepStateId(StepState::Played)), "played", "played id");
	checkEqual(std::string(stepStateId(StepState::Next)), "next", "next id");
	checkEqual(
	  std::string(stepStateId(StepState::Queued)), "queued", "queued id");
}

// A miss makes the step the chart of the miss, wherever the hand's tempo has
// moved since, and the next step is the one after it. The next play day the
// step is open again on the chart of the working tempo.
void
testMissedStep()
{
	// Yesterday the left hand reaches 70 and the right hand 65.
	std::vector<ScoreAttempt> attempts = {
		attempt(
		  pillarTrill, handRight, 60, "2026-03-14 08:00:00", "M1", 99.0, false),
		attempt(
		  pillarTrill, handLeft, 60, "2026-03-14 09:00:00", "M2", 99.0, false),
		attempt(
		  pillarTrill, handLeft, 65, "2026-03-14 10:00:00", "M3", 99.0, false),
		// A hard failure at 70 moves the left hand down two steps to 60.
		attempt(
		  pillarTrill, handLeft, 70, "2026-03-15 09:00:00", "M4", 90.0, false),
	};
	EvaluationResult r = evaluateAll(attempts);
	check(verdictOf(r, pillarTrill, "M4", handLeft) == VerdictKind::Demoted,
		  "missed: the failure demotes");
	std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkStep(steps, 0, pillarTrill, handLeft, 70, 60, true, false, "missed");
	if (steps.size() != fullStepCount) {
		check(false, "missed: expected the full routine");
		return;
	}
	check(steps[0].missedToday && !steps[0].passedToday, "missed flags");
	check(!steps[1].missedToday, "an untouched step is not missed");
	checkEqual(stateIds(steps),
			   "missed,next," + join(std::vector<std::string>(15, "queued")),
			   "missed states");
	const auto found = catalog().byKey.find(steps[0].chartKey);
	check(found != catalog().byKey.end(),
		  "missed: the chart is in the catalog");
	if (found != catalog().byKey.end()) {
		checkBits(steps[0].durationSec,
				  chartDurationSec(catalog().charts[found->second]),
				  "missed: the duration is the miss chart's");
	}
	check(steps[0].bestWifeLeftToday.has_value(), "missed has a best");
	if (steps[0].bestWifeLeftToday) {
		checkBits(*steps[0].bestWifeLeftToday, 90.0, "missed best");
	}
	const RoutineSummary full = summarizeRoutine("full", steps);
	checkEqual(full.doneCount, 0, "missed: done count");
	checkEqual(full.settledCount, 1, "missed: settled count");
	check(full.firstOpenIndex && *full.firstOpenIndex == 1,
		  "missed: first open");

	// A clean play of the closed hand at its new tempo changes nothing: the
	// step stays missed on the chart of the miss.
	attempts.push_back(attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 10:00:00", "M5", 99.0, false));
	r = evaluateAll(attempts);
	check(verdictOf(r, pillarTrill, "M5", handLeft) ==
			VerdictKind::ClosedForDay,
		  "missed: the later play is closed");
	steps = buildDailySteps(r, catalog(), today);
	checkStep(steps, 0, pillarTrill, handLeft, 70, 60, true, false, "closed");
	checkEqual(stateIds(steps),
			   "missed,next," + join(std::vector<std::string>(15, "queued")),
			   "closed states");

	// The next play day the step is open on the chart of the working tempo.
	steps = buildDailySteps(r, catalog(), "2026-03-16");
	checkStep(
	  steps, 0, pillarTrill, handLeft, 60, 60, false, false, "next day");
	checkEqual(stateIds(steps),
			   "next," + join(std::vector<std::string>(16, "queued")),
			   "missed next day states");
}

// A play that is only not a pass settles the step as played; plays the rules
// ignore settle nothing, although the step's chart shows them as played.
void
testIgnoredPlaysSettleNothing()
{
	{
		const EvaluationResult r = evaluateAll({ attempt(pillarTrill,
														 handLeft,
														 60,
														 "2026-03-15 09:00:00",
														 "P1",
														 96.0,
														 false) });
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		check(!steps.empty() && !steps[0].missedToday &&
				steps[0].countedPlayToday && !steps[0].passedToday,
			  "not passed: a counted play, no miss");
		check(startsWith(stateIds(steps), "played,next,queued"),
			  "not passed states");
	}
	{
		ScoreAttempt incomplete = attempt(
		  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "I1", 97.5, false);
		incomplete.completion = 0.5;
		const EvaluationResult r = evaluateAll({ incomplete });
		check(verdictOf(r, pillarTrill, "I1", handLeft) ==
				VerdictKind::IncompleteIgnored,
			  "incomplete: the rules leave the play out");
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		checkStep(
		  steps, 0, pillarTrill, handLeft, 60, 60, true, false, "incomplete");
		check(!steps.empty() && !steps[0].countedPlayToday &&
				!steps[0].missedToday,
			  "incomplete: nothing counted");
		check(startsWith(stateIds(steps), "next,queued,queued"),
			  "incomplete states");
		const RoutineSummary full = summarizeRoutine("full", steps);
		checkEqual(full.settledCount, 0, "incomplete: settled count");
		check(full.firstOpenIndex && *full.firstOpenIndex == 0,
			  "incomplete: first open");
	}
}

// A routine whose steps are all passed or missed has no open step; only the
// passes are counted as done.
void
testEveryStepSettled()
{
	std::vector<ScoreAttempt> attempts;
	std::vector<std::string> states;
	int passes = 0;
	for (std::size_t i = 0; i < std::size(fullOrder); ++i) {
		const StepWant& want = fullOrder[i];
		const bool miss = i % 3 == 1;
		const double wife = miss ? 94.0 : 97.5;
		const std::string key = sformat("E%zu", i);
		const std::string at = sformat("2026-03-15 09:%02zu:00", i);
		if (std::string(want.hand) == "both") {
			attempts.push_back(
			  attempt(want.pillar, handLeft, 60, at, key, wife, false));
			attempts.push_back(
			  attempt(want.pillar, handRight, 60, at, key, wife, false));
		} else {
			attempts.push_back(
			  attempt(want.pillar, want.hand, 60, at, key, wife, false));
		}
		states.push_back(miss ? "missed" : "done");
		passes += miss ? 0 : 1;
	}
	const EvaluationResult r = evaluateAll(attempts);
	const std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
	checkEqual(stateIds(steps), join(states), "settled states");

	const RoutineSummary full = summarizeRoutine("full", steps);
	checkEqual(full.stepCount, 17, "settled: step count");
	checkEqual(full.doneCount, passes, "settled: done counts passes only");
	checkEqual(full.settledCount, 17, "settled: settled count");
	check(!full.firstOpenIndex.has_value(), "settled: no open step");
	checkBits(full.remainingSeconds, 0.0, "settled: nothing remaining");
	checkBits(full.totalSeconds, 4122.0, "settled: total");

	const RoutineSummary two = summarizeRoutine("twohands", steps);
	checkEqual(two.settledCount, two.stepCount, "settled: twohands");
	check(!two.firstOpenIndex.has_value(),
		  "settled: twohands has no open step");
}

// A both-hands step is missed when a play of today closed either hand and no
// play passed; a later play does not undo it.
void
testBothHandsStepClosedByOneHand()
{
	const std::string first = "2026-03-15 09:00:00";
	const std::string later = "2026-03-15 10:00:00";
	{
		// The left hand misses, the right hand passes in the same play.
		std::vector<ScoreAttempt> attempts = {
			attempt(pillarHandoff, handLeft, 60, first, "B1", 94.0, false),
			attempt(pillarHandoff, handRight, 60, first, "B1", 97.5, false),
		};
		EvaluationResult r = evaluateAll(attempts);
		check(verdictOf(r, pillarHandoff, "B1", handLeft) ==
				VerdictKind::Demoted,
			  "both hands: the left hand misses");
		check(verdictOf(r, pillarHandoff, "B1", handRight) ==
				VerdictKind::CleanPassProgress,
			  "both hands: the right hand passes");
		std::vector<RoutineStep> steps = buildDailySteps(r, catalog(), today);
		checkStep(steps,
				  12,
				  pillarHandoff,
				  handBoth,
				  60,
				  60,
				  true,
				  false,
				  "one closed");
		check(steps.size() == fullStepCount && steps[12].missedToday &&
				!steps[12].passedToday,
			  "both hands: the step is missed");
		checkEqual(stateIds(steps),
				   "next," + join(std::vector<std::string>(11, "queued")) +
					 ",missed,queued,queued,queued,queued",
				   "both hands: missed states");

		// A later clean play of both hands: the left hand is closed, so the
		// play does not pass.
		attempts.push_back(
		  attempt(pillarHandoff, handLeft, 60, later, "B2", 99.0, false));
		attempts.push_back(
		  attempt(pillarHandoff, handRight, 60, later, "B2", 99.0, false));
		r = evaluateAll(attempts);
		check(verdictOf(r, pillarHandoff, "B2", handLeft) ==
				VerdictKind::ClosedForDay,
			  "both hands: the later left attempt is closed");
		steps = buildDailySteps(r, catalog(), today);
		check(steps.size() == fullStepCount && steps[12].missedToday &&
				!steps[12].passedToday,
			  "both hands: the step stays missed");
	}
	{
		// Neither hand passes or misses: the play counts, so the step is
		// played.
		const EvaluationResult r = evaluateAll(
		  { attempt(pillarHandoff, handLeft, 60, first, "B3", 96.0, false),
			attempt(pillarHandoff, handRight, 60, first, "B3", 96.0, false) });
		const std::vector<RoutineStep> steps =
		  buildDailySteps(r, catalog(), today);
		check(steps.size() == fullStepCount && !steps[12].missedToday &&
				steps[12].countedPlayToday && !steps[12].passedToday,
			  "both hands: a counted play that is not a pass");
		checkEqual(stateIds(steps),
				   "next," + join(std::vector<std::string>(11, "queued")) +
					 ",played,queued,queued,queued,queued",
				   "both hands: played states");
	}
}

// ---------------------------------------------------------------------------
// Versions of a family: the catalog with a second version of the left trill.

// The shipped families and, after them, a second version of the left trill
// with notes of its own. The first version keeps its charts and keys.
auto
versionedCatalog() -> const Benchmark::CatalogIndex&
{
	static const Benchmark::CatalogIndex index = [] {
		auto table = Benchmark::families();
		const Benchmark::FamilyDef* first =
		  Benchmark::findFamily(table, pillarTrill, handLeft, "");
		if (first != nullptr) {
			Benchmark::FamilyDef second = *first;
			second.version = 2;
			second.titleStem = "Left Trill Two";
			for (Benchmark::SectionDef& section : second.sections) {
				section.loop = section.half == 1 ? "1221" : "2112";
			}
			table.push_back(second);
		}
		return Benchmark::indexCatalog(
		  Benchmark::buildCatalog(table, [](const std::string& s) {
			  return sha1_for_tests::sha1Hex(s);
		  }));
	}();
	return index;
}

void
testSecondVersionOfAFamily()
{
	const Benchmark::CatalogIndex& versioned = versionedCatalog();
	const std::string firstKey = keyOf(pillarTrill, handLeft, 60);
	const Benchmark::Chart* first = Benchmark::findChart(versioned, firstKey);
	const Benchmark::Chart* second =
	  Benchmark::findChartByCenterKey(versioned, pillarTrill, handLeft, 60, "");
	check(first != nullptr && !first->current && first->version == 1,
		  "the key of the first version finds a chart that is not current");
	check(second != nullptr && second->current && second->version == 2,
		  "the second version is the current one");
	if (first == nullptr || second == nullptr) {
		return;
	}
	check(first->chartKey != second->chartKey, "the versions have two keys");
	checkEqual(versioned.byKey.size(),
			   versioned.charts.size(),
			   "every chart of both versions has a key of its own");

	// A fresh player is offered the current version of the left trill; the
	// other steps are the steps of the shipped catalog.
	const std::vector<RoutineStep> fresh =
	  buildDailySteps(freshResult(), versioned, today);
	const std::vector<RoutineStep> shipped =
	  buildDailySteps(freshResult(), catalog(), today);
	if (fresh.size() != fullStepCount || shipped.size() != fullStepCount) {
		check(false, "versions: expected the full routine");
		return;
	}
	checkEqual(fresh[0].chartKey, second->chartKey, "fresh step offers v2");
	checkEqual(fresh[0].title,
			   std::string("Left Trill Two 060 BPM"),
			   "fresh step title");
	for (std::size_t i = 1; i < fresh.size(); ++i) {
		checkEqual(fresh[i].chartKey,
				   shipped[i].chartKey,
				   "versions: step " + std::to_string(i) + " chart key");
	}

	// A very clean play of the first version's chart counts for the left trill
	// as it does without a second version: the attempt is routed by pillar and
	// hand, the hand moves up, and the step shows the chart that was played.
	EvaluationResult r = evaluateAll({ attempt(
	  pillarTrill, handLeft, 60, "2026-03-15 09:00:00", "V1", 99.0, false) });
	check(verdictOf(r, pillarTrill, "V1", handLeft) == VerdictKind::Advanced,
		  "a play of the first version advances the hand");
	checkEqual(summaryOf(r, pillarTrill).left.workingBpm,
			   65,
			   "a play of the first version moves the working tempo");
	const std::vector<RoutineStep> played =
	  buildDailySteps(r, versioned, today);
	checkStep(
	  played, 0, pillarTrill, handLeft, 60, 65, true, true, "first version");
	checkEqual(stateIds(played), firstStepDoneStates(), "first version states");
	checkEqual(stateIds(played),
			   stateIds(buildDailySteps(r, catalog(), today)),
			   "the states do not depend on a second version");

	// The next day the step offers the current version at the new tempo.
	const std::vector<RoutineStep> next =
	  buildDailySteps(r, versioned, "2026-03-16");
	const Benchmark::Chart* nextChart =
	  Benchmark::findChartByCenterKey(versioned, pillarTrill, handLeft, 65, "");
	check(nextChart != nullptr && nextChart->version == 2,
		  "the chart at the new tempo is of the second version");
	if (next.size() == fullStepCount && nextChart != nullptr) {
		checkEqual(next[0].bpm, 65, "next day tempo");
		checkEqual(next[0].chartKey,
				   nextChart->chartKey,
				   "next day step offers the second version");
		check(!next[0].passedToday && !next[0].playedToday,
			  "next day step is open");
	} else {
		check(false, "versions: next day steps");
	}
}

// ---------------------------------------------------------------------------
// The chart lookup and the time to build the catalog.

void
testCatalogBuildTimes()
{
	const BuiltCatalog& built = builtCatalog();
	std::printf("[INFO] catalog build: %zu charts in %.1f ms, index: %.1f ms\n",
				built.index.charts.size(),
				built.buildMs,
				built.indexMs);
	checkEqual(built.index.byKey.size(),
			   built.index.charts.size(),
			   "every chart has a key of its own");
}

// The lookup finds exactly what a scan of the charts finds: the first current
// chart of the key mode, pillar, hand, owner and tempo.
void
testCurrentChartLookup()
{
	const Benchmark::CatalogIndex& all = catalog();
	std::size_t current = 0;
	for (std::size_t i = 0; i < all.charts.size(); ++i) {
		const Benchmark::Chart& c = all.charts[i];
		const Benchmark::Chart* found = Benchmark::findCurrentChart(
		  all, c.keyMode, c.pillarId, c.hand, c.centerKeyHand, c.bpm);
		if (c.current) {
			++current;
			check(found == &c,
				  "a current chart is found by its own values: " + c.title);
		} else {
			check(found != nullptr && found != &c && found->current &&
					found->version > c.version,
				  "a chart of an earlier version is not offered: " + c.title);
		}
	}
	check(current > 0 && current < all.charts.size(),
		  "the catalog has current and earlier charts");

	// The owner is matched exactly, and the key mode is part of the match.
	check(Benchmark::findCurrentChart(
			all, "7k", pillarBracket7k, handLeft, "left", 60) != nullptr,
		  "a seven-key chart is found by its owner");
	check(Benchmark::findCurrentChart(
			all, "7k", pillarBracket7k, handLeft, "", 60) == nullptr,
		  "an empty owner finds no chart that names one");
	check(Benchmark::findCurrentChart(
			all, "7k", pillarTwoHandBracket7k, handBoth, "left", 60) == nullptr,
		  "an owner finds no chart that names none");
	check(Benchmark::findCurrentChart(
			all, "4k", pillarBracket7k, handLeft, "left", 60) == nullptr,
		  "the key mode is part of the match");
	check(Benchmark::findCurrentChart(
			all, "4k", pillarTrill, handLeft, "", 61) == nullptr,
		  "a tempo off the ladder finds nothing");
	check(Benchmark::findCurrentChart(
			Benchmark::CatalogIndex(), "4k", pillarTrill, handLeft, "", 60) ==
			nullptr,
		  "an empty catalog finds nothing");
}

// ---------------------------------------------------------------------------
// Four keys: the chordroll and chordjack steps, and the routine sizes.

void
testFourKeyRoutineSizes()
{
	const std::vector<RoutineStep> full =
	  buildDailySteps(freshResult(), catalog(), today);
	if (full.size() != fullStepCount) {
		check(false, "sizes: expected the full routine");
		return;
	}
	struct Want
	{
		const char* id;
		int count;
	};
	const Want wants[] = { { "full", 17 },	  { "speed", 6 }, { "control", 6 },
						   { "twohands", 5 }, { "left", 6 },  { "right", 6 } };
	for (const Want& w : wants) {
		checkEqual(static_cast<int>(stepsOfRoutine(w.id, full).size()),
				   w.count,
				   std::string("size of routine ") + w.id);
		checkEqual(summarizeRoutine(w.id, full).stepCount,
				   w.count,
				   std::string("summary size of routine ") + w.id);
	}
	checkEqual(summarizeRoutines(full).size(),
			   routineIds().size(),
			   "a summary for every routine");

	// chordroll and chordjack come last, in two hands, with one chart for both
	// hands each, after the fifteen steps of the other pillars.
	for (std::size_t i = 0; i < 15; ++i) {
		checkEqual(full[i].fullIndex, static_cast<int>(i), "index is kept");
	}
	const std::string_view added[] = { pillarChordRoll, pillarChordJack };
	for (std::size_t i = 0; i < 2; ++i) {
		const RoutineStep& s = full[15 + i];
		checkEqual(s.pillarId, std::string(added[i]), "added pillar");
		checkEqual(s.group, std::string("twohands"), "added pillar group");
		checkEqual(s.hand, std::string("both"), "added pillar hand");
		checkEqual(
		  s.chartKey, keyOf(added[i], handBoth, 60), "added pillar chart");
		check(s.chartFound && s.durationSec > 0.0, "added pillar has a chart");
	}

	// An explicit "4k" is the default.
	const std::vector<RoutineStep> explicitFour =
	  buildDailySteps(freshResult(), catalog(), today, 0, "4k", "right");
	checkEqual(explicitFour.size(), full.size(), "explicit four keys");
	for (std::size_t i = 0; i < explicitFour.size() && i < full.size(); ++i) {
		checkEqual(explicitFour[i].chartKey,
				   full[i].chartKey,
				   "four keys ignore the center-key setting");
	}
}

// A step of the two-hand trill and of the jumptrill offers the second version.
// A counted play of the first version's chart today is still the step's play,
// and the next day the step offers the second version again.
void
testStepAcrossVersions()
{
	struct Case
	{
		std::string_view pillar;
		std::size_t index;
		bool miss;
	};
	const Case cases[] = { { pillarTwoHandTrill, 14, false },
						   { pillarJumptrill, 13, true } };
	for (const Case& c : cases) {
		const std::string name(c.pillar);
		const std::string v1 = keyOfVersion(c.pillar, handBoth, 60, 1);
		const std::string v2 = keyOfVersion(c.pillar, handBoth, 60, 2);
		check(!v1.empty() && !v2.empty() && v1 != v2, name + ": two versions");

		const std::vector<RoutineStep> fresh =
		  buildDailySteps(freshResult(), catalog(), today);
		if (fresh.size() != fullStepCount) {
			check(false, name + ": expected the full routine");
			return;
		}
		checkEqual(fresh[c.index].chartKey, v2, name + ": a fresh step is v2");

		// A play of the first version's chart, as a saved play of it would be.
		const double leftWife = c.miss ? 94.0 : 99.0;
		const double rightWife = c.miss ? 97.5 : 99.0;
		ScoreAttempt left = attempt(
		  c.pillar, handLeft, 60, "2026-03-15 09:00:00", "V1", leftWife, false);
		ScoreAttempt right = attempt(c.pillar,
									 handRight,
									 60,
									 "2026-03-15 09:00:00",
									 "V1",
									 rightWife,
									 false);
		left.chartKey = v1;
		right.chartKey = v1;
		const EvaluationResult r = evaluateAll({ left, right });
		const std::vector<RoutineStep> played =
		  buildDailySteps(r, catalog(), today);
		if (played.size() != fullStepCount) {
			check(false, name + ": expected the full routine today");
			return;
		}
		const RoutineStep& step = played[c.index];
		checkEqual(step.chartKey, v1, name + ": today's play shows its chart");
		checkEqual(step.bpm, 60, name + ": today's play shows its tempo");
		check(step.playedToday, name + ": the play of v1 is played today");
		checkEqual(step.passedToday, !c.miss, name + ": passed");
		checkEqual(step.missedToday, c.miss, name + ": missed");
		checkEqual(std::string(stepStateId(step.state)),
				   std::string(c.miss ? "missed" : "done"),
				   name + ": the state follows the play");
		check(step.bestWifeLeftToday && step.bestWifeRightToday,
			  name + ": the bests come from the played chart");

		// The next day the step offers the second version at the hand's tempo.
		const std::vector<RoutineStep> next =
		  buildDailySteps(r, catalog(), "2026-03-16");
		if (next.size() != fullStepCount) {
			check(false, name + ": expected the full routine tomorrow");
			return;
		}
		const int nextBpm = next[c.index].workingBpm;
		checkEqual(
		  next[c.index].bpm, nextBpm, name + ": the tempo is the hand's");
		checkEqual(next[c.index].chartKey,
				   keyOfVersion(c.pillar, handBoth, nextBpm, 2),
				   name + ": tomorrow's step offers v2");
		check(!next[c.index].playedToday && !next[c.index].passedToday,
			  name + ": tomorrow's step is open");
	}
}

// ---------------------------------------------------------------------------
// Seven keys.

struct SevenStepWant
{
	const char* group;
	const char* pillar;
	const char* hand;
};

const SevenStepWant sevenOrder[] = {
	{ "trills", "trill7k", "left" },
	{ "trills", "trill7k", "right" },
	{ "trills", "twohandtrill7k", "both" },
	{ "trills", "splitjumptrill7k", "both" },
	{ "anchors", "rotatinganchor7k", "left" },
	{ "anchors", "rotatinganchor7k", "right" },
	{ "anchors", "thumbanchor7k", "both" },
	{ "brackets", "bracket7k", "left" },
	{ "brackets", "bracket7k", "right" },
	{ "brackets", "twohandbracket7k", "both" },
	{ "brackets", "bracketother7k", "left" },
	{ "brackets", "bracketother7k", "right" },
	{ "chordjacks", "jackstays7k", "left" },
	{ "chordjacks", "jackstays7k", "right" },
	{ "chordjacks", "jackpairs7k", "left" },
	{ "chordjacks", "jackpairs7k", "right" },
	{ "chordjacks", "chordladder7k", "both" },
	{ "chordjacks", "threekeyslide7k", "both" },
	{ "chordjacks", "thumbblocks7k", "both" },
	{ "chordjacks", "pairsalone7k", "both" },
	{ "rolls", "roll7k", "both" },
	{ "rolls", "rolleveryother7k", "both" },
	{ "rolls", "fullstair7k", "both" },
	{ "rolls", "chordroll7k", "both" },
	{ "handstrade", "jumphands7k", "both" },
	{ "handstrade", "jumpouter7k", "both" },
	{ "handstrade", "jumpstream7k", "both" },
};

// The owner of the center key a pillar's step reads: empty when the pillar has
// an entry that names none, else the setting.
auto
ownerOfEntry(std::string_view pillar, std::string_view setting) -> std::string
{
	for (const LayoutPillarDef& def : layoutPillarDefs) {
		if (def.pillarId == pillar && def.centerKeyHand.empty()) {
			return std::string();
		}
	}
	return std::string(setting);
}

auto
sevenKeySteps(const EvaluationResult& r,
			  std::string_view setting,
			  std::string_view day = today) -> std::vector<RoutineStep>
{
	return buildDailySteps(r, catalog(), day, 0, "7k", setting);
}

// A seven-key attempt of a pillar for an owner of the center key, as the
// model's own tests build one: no finger measures and seven column entries.
auto
layoutAttempt(std::string_view pillar,
			  std::string_view owner,
			  std::string_view hand,
			  int bpm,
			  const std::string& dateTime,
			  const std::string& scoreKey,
			  double wife) -> ScoreAttempt
{
	ScoreAttempt a =
	  attempt(pillar, hand, bpm, dateTime, scoreKey, wife, false);
	a.chartKey = keyOf(pillar, hand, bpm, owner);
	a.centerKeyHand = std::string(owner);
	a.hasFingerMeasures = false;
	a.columns = std::vector<ColumnMetric>(7);
	return a;
}

void
testSevenKeyOrderAndRoutines()
{
	for (const char* setting : { "left", "right" }) {
		const std::string what = std::string("7k under ") + setting;
		const std::vector<RoutineStep> steps =
		  sevenKeySteps(freshResult(), setting);
		checkEqual(steps.size(), sevenKeyStepCount, what + ": step count");
		if (steps.size() != sevenKeyStepCount ||
			std::size(sevenOrder) != sevenKeyStepCount) {
			continue;
		}
		for (std::size_t i = 0; i < steps.size(); ++i) {
			const RoutineStep& s = steps[i];
			const std::string at = what + ": step " + std::to_string(i);
			checkEqual(s.fullIndex, static_cast<int>(i), at + " index");
			checkEqual(
			  s.group, std::string(sevenOrder[i].group), at + " group");
			checkEqual(
			  s.pillarId, std::string(sevenOrder[i].pillar), at + " pillar");
			checkEqual(s.hand, std::string(sevenOrder[i].hand), at + " hand");
			checkEqual(s.bpm, 60, at + " tempo");
			check(s.chartFound && s.durationSec > 0.0, at + " has a chart");
			checkEqual(std::string(stepStateId(s.state)),
					   std::string(i == 0 ? "next" : "queued"),
					   at + " state");
		}

		std::vector<std::string> ids;
		for (std::string_view id : routineIds("7k")) {
			ids.emplace_back(id);
		}
		checkEqual(join(ids),
				   std::string("full,trills,anchors,brackets,chordjacks,rolls,"
							   "handstrade"),
				   what + ": routine ids");
		const struct
		{
			const char* id;
			std::size_t count;
		} sizes[] = { { "full", 27 },	  { "trills", 4 },	   { "anchors", 3 },
					  { "brackets", 5 },  { "chordjacks", 8 }, { "rolls", 4 },
					  { "handstrade", 3 } };
		std::size_t grouped = 0;
		for (const auto& want : sizes) {
			const std::vector<RoutineStep> routine =
			  stepsOfRoutine(want.id, steps, "7k");
			checkEqual(routine.size(),
					   want.count,
					   what + ": size of routine " + want.id);
			checkEqual(summarizeRoutine(want.id, steps, "7k").stepCount,
					   static_cast<int>(want.count),
					   what + ": summary size of routine " + want.id);
			if (std::string(want.id) != "full") {
				grouped += routine.size();
				for (const RoutineStep& s : routine) {
					checkEqual(s.group,
							   std::string(want.id),
							   what + ": a group routine holds its group");
				}
			}
		}
		checkEqual(
		  grouped, steps.size(), what + ": the groups cover every step");
		checkEqual(summarizeRoutines(steps, "7k").size(),
				   routineIds("7k").size(),
				   what + ": a summary for every routine");
		check(stepsOfRoutine("left", steps, "7k").empty() &&
				stepsOfRoutine("right", steps, "7k").empty() &&
				stepsOfRoutine("speed", steps, "7k").empty(),
			  what + ": no hand routines in seven keys");
		const std::vector<RoutineStep> fourKeys =
		  buildDailySteps(freshResult(), catalog(), today);
		check(stepsOfRoutine("trills", fourKeys).empty(),
			  "a seven-key routine id is unknown in four keys");
	}
}

// Every seven-key slot agrees with the catalog: the hands of the pillar's
// families, the owner of each step's chart, and a chart at the working tempo.
void
testSevenKeySlotsAgreeWithTheCatalog()
{
	for (const char* setting : { "left", "right" }) {
		const std::string what = std::string("slots under ") + setting;
		const std::vector<RoutineStep> steps =
		  sevenKeySteps(freshResult(), setting);
		for (const RoutineStep& s : steps) {
			const std::string at = what + ": " + s.pillarId + " " + s.hand;
			const std::string owner = ownerOfEntry(s.pillarId, setting);
			const std::string chartHand =
			  s.hand == handBoth ? std::string(handBoth) : s.hand;
			const Benchmark::FamilyDef* family =
			  Benchmark::findFamily(s.pillarId, chartHand, owner);
			check(family != nullptr, at + ": the catalog has the family");
			if (family == nullptr) {
				continue;
			}
			checkEqual(family->keyMode, std::string("7k"), at + " key mode");
			checkEqual(family->centerKeyHand, owner, at + " family owner");
			// The pillar has a family for this hand and none for the other
			// kind of step.
			for (const Benchmark::FamilyDef& other : Benchmark::families()) {
				if (other.pillarId == s.pillarId) {
					check((other.hand == handBoth) == (s.hand == handBoth),
						  at + ": every family of the pillar has this kind of "
							   "hand");
				}
			}
			check(s.chartFound, at + ": a chart at the working tempo");
			const Benchmark::Chart* chart =
			  Benchmark::findChart(catalog(), s.chartKey);
			check(chart != nullptr, at + ": the chart is in the catalog");
			if (chart == nullptr) {
				continue;
			}
			check(chart->current && chart->keyMode == "7k" &&
					chart->pillarId == s.pillarId && chart->hand == chartHand &&
					chart->bpm == s.bpm,
				  at + ": the chart is the current one of the step");
			checkEqual(chart->centerKeyHand,
					   owner,
					   at + ": the chart is of the owner's family");
			checkEqual(s.title,
					   Benchmark::chartTitle(*family, s.bpm),
					   at + ": the title is the owner's family's");
		}
	}

	// A pillar with an entry that names no owner has the same chart under both
	// settings; a pillar with an entry per owner has a chart of each owner.
	const std::vector<RoutineStep> left = sevenKeySteps(freshResult(), "left");
	const std::vector<RoutineStep> right =
	  sevenKeySteps(freshResult(), "right");
	if (left.size() != right.size()) {
		check(false, "both settings have the same steps");
		return;
	}
	int shared = 0;
	int perOwner = 0;
	for (std::size_t i = 0; i < left.size(); ++i) {
		const bool noOwner = ownerOfEntry(left[i].pillarId, "left").empty();
		if (noOwner) {
			++shared;
			checkEqual(left[i].chartKey,
					   right[i].chartKey,
					   "the same chart under both settings: " +
						 left[i].pillarId);
		} else {
			++perOwner;
			const Benchmark::Chart* a =
			  Benchmark::findChart(catalog(), left[i].chartKey);
			const Benchmark::Chart* b =
			  Benchmark::findChart(catalog(), right[i].chartKey);
			check(a != nullptr && b != nullptr && a->centerKeyHand == "left" &&
					b->centerKeyHand == "right",
				  "a chart of each owner: " + left[i].pillarId);
		}
	}
	check(shared > 0 && perOwner > 0,
		  "both kinds of pillar are in the routine");
}

// A step reads the entry of the player's setting: an attempt under one owner
// changes the steps under that setting only, while an attempt of a pillar with
// an entry that names no owner changes both.
void
testSevenKeyProgressFollowsTheSetting()
{
	const std::string day = "2026-03-15";
	// A very clean play of the left trill advances its hand under owner left; a
	// play that is not a pass is a counted play of the right trill.
	const EvaluationResult r = evaluateAll(
	  { layoutAttempt(
		  pillarTrill7k, "left", handLeft, 60, day + " 09:00:00", "L1", 99.0),
		layoutAttempt(
		  pillarTrill7k, "left", handRight, 60, day + " 09:05:00", "L2", 96.0),
		// A play of a pillar with no owner in its entry, both hands.
		layoutAttempt(
		  pillarRoll7k, "", handLeft, 60, day + " 09:10:00", "R1", 99.0),
		layoutAttempt(
		  pillarRoll7k, "", handRight, 60, day + " 09:10:00", "R1", 99.0) });

	const std::vector<RoutineStep> underLeft = sevenKeySteps(r, "left");
	const std::vector<RoutineStep> underRight = sevenKeySteps(r, "right");
	if (underLeft.size() != sevenKeyStepCount ||
		underRight.size() != sevenKeyStepCount) {
		check(false, "progress: expected the seven-key routine");
		return;
	}
	// The left trill step is index 0, the right trill step index 1, the roll
	// step index 20.
	check(underLeft[0].passedToday && underLeft[0].playedToday,
		  "under the left setting the left trill is done");
	checkEqual(underLeft[0].workingBpm, 65, "the left hand moved up");
	checkEqual(underLeft[0].chartKey,
			   keyOf(pillarTrill7k, handLeft, 60, "left"),
			   "the step shows the chart that was played");
	check(underLeft[1].playedToday && underLeft[1].countedPlayToday &&
			!underLeft[1].passedToday,
		  "under the left setting the right trill is played");
	check(!underRight[0].playedToday && !underRight[0].passedToday &&
			!underRight[1].playedToday,
		  "under the right setting the trill steps are untouched");
	checkEqual(underRight[0].workingBpm, 60, "the right setting's tempo");
	checkEqual(underRight[0].chartKey,
			   keyOf(pillarTrill7k, handLeft, 60, "right"),
			   "the right setting offers the right owner's chart");
	check(underLeft[20].passedToday && underRight[20].passedToday,
		  "a pillar with no owner in its entry is done under both settings");
	checkEqual(underLeft[20].chartKey,
			   underRight[20].chartKey,
			   "the roll chart is the same under both settings");

	// The states follow the four-key rules inside each routine.
	check(startsWith(stateIds(underLeft), "done,played,next,queued,queued"),
		  "states under the left setting");
	check(startsWith(stateIds(underRight), "next,queued,queued,queued"),
		  "states under the right setting");
	checkEqual(stateIds(stepsOfRoutine("trills", underLeft, "7k")),
			   std::string("done,played,next,queued"),
			   "the trills routine under the left setting");
	checkEqual(stateIds(stepsOfRoutine("rolls", underLeft, "7k")),
			   std::string("done,next,queued,queued"),
			   "the rolls routine under the left setting");
	checkEqual(stateIds(stepsOfRoutine("rolls", underRight, "7k")),
			   std::string("done,next,queued,queued"),
			   "the rolls routine under the right setting");
	checkEqual(summarizeRoutine("full", underLeft, "7k").doneCount,
			   2,
			   "done count under the left setting");
	checkEqual(summarizeRoutine("full", underRight, "7k").doneCount,
			   1,
			   "done count under the right setting");

	// The next play day nothing is played, and the left trill offers the chart
	// of its new tempo.
	const std::vector<RoutineStep> nextDay =
	  sevenKeySteps(r, "left", "2026-03-16");
	if (nextDay.size() == sevenKeyStepCount) {
		check(!nextDay[0].playedToday && !nextDay[0].passedToday,
			  "the next day starts over in seven keys");
		checkEqual(nextDay[0].bpm, 65, "the next day's tempo");
		checkEqual(nextDay[0].chartKey,
				   keyOf(pillarTrill7k, handLeft, 65, "left"),
				   "the next day's chart");
	}

	// A pillar with one chart for both hands and an entry per owner keeps its
	// progress with its own setting as well.
	const EvaluationResult p = evaluateAll({ layoutAttempt(pillarPairsAlone7k,
														   "left",
														   handLeft,
														   60,
														   day + " 09:00:00",
														   "P1",
														   99.0),
											 layoutAttempt(pillarPairsAlone7k,
														   "left",
														   handRight,
														   60,
														   day + " 09:00:00",
														   "P1",
														   99.0) });
	check(sevenKeySteps(p, "left")[19].passedToday &&
			!sevenKeySteps(p, "right")[19].playedToday,
		  "a both-hands entry per owner is read under its setting only");

	// A seven-key attempt never changes the four-key steps.
	const std::vector<RoutineStep> four = buildDailySteps(r, catalog(), today);
	checkEqual(stateIds(four),
			   "next," + join(std::vector<std::string>(16, "queued")),
			   "four-key states ignore seven-key plays");
}

// A miss closes the hand in seven keys as in four.
void
testSevenKeyMiss()
{
	const EvaluationResult r =
	  evaluateAll({ layoutAttempt(pillarTrill7k,
								  "right",
								  handLeft,
								  60,
								  "2026-03-15 09:00:00",
								  "M1",
								  94.0) });
	const std::vector<RoutineStep> underRight = sevenKeySteps(r, "right");
	const std::vector<RoutineStep> underLeft = sevenKeySteps(r, "left");
	if (underRight.size() != sevenKeyStepCount ||
		underLeft.size() != sevenKeyStepCount) {
		check(false, "miss: expected the seven-key routine");
		return;
	}
	check(underRight[0].missedToday && !underRight[0].passedToday,
		  "a miss under owner right is a miss under the right setting");
	check(!underLeft[0].missedToday && !underLeft[0].playedToday,
		  "and no play under the left setting");
	check(startsWith(stateIds(underRight), "missed,next,queued"),
		  "missed states");
}

void
testSevenKeyBuildTime()
{
	using Clock = std::chrono::steady_clock;
	const EvaluationResult r = freshResult();
	const auto start = Clock::now();
	const std::vector<RoutineStep> steps = sevenKeySteps(r, "left");
	const auto stop = Clock::now();
	const double us =
	  std::chrono::duration<double, std::micro>(stop - start).count();
	std::printf("[INFO] building the %zu seven-key steps took %.0f us\n",
				steps.size(),
				us);
}

// ---------------------------------------------------------------------------
// A key mode with no routines.

void
testUnknownKeyMode()
{
	const std::vector<RoutineStep> full =
	  buildDailySteps(freshResult(), catalog(), today);
	for (const char* mode : { "", "9k", "4K", "7k ", "full" }) {
		const std::string what = std::string("key mode [") + mode + "]";
		check(buildDailySteps(freshResult(), catalog(), today, 0, mode).empty(),
			  what + ": no steps");
		check(routineIds(mode).empty(), what + ": no routine ids");
		check(stepsOfRoutine("full", full, mode).empty(),
			  what + ": no routine");
		check(summarizeRoutines(full, mode).empty(), what + ": no summaries");
		const RoutineSummary none = summarizeRoutine("full", full, mode);
		check(none.stepCount == 0 && !none.firstOpenIndex,
			  what + ": an empty summary");
	}
	// A center-key setting that is neither hand reads as the default.
	const std::vector<RoutineStep> junk =
	  buildDailySteps(freshResult(), catalog(), today, 0, "7k", "middle");
	const std::vector<RoutineStep> left = sevenKeySteps(freshResult(), "left");
	checkEqual(junk.size(), left.size(), "a junk setting reads as the default");
	for (std::size_t i = 0; i < junk.size() && i < left.size(); ++i) {
		checkEqual(junk[i].chartKey,
				   left[i].chartKey,
				   "a junk setting reads as the default: step " +
					 std::to_string(i));
	}
}

void
testLongNoteRoutines()
{
	const std::vector<std::string_view> wantIds = {
		"full", "releases", "holding", "legato", "inverse"
	};
	for (const char* mode : { "4k", "7k" }) {
		for (const char* set : { "longnotes", "longnote" }) {
			check(routineIds(mode, set) == wantIds,
				  std::string(mode) + " " + set + ": routine ids");
		}
	}

	const std::vector<RoutineStep> ln4 = buildDailySteps(
	  freshResult(), catalog(), today, 0, "4k", "left", "longnotes");
	checkEqual(ln4.size(), std::size_t{ 46 }, "4k LN full step count");
	for (const RoutineStep& s : ln4) {
		check(s.chartFound, "4k LN step chart found: " + s.pillarId);
		checkBits(s.passGoalPercent,
				  timedReleaseCleanPassWifeMin,
				  "4k LN step pass goal: " + s.pillarId);
	}
	const std::pair<const char*, std::size_t> want4[] = {
		{ "full", 46 },	  { "releases", 9 }, { "holding", 8 },
		{ "legato", 13 }, { "inverse", 16 },
	};
	for (const auto& [id, count] : want4) {
		const auto sub = stepsOfRoutine(id, ln4, "4k", "longnotes");
		checkEqual(sub.size(), count, std::string("4k LN ") + id + " count");
		const auto alias = stepsOfRoutine(id, ln4, "4k", "longnote");
		checkEqual(
		  alias.size(), count, std::string("4k LN alias ") + id + " count");
	}
	checkEqual(summarizeRoutines(ln4, "4k", "longnotes").size(),
			   wantIds.size(),
			   "4k LN summary count");

	const std::pair<const char*, std::size_t> want7[] = {
		{ "full", 63 },	  { "releases", 9 }, { "holding", 12 },
		{ "legato", 15 }, { "inverse", 27 },
	};
	for (const char* hand : { "left", "right" }) {
		const std::vector<RoutineStep> ln7 = buildDailySteps(
		  freshResult(), catalog(), today, 0, "7k", hand, "longnotes");
		checkEqual(ln7.size(),
				   std::size_t{ 63 },
				   std::string("7k LN ") + hand + " full step count");
		for (const RoutineStep& s : ln7) {
			check(s.chartFound,
				  std::string("7k LN ") + hand + " chart found: " + s.pillarId);
			checkBits(s.passGoalPercent,
					  timedReleaseCleanPassWifeMin,
					  std::string("7k LN ") + hand + " goal: " + s.pillarId);
		}
		for (const auto& [id, count] : want7) {
			checkEqual(stepsOfRoutine(id, ln7, "7k", "longnotes").size(),
					   count,
					   std::string("7k LN ") + hand + " " + id + " count");
		}
	}

	// Unknown set yields empty routines.
	check(routineIds("4k", "other").empty(), "unknown set ids empty");
	check(
	  buildDailySteps(freshResult(), catalog(), today, 0, "4k", "left", "other")
		.empty(),
	  "unknown set steps empty");
	checkEqual(summarizeRoutine("full", ln4, "4k", "other").stepCount,
			   0,
			   "unknown set summary empty");
}

} // namespace

int
main()
{
	testCatalogBuildTimes();
	testCurrentChartLookup();
	testFreshPlayer();
	testRoutineMemberships();
	testDurations();
	testBothHandsStepUsesTheSlowerHand();
	testMixedDay();
	testBothHandsPassRules();
	testTempoChangeDuringTheDay();
	testMalformedLocalDate();
	testAnchorSteps();
	testLiteralChartsOfLaterPillars();
	testReturnToAnEarlierTempo();
	testPaddedDateText();
	testPlayDayStartHour();
	testCatalogWithoutAChart();
	testScenarioStepsAtDifferentTempos();
	testScenarioStepsToday();
	testScenarioStepsAfterAnAdvance();
	testPassThatMovesTheHandUp();
	testLastNeededPassDayMovesTheHandUp();
	testPassThatDoesNotMoveTheHand();
	testPlaysAfterAPassThatMovedTheHandUp();
	testPassFollowedByAMoveDown();
	testPlayedWithoutAPass();
	testCleanPlayAtAnotherTempoCountsForNothing();
	testNextPlayDayAndStartHour();
	testBothHandsStepIsDoneByItsPass();
	testPassHeldBackByTheOtherHand();
	testPassAtTheTopTempo();
	testBothHandsPlayWhereOneHandIsNotClean();
	testRoutinesShowTheFullRoutinesSteps();
	testStepStateIds();
	testMissedStep();
	testIgnoredPlaysSettleNothing();
	testEveryStepSettled();
	testBothHandsStepClosedByOneHand();
	testSecondVersionOfAFamily();
	testFourKeyRoutineSizes();
	testStepAcrossVersions();
	testSevenKeyOrderAndRoutines();
	testSevenKeySlotsAgreeWithTheCatalog();
	testSevenKeyProgressFollowsTheSetting();
	testSevenKeyMiss();
	testSevenKeyBuildTime();
	testUnknownKeyMode();
	testLongNoteRoutines();

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
