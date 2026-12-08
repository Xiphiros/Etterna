// sources: src/Etterna/Models/Training/TrainingAttemptEvaluator.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/Models/Training/TrainingModel.cpp
// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
//
// Standalone test of the attempt evaluator: what one saved play of a benchmark
// chart measured for each hand. It holds the engine's accuracy function against
// a single-precision port of the published curve, small plays with every
// result spelled out, generated plays whose expected numbers were produced by a
// separate implementation of the same rules, which saved plays count, and a
// seeded property run over replays padded with presses that must change
// nothing. Plays of families with long notes are judged with timed releases by
// the ruleset engine, and the verdicts of the rules on those plays are read
// from the training model. Every scenario runs once with the engine's own
// points function (only with libstdc++, where it equals the port exactly; see
// testPointsFunctions) and once with the port. Run from the repository root.

// The engine's RageUtil.h ends a diagnostic block with "#pragma GCC pop", which
// GCC does not know, so the include needs -Wunknown-pragmas off under
// -Werror. That header also pushes a diagnostic state that the unknown pragma
// never pops, so on GCC the include is followed by two pops: one for the
// engine's push and one for the push below.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#include "RageUtil/Utils/RageUtil.h"
#pragma GCC diagnostic pop
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingAttemptEvaluator.h"
#include "Etterna/Models/Training/TrainingModel.h"
#include "Etterna/RulesetEngine/RulesetEngine.h"
#include "sha1_for_tests.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Training;

namespace {

int failures = 0;

constexpr double qNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();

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

// Bit-exact comparison, so NaN equals NaN and a last-bit rounding difference
// fails.
void
checkBits(double got, double want, const std::string& what)
{
	if (std::memcmp(&got, &want, sizeof got) != 0) {
		++failures;
		std::printf(
		  "FAIL: %s: got [%.17g] want [%.17g]\n", what.c_str(), got, want);
	}
}

void
checkNear(double got, double want, double tolerance, const std::string& what)
{
	if (!(std::fabs(got - want) <= tolerance)) {
		++failures;
		std::printf(
		  "FAIL: %s: got [%.17g] want [%.17g]\n", what.c_str(), got, want);
	}
}

// The published curve in the same single-precision steps, with the error
// function evaluated in double precision before the final rounding to float.
float
portErf(float x)
{
	const float a1 = 0.254829592F;
	const float a2 = -0.284496736F;
	const float a3 = 1.421413741F;
	const float a4 = -1.453152027F;
	const float a5 = 1.061405429F;
	const float p = 0.3275911F;
	float sign = 1.F;
	if (x < 0) {
		sign = -1.F;
		x = -x;
	}
	const float t = 1.F / (1.F + p * x);
	const double poly =
	  static_cast<double>(((((a5 * t + a4) * t + a3) * t + a2) * t + a1) * t);
	const double y = 1.0 - poly * std::exp(static_cast<double>(-x * x));
	return sign * static_cast<float>(y);
}

float
portPoints(float offsetSeconds, float timingScale)
{
	if (timingScale <= 0) {
		timingScale = 1.F;
	}
	const float ridiculous = 5.F * timingScale;
	const float maxBoo = 180.F * timingScale;
	float ms = offsetSeconds * 1000.F;
	if (ms < 0) {
		ms = -ms;
	}
	if (ms <= ridiculous) {
		return 2.F;
	}
	float scale = 1.F;
	if (timingScale != 1.F) {
		scale =
		  static_cast<float>(std::pow(static_cast<double>(timingScale), 0.75));
	}
	const float zero = 65.F * scale;
	const float dev = 22.7F * scale;
	if (ms <= zero) {
		return 2.F * portErf((zero - ms) / dev);
	}
	if (ms <= maxBoo) {
		return (ms - zero) * -5.5F / (maxBoo - zero);
	}
	return -5.5F;
}

float
enginePoints(float offsetSeconds, float timingScale)
{
	return wife3(offsetSeconds, timingScale);
}

// ---- Charts -----------------------------------------------------------------

Benchmark::NotePos
note(int col, int row, int half)
{
	return { col, row, half };
}

Benchmark::SectionSpan
section(int half, int startNoteRow, int endNoteRow)
{
	Benchmark::SectionSpan span;
	span.half = half;
	span.startNoteRow = startNoteRow;
	span.endNoteRow = endNoteRow;
	return span;
}

Benchmark::Chart
makeChart(const std::string& pillar,
		  const std::string& hand,
		  int bpm,
		  int totalNotes,
		  std::vector<Benchmark::SectionSpan> sections,
		  std::vector<Benchmark::NotePos> notes)
{
	auto layout = std::make_shared<Benchmark::Layout>();
	layout->sections = std::move(sections);
	layout->notes = std::move(notes);
	Benchmark::Chart chart;
	chart.pillarId = pillar;
	chart.hand = hand;
	chart.bpm = bpm;
	chart.chartKey = "X" + pillar + std::to_string(bpm);
	chart.totalNotes = totalNotes;
	chart.scoring = RulesetEngine::Family::Wife3;
	chart.layout = layout;
	return chart;
}

// Charts that exercise the rules the benchmark catalog never reaches: notes
// whose half the layout leaves open, rows with several notes, a chart for
// both hands, and a hand with no notes.
std::vector<Benchmark::Chart>
inlineCharts()
{
	std::vector<Benchmark::Chart> charts;
	charts.push_back(makeChart("trill",
							   "left",
							   100,
							   8,
							   { section(2, 0, 24), section(1, 24, 60) },
							   { note(0, 0, 0),
								 note(1, 12, 0),
								 note(0, 24, 0),
								 note(1, 36, 0),
								 note(0, 48, 0),
								 note(1, 60, 0),
								 note(0, 72, 0),
								 note(1, 84, 3) }));
	charts.push_back(makeChart("double",
							   "left",
							   110,
							   6,
							   {},
							   { note(0, 0, 0),
								 note(0, 12, 0),
								 note(1, 24, 0),
								 note(1, 36, 0),
								 note(0, 48, 0),
								 note(1, 60, 0) }));
	charts.push_back(makeChart("bracket",
							   "left",
							   120,
							   10,
							   {},
							   { note(0, 0, 1),
								 note(1, 0, 1),
								 note(0, 12, 1),
								 note(1, 24, 1),
								 note(0, 36, 1),
								 note(1, 36, 2),
								 note(1, 48, 2),
								 note(0, 60, 2),
								 note(0, 72, 2),
								 note(1, 84, 2) }));
	charts.push_back(makeChart("handoff",
							   "both",
							   130,
							   12,
							   {},
							   { note(0, 0, 1),
								 note(1, 12, 1),
								 note(2, 12, 1),
								 note(3, 24, 1),
								 note(0, 36, 1),
								 note(1, 48, 2),
								 note(2, 60, 2),
								 note(3, 60, 2),
								 note(3, 72, 2),
								 note(2, 84, 2),
								 note(1, 96, 2),
								 note(0, 108, 2) }));
	charts.push_back(makeChart(
	  "trill",
	  "right",
	  140,
	  4,
	  {},
	  { note(0, 0, 1), note(1, 12, 1), note(0, 24, 2), note(1, 36, 2) }));
	return charts;
}

// ---- Result comparison ------------------------------------------------------

struct WantColumn
{
	int hits;
	int misses;
	double meanMs;
	double sdMs;
	int cbCount;
	double cbShare;
};

struct WantHand
{
	const char* hand;
	bool hasReplay;
	double completion;
	double overallWife;
	int half1Total;
	int half1Hits;
	double half1Wife;
	int half2Total;
	int half2Hits;
	double half2Wife;
	WantColumn columns[4];
	double spreadGapMs;
	double maxCbShare;
	int orderSwaps;
};

void
checkHand(const ScoreAttempt& got, const WantHand& want, const std::string& at)
{
	checkEqual(got.hand, std::string(want.hand), at + " hand");
	checkEqual(got.hasReplay, want.hasReplay, at + " hasReplay");
	checkBits(got.completion, want.completion, at + " completion");
	checkBits(got.overallWife, want.overallWife, at + " overallWife");
	checkEqual(got.half1.half, 1, at + " half1.half");
	checkEqual(got.half1.totalNotes, want.half1Total, at + " half1.totalNotes");
	checkEqual(got.half1.hits, want.half1Hits, at + " half1.hits");
	checkBits(got.half1.wifePercent, want.half1Wife, at + " half1.wifePercent");
	checkEqual(got.half2.half, 2, at + " half2.half");
	checkEqual(got.half2.totalNotes, want.half2Total, at + " half2.totalNotes");
	checkEqual(got.half2.hits, want.half2Hits, at + " half2.hits");
	checkBits(got.half2.wifePercent, want.half2Wife, at + " half2.wifePercent");
	for (std::size_t c = 0; c < 4; ++c) {
		const auto name = at + " column " + std::to_string(c);
		checkEqual(got.columns[c].col, static_cast<int>(c), name + " col");
		checkEqual(got.columns[c].hits, want.columns[c].hits, name + " hits");
		checkEqual(
		  got.columns[c].misses, want.columns[c].misses, name + " misses");
		checkBits(
		  got.columns[c].meanMs, want.columns[c].meanMs, name + " mean");
		checkBits(got.columns[c].sdMs, want.columns[c].sdMs, name + " sd");
		checkEqual(
		  got.columns[c].cbCount, want.columns[c].cbCount, name + " cbCount");
		checkBits(
		  got.columns[c].cbShare, want.columns[c].cbShare, name + " cbShare");
	}
	checkBits(got.fingerSpreadGapMs, want.spreadGapMs, at + " spread gap");
	checkBits(got.maxFingerCbShare, want.maxCbShare, at + " max cb share");
	checkEqual(got.orderSwaps, want.orderSwaps, at + " order swaps");
}

bool
sameMeasurement(const ScoreAttempt& a, const ScoreAttempt& b, int first)
{
	const auto same = [](double x, double y) {
		return std::memcmp(&x, &y, sizeof x) == 0;
	};
	if (!same(a.overallWife, b.overallWife) ||
		!same(a.half1.wifePercent, b.half1.wifePercent) ||
		!same(a.half2.wifePercent, b.half2.wifePercent) ||
		!same(a.fingerSpreadGapMs, b.fingerSpreadGapMs) ||
		!same(a.maxFingerCbShare, b.maxFingerCbShare) ||
		!same(a.completion, b.completion) || a.orderSwaps != b.orderSwaps ||
		a.half1.hits != b.half1.hits || a.half2.hits != b.half2.hits) {
		return false;
	}
	const auto begin = static_cast<std::size_t>(first);
	for (auto c = begin; c < begin + 2; ++c) {
		const auto& x = a.columns[c];
		const auto& y = b.columns[c];
		if (x.hits != y.hits || x.misses != y.misses ||
			x.cbCount != y.cbCount || !same(x.meanMs, y.meanMs) ||
			!same(x.sdMs, y.sdMs) || !same(x.cbShare, y.cbShare)) {
			return false;
		}
	}
	return true;
}

// ---- Points function --------------------------------------------------------

void
testPointsFunctions()
{
	checkEqual(portPoints(0.F, 1.F), 2.F, "port: 0 ms");
	checkEqual(portPoints(0.005F, 1.F), 2.F, "port: 5 ms");
	checkNear(portPoints(0.065F, 1.F), 0.0, 1e-6, "port: 65 ms");
	checkNear(portPoints(0.180F, 1.F), -5.5, 1e-5, "port: 180 ms");
	checkEqual(portPoints(0.250F, 1.F), -5.5F, "port: 250 ms");
	checkEqual(portPoints(0.010F, 0.F),
			   portPoints(0.010F, 1.F),
			   "port: a non-positive scale means 1");

	checkEqual(
	  wife3MaxPoints, wife3(0.F, 1.F), "max points equal the engine's");
	checkEqual(
	  wife3MissPoints, wife3_miss_weight, "miss points equal the engine's");

	float previousPort = 3.F;
	float previousEngine = 3.F;
	for (int ms = 0; ms <= 250; ++ms) {
		const auto offset = static_cast<float>(ms) / 1000.F;
		check(portPoints(offset, 1.F) == portPoints(-offset, 1.F),
			  "port: symmetric at " + std::to_string(ms) + " ms");
		check(enginePoints(offset, 1.F) == enginePoints(-offset, 1.F),
			  "engine: symmetric at " + std::to_string(ms) + " ms");
		check(portPoints(offset, 1.F) <= previousPort + 1e-6F,
			  "port: not rising at " + std::to_string(ms) + " ms");
		check(enginePoints(offset, 1.F) <= previousEngine + 1e-6F,
			  "engine: not rising at " + std::to_string(ms) + " ms");
		previousPort = portPoints(offset, 1.F);
		previousEngine = enginePoints(offset, 1.F);
	}

	// The engine's function and the port agree on a dense grid that includes
	// both signs and the three breakpoints. The engine calls an unqualified exp
	// on a float (RageUtil.h:116): libstdc++ runs it in double, as the port
	// does, while libc++ and MSVC run it in float. The agreement is therefore
	// exact with libstdc++ and within one float unit in the last place
	// elsewhere.
	const auto samePoints = [](float a, float b) {
#ifdef __GLIBCXX__
		return std::memcmp(&a, &b, sizeof a) == 0;
#else
		return a == b || std::nextafter(a, b) == b;
#endif
	};
	int disagreements = 0;
	for (int k = -40000; k <= 40000; ++k) {
		const auto offset = static_cast<float>(k) * 1e-5F;
		const auto a = enginePoints(offset, 1.F);
		const auto b = portPoints(offset, 1.F);
		if (!samePoints(a, b)) {
			if (++disagreements <= 3) {
				std::printf(
				  "FAIL: points differ at %.9g s: engine %.9g port %.9g\n",
				  static_cast<double>(offset),
				  static_cast<double>(a),
				  static_cast<double>(b));
			}
		}
	}
	for (const float edge : { 0.005F, 0.065F, 0.180F }) {
		float value = edge;
		for (int step = 0; step < 6; ++step) {
			value = std::nextafter(value, 1.F);
			const auto a = enginePoints(value, 1.F);
			const auto b = portPoints(value, 1.F);
			if (!samePoints(a, b)) {
				++disagreements;
			}
		}
		value = edge;
		for (int step = 0; step < 6; ++step) {
			value = std::nextafter(value, -1.F);
			const auto a = enginePoints(value, 1.F);
			const auto b = portPoints(value, 1.F);
			if (!samePoints(a, b)) {
				++disagreements;
			}
		}
	}
	failures += disagreements > 0 ? 1 : 0;
}

// ---- Which plays count ------------------------------------------------------

struct CountedCase
{
	double groupRate;
	double rate;
	double judgeScale;
	double wife;
	const char* key;
	bool counted;
};

void
testCountedPlays()
{
	// Cases sit on both sides of each tolerance, including 0.995, whose
	// distance from 1 in double precision is just over 0.005.
	const CountedCase cases[] = {
		{ 1.0, 1.0, 1.0, 0.98, "k", true },
		{ 1.0, 1.0, 0.0, 0.98, "k", true },
		{ 1.0, 1.0, 0.84, 0.98, "k", true },
		{ 1.0, 1.0, 0.66, 0.98, "k", true },
		{ 1.0, 1.0, 0.50, 0.98, "k", true },
		{ 1.0, 1.0, 0.33, 0.98, "k", true },
		{ 1.0, 1.0, 0.20, 0.98, "k", true },
		{ 1.0, 1.0, 0.75, 0.98, "k", true },
		{ 1.0, 1.0, 0.9949, 0.98, "k", true },
		{ 1.0, 1.0, 0.995, 0.98, "k", true },
		{ 1.0, 1.0, 1.004, 0.98, "k", true },
		{ 1.0, 1.0, 1.0049, 0.98, "k", true },
		{ 1.0, 1.0, 1.006, 0.98, "k", true },
		{ 1.0, 1.0, inf, 0.98, "k", true },
		{ 1.0, 1.0, qNaN, 0.98, "k", true },
		{ 0.995, 1.0, 1.0, 0.98, "k", false },
		{ 0.994, 0.994, 1.0, 0.98, "k", false },
		{ 1.0, 0.9951, 1.0, 0.98, "k", true },
		{ 1.0, 1.003, 1.0, 0.98, "k", true },
		{ 1.0, 1.0051, 1.0, 0.98, "k", false },
		{ 1.0, 1.2, 1.0, 0.98, "k", false },
		{ 1.0, qNaN, 1.0, 0.98, "k", false },
		{ 1.002, 1.003, 1.0, 0.98, "k", true },
		{ 1.0049, 1.0049, 1.0, 0.98, "k", true },
		{ 1.006, 1.006, 1.0, 0.98, "k", false },
		{ 1.1, 1.0, 1.0, 0.98, "k", false },
		{ qNaN, qNaN, 1.0, 0.98, "k", false },
		{ 1.0, 1.0, 1.0, -0.5, "k", true },
		{ 1.0, 1.0, 1.0, 0.0, "k", true },
		{ 1.0, 1.0, 1.0, inf, "k", false },
		{ 1.0, 1.0, 1.0, qNaN, "k", false },
		{ 1.0, 1.0, 1.0, 0.98, "", false },
	};
	int index = 0;
	for (const auto& c : cases) {
		PlayFacts facts;
		facts.scoreKey = c.key;
		facts.groupRate = c.groupRate;
		facts.rate = c.rate;
		facts.judgeScale = c.judgeScale;
		facts.wifeScore = c.wife;
		checkEqual(isCountedPlay(facts),
				   c.counted,
				   "counted play, case " + std::to_string(index));
		++index;
	}
}

void
testHands()
{
	checkEqual(handsForChart("both").size(), std::size_t{ 2 }, "both: count");
	checkEqual(std::string(handsForChart("both")[0]), "left", "both: first");
	checkEqual(std::string(handsForChart("both")[1]), "right", "both: second");
	checkEqual(handsForChart("right").size(), std::size_t{ 1 }, "right: count");
	checkEqual(std::string(handsForChart("right")[0]), "right", "right: hand");
	checkEqual(handsForChart("left").size(), std::size_t{ 1 }, "left: count");
	checkEqual(std::string(handsForChart("left")[0]), "left", "left: hand");
	checkEqual(std::string(handsForChart("")[0]), "left", "unknown: hand");
	checkEqual(std::string(handsForChart("weird")[0]), "left", "weird: hand");
}

// ---- Small plays ------------------------------------------------------------

ReplayEvent
press(int col, double music, int row, double offset)
{
	return { col, true, music, row, offset };
}

ReplayEvent
release(int col, double music, int row, double offset)
{
	return { col, false, music, row, offset };
}

PlayFacts
facts(const std::string& key,
	  double wife,
	  const std::string& grade,
	  int judgedTaps)
{
	PlayFacts f;
	f.scoreKey = key;
	f.chartKey = "Xchart";
	f.dateTime = "2026-01-02 03:04:05";
	f.wifeScore = wife;
	f.grade = grade;
	f.judgedTaps = judgedTaps;
	return f;
}

// A left-hand chart of four notes, two per half, and four saves of it: one
// with a replay, one the judge scale rejects, one with no replay, one the
// rate rejects.
void
testReplayAndMetrics(const PointsFn& points, const std::string& label)
{
	const auto chart = makeChart(
	  "trill",
	  "left",
	  120,
	  4,
	  { section(1, 0, 24), section(2, 24, 48) },
	  { note(1, 0, 1), note(0, 12, 1), note(0, 24, 2), note(1, 36, 2) });

	// Row 0, column 1: the release is ignored, the first press claims the note
	// at 2 ms (2 points) and the second press at 60 ms changes nothing.
	// Row 12, column 0: a hit at 50 ms (a combo break) that the song reaches
	// before the previous hit, so one order swap.
	// Row 24, column 0: a hit at 4 ms.
	// Row 36, column 1: a press at 200 ms is outside the window, so the note is
	// a miss.
	Replay replay;
	replay.events = { release(1, 0.990, 0, 0.001), press(1, 1.000, 0, 0.002),
					  press(1, 1.050, 0, 0.060),   press(0, 0.900, 12, 0.050),
					  press(0, 2.000, 24, 0.004),  press(1, 3.000, 36, 0.200) };

	auto okFacts = facts("S_ok", 0.9750, "Tier04", 4);
	okFacts.tensionFlagged = true;
	auto badJudge = facts("S_bad_judge", 0.9900, "Tier04", 0);
	badJudge.judgeScale = 0.75;
	auto noReplay = facts("S_noreplay", 0.9880, "Tier03", 4);
	noReplay.judgeScale = 0;
	auto fastRate = facts("S_fast_rate", 0.99, "Tier03", 0);
	fastRate.groupRate = 1.1;
	fastRate.rate = 1.1;

	const auto okAttempts = evaluatePlay(okFacts, chart, replay, points);
	checkEqual(okAttempts.size(), std::size_t{ 1 }, label + " S_ok count");
	if (!okAttempts.empty()) {
		const auto& a = okAttempts[0];
		check(a.hasReplay && a.tensionFlagged, label + " S_ok flags");
		checkEqual(a.orderSwaps, 1, label + " S_ok order swaps");
		checkEqual(a.columns[0].hits, 2, label + " S_ok col 0 hits");
		checkEqual(a.columns[0].cbCount, 1, label + " S_ok col 0 cb");
		checkNear(
		  a.columns[0].cbShare, 50.0, 1e-6, label + " S_ok col 0 share");
		checkEqual(a.columns[1].hits, 1, label + " S_ok col 1 hits");
		checkEqual(a.columns[1].misses, 1, label + " S_ok col 1 misses");
		checkEqual(a.columns[1].cbCount, 1, label + " S_ok col 1 cb");
		checkNear(a.maxFingerCbShare, 50.0, 1e-6, label + " S_ok max cb share");
		checkEqual(a.xmlWife, 97.5, label + " S_ok saved accuracy");
		checkBits(a.completion, 1.0, label + " S_ok completion");
		checkEqual(a.pillarId, std::string("trill"), label + " S_ok pillar");
		checkEqual(a.bpm, 120, label + " S_ok bpm");
	}

	check(!evaluatePlay(badJudge, chart, replay, points).empty(),
		  label + " a 1.0x play with judge scale 0.75 counts");
	check(evaluatePlay(fastRate, chart, replay, points).empty(),
		  label + " a rate of 1.1 does not count");

	const auto fallback = evaluatePlay(noReplay, chart, std::nullopt, points);
	checkEqual(fallback.size(), std::size_t{ 1 }, label + " fallback count");
	if (!fallback.empty()) {
		const auto& a = fallback[0];
		check(!a.hasReplay, label + " fallback has no replay");
		checkNear(a.half1.wifePercent, 98.8, 1e-6, label + " fallback half 1");
		checkNear(a.half2.wifePercent, 98.8, 1e-6, label + " fallback half 2");
		checkNear(a.overallWife, 98.8, 1e-6, label + " fallback overall");
		checkEqual(a.half1.totalNotes, 2, label + " fallback half 1 notes");
		checkEqual(a.half2.totalNotes, 2, label + " fallback half 2 notes");
		checkEqual(a.half1.hits, 0, label + " fallback half 1 hits");
		checkBits(a.completion, 1.0, label + " fallback completion");
		checkEqual(a.columns[3].col, 3, label + " fallback column index");
	}
}

// A chart for both hands gives a left and a right attempt; each measures only
// its own columns.
void
testHandoffBothHands(const PointsFn& points, const std::string& label)
{
	const auto chart = makeChart(
	  "handoff",
	  "both",
	  140,
	  4,
	  {},
	  { note(0, 0, 1), note(1, 12, 2), note(2, 24, 1), note(3, 36, 2) });
	Replay replay;
	replay.events = { press(0, 1.000, 0, 0.001),
					  press(1, 1.100, 12, 0.002),
					  press(2, 1.200, 24, 0.003) };
	const auto attempts =
	  evaluatePlay(facts("S_ho", 0.98, "Tier03", 4), chart, replay, points);
	checkEqual(attempts.size(), std::size_t{ 2 }, label + " hand count");
	if (attempts.size() != 2) {
		return;
	}
	const auto& left = attempts[0];
	const auto& right = attempts[1];
	checkEqual(left.hand, std::string("left"), label + " first hand");
	checkEqual(right.hand, std::string("right"), label + " second hand");
	checkNear(left.overallWife, 100.0, 1e-6, label + " left overall");
	checkEqual(left.columns[0].hits, 1, label + " left col 0 hits");
	checkEqual(left.columns[1].hits, 1, label + " left col 1 hits");
	checkEqual(left.columns[2].hits, 0, label + " left col 2 hits");
	// One hit (+2) and one miss (-5.5) over a best of 4: -3.5 / 4 * 100.
	checkNear(right.overallWife, -87.5, 1e-6, label + " right overall");
	checkEqual(right.columns[2].hits, 1, label + " right col 2 hits");
	checkEqual(right.columns[3].misses, 1, label + " right col 3 misses");
}

// A non-finite offset is not a hit: its note is a miss, and no measured field
// is NaN. Saves without a usable replay keep the saved accuracy.
void
testNonFiniteOffsetAndNoReplay(const PointsFn& points, const std::string& label)
{
	const auto chart =
	  makeChart("trill", "left", 120, 2, {}, { note(0, 0, 1), note(1, 12, 2) });
	Replay replay;
	replay.events = { press(0, 1.000, 0, qNaN), press(1, 1.100, 12, 0.002) };
	const auto attempts =
	  evaluatePlay(facts("S_nan", 0.985, "Tier03", 2), chart, replay, points);
	checkEqual(attempts.size(), std::size_t{ 1 }, label + " nan count");
	if (!attempts.empty()) {
		const auto& a = attempts[0];
		check(a.hasReplay, label + " nan has replay");
		checkEqual(a.columns[0].hits, 0, label + " nan col 0 hits");
		checkEqual(a.columns[0].misses, 1, label + " nan col 0 misses");
		checkEqual(a.columns[1].hits, 1, label + " nan col 1 hits");
		check(!std::isnan(a.overallWife) && !std::isnan(a.columns[0].meanMs) &&
				!std::isnan(a.fingerSpreadGapMs),
			  label + " nan does not leak");
	}
	const auto missing = evaluatePlay(
	  facts("S_gone", 0.985, "Tier03", 2), chart, std::nullopt, points);
	checkEqual(missing.size(), std::size_t{ 1 }, label + " missing count");
	if (!missing.empty()) {
		check(!missing[0].hasReplay, label + " missing has no replay");
		checkNear(
		  missing[0].overallWife, 98.5, 1e-9, label + " missing accuracy");
	}
}

// An order swap is a hit on another column and a later row whose song time is
// equal to or before the previous hit's. The same column twice in a row is
// never a swap, whatever the times.
void
testOrderSwapRule(const PointsFn& points, const std::string& label)
{
	const auto chart = makeChart("double",
								 "left",
								 110,
								 6,
								 {},
								 { note(0, 0, 1),
								   note(0, 12, 1),
								   note(1, 24, 1),
								   note(1, 36, 1),
								   note(0, 48, 1),
								   note(1, 60, 1) });
	Replay replay;
	replay.events = { press(0, 1.0, 0, 0.001),	press(0, 1.0, 12, 0.001),
					  press(1, 1.0, 24, 0.001), press(1, 0.9, 36, 0.001),
					  press(0, 0.9, 48, 0.001), press(1, 1.5, 60, 0.001) };
	const auto a = evaluateHandAttempt(
	  facts("S_swap", 0.9, "Tier03", 6), chart, "left", replay, points);
	checkEqual(a.orderSwaps, 2, label + " order swaps");
	checkEqual(a.columns[0].hits, 3, label + " order swap case hits");
}

// The right hand of a chart whose notes sit on the left columns has nothing to
// measure: the replay is ignored and the saved accuracy stands.
void
testHandWithoutNotes(const PointsFn& points, const std::string& label)
{
	const auto chart = inlineCharts()[4];
	Replay replay;
	replay.events = { press(0, 1.0, 0, 0.001) };
	const auto a = evaluateHandAttempt(
	  facts("S_none", 0.9, "Tier03", 0), chart, "right", replay, points);
	check(!a.hasReplay, label + " no notes: no replay");
	checkNear(a.overallWife, 90.0, 1e-9, label + " no notes: accuracy");
	checkEqual(a.half1.totalNotes, 0, label + " no notes: half 1");
	checkEqual(a.half2.totalNotes, 0, label + " no notes: half 2");
	checkBits(a.completion, 1.0, label + " no notes: completion");

	const auto failed = evaluateHandAttempt(
	  facts("S_none", 0.9, "FaIlEd", 0), chart, "right", replay, points);
	checkBits(failed.completion, 0.0, label + " no notes: failed completion");
	const auto judged = evaluateHandAttempt(
	  facts("S_none", 0.9, "Failed", 3), chart, "right", replay, points);
	checkBits(judged.completion, 0.75, label + " judged taps beat the grade");
	const auto over = evaluateHandAttempt(
	  facts("S_none", 0.9, "Failed", 9), chart, "right", replay, points);
	checkBits(over.completion, 1.0, label + " completion is capped at 1");
}

// A default chart has no layout. The attempt carries the saved accuracy and
// the completion, and no replay is measured.
void
testChartWithoutLayout(const PointsFn& points, const std::string& label)
{
	const Benchmark::Chart chart;
	check(chart.layout == nullptr, label + " default chart has no layout");
	Replay replay;
	replay.events = { press(0, 1.0, 0, 0.001) };
	for (const auto* hand : { "left", "right" }) {
		const auto a = evaluateHandAttempt(
		  facts("S_nolayout", 0.9, "Tier03", 0), chart, hand, replay, points);
		check(!a.hasReplay, label + " no layout: no replay");
		checkNear(a.overallWife, 90.0, 1e-9, label + " no layout: accuracy");
		checkEqual(a.half1.totalNotes, 0, label + " no layout: half 1 notes");
		checkEqual(a.half2.totalNotes, 0, label + " no layout: half 2 notes");
		checkBits(a.completion, 1.0, label + " no layout: completion");
	}
	checkEqual(
	  evaluatePlay(
		facts("S_nolayout", 0.9, "Tier03", 0), chart, std::nullopt, points)
		.size(),
	  std::size_t{ 1 },
	  label + " no layout: one attempt");
}

// ---- Generated plays --------------------------------------------------------

struct CaseFacts
{
	const char* scoreKey;
	double wife;
	int valid;
	const char* grade;
	int judgedTaps;
	int tension;
};

struct GeneratedCase
{
	int chart;
	CaseFacts facts;
	bool hasReplay;
	std::vector<ReplayEvent> events;
	std::vector<ReplayMiss> misses;
	std::vector<WantHand> want;
};

// Expected numbers come from an independent implementation of the same rules
// run on these inputs: replays with releases, presses outside the window,
// duplicates, off-chart rows, columns out of range, non-finite values, listed
// misses, notes of unresolved half, and chords.
// clang-format off
const std::vector<GeneratedCase>&
generatedCases()
{
	static const std::vector<GeneratedCase> cases = {
		// generated: no sections, notes of unresolved half
		{
		  1,
		  { "D1_0", 0.8847260761073128, 1, "failed", 3, 0 },
		  true,
		  {
			{ 0, false, 0.99, 0, 0.001 },
			{ 0, false, 1.11, 12, 0.001 },
			{ 0, true, 0.82, 12, 0.639712 },
			{ 0, true, 1.12, 12, 0.026542 },
			{ 0, true, 1.62, 12, 0.073627 },
			{ 1, true, 0.94, 24, 0.420403 },
			{ 1, true, 1.24, 24, 0.020932 },
			{ 1, true, 1.74, 24, -0.059811 },
			{ 1, true, 1.36, 36, 0.13699 },
			{ 0, true, 1.48, 48, 0.02503 },
			{ 1, false, 1.59, 60, 0.001 },
			{ 1, true, 1.3, 60, 0.263935 },
			{ 2, true, 1.6, 61, 0.002 },
			{ 1, true, 1.6, 60, -0.045 },
			{ 4, true, 2, 0, 0.01 },
			{ -1, true, 2, 0, 0.01 },
			{ 0, true, qNaN, 0, 0.001 },
			{ 1, true, 1, 12, inf },
			{ 2, true, inf, 24, 0.002 },
		  },
		  { { 0, 0 }, { 7, 0 }, { 0, 99999 } },
		  {
			{ "left", true, 0.5, -11.994222799936932,
			  6, 5, -11.994222799936932, 0, 0, 0,
			  { { 2, 1, 25.786, 0.7559999999999985, 1, 33.33333333333333 }, { 3, 0, 37.64066666666667, 75.23064393952477, 1, 33.33333333333333 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  74.47464393952477, 33.33333333333333, 0 },
		  },
		},
		// generated: sections give the half of notes the layout leaves open
		{
		  0,
		  { "D0_0", 0.9599709150113376, 1, "", 3, 0 },
		  true,
		  {
			{ 0, true, 0.7, 0, 0.680476 },
			{ 0, true, 1, 0, 0.023808 },
			{ 1, true, 1.12, 12, 0.020023 },
			{ 0, true, 0.94, 24, 0.473081 },
			{ 0, true, 1.24, 24, -0.01733 },
			{ 1, true, 1.36, 36, 0.003277 },
			{ 0, true, 1.48, 48, -0.006391 },
		  },
		  {},
		  {
			{ "left", true, 0.375, -40.857478231191635,
			  6, 3, -87.55400975545248, 2, 2, 99.23211634159088,
			  { { 3, 1, 0.02899999999999932, 17.3972423293655, 1, 25 }, { 2, 2, 11.65, 8.373, 2, 50 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  9.024242329365501, 50, 0 },
		  },
		},
		{
		  0,
		  { "D0_1", 0.856155182218767, 1, "Failed", 8, 0 },
		  true,
		  {
			{ 0, true, 1, 0, -0.025297 },
			{ 1, true, 0.998, 12, 0.017167 },
			{ 1, true, 1.498, 12, -0.004754 },
			{ 0, true, 0.94, 24, 0.221427 },
			{ 0, true, 1.24, 24, -0.024753 },
			{ 0, true, 1.74, 24, -0.050179 },
			{ 0, true, 1.48, 48, -0.019321 },
			{ 1, true, 1.6, 60, 0.002898 },
			{ 0, true, 1.72, 72, 0.18 },
			{ 1, true, 1.84, 84, -0.091977 },
			{ 1, true, 2.34, 84, 0.046148 },
		  },
		  {},
		  {
			{ "left", true, 1, -14.724460244178772,
			  6, 5, -52.694910764694214, 2, 2, 99.18689131736755,
			  { { 4, 0, 27.65725, 87.98615849772906, 1, 25 }, { 3, 1, -23.97066666666667, 48.43928928967568, 2, 50 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  39.54686920805339, 50, 1 },
		  },
		},
		// generated: rows with two notes of the hand
		{
		  2,
		  { "D2_0", 0.9237875854297151, 1, "Tier01", 3, 0 },
		  true,
		  {
			{ 0, false, 0.99, 0, 0.001 },
			{ 0, true, 0.7, 0, 0.493058 },
			{ 0, true, 1, 0, -0.045 },
			{ 0, true, 1.5, 0, 0.068542 },
			{ 1, false, 0.99, 0, 0.001 },
			{ 1, true, 0.7, 0, 0.423555 },
			{ 1, true, 1, 0, -0.067296 },
			{ 0, false, 1.11, 12, 0.001 },
			{ 0, true, 0.82, 12, 0.470255 },
			{ 0, true, 1.12, 12, 0.011778 },
			{ 1, false, 1.23, 24, 0.001 },
			{ 1, true, 0.94, 24, 0.429717 },
			{ 1, true, 1.24, 24, 0.045 },
			{ 1, true, 1.74, 24, -0.09019 },
			{ 0, true, 1.238, 36, -0.017207 },
			{ 1, true, 1.36, 36, 0.145559 },
			{ 1, false, 1.348, 48, 0.001 },
			{ 1, true, 1.058, 48, 0.468547 },
			{ 1, true, 1.358, 48, -0.057865 },
			{ 1, true, 1.858, 48, 0.061097 },
			{ 0, true, 1.056, 60, 0.441014 },
			{ 0, true, 1.356, 60, 0.045 },
			{ 0, false, 1.344, 72, 0.001 },
			{ 1, true, 1.84, 84, -0.016619 },
			{ 1, true, 2.34, 84, 0.042985 },
		  },
		  {},
		  {
			{ "left", true, 0.3, 9.673248454928398,
			  5, 5, 70.31497582793236, 5, 4, -50.96847891807557,
			  { { 4, 1, -1.3572500000000005, 33.45681403970647, 1, 20 }, { 5, 0, 9.755799999999999, 78.60005765239616, 3, 60 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  45.14324361268969, 60, 1 },
		  },
		},
		{
		  2,
		  { "D2_1", 0.8585070074571578, 1, "FAILED", 15, 0 },
		  true,
		  {
			{ 0, true, 1, 0, -0.008509 },
			{ 1, true, 1, 0, 0.004218 },
			{ 0, true, 0.998, 12, 0.18 },
			{ 1, true, 1.24, 24, -0.027543 },
			{ 1, true, 1.36, 36, 0.133995 },
			{ 1, true, 1.358, 48, 0.01243 },
			{ 0, true, 1.056, 60, 0.224442 },
			{ 0, true, 1.356, 60, 0.073742 },
			{ 0, false, 1.344, 72, 0.001 },
			{ 0, true, 1.354, 72, -0.012679 },
			{ 0, true, 1.854, 72, -0.097074 },
			{ 1, true, 1.84, 84, -0.039886 },
		  },
		  { { 0, 36 } },
		  {
			{ "left", true, 1, -14.988261014223097,
			  5, 4, -50.40100932121276, 5, 5, 20.42448729276657,
			  { { 4, 1, 58.1385, 78.3433180893559, 3, 60 }, { 5, 0, 16.6428, 61.79247904850558, 1, 20 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  16.550839040850327, 60, 1 },
		  },
		},
		// generated: a chart for both hands, with a right-hand hit group that
		// the left hand must not see
		{
		  3,
		  { "D3_0", 0.943948480932731, 0, "Tier01", 0, 0 },
		  true,
		  {
			{ 0, true, 1, 0, 0.05508 },
			{ 1, true, 0.82, 12, 0.364197 },
			{ 1, true, 1.12, 12, -0.118031 },
			{ 2, true, 1.12, 12, 0.002536 },
			{ 3, true, 1.118, 24, 0.021283 },
			{ 3, true, 1.618, 24, -0.065233 },
			{ 0, true, 1.36, 36, 0.015728 },
			{ 1, true, 1.48, 48, -0.039919 },
			{ 2, false, 1.59, 60, 0.001 },
			{ 2, true, 1.6, 60, 0.010767 },
			{ 3, true, 1.6, 60, -0.025853 },
			{ 3, true, 1.72, 72, -0.02537 },
			{ 2, true, 1.84, 84, 0.027018 },
			{ 1, true, 1.96, 96, 0.029743 },
			{ 1, true, 2.46, 96, -0.025985 },
		  },
		  {},
		  {
			{ "left", true, 0.8333333333333334, -11.717552940050762,
			  3, 3, 6.4386725425720215, 3, 2, -29.873778422673542,
			  { { 2, 1, 35.403999999999996, 19.676, 2, 66.66666666666666 }, { 3, 0, -42.73566666666667, 60.361350643897595, 1, 33.33333333333333 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  40.68535064389759, 66.66666666666666, 0 },
			{ "right", true, 1, 99.10936256249747,
			  2, 2, 99.6770977973938, 4, 4, 98.82549494504929,
			  { { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 }, { 3, 0, 13.440333333333333, 10.171925885604074, 0, 0 }, { 3, 0, -9.98, 22.10715870481777, 0, 0 } },
			  11.935232819213697, 0, 1 },
		  },
		},
		{
		  3,
		  { "D3_1", 0.9233225815820936, 1, "failed", 17, 0 },
		  true,
		  {
			{ 0, true, 1, 0, 0.007877 },
			{ 1, true, 1.12, 12, 0.000593 },
			{ 2, true, 1.12, 12, 0.18 },
			{ 3, true, 1.24, 24, 0.180001 },
			{ 0, true, 1.36, 36, -0.004113 },
			{ 1, true, 1.48, 48, 0.005 },
			{ 3, true, 1.6, 60, 0.056167 },
			{ 3, true, 1.72, 72, 0.001606 },
			{ 2, true, 1.84, 84, -0.009188 },
			{ 0, true, 2.08, 108, 0.084402 },
		  },
		  {},
		  {
			{ "left", true, 1, 13.094441592693329,
			  3, 3, 99.98757839202881, 3, 2, -73.79869520664215,
			  { { 3, 0, 29.388666666666666, 39.20705853400493, 1, 33.33333333333333 }, { 2, 1, 2.7965, 2.2035, 1, 33.33333333333333 }, { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 } },
			  37.00355853400493, 33.33333333333333, 0 },
			{ "right", true, 1, -97.21037298440933,
			  2, 1, -275, 4, 3, -8.315559476613998,
			  { { 0, 0, 0, 0, 0, 0 }, { 0, 0, 0, 0, 0, 0 }, { 2, 1, 85.406, 94.59400000000001, 2, 66.66666666666666 }, { 2, 1, 28.8865, 27.2805, 2, 66.66666666666666 } },
			  67.3135, 66.66666666666666, 0 },
		  },
		},
	};
	return cases;
}
// clang-format on

void
testGeneratedCases(const PointsFn& points, const std::string& label)
{
	const auto charts = inlineCharts();
	int index = 0;
	for (const auto& c : generatedCases()) {
		const auto at = label + " generated " + c.facts.scoreKey;
		const auto& chart = charts[static_cast<std::size_t>(c.chart)];
		PlayFacts f = facts(
		  c.facts.scoreKey, c.facts.wife, c.facts.grade, c.facts.judgedTaps);
		f.valid = c.facts.valid != 0;
		f.tensionFlagged = c.facts.tension != 0;
		std::optional<Replay> replay;
		if (c.hasReplay) {
			replay = Replay{ c.events, c.misses };
		}
		const auto attempts = evaluatePlay(f, chart, replay, points);
		checkEqual(attempts.size(), c.want.size(), at + " attempt count");
		for (std::size_t k = 0; k < attempts.size() && k < c.want.size(); ++k) {
			checkHand(attempts[k], c.want[k], at + " " + c.want[k].hand);
			checkBits(attempts[k].xmlWife, c.facts.wife * 100.0, at + " saved");
			checkEqual(
			  attempts[k].etternaValid, c.facts.valid != 0, at + " valid");
		}
		++index;
	}
	checkEqual(index, 7, label + " generated case count");
}

// ---- Real catalog charts ----------------------------------------------------

const Benchmark::Chart&
catalogChart(const std::vector<Benchmark::Chart>& catalog,
			 std::string_view pillar,
			 std::string_view hand,
			 int bpm)
{
	for (const auto& chart : catalog) {
		if (chart.pillarId == pillar && chart.hand == hand &&
			chart.bpm == bpm) {
			return chart;
		}
	}
	std::printf("FAIL: no catalog chart %s %s %d\n",
				std::string(pillar).c_str(),
				std::string(hand).c_str(),
				bpm);
	++failures;
	return catalog.front();
}

// The seven-key chart of the family with this pillar, hand and center-key hand
// (empty for a family that names none), at 60 BPM.
const Benchmark::Chart&
sevenKeyChart(const std::vector<Benchmark::Chart>& catalog,
			  std::string_view pillar,
			  std::string_view hand,
			  std::string_view centerKeyHand)
{
	for (const auto& chart : catalog) {
		if (chart.keyMode == Benchmark::sevenKeyModeId &&
			chart.pillarId == pillar && chart.hand == hand &&
			chart.centerKeyHand == centerKeyHand && chart.bpm == 60) {
			return chart;
		}
	}
	std::printf("FAIL: no seven-key chart %s %s [%s]\n",
				std::string(pillar).c_str(),
				std::string(hand).c_str(),
				std::string(centerKeyHand).c_str());
	++failures;
	return catalog.front();
}

// Every note of the chart pressed 1 ms late, in row order, except the notes of
// skipColumn (-1 skips none).
Replay
replayOfChart(const Benchmark::Chart& chart, int skipColumn)
{
	Replay replay;
	double seconds = 1.0;
	for (const auto& n : chart.layout->notes) {
		if (n.col != skipColumn) {
			replay.events.push_back(press(n.col, seconds, n.noteRow, 0.001));
		}
		seconds += 0.1;
	}
	return replay;
}

// How many notes of the chart sit on these columns.
int
notesOn(const Benchmark::Chart& chart, const std::vector<int>& columns)
{
	int count = 0;
	for (const auto& n : chart.layout->notes) {
		if (std::find(columns.begin(), columns.end(), n.col) != columns.end()) {
			++count;
		}
	}
	return count;
}

// How many notes of the chart on these columns sit in a section of this half,
// read from the chart's own sections.
int
notesOnInHalf(const Benchmark::Chart& chart,
			  const std::vector<int>& columns,
			  int half)
{
	int count = 0;
	for (const auto& n : chart.layout->notes) {
		if (std::find(columns.begin(), columns.end(), n.col) == columns.end()) {
			continue;
		}
		for (const auto& s : chart.layout->sections) {
			if (n.noteRow >= s.startNoteRow && n.noteRow < s.endNoteRow &&
				s.half == half) {
				++count;
				break;
			}
		}
	}
	return count;
}

// Bit-for-bit equality of everything an attempt measures.
bool
sameAttempt(const ScoreAttempt& a, const ScoreAttempt& b)
{
	const auto same = [](double x, double y) {
		return std::memcmp(&x, &y, sizeof x) == 0;
	};
	if (a.hand != b.hand || a.familyName != b.familyName ||
		a.hasReplay != b.hasReplay ||
		a.hasFingerMeasures != b.hasFingerMeasures ||
		!same(a.overallWife, b.overallWife) ||
		!same(a.completion, b.completion) ||
		!same(a.fingerSpreadGapMs, b.fingerSpreadGapMs) ||
		!same(a.maxFingerCbShare, b.maxFingerCbShare) ||
		a.orderSwaps != b.orderSwaps ||
		a.half1.totalNotes != b.half1.totalNotes ||
		a.half1.hits != b.half1.hits ||
		!same(a.half1.wifePercent, b.half1.wifePercent) ||
		a.half2.totalNotes != b.half2.totalNotes ||
		a.half2.hits != b.half2.hits ||
		!same(a.half2.wifePercent, b.half2.wifePercent) ||
		a.columns.size() != b.columns.size()) {
		return false;
	}
	for (std::size_t c = 0; c < a.columns.size(); ++c) {
		const auto& x = a.columns[c];
		const auto& y = b.columns[c];
		if (x.col != y.col || x.hits != y.hits || x.misses != y.misses ||
			x.cbCount != y.cbCount || !same(x.meanMs, y.meanMs) ||
			!same(x.sdMs, y.sdMs) || !same(x.cbShare, y.cbShare)) {
			return false;
		}
	}
	return true;
}

// A chart of a key mode the catalog does not know gives no attempts, whatever
// the replay holds. The same facts and replay shape give attempts for a
// four-key chart, so the empty result is the key mode's doing and not the
// facts'.
void
testUnknownKeyModeGivesNoAttempts(const PointsFn& points,
								  const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });

	const auto& trill = catalogChart(catalog, "trill", "left", 120);
	const auto& handoff = catalogChart(catalog, "handoff", "both", 120);
	const auto control = facts("S_control", 0.99, "Tier02", 8);
	check(
	  !evaluatePlay(control, trill, replayOfChart(trill, -1), points).empty(),
	  label + " a four-key play with a replay gives attempts");
	check(!evaluatePlay(control, trill, std::nullopt, points).empty(),
		  label + " a four-key play without a replay gives attempts");
	checkEqual(
	  evaluatePlay(control, handoff, replayOfChart(handoff, -1), points).size(),
	  std::size_t{ 2 } * Training::tracks.size(),
	  label + " a four-key play of both hands gives three tracks per hand");

	for (const char* unknown : { "9k", "", "4K", "7k " }) {
		auto relabeled = trill;
		relabeled.keyMode = unknown;
		const auto what = label + " key mode [" + unknown + "]";
		check(evaluatePlay(control, relabeled, replayOfChart(trill, -1), points)
				.empty(),
			  what + " gives no attempts with a replay");
		check(evaluatePlay(control, relabeled, std::nullopt, points).empty(),
			  what + " gives no attempts without a replay");
		check(handColumns(relabeled, "left", "left").empty(),
			  what + " has no hand columns");

		const auto attempt = evaluateHandAttempt(
		  control, relabeled, "left", replayOfChart(trill, -1), points);
		check(attempt.columns.empty(), what + " has no column entries");
		check(!attempt.hasFingerMeasures, what + " has no finger measures");
		check(!attempt.hasReplay, what + " measures no notes");
	}
}

// The columns each hand plays: four-key is fixed, seven-key gives the center
// column to the hand centerKeyOwner() names.
void
testHandColumns()
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	const auto& trill = catalogChart(catalog, "trill", "left", 120);
	const auto& both = sevenKeyChart(catalog, "twohandbracket7k", "both", "");
	const auto& leftOwns = sevenKeyChart(catalog, "bracket7k", "left", "left");
	const auto& rightOwns =
	  sevenKeyChart(catalog, "bracket7k", "left", "right");
	using Columns = std::vector<int>;

	for (const char* setting : { "left", "right", "", "junk" }) {
		const std::string at = std::string("[") + setting + "] ";
		check(handColumns(trill, "left", setting) == Columns{ 0, 1 },
			  at + "four-key left columns");
		check(handColumns(trill, "right", setting) == Columns{ 2, 3 },
			  at + "four-key right columns");
		check(handColumns(trill, "both", setting) == Columns{ 0, 1 },
			  at + "an unknown hand plays the left columns");
		check(handColumns(leftOwns, "left", setting) == Columns{ 0, 1, 2, 3 },
			  at + "the family that names left gives the center column left");
		check(handColumns(leftOwns, "right", setting) == Columns{ 4, 5, 6 },
			  at + "the family that names left keeps it from the right hand");
		check(handColumns(rightOwns, "left", setting) == Columns{ 0, 1, 2 },
			  at + "the family that names right keeps it from the left hand");
		check(handColumns(rightOwns, "right", setting) == Columns{ 3, 4, 5, 6 },
			  at + "the family that names right gives the center column right");
	}
	check(handColumns(both, "left", "left") == Columns{ 0, 1, 2, 3 },
		  "both-hands family, setting left: left columns");
	check(handColumns(both, "right", "left") == Columns{ 4, 5, 6 },
		  "both-hands family, setting left: right columns");
	check(handColumns(both, "left", "right") == Columns{ 0, 1, 2 },
		  "both-hands family, setting right: left columns");
	check(handColumns(both, "right", "right") == Columns{ 3, 4, 5, 6 },
		  "both-hands family, setting right: right columns");
	for (const char* wrong : { "", "LEFT", "Right", " right", "middle" }) {
		check(handColumns(both, "left", wrong) ==
				handColumns(both, "left", defaultCenterKeyHand),
			  std::string("a wrong setting [") + wrong +
				"] reads as the default for the left hand");
		check(handColumns(both, "right", wrong) ==
				handColumns(both, "right", defaultCenterKeyHand),
			  std::string("a wrong setting [") + wrong +
				"] reads as the default for the right hand");
	}

	checkEqual(centerKeyOwner(trill, "right"),
			   std::string("right"),
			   "a chart that names no hand follows the setting");
	checkEqual(centerKeyOwner(leftOwns, "right"),
			   std::string("left"),
			   "a chart that names left ignores the setting");
	checkEqual(centerKeyOwner(rightOwns, "left"),
			   std::string("right"),
			   "a chart that names right ignores the setting");
	checkEqual(centerKeyOwner(both, "nonsense"),
			   std::string(defaultCenterKeyHand),
			   "an unknown setting reads as the default");
}

// One hand of a seven-key chart, every note hit: the hand's accuracy and both
// halves count exactly the chart's notes, the columns are seven, the finger
// measures are not computed, and no attempt exists for the other hand. The
// family names the center key's hand, so the setting changes nothing.
void
testSevenKeySingleHand(const PointsFn& points, const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });

	struct Case
	{
		const char* hand;
		const char* centerKeyHand;
		const char* title;
		std::vector<int> columns;
	};
	const Case cases[] = {
		{ "left", "right", "Left Bracket 7K", { 0, 1, 2 } },
		{ "left", "left", "Left Bracket 7K Center", { 0, 1, 2, 3 } },
		{ "right", "left", "Right Bracket 7K", { 4, 5, 6 } },
		{ "right", "right", "Right Bracket 7K Center", { 3, 4, 5, 6 } },
	};
	for (const auto& c : cases) {
		const auto& chart =
		  sevenKeyChart(catalog, "bracket7k", c.hand, c.centerKeyHand);
		const auto play = facts("S_seven", 0.99, "Tier02", chart.totalNotes);
		const auto replay = replayOfChart(chart, -1);
		const auto wanted = notesOn(chart, c.columns);
		const auto wantedHalf1 = notesOnInHalf(chart, c.columns, 1);
		const auto wantedHalf2 = notesOnInHalf(chart, c.columns, 2);
		checkEqual(wanted,
				   chart.totalNotes,
				   label + " " + c.title + " every note is the hand's");
		checkEqual(wantedHalf1 + wantedHalf2,
				   wanted,
				   label + " " + c.title + " every note sits in a section");

		std::vector<ScoreAttempt> first;
		for (const char* setting : { "left", "right", "", "junk" }) {
			const auto at = label + " " + c.title + " [" + setting + "]";
			const auto attempts =
			  evaluatePlay(play, chart, replay, points, setting);
			checkEqual(attempts.size(),
					   Training::tracks.size(),
					   at + " attempts across tracks");
			if (attempts.size() != Training::tracks.size()) {
				continue;
			}
			const auto& a = attempts[0];
			checkEqual(a.hand, std::string(c.hand), at + " hand");
			checkEqual(a.familyName, std::string(c.title), at + " family");
			check(a.hasReplay, at + " hasReplay");
			checkEqual(a.half1.totalNotes + a.half2.totalNotes,
					   wanted,
					   at + " half totals count the chart's notes");
			checkEqual(a.half1.hits + a.half2.hits,
					   wanted,
					   at + " half hits count the chart's notes");
			check(wantedHalf1 > 0 && wantedHalf2 > 0,
				  at + " both halves have notes");
			checkEqual(a.half1.totalNotes,
					   wantedHalf1,
					   at + " half 1 counts the notes of its sections");
			checkEqual(a.half2.totalNotes,
					   wantedHalf2,
					   at + " half 2 counts the notes of its sections");
			checkEqual(a.half1.hits,
					   wantedHalf1,
					   at + " half 1 hits the notes of its sections");
			checkEqual(a.half2.hits,
					   wantedHalf2,
					   at + " half 2 hits the notes of its sections");
			checkBits(a.overallWife, 100.0, at + " overall accuracy");
			checkBits(a.half1.wifePercent, 100.0, at + " half 1 accuracy");
			checkBits(a.half2.wifePercent, 100.0, at + " half 2 accuracy");
			checkBits(a.completion, 1.0, at + " completion");
			checkEqual(a.columns.size(), std::size_t{ 7 }, at + " columns");
			for (std::size_t col = 0; col < a.columns.size(); ++col) {
				const auto owned =
				  std::find(c.columns.begin(),
							c.columns.end(),
							static_cast<int>(col)) != c.columns.end();
				checkEqual(a.columns[col].col,
						   static_cast<int>(col),
						   at + " column index");
				checkEqual(a.columns[col].hits,
						   owned ? notesOn(chart, { static_cast<int>(col) })
								 : 0,
						   at + " column hits");
				checkEqual(a.columns[col].misses, 0, at + " column misses");
			}
			check(!a.hasFingerMeasures, at + " finger measures flag");
			checkBits(a.fingerSpreadGapMs, 0.0, at + " spread gap");
			checkBits(a.maxFingerCbShare, 0.0, at + " max cb share");
			checkEqual(a.orderSwaps, 0, at + " order swaps");

			if (first.empty()) {
				first.push_back(a);
			} else {
				check(sameAttempt(first[0], a),
					  at + " measures like the first setting");
			}
		}

		const auto noReplay =
		  evaluatePlay(play, chart, std::nullopt, points, "left");
		checkEqual(
		  noReplay.size(), std::size_t{ 1 }, label + " no replay: attempts");
		if (noReplay.size() == 1) {
			const auto& a = noReplay[0];
			check(!a.hasReplay, label + " no replay: hasReplay");
			checkEqual(a.half1.totalNotes + a.half2.totalNotes,
					   wanted,
					   label + " no replay: half totals");
			checkEqual(a.columns.size(),
					   std::size_t{ 7 },
					   label + " no replay: columns");
			check(!a.hasFingerMeasures, label + " no replay: finger flag");
		}

		// A miss on a column the hand plays lowers its accuracy; the first
		// column of the hand is one of them.
		const auto missing = c.columns.front();
		const auto missed = evaluatePlay(
		  play, chart, replayOfChart(chart, missing), points, "left");
		if (missed.size() == Training::tracks.size()) {
			check(missed[0].overallWife < 100.0,
				  label + " " + c.title + " a missed column lowers accuracy");
			const auto& column =
			  missed[0].columns[static_cast<std::size_t>(missing)];
			checkEqual(column.misses,
					   notesOn(chart, { missing }),
					   label + " " + c.title + " misses are counted");
		}
	}
}

// Both hands at once: the center column's notes count for the hand the
// setting names and for the other hand not at all.
void
testSevenKeyBothHands(const PointsFn& points, const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	const auto& chart = sevenKeyChart(catalog, "twohandbracket7k", "both", "");
	const auto play = facts("S_both", 0.99, "Tier02", chart.totalNotes);
	const std::vector<int> leftBase = { 0, 1, 2 };
	const std::vector<int> rightBase = { 4, 5, 6 };
	const int center =
	  Benchmark::findKeyMode(Benchmark::sevenKeyModeId)->centerColumn;
	const auto centerNotes = notesOn(chart, { center });
	check(centerNotes > 0, label + " the chart plays the center column");

	for (const char* setting : { "left", "right" }) {
		const bool leftOwns = std::string(setting) == "left";
		const auto at = label + " both hands [" + setting + "]";
		auto leftColumns = leftBase;
		auto rightColumns = rightBase;
		(leftOwns ? leftColumns : rightColumns).push_back(center);
		const auto leftNotes = notesOn(chart, leftColumns);
		const auto rightNotes = notesOn(chart, rightColumns);
		checkEqual(leftNotes + rightNotes,
				   chart.totalNotes,
				   at + " the hands share every note once");

		const auto attempts =
		  evaluatePlay(play, chart, replayOfChart(chart, -1), points, setting);
		const std::size_t trackCount = Training::tracks.size();
		checkEqual(attempts.size(), std::size_t{ 2 } * trackCount, at + " attempts");
		if (attempts.size() != std::size_t{ 2 } * trackCount) {
			continue;
		}
		checkEqual(attempts[0].hand, std::string("left"), at + " first hand");
		checkEqual(
		  attempts[trackCount].hand, std::string("right"), at + " second hand");
		checkEqual(attempts[0].half1.totalNotes + attempts[0].half2.totalNotes,
				   leftNotes,
				   at + " left half totals");
		checkEqual(attempts[trackCount].half1.totalNotes +
					 attempts[trackCount].half2.totalNotes,
				   rightNotes,
				   at + " right half totals");
		for (const auto& a : attempts) {
			checkEqual(a.columns.size(), std::size_t{ 7 }, at + " columns");
			check(!a.hasFingerMeasures, at + " finger measures flag");
			checkBits(a.overallWife, 100.0, at + " perfect accuracy");
		}
		const auto& owner = leftOwns ? attempts[0] : attempts[trackCount];
		const auto& other = leftOwns ? attempts[trackCount] : attempts[0];
		checkEqual(owner.columns[3].hits,
				   centerNotes,
				   at + " the owner hits the center column");
		checkEqual(other.columns[3].hits + other.columns[3].misses,
				   0,
				   at + " the other hand has no center notes");

		const auto missed = evaluatePlay(
		  play, chart, replayOfChart(chart, center), points, setting);
		checkEqual(missed.size(),
				   std::size_t{ 2 } * trackCount,
				   at + " attempts, a miss");
		if (missed.size() != std::size_t{ 2 } * trackCount) {
			continue;
		}
		const auto& missedOwner = leftOwns ? missed[0] : missed[trackCount];
		const auto& missedOther = leftOwns ? missed[trackCount] : missed[0];
		check(missedOwner.overallWife < 100.0,
			  at + " a center miss lowers the owner's accuracy");
		checkEqual(missedOwner.columns[3].misses,
				   centerNotes,
				   at + " the center misses are the owner's");
		checkBits(
		  missedOther.overallWife, 100.0, at + " the other hand is untouched");
		checkEqual(missedOther.columns[3].misses,
				   0,
				   at + " the other hand has no center misses");
	}

	// A setting that is not exactly "left" or "right" reads as the default.
	const auto reference = evaluatePlay(play,
										chart,
										replayOfChart(chart, center),
										points,
										std::string(defaultCenterKeyHand));
	for (const char* wrong : { "", "LEFT", "Right", " right", "middle" }) {
		const auto got = evaluatePlay(
		  play, chart, replayOfChart(chart, center), points, wrong);
		checkEqual(got.size(), reference.size(), label + " wrong setting size");
		for (std::size_t i = 0; i < got.size() && i < reference.size(); ++i) {
			check(sameAttempt(got[i], reference[i]),
				  label + " the wrong setting [" + wrong +
					"] reads as the default");
		}
	}
	const auto differing = evaluatePlay(play,
										chart,
										replayOfChart(chart, center),
										points,
										std::string(centerKeyHandRight));
	check(differing.size() == std::size_t{ 2 } * Training::tracks.size() &&
			reference.size() == std::size_t{ 2 } * Training::tracks.size() &&
			!sameAttempt(differing[0], reference[0]),
		  label + " the other valid setting does change the result");
}

// A four-key attempt keeps its four column entries and its finger measures,
// and the center key hand has no effect on it.
void
testFourKeyIgnoresCenterKeyHand(const PointsFn& points,
								const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	for (const auto* chart :
		 { &catalogChart(catalog, "trill", "left", 120),
		   &catalogChart(catalog, "handoff", "both", 120) }) {
		const auto play = facts("S_four", 0.99, "Tier02", chart->totalNotes);
		const auto replay = replayOfChart(*chart, -1);
		const auto reference = evaluatePlay(play, *chart, replay, points);
		check(!reference.empty(), label + " four-key attempts");
		for (const char* setting : { "left", "right", "", "junk" }) {
			const auto got =
			  evaluatePlay(play, *chart, replay, points, setting);
			checkEqual(got.size(), reference.size(), label + " attempt count");
			for (std::size_t i = 0; i < got.size() && i < reference.size();
				 ++i) {
				check(sameAttempt(got[i], reference[i]),
					  label + " four-key setting [" + setting + "]");
				checkEqual(got[i].columns.size(),
						   std::size_t{ 4 },
						   label + " four column entries");
				check(got[i].hasFingerMeasures,
					  label + " four-key finger measures flag");
			}
		}
	}
}

// Every attempt carries the center-key hand of its chart's family: the value of
// a seven-key family played under that setting, and empty for the seven-key
// family of both hands and for every four-key family. The player's setting and
// a missing replay change nothing.
void
testAttemptsCarryTheCenterKeyHand(const PointsFn& points,
								  const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });

	struct Case
	{
		const char* pillar;
		const char* hand;
		const char* centerKeyHand;
	};
	const Case cases[] = {
		{ "bracket7k", "left", "right" },	{ "bracket7k", "left", "left" },
		{ "bracket7k", "right", "left" },	{ "bracket7k", "right", "right" },
		{ "twohandbracket7k", "both", "" },
	};
	for (const auto& c : cases) {
		const auto& chart =
		  sevenKeyChart(catalog, c.pillar, c.hand, c.centerKeyHand);
		const auto play = facts("S_ckh", 0.99, "Tier02", chart.totalNotes);
		for (const char* setting : { "left", "right" }) {
			const auto at = label + " " + c.pillar + " " + c.hand + " [" +
							c.centerKeyHand + "] setting " + setting;
			for (const auto& replay :
				 { std::optional<Replay>(replayOfChart(chart, -1)),
				   std::optional<Replay>() }) {
				const auto attempts =
				  evaluatePlay(play, chart, replay, points, setting);
				check(!attempts.empty(), at + " attempts");
				for (const auto& a : attempts) {
					checkEqual(a.centerKeyHand,
							   std::string(c.centerKeyHand),
							   at + " center-key hand");
					checkEqual(
					  a.pillarId, std::string(c.pillar), at + " pillar");
				}
			}
		}
	}

	int fourKeyCharts = 0;
	for (const auto& chart : catalog) {
		if (chart.keyMode != Benchmark::fourKeyModeId || chart.bpm != 60 ||
			!chart.layout) {
			continue;
		}
		++fourKeyCharts;
		const auto play = facts("S_ckh4", 0.99, "Tier02", chart.totalNotes);
		const auto attempts =
		  evaluatePlay(play, chart, replayOfChart(chart, -1), points, "left");
		check(!attempts.empty(), label + " four-key attempts " + chart.title);
		for (const auto& a : attempts) {
			checkEqual(a.centerKeyHand,
					   std::string(),
					   label + " four-key center-key hand " + chart.title);
		}
	}
	check(fourKeyCharts > 0, label + " four-key charts were checked");
}

// Every note hit 1 ms late, in order, then the same replay cut at the end of
// the first half.
void
testCatalogChart(const PointsFn& points, const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	const auto& chart = catalogChart(catalog, "trill", "left", 120);
	const auto& notes = chart.layout->notes;

	Replay full;
	Replay firstHalf;
	double seconds = 1.0;
	for (const auto& n : notes) {
		const auto e = press(n.col, seconds, n.noteRow, 0.001);
		full.events.push_back(e);
		if (n.half == 1) {
			firstHalf.events.push_back(e);
		}
		seconds += 0.1;
	}
	const auto total = static_cast<int>(notes.size());
	auto f = facts("S_cat", 0.99, "Tier02", total);

	const auto perfect = evaluatePlay(f, chart, full, points);
	checkEqual(perfect.size(),
			   Training::tracks.size(),
			   label + " catalog count across tracks");
	if (!perfect.empty()) {
		const auto& a = perfect[0];
		checkBits(a.overallWife, 100.0, label + " catalog overall");
		checkBits(a.half1.wifePercent, 100.0, label + " catalog half 1");
		checkBits(a.half2.wifePercent, 100.0, label + " catalog half 2");
		checkEqual(
		  a.half1.hits, a.half1.totalNotes, label + " catalog half 1 hits");
		checkEqual(
		  a.half2.hits, a.half2.totalNotes, label + " catalog half 2 hits");
		checkEqual(a.half1.totalNotes + a.half2.totalNotes,
				   total,
				   label + " catalog notes");
		checkEqual(a.orderSwaps, 0, label + " catalog order swaps");
		checkBits(a.maxFingerCbShare, 0.0, label + " catalog cb share");
		checkBits(a.fingerSpreadGapMs, 0.0, label + " catalog spread gap");
		checkBits(a.columns[0].sdMs, 0.0, label + " catalog sd");
		checkBits(a.completion, 1.0, label + " catalog completion");
		checkEqual(a.columns[2].hits + a.columns[3].hits,
				   0,
				   label + " catalog other hand");
		checkEqual(
		  a.familyName, std::string("Left Trill"), label + " catalog family");
		checkEqual(
		  a.chartKey, std::string("Xchart"), label + " catalog chart key");
		checkEqual(a.bpm, 120, label + " catalog bpm");
	}

	auto halfFacts = facts("S_cat2", 0.99, "Tier02", total / 2);
	const auto cut = evaluatePlay(halfFacts, chart, firstHalf, points);
	checkEqual(cut.size(),
			   Training::tracks.size(),
			   label + " cut count across tracks");
	if (!cut.empty()) {
		const auto& a = cut[0];
		checkBits(a.half1.wifePercent, 100.0, label + " cut half 1");
		// Every note of the second half is a miss under osu! Lazer: 0 points.
		checkBits(a.half2.wifePercent, 0.0, label + " cut half 2");
		checkEqual(a.half2.hits, 0, label + " cut half 2 hits");
		checkBits(a.completion, 0.5, label + " cut completion");
	}

	// Without judged taps the completion is the share the replay judged: hits
	// and listed misses.
	auto unknown = facts("S_cat3", 0.99, "Tier02", 0);
	Replay listed = firstHalf;
	for (const auto& n : notes) {
		if (n.half == 2) {
			listed.misses.push_back({ n.col, n.noteRow });
		}
	}
	const auto withMisses = evaluatePlay(unknown, chart, listed, points);
	checkEqual(withMisses.size(),
			   Training::tracks.size(),
			   label + " listed count across tracks");
	if (!withMisses.empty()) {
		checkBits(
		  withMisses[0].completion, 1.0, label + " listed misses are judged");
	}
	const auto unlisted = evaluatePlay(unknown, chart, firstHalf, points);
	checkEqual(unlisted.size(),
			   Training::tracks.size(),
			   label + " unlisted count across tracks");
	if (!unlisted.empty()) {
		checkBits(unlisted[0].completion,
				  0.5,
				  label + " unlisted misses are not judged");
	}

	const auto handoff = catalogChart(catalog, "handoff", "both", 120);
	const auto both = evaluatePlay(f, handoff, std::nullopt, points);
	checkEqual(both.size(), std::size_t{ 2 }, label + " handoff attempts");
}

// The family named in an attempt is the family of the chart's own version. The
// shipped Left Trill has a first version only, so the same chart marked as a
// later version has no family there and its attempt has no family name. The
// shipped Two-Hand Trills and Jumptrills have two versions, and each play names
// the family of the version it was played on.
void
testFamilyNameFollowsTheVersion(const PointsFn& points,
								const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	const auto& first = catalogChart(catalog, "trill", "left", 120);
	const auto f = facts("S_version", 0.99, "Tier02", first.totalNotes);

	const auto before = evaluatePlay(f, first, std::nullopt, points);
	checkEqual(before.size(), std::size_t{ 1 }, label + " version 1 count");
	if (before.size() == 1) {
		checkEqual(before[0].familyName,
				   std::string("Left Trill"),
				   label + " version 1 family name");
	}

	auto later = first;
	later.version = 2;
	const auto after = evaluatePlay(f, later, std::nullopt, points);
	checkEqual(after.size(), std::size_t{ 1 }, label + " version 2 count");
	if (after.size() == 1) {
		checkEqual(after[0].familyName,
				   std::string(),
				   label + " version 2 has no family in the shipped table");
		checkEqual(
		  after[0].pillarId, std::string("trill"), label + " version 2 pillar");
		checkEqual(
		  after[0].hand, std::string("left"), label + " version 2 hand");
		checkEqual(after[0].bpm, 120, label + " version 2 tempo");
	}

	// A chart of an earlier version is not current; its play counts as before.
	auto earlier = first;
	earlier.current = false;
	const auto old = evaluatePlay(f, earlier, std::nullopt, points);
	checkEqual(old.size(), std::size_t{ 1 }, label + " earlier version count");
	if (old.size() == 1) {
		checkEqual(old[0].familyName,
				   std::string("Left Trill"),
				   label + " earlier version family name");
		checkEqual(old[0].pillarId,
				   std::string("trill"),
				   label + " earlier version pillar");
		checkEqual(old[0].bpm, 120, label + " earlier version tempo");
	}

	// Two pillars have a second version in the shipped table. A play of either
	// version names the family of the version it was played on, and a play of
	// the first version, which is no longer current, counts for the same
	// pillar as one of the second.
	struct Versioned
	{
		const char* pillarId;
		const char* firstStem;
		const char* secondStem;
		const char* thirdStem;
	};
	const Versioned versioned[] = {
		{ "twohandtrill",
		  "Two-Hand Trills",
		  "Two-Hand Trills V2",
		  "Two-Hand Trills V3" },
		{ "jumptrill", "Jumptrills", "Jumptrills V2", "Jumptrills V3" },
	};
	for (const auto& pillar : versioned) {
		for (const int version : { 1, 2, 3 }) {
			const Benchmark::Chart* chart = nullptr;
			for (const auto& candidate : catalog) {
				if (candidate.pillarId == pillar.pillarId &&
					candidate.hand == "both" && candidate.bpm == 120 &&
					candidate.version == version) {
					chart = &candidate;
				}
			}
			const auto at = label + " " + pillar.pillarId + " version " +
							std::to_string(version);
			check(chart != nullptr, at + " chart exists");
			if (chart == nullptr) {
				continue;
			}
			checkEqual(chart->current, version == 3, at + " is current");
			const auto play =
			  facts("S_versions", 0.99, "Tier02", chart->totalNotes);
			const auto attempts =
			  evaluatePlay(play, *chart, std::nullopt, points);
			checkEqual(
			  attempts.size(), std::size_t{ 2 }, at + " attempt count");
			const char* wantStem = version == 1
									 ? pillar.firstStem
									 : (version == 2 ? pillar.secondStem
													 : pillar.thirdStem);
			for (const auto& attempt : attempts) {
				checkEqual(attempt.familyName,
						   std::string(wantStem),
						   at + " family name");
				checkEqual(attempt.pillarId,
						   std::string(pillar.pillarId),
						   at + " pillar");
				checkEqual(attempt.bpm, 120, at + " tempo");
			}
		}
	}
}

// ---- Padding that must change nothing ---------------------------------------

class Rng
{
  public:
	explicit Rng(std::uint64_t seed)
	  : state(seed)
	{
	}

	std::uint64_t next()
	{
		state += 0x9E3779B97F4A7C15ULL;
		auto z = state;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}

	double unit()
	{
		return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
	}

	int below(int n)
	{
		return static_cast<int>(next() % static_cast<std::uint64_t>(n));
	}

  private:
	std::uint64_t state;
};

// Releases, presses further than the window from their note, presses on rows
// the chart lacks and later duplicates of a claimed note change nothing, and
// events of one hand never reach the other hand's attempt.
void
testPaddingChangesNothing(const PointsFn& points, const std::string& label)
{
	Rng rng(889900);
	const auto chart = makeChart("handoff",
								 "both",
								 180,
								 8,
								 {},
								 { note(0, 0, 1),
								   note(1, 12, 1),
								   note(2, 24, 1),
								   note(3, 36, 1),
								   note(3, 48, 2),
								   note(2, 60, 2),
								   note(1, 72, 2),
								   note(0, 84, 2) });
	const auto f = facts("S_iso", 0.98, "Tier03", 8);

	for (int trial = 0; trial < 1000; ++trial) {
		Replay base;
		int index = 0;
		for (const auto& n : chart.layout->notes) {
			const auto offset = (rng.unit() * 2.0 - 1.0) * 0.035;
			base.events.push_back(
			  press(n.col, 1.0 + index * 0.10, n.noteRow, offset));
			++index;
		}
		const auto baseLeft =
		  evaluateHandAttempt(f, chart, "left", base, points);
		const auto baseRight =
		  evaluateHandAttempt(f, chart, "right", base, points);

		Replay padded;
		for (const auto& n : chart.layout->notes) {
			padded.events.push_back(release(n.col, 0.800, n.noteRow, 0.001));
			const auto sign = rng.below(2) == 0 ? 1.0 : -1.0;
			padded.events.push_back(press(
			  n.col, 0.500, n.noteRow, sign * (0.1805 + rng.unit() * 0.800)));
			padded.events.push_back(
			  press(n.col, 4.000, 999 + n.noteRow, 0.002));
		}
		padded.events.insert(
		  padded.events.end(), base.events.begin(), base.events.end());
		for (const auto& n : chart.layout->notes) {
			const auto copies = 1 + rng.below(4);
			for (int d = 0; d < copies; ++d) {
				padded.events.push_back(press(
				  n.col, 3.500, n.noteRow, (rng.unit() * 2.0 - 1.0) * 0.170));
			}
		}
		const auto paddedLeft =
		  evaluateHandAttempt(f, chart, "left", padded, points);
		const auto paddedRight =
		  evaluateHandAttempt(f, chart, "right", padded, points);
		if (!sameMeasurement(baseLeft, paddedLeft, 0) ||
			!sameMeasurement(baseRight, paddedRight, 2)) {
			check(false,
				  label + " padding changed the measurement, trial " +
					std::to_string(trial));
			return;
		}

		Replay leftOnly;
		for (const auto& e : base.events) {
			if (e.column < 2) {
				leftOnly.events.push_back(e);
			}
		}
		if (rng.below(2) == 0) {
			leftOnly.events.push_back(press(2, 2.500, 24, 0.120));
			leftOnly.events.push_back(press(3, 2.400, 36, -0.140));
		}
		const auto chaosLeft =
		  evaluateHandAttempt(f, chart, "left", leftOnly, points);
		if (!sameMeasurement(baseLeft, chaosLeft, 0) ||
			chaosLeft.columns[2].hits != 0 || chaosLeft.columns[3].hits != 0) {
			check(false,
				  label + " right-hand events reached the left hand, trial " +
					std::to_string(trial));
			return;
		}
	}
}

// ---- Plays scored with timed releases ---------------------------------------

constexpr int timedBpm = 60;

// Chart time of a note row in song seconds: 48 rows per beat, from 0 seconds.
double
rowSeconds(int row, int bpm)
{
	return static_cast<double>(row) * 1.25 / static_cast<double>(bpm);
}

// A family with long notes in a chart written by the catalog's own layout
// code: a hold and a tap per loop row group in each half, so each hand has both
// kinds of note in both halves.
struct TimedFamily
{
	const char* label;
	const char* pillar;
	const char* hand;
	const char* keyMode;
	const char* centerKeyHand;
	const char* loopA;
	const char* loopB;
};

const TimedFamily timedFamilies[] = {
	{ "one hand, four keys",
	  "trill",
	  "left",
	  "4k",
	  "",
	  "{1:4}2.......",
	  "{2:4}1......." },
	{ "both hands, four keys",
	  "handoff",
	  "both",
	  "4k",
	  "",
	  "{1:4}{3:4}[24].......",
	  "{2:4}{4:4}[13]......." },
	{ "center key, seven keys",
	  "bracket7k",
	  "left",
	  "7k",
	  "left",
	  "{4:4}1.......",
	  "{1:4}4......." },
};

Benchmark::Chart
timedChart(const TimedFamily& spec)
{
	Benchmark::FamilyDef family;
	family.pillarId = spec.pillar;
	family.hand = spec.hand;
	family.titleStem = spec.label;
	family.leadInBars = 1;
	family.restBars = 1;
	family.keyMode = spec.keyMode;
	family.centerKeyHand = spec.centerKeyHand;
	family.sections = { { "first", 1, spec.loopA, 2 },
						{ "second", 2, spec.loopB, 2 } };
	family.scoring = RulesetEngine::Family::Wife3Ln;
	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	return Benchmark::buildChart(family, layout, timedBpm, [](const auto& s) {
		return sha1_for_tests::sha1Hex(s);
	});
}

// What the player does with one note, in seconds of real time.
struct NoteBehavior
{
	bool pressed = true;
	double headOffsetSec = 0.0;
	bool released = true;
	// From the tail of a long note.
	double releaseOffsetSec = 0.0;
	// At least 0: an early release is followed by a second press this long
	// after it and by a final release on the tail.
	double repressAfterSec = -1.0;
};

using BehaviorFn = std::function<NoteBehavior(const Benchmark::NotePos&, int)>;

// The offsets a replay carries and where its events lie against the chart's own
// row times: the notes of a play recorded with a song offset and a global
// offset sit at -songOffset - rate * globalOffset from their rows on the
// replay's clock. A replay whose offsets are not known lies on the chart's.
struct RecordedClock
{
	double songOffset = qNaN;
	double globalOffset = 0.0;
	double shift = 0.0;
};

RecordedClock
clockRecordedWith(double songOffset, double globalOffset, double rate)
{
	return { songOffset, globalOffset, -songOffset - rate * globalOffset };
}

// The events of a play at the given rate: song time moves rate times faster
// than real time, so a real offset is scaled by the rate. Every tap is
// released shortly after its press.
Replay
timedReplay(const Benchmark::Chart& chart,
			double rate,
			const BehaviorFn& behave,
			const RecordedClock& clock = RecordedClock())
{
	Replay replay;
	replay.songOffsetSeconds = clock.songOffset;
	replay.globalOffsetSeconds = clock.globalOffset;
	int index = 0;
	for (const auto& n : chart.layout->notes) {
		const auto b = behave(n, index++);
		const auto pressAt = rowSeconds(n.noteRow, chart.bpm) + clock.shift +
							 b.headOffsetSec * rate;
		if (b.pressed) {
			replay.events.push_back(
			  press(n.col, pressAt, n.noteRow, b.headOffsetSec));
		}
		if (n.durationNoteRows == 0) {
			if (b.pressed) {
				replay.events.push_back(
				  release(n.col, pressAt + 0.03, n.noteRow, 0.0));
			}
			continue;
		}
		if (!b.released) {
			continue;
		}
		const auto tail =
		  rowSeconds(n.noteRow + n.durationNoteRows, chart.bpm) + clock.shift;
		const auto releaseAt = tail + b.releaseOffsetSec * rate;
		replay.events.push_back(
		  release(n.col, releaseAt, n.noteRow, b.releaseOffsetSec));
		if (b.repressAfterSec >= 0.0) {
			// An offset beyond the hit window: this press claims no note.
			replay.events.push_back(press(
			  n.col, releaseAt + b.repressAfterSec * rate, n.noteRow, 1.0));
			replay.events.push_back(release(n.col, tail, n.noteRow, 0.0));
		}
	}
	return replay;
}

PlayFacts
timedFacts(const Benchmark::Chart& chart, double rate)
{
	auto f = facts("S_timed", 0.97, "Tier03", chart.totalNotes);
	f.rate = rate;
	return f;
}

// How many taps and long notes a hand has in each half.
struct HalfShape
{
	int taps = 0;
	int holds = 0;
};

struct HandShape
{
	HalfShape half[2];
};

HandShape
shapeOf(const Benchmark::Chart& chart, const std::string& hand)
{
	const auto columns = handColumns(chart, hand, "left");
	HandShape shape;
	for (const auto& n : chart.layout->notes) {
		if (std::find(columns.begin(), columns.end(), n.col) == columns.end()) {
			continue;
		}
		auto& half = shape.half[n.half == 2 ? 1 : 0];
		++(n.durationNoteRows > 0 ? half.holds : half.taps);
	}
	return shape;
}

// Every judgment is worth at most 2 points: a tap one, a long note two (its
// head and its release).
double
maxPointsOf(const HalfShape& half)
{
	return 2.0 * (half.taps + 2.0 * half.holds);
}

// The points of a half whose every head and tap earned headPoints and every
// release earned releasePoints.
double
pointsOf(const HalfShape& half, double headPoints, double releasePoints)
{
	return half.taps * headPoints + half.holds * (headPoints + releasePoints);
}

double
percentOf(double points, double maxPoints)
{
	return maxPoints > 0.0 ? (points / maxPoints) * 100.0 : 0.0;
}

struct TimedExpectation
{
	double half1 = 0.0;
	double half2 = 0.0;
	double overall = 0.0;
};

// The percents of a hand that scored these points in each half.
TimedExpectation
expectationOf(const HandShape& shape, double points1, double points2)
{
	const auto max1 = maxPointsOf(shape.half[0]);
	const auto max2 = maxPointsOf(shape.half[1]);
	return { percentOf(points1, max1),
			 percentOf(points2, max2),
			 percentOf(points1 + points2, max1 + max2) };
}

void
checkPercents(const ScoreAttempt& a,
			  const TimedExpectation& want,
			  const std::string& what)
{
	checkNear(a.half1.wifePercent, want.half1, 1e-9, what + " half 1");
	checkNear(a.half2.wifePercent, want.half2, 1e-9, what + " half 2");
	checkNear(a.overallWife, want.overall, 1e-9, what + " overall");
}

// The attempts as the rules judge them, in the order given.
std::vector<ScoreAttempt>
ruled(const std::vector<ScoreAttempt>& attempts)
{
	const auto result = evaluateAll(attempts);
	std::vector<ScoreAttempt> out;
	for (const auto& a : attempts) {
		const std::vector<ScoreAttempt>* list = nullptr;
		const auto byPillar = result.attemptsByPillar.find(a.pillarId);
		if (byPillar != result.attemptsByPillar.end()) {
			list = &byPillar->second;
		} else {
			const auto byLayout = result.attemptsByLayout.find(
			  layoutPillarId(a.pillarId, a.centerKeyHand));
			if (byLayout != result.attemptsByLayout.end()) {
				list = &byLayout->second;
			}
		}
		bool found = false;
		if (list != nullptr) {
			for (const auto& r : *list) {
				if (r.scoreKey == a.scoreKey && r.hand == a.hand) {
					out.push_back(r);
					found = true;
					break;
				}
			}
		}
		if (!found) {
			check(false,
				  "attempt " + a.hand + " is missing from the rules' result");
			out.push_back(a);
		}
	}
	return out;
}

void
checkVerdict(const ScoreAttempt& a,
			 VerdictKind kind,
			 bool pass,
			 bool demote,
			 const std::string& what)
{
	checkEqual(static_cast<int>(a.verdict.kind),
			   static_cast<int>(kind),
			   what + " verdict kind");
	checkEqual(a.qualifiesPass, pass, what + " qualifiesPass");
	checkEqual(a.triggersDemote, demote, what + " triggersDemote");
}

// The first long note of the hand in the first half, by row.
Benchmark::NotePos
firstHoldOfFirstHalf(const Benchmark::Chart& chart, const std::string& hand)
{
	const auto columns = handColumns(chart, hand, "left");
	Benchmark::NotePos best;
	bool any = false;
	for (const auto& n : chart.layout->notes) {
		if (n.durationNoteRows > 0 && n.half == 1 &&
			std::find(columns.begin(), columns.end(), n.col) != columns.end() &&
			(!any || n.noteRow < best.noteRow)) {
			best = n;
			any = true;
		}
	}
	check(any, "the " + hand + " hand has a long note in the first half");
	return best;
}

void
testTimedReleasesOnTimeAndLate(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto play = timedFacts(chart, 1.0);

	// Every note and every release on time: a full score, a clean pass, and
	// over the fast-track number, so the hand advances on this one play.
	const auto onTime =
	  timedReplay(chart, 1.0, [](const auto&, int) { return NoteBehavior{}; });
	const auto onTimeAttempts = evaluatePlay(play, chart, onTime, portPoints);
	checkEqual(onTimeAttempts.size(),
			   handsForChart(spec.hand).size(),
			   label + "on time: attempts");
	const auto onTimeRuled = ruled(onTimeAttempts);
	for (std::size_t i = 0; i < onTimeAttempts.size(); ++i) {
		const auto& a = onTimeAttempts[i];
		const auto at = label + "on time " + a.hand + ": ";
		check(a.scoring == RulesetEngine::Family::Wife3Ln,
			  at + "the attempt carries the family's scoring");
		check(a.hasReplay, at + "has a replay");
		checkNear(a.overallWife, 100.0, 1e-9, at + "overall");
		checkNear(a.half1.wifePercent, 100.0, 1e-9, at + "half 1");
		checkNear(a.half2.wifePercent, 100.0, 1e-9, at + "half 2");
		checkBits(a.completion, 1.0, at + "completion");
		checkVerdict(
		  onTimeRuled[i], VerdictKind::Advanced, true, false, at + "rules");
	}

	// Every release 60 ms late on judge 4: the engine reads the curve at the
	// offset over the release factor. The play sits between the two rules.
	const auto lateRelease = RulesetEngine::Wife3Curve(
	  60.0 / RulesetEngine::kWife3LnReleaseFactor, 1.0);
	const auto late = timedReplay(chart, 1.0, [](const auto&, int) {
		NoteBehavior b;
		b.releaseOffsetSec = 0.060;
		return b;
	});
	const auto lateAttempts = evaluatePlay(play, chart, late, portPoints);
	checkEqual(lateAttempts.size(),
			   handsForChart(spec.hand).size(),
			   label + "late: attempts");
	const auto lateRuled = ruled(lateAttempts);
	for (std::size_t i = 0; i < lateAttempts.size(); ++i) {
		const auto& a = lateAttempts[i];
		const auto at = label + "60 ms late " + a.hand + ": ";
		const auto shape = shapeOf(chart, a.hand);
		checkPercents(a,
					  expectationOf(shape,
									pointsOf(shape.half[0], 2.0, lateRelease),
									pointsOf(shape.half[1], 2.0, lateRelease)),
					  at + "percent");
		for (const auto percent :
			 { a.overallWife, a.half1.wifePercent, a.half2.wifePercent }) {
			check(percent < cleanPassWifeMin &&
					percent >= timedReleaseCleanPassWifeMin,
				  at + "between the two clean-pass numbers");
		}
		checkVerdict(lateRuled[i],
					 VerdictKind::CleanPassProgress,
					 true,
					 false,
					 at + "passes with timed releases");

		// The same numbers under the tap rule do not pass.
		auto asTap = a;
		asTap.scoring = RulesetEngine::Family::Wife3;
		const auto tapRuled = ruled({ asTap });
		checkVerdict(
		  tapRuled[0], VerdictKind::NotPassed, false, false, at + "tap rule");
		checkEqual(static_cast<int>(tapRuled[0].verdict.passCheck),
				   static_cast<int>(PassCheck::BelowWifeFloor),
				   at + "tap rule check");
	}

	// The tap path of the same replay sees no release: presses alone are all
	// on time. Every measure taken from presses is the same under both
	// scorings.
	auto tapChart = chart;
	tapChart.scoring = RulesetEngine::Family::Wife3;
	for (const auto hand : handsForChart(spec.hand)) {
		const auto tap =
		  evaluateHandAttempt(play, tapChart, hand, late, portPoints);
		const auto timed =
		  evaluateHandAttempt(play, chart, hand, late, portPoints);
		const auto at = label + "press measures " + std::string(hand) + ": ";
		checkNear(tap.overallWife, 100.0, 1e-9, at + "press-only percent");
		check(timed.overallWife < tap.overallWife,
			  at + "timed releases lower the percent");
		const auto same = [](double x, double y) {
			return std::memcmp(&x, &y, sizeof x) == 0;
		};
		check(same(tap.completion, timed.completion) &&
				same(tap.fingerSpreadGapMs, timed.fingerSpreadGapMs) &&
				same(tap.maxFingerCbShare, timed.maxFingerCbShare) &&
				tap.orderSwaps == timed.orderSwaps &&
				tap.hasFingerMeasures == timed.hasFingerMeasures &&
				tap.half1.hits == timed.half1.hits &&
				tap.half2.hits == timed.half2.hits &&
				tap.half1.totalNotes == timed.half1.totalNotes &&
				tap.half2.totalNotes == timed.half2.totalNotes &&
				tap.hasReplay == timed.hasReplay,
			  at + "scalars");
		check(tap.columns.size() == timed.columns.size(), at + "columns");
		for (std::size_t c = 0;
			 c < std::min(tap.columns.size(), timed.columns.size());
			 ++c) {
			const auto& x = tap.columns[c];
			const auto& y = timed.columns[c];
			check(x.hits == y.hits && x.misses == y.misses &&
					x.cbCount == y.cbCount && same(x.meanMs, y.meanMs) &&
					same(x.sdMs, y.sdMs) && same(x.cbShare, y.cbShare),
				  at + "column " + std::to_string(c));
		}
	}
}

void
testTimedReleasesDroppedAndCapped(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto play = timedFacts(chart, 1.0);

	// One long note of each hand, in the first half.
	std::vector<Benchmark::NotePos> targets;
	for (const auto hand : handsForChart(spec.hand)) {
		targets.push_back(firstHoldOfFirstHalf(chart, std::string(hand)));
	}
	const auto isTarget = [&](const Benchmark::NotePos& n) {
		return std::any_of(targets.begin(), targets.end(), [&](const auto& t) {
			return t.col == n.col && t.noteRow == n.noteRow;
		});
	};

	// Let go half a second early and never press again: the release is a
	// miss, 5.5 points under the best, 7.5 points below a release on time.
	const auto dropped = timedReplay(chart, 1.0, [&](const auto& n, int) {
		NoteBehavior b;
		if (isTarget(n)) {
			b.releaseOffsetSec = -0.500;
		}
		return b;
	});
	for (const auto& a : evaluatePlay(play, chart, dropped, portPoints)) {
		const auto at = label + "dropped " + a.hand + ": ";
		const auto shape = shapeOf(chart, a.hand);
		const auto best1 = pointsOf(shape.half[0], 2.0, 2.0);
		const auto best2 = pointsOf(shape.half[1], 2.0, 2.0);
		checkPercents(
		  a,
		  expectationOf(
			shape, best1 - (2.0 - RulesetEngine::kWifeMissWeight), best2),
		  at + "percent");
		check(a.half1.wifePercent < 100.0 && a.half2.wifePercent == 100.0,
			  at + "only the half with the drop is lower");
	}

	// Let go 150 ms early and press again within 250 ms, then release on the
	// tail: the release earns at most 0 points, 2 points under a release on
	// time.
	const auto capped = timedReplay(chart, 1.0, [&](const auto& n, int) {
		NoteBehavior b;
		if (isTarget(n)) {
			b.releaseOffsetSec = -0.150;
			b.repressAfterSec = 0.100;
		}
		return b;
	});
	for (const auto& a : evaluatePlay(play, chart, capped, portPoints)) {
		const auto at = label + "capped " + a.hand + ": ";
		const auto shape = shapeOf(chart, a.hand);
		const auto best1 = pointsOf(shape.half[0], 2.0, 2.0);
		const auto best2 = pointsOf(shape.half[1], 2.0, 2.0);
		checkPercents(
		  a,
		  expectationOf(shape,
						best1 - (2.0 - RulesetEngine::kWife3LnBrokenReleaseCap),
						best2),
		  at + "percent");
	}
}

void
testTimedReleasesBadOnlyInTheSecondHalf(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto play = timedFacts(chart, 1.0);

	// 75 ms late releases in the second half only: that half falls under the
	// half number of the timed rule while the overall percent stays above its
	// overall number, so the half rule alone demotes.
	const auto release75 = RulesetEngine::Wife3Curve(
	  75.0 / RulesetEngine::kWife3LnReleaseFactor, 1.0);
	const auto badSecond = timedReplay(chart, 1.0, [](const auto& n, int) {
		NoteBehavior b;
		if (n.half == 2) {
			b.releaseOffsetSec = 0.075;
		}
		return b;
	});
	const auto attempts = evaluatePlay(play, chart, badSecond, portPoints);
	const auto verdicts = ruled(attempts);
	checkEqual(attempts.size(),
			   handsForChart(spec.hand).size(),
			   label + "second half: attempts");
	for (std::size_t i = 0; i < attempts.size(); ++i) {
		const auto& a = attempts[i];
		const auto at = label + "second half " + a.hand + ": ";
		const auto shape = shapeOf(chart, a.hand);
		checkPercents(a,
					  expectationOf(shape,
									pointsOf(shape.half[0], 2.0, 2.0),
									pointsOf(shape.half[1], 2.0, release75)),
					  at + "percent");
		check(a.half2.wifePercent < timedReleaseDemoteHalfWifeMin &&
				a.half2.wifePercent >= timedReleaseVeryRoughWifeMax,
			  at + "the second half is under the half number");
		check(a.overallWife >= timedReleaseDemoteOverallWifeMin,
			  at + "the overall percent is over the overall number");
		checkVerdict(
		  verdicts[i], VerdictKind::Demoted, false, true, at + "rules");
		checkEqual(static_cast<int>(verdicts[i].verdict.cause),
				   static_cast<int>(EpochCause::Half2WifeLow),
				   at + "the half rule names the cause");
	}
}

void
testTimedReleasesNotJudgeable(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto play = timedFacts(chart, 1.0);
	const auto full =
	  timedReplay(chart, 1.0, [](const auto&, int) { return NoteBehavior{}; });

	const auto checkListedNotCounted =
	  [&](const std::vector<ScoreAttempt>& attempts, const std::string& what) {
		  const auto verdicts = ruled(attempts);
		  for (std::size_t i = 0; i < attempts.size(); ++i) {
			  const auto& a = attempts[i];
			  const auto at = label + what + " " + a.hand + ": ";
			  check(std::isnan(a.overallWife) &&
					  std::isnan(a.half1.wifePercent) &&
					  std::isnan(a.half2.wifePercent),
					at + "no percent");
			  checkVerdict(verdicts[i],
						   VerdictKind::NonFiniteIgnored,
						   false,
						   false,
						   at + "rules");
		  }
	  };

	// A replay of presses alone holds no release event.
	Replay pressesOnly;
	for (const auto& e : full.events) {
		if (e.isPress) {
			pressesOnly.events.push_back(e);
		}
	}
	const auto noRelease = evaluatePlay(play, chart, pressesOnly, portPoints);
	checkEqual(noRelease.size(),
			   handsForChart(spec.hand).size(),
			   label + "no release: attempts");
	checkListedNotCounted(noRelease, "no release event");
	for (const auto& a : noRelease) {
		check(a.hasReplay, label + "no release: the replay is measured");
		check(std::any_of(a.columns.begin(),
						  a.columns.end(),
						  [](const auto& column) { return column.hits > 0; }),
			  label + "no release: presses are still measured");
	}

	// The same replay on a chart scored on presses alone has a percent.
	auto tapChart = chart;
	tapChart.scoring = RulesetEngine::Family::Wife3;
	for (const auto& a :
		 evaluatePlay(play, tapChart, pressesOnly, portPoints)) {
		check(std::isfinite(a.overallWife),
			  label + "no release: a tap family still has a percent");
	}

	// No replay at all.
	const auto noReplay =
	  evaluatePlay(play, chart, std::optional<Replay>(), portPoints);
	checkEqual(noReplay.size(),
			   handsForChart(spec.hand).size(),
			   label + "no replay: attempts");
	checkListedNotCounted(noReplay, "no replay");
	for (const auto& a : noReplay) {
		check(!a.hasReplay, label + "no replay: flag");
	}

	// A replay with no event at all holds no release either.
	const auto emptyReplay = evaluatePlay(play, chart, Replay(), portPoints);
	checkEqual(emptyReplay.size(),
			   handsForChart(spec.hand).size(),
			   label + "empty replay: attempts");
	checkListedNotCounted(emptyReplay, "empty replay");

	// A hand is judged when the replay holds releases anywhere, whatever its
	// own keys did. The other hand's releases make the replay judgeable.
	if (std::string(spec.hand) == "both") {
		const auto rightColumns = handColumns(chart, "right", "left");
		const auto isRight = [&](const ReplayEvent& e) {
			return std::find(rightColumns.begin(),
							 rightColumns.end(),
							 e.column) != rightColumns.end();
		};

		// The left hand presses and never lets go: its releases are overheld.
		Replay leftNeverReleases;
		for (const auto& e : full.events) {
			if (e.isPress || isRight(e)) {
				leftNeverReleases.events.push_back(e);
			}
		}
		const auto held =
		  evaluatePlay(play, chart, leftNeverReleases, portPoints);
		checkEqual(held.size(), std::size_t{ 2 }, label + "held: count");
		if (held.size() == 2) {
			const auto shape = shapeOf(chart, "left");
			const auto overheld = RulesetEngine::kWifeMissWeight;
			checkPercents(held[0],
						  expectationOf(shape,
										pointsOf(shape.half[0], 2.0, overheld),
										pointsOf(shape.half[1], 2.0, overheld)),
						  label + "left hand that never releases");
			checkNear(held[1].overallWife,
					  100.0,
					  1e-9,
					  label + "the hand with releases is judged");
		}

		// The left hand does nothing at all: every judgment of its notes is a
		// miss, as the tap path counts them, and the hand demotes.
		Replay rightOnly;
		for (const auto& e : full.events) {
			if (isRight(e)) {
				rightOnly.events.push_back(e);
			}
		}
		const auto idle = evaluatePlay(play, chart, rightOnly, portPoints);
		checkEqual(idle.size(), std::size_t{ 2 }, label + "idle: count");
		if (idle.size() == 2) {
			const auto shape = shapeOf(chart, "left");
			const auto missed = RulesetEngine::kWifeMissWeight;
			checkPercents(
			  idle[0],
			  expectationOf(shape,
							pointsOf(shape.half[0], missed, missed),
							pointsOf(shape.half[1], missed, missed)),
			  label + "idle left hand");
			checkNear(idle[0].overallWife,
					  100.0 * missed / RulesetEngine::kWifeMaxPoints,
					  1e-9,
					  label + "idle left hand misses every note");
			const auto verdicts = ruled(idle);
			checkVerdict(verdicts[0],
						 VerdictKind::Demoted,
						 false,
						 true,
						 label + "idle left hand rules");
			checkNear(idle[1].overallWife,
					  100.0,
					  1e-9,
					  label + "the busy hand is judged");
		}
	}
}

// One play at rate 1.2: song time runs 1.2 times as fast as real time, so the
// same real offsets are 1.2 times as long in song seconds, and the engine
// scales them back. Read at rate 1.0 the same events score lower.
void
testTimedReleasesAtRate(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const double rate = 1.2;

	const auto headPoints = RulesetEngine::Wife3Curve(20.0, 1.0);
	const auto releasePoints = RulesetEngine::Wife3Curve(
	  60.0 / RulesetEngine::kWife3LnReleaseFactor, 1.0);
	const auto replay = timedReplay(chart, rate, [](const auto&, int) {
		NoteBehavior b;
		b.headOffsetSec = 0.020;
		b.releaseOffsetSec = 0.060;
		return b;
	});
	for (const auto hand : handsForChart(spec.hand)) {
		const auto at = label + "rate 1.2 " + std::string(hand) + ": ";
		const auto shape = shapeOf(chart, std::string(hand));
		const auto want =
		  expectationOf(shape,
						pointsOf(shape.half[0], headPoints, releasePoints),
						pointsOf(shape.half[1], headPoints, releasePoints));
		const auto scaled = evaluateHandAttempt(
		  timedFacts(chart, rate), chart, hand, replay, portPoints);
		checkPercents(scaled, want, at + "percent");
		const auto unscaled = evaluateHandAttempt(
		  timedFacts(chart, 1.0), chart, hand, replay, portPoints);
		check(std::fabs(unscaled.overallWife - want.overall) > 0.1,
			  at + "the rate changes the percent");
	}
}

// The last release of the first half and the first press of the second are
// judged in the half of the note they belong to. A release 70 ms after the tail
// of the last long note of the first half earns the curve's points for it, and
// a press 70 ms before the first note of the second half is judged against
// that note, on a family whose halves have a wide rest between them.
void
testTimedReleasesAtTheChangeOfHalf(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto play = timedFacts(chart, 1.0);
	const auto& notes = chart.layout->notes;

	check(halvesSeparable(chart), label + "the halves can be told apart");
	check(halvesSeparable(chart, 1.2),
		  label + "the halves can be told apart at rate 1.2");

	int lastHoldRow = -1;
	int firstSecondRow = -1;
	for (const auto& n : notes) {
		if (n.half == 1 && n.durationNoteRows > 0) {
			lastHoldRow = std::max(lastHoldRow, n.noteRow);
		}
		if (n.half == 2 && (firstSecondRow < 0 || n.noteRow < firstSecondRow)) {
			firstSecondRow = n.noteRow;
		}
	}
	const auto lateRelease = RulesetEngine::Wife3Curve(
	  70.0 / RulesetEngine::kWife3LnReleaseFactor, 1.0);
	const auto earlyHead = RulesetEngine::Wife3Curve(-70.0, 1.0);
	check(lateRelease > 1.4 && lateRelease < 1.6,
		  label + "a release 70 ms late is worth about +1.49");

	const auto replay = timedReplay(chart, 1.0, [&](const auto& n, int) {
		NoteBehavior b;
		if (n.half == 1 && n.durationNoteRows > 0 && n.noteRow == lastHoldRow) {
			b.releaseOffsetSec = 0.070;
		}
		if (n.half == 2 && n.noteRow == firstSecondRow) {
			b.headOffsetSec = -0.070;
		}
		return b;
	});
	for (const auto hand : handsForChart(spec.hand)) {
		const auto columns = handColumns(chart, std::string(hand), "left");
		const auto onHand = [&](const Benchmark::NotePos& n) {
			return std::find(columns.begin(), columns.end(), n.col) !=
				   columns.end();
		};
		int lateHolds = 0;
		int earlyHeads = 0;
		for (const auto& n : notes) {
			if (!onHand(n)) {
				continue;
			}
			lateHolds += (n.half == 1 && n.durationNoteRows > 0 &&
						  n.noteRow == lastHoldRow)
						   ? 1
						   : 0;
			earlyHeads += (n.half == 2 && n.noteRow == firstSecondRow) ? 1 : 0;
		}
		const auto shape = shapeOf(chart, std::string(hand));
		const auto a =
		  evaluateHandAttempt(play, chart, hand, replay, portPoints);
		checkPercents(
		  a,
		  expectationOf(
			shape,
			pointsOf(shape.half[0], 2.0, 2.0) - lateHolds * (2.0 - lateRelease),
			pointsOf(shape.half[1], 2.0, 2.0) - earlyHeads * (2.0 - earlyHead)),
		  label + "at the change of half " + std::string(hand));
	}
}

// Halves with no rest wide enough between them cannot be judged apart: the play
// is listed and not counted, whatever the player did.
void
testTimedReleasesHalvesTooClose()
{
	const std::string label = "[timed halves too close] ";
	const auto onTime = [](const auto&, int) { return NoteBehavior{}; };
	const auto sha1 = [](const auto& s) { return sha1_for_tests::sha1Hex(s); };

	Benchmark::FamilyDef family;
	family.pillarId = "trill";
	family.hand = "left";
	family.titleStem = "Close";
	family.leadInBars = 1;
	family.restBars = 0;
	family.sections = { { "first", 1, "{1:3}2...", 2 },
						{ "second", 2, "{2:3}1...", 2 } };
	family.scoring = RulesetEngine::Family::Wife3Ln;
	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	const auto close = Benchmark::buildChart(family, layout, timedBpm, sha1);
	check(!halvesSeparable(close), label + "no rest: not separable");
	check(!halvesSeparable(close, 1.2), label + "no rest: not separable, 1.2");

	const auto replay = timedReplay(close, 1.0, onTime);
	const auto attempt = evaluateHandAttempt(
	  timedFacts(close, 1.0), close, "left", replay, portPoints);
	check(attempt.hasReplay, label + "no rest: the replay is measured");
	check(std::isnan(attempt.overallWife) &&
			std::isnan(attempt.half1.wifePercent) &&
			std::isnan(attempt.half2.wifePercent),
		  label + "no rest: no percent");
	const auto verdicts = ruled({ attempt });
	checkVerdict(verdicts[0],
				 VerdictKind::NonFiniteIgnored,
				 false,
				 false,
				 label + "no rest: rules");

	// The same family with a bar of rest between the halves is judged.
	family.restBars = 1;
	const auto roomy = Benchmark::buildChart(
	  family,
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family)),
	  timedBpm,
	  sha1);
	check(halvesSeparable(roomy), label + "a rest bar: separable");
	const auto judged = evaluateHandAttempt(timedFacts(roomy, 1.0),
											roomy,
											"left",
											timedReplay(roomy, 1.0, onTime),
											portPoints);
	checkNear(judged.overallWife, 100.0, 1e-9, label + "a rest bar: judged");

	// A long note that spans the change of half leaves no rest.
	auto spans = makeChart("trill", "left", 120, 2, {}, {});
	spans.scoring = RulesetEngine::Family::Wife3Ln;
	{
		auto layoutSpans = std::make_shared<Benchmark::Layout>();
		layoutSpans->notes = { { 0, 0, 1, 96 }, { 1, 48, 2, 0 } };
		spans.layout = layoutSpans;
	}
	check(!halvesSeparable(spans), label + "a long note across the change");
	const auto spanAttempt =
	  evaluateHandAttempt(timedFacts(spans, 1.0),
						  spans,
						  "left",
						  timedReplay(spans, 1.0, onTime),
						  portPoints);
	check(std::isnan(spanAttempt.overallWife),
		  label + "a long note across the change: no percent");

	// The rest has to be wider than twice the reach, which grows with the rate:
	// 0.604 s of rest is enough at rate 1 (0.54 s) and not at rate 1.2 (0.648
	// s).
	auto gap = makeChart("trill", "left", 120, 2, {}, {});
	gap.scoring = RulesetEngine::Family::Wife3Ln;
	{
		auto layoutGap = std::make_shared<Benchmark::Layout>();
		layoutGap->notes = { { 0, 0, 1, 48 }, { 1, 106, 2, 0 } };
		gap.layout = layoutGap;
	}
	check(halvesSeparable(gap, 1.0), label + "0.604 s of rest at rate 1");
	check(!halvesSeparable(gap, 1.2), label + "0.604 s of rest at rate 1.2");
	const auto atOne = evaluateHandAttempt(timedFacts(gap, 1.0),
										   gap,
										   "left",
										   timedReplay(gap, 1.0, onTime),
										   portPoints);
	checkNear(atOne.overallWife, 100.0, 1e-9, label + "judged at rate 1");
	const auto atMore = evaluateHandAttempt(timedFacts(gap, 1.2),
											gap,
											"left",
											timedReplay(gap, 1.2, onTime),
											portPoints);
	check(std::isnan(atMore.overallWife), label + "not judged at rate 1.2");

	// At rate 1 the cut of that chart lies 0.302 s from the tail before it and
	// from the head after it. A release 260 ms after the tail and a press 170
	// ms before the head both lie between their note and the cut, so each is
	// judged against its own note, in its own half.
	const auto lateRelease = RulesetEngine::Wife3Curve(
	  260.0 / RulesetEngine::kWife3LnReleaseFactor, 1.0);
	const auto earlyHead = RulesetEngine::Wife3Curve(-170.0, 1.0);
	const auto atTheMargin =
	  evaluateHandAttempt(timedFacts(gap, 1.0),
						  gap,
						  "left",
						  timedReplay(gap,
									  1.0,
									  [](const auto& n, int) {
										  NoteBehavior b;
										  if (n.durationNoteRows > 0) {
											  b.releaseOffsetSec = 0.260;
										  } else {
											  b.headOffsetSec = -0.170;
										  }
										  return b;
									  }),
						  portPoints);
	checkPercents(
	  atTheMargin,
	  expectationOf(shapeOf(gap, "left"), 2.0 + lateRelease, earlyHead),
	  label + "events between a note and the cut");

	// A layout that leaves the half of its notes open is split by its sections,
	// as a play of it is.
	auto open = makeChart("trill",
						  "left",
						  120,
						  2,
						  { section(1, 0, 96), section(2, 96, 192) },
						  { { 0, 0, 0, 48 }, { 1, 106, 0, 0 } });
	open.scoring = RulesetEngine::Family::Wife3Ln;
	check(halvesSeparable(open, 1.0), label + "open halves at rate 1");
	check(!halvesSeparable(open, 1.2), label + "open halves at rate 1.2");
	const auto openAtMore = evaluateHandAttempt(timedFacts(open, 1.2),
												open,
												"left",
												timedReplay(open, 1.2, onTime),
												portPoints);
	check(std::isnan(openAtMore.overallWife),
		  label + "open halves: not judged at rate 1.2");

	// A chart without a usable tempo cannot be judged; one without notes has
	// nothing to separate.
	auto noTempo = close;
	noTempo.bpm = 0;
	check(!halvesSeparable(noTempo), label + "no tempo");
	check(halvesSeparable(Benchmark::Chart()), label + "no layout");
}

// A play recorded with a song offset or a global offset has its events on the
// replay's clock, which is the chart's moved by those offsets, as the engine
// moves the notes of a saved play. Events that are on time on that clock score
// full points; the same events read without the offsets are late or early by
// the offsets.
void
testTimedReleasesOnTheReplayClock(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	const auto onTime = [](const auto&, int) { return NoteBehavior{}; };

	const auto percentsOf = [&](const Replay& replay, double rate) {
		std::vector<double> percents;
		for (const auto hand : handsForChart(spec.hand)) {
			const auto a = evaluateHandAttempt(
			  timedFacts(chart, rate), chart, hand, replay, portPoints);
			percents.push_back(a.overallWife);
			percents.push_back(a.half1.wifePercent);
			percents.push_back(a.half2.wifePercent);
		}
		return percents;
	};
	const auto allFull = [&](const std::vector<double>& percents,
							 const std::string& what) {
		check(!percents.empty(), what + " has percents");
		for (const auto p : percents) {
			checkNear(p, 100.0, 1e-9, what);
		}
	};
	const auto anyBelow = [&](const std::vector<double>& percents,
							  const std::string& what) {
		check(std::any_of(percents.begin(),
						  percents.end(),
						  [](double p) { return !(p > 100.0 - 1e-3); }),
			  what);
	};

	// Global offsets of +7, -20, +50 and -50 ms at two rates. The 50 ms ones
	// pin the rate factor: at rate 1.2 an offset applied without it leaves the
	// events 8 ms off, past the 5 ms that still earn full points.
	for (const double rate : { 1.0, 1.2 }) {
		for (const double global : { 0.007, -0.020, 0.050, -0.050 }) {
			const auto at = label + "global " + std::to_string(global) +
							" rate " + std::to_string(rate) + ": ";
			const auto replay = timedReplay(
			  chart, rate, onTime, clockRecordedWith(0.0, global, rate));
			allFull(percentsOf(replay, rate), at + "on time on its clock");

			// The same events with the offsets left out.
			auto unshifted = replay;
			unshifted.songOffsetSeconds = qNaN;
			unshifted.globalOffsetSeconds = 0.0;
			anyBelow(percentsOf(unshifted, rate),
					 at + "off time without the offsets");
		}
	}

	// A song offset equal to the chart's changes nothing; another one moves the
	// notes with it.
	const auto base = timedReplay(chart, 1.0, onTime);
	const auto sameAsChart =
	  timedReplay(chart,
				  1.0,
				  onTime,
				  clockRecordedWith(chartBeatZeroOffsetSeconds, 0.0, 1.0));
	check(percentsOf(base, 1.0) == percentsOf(sameAsChart, 1.0),
		  label + "the chart's own song offset changes nothing");
	allFull(percentsOf(sameAsChart, 1.0), label + "the chart's own offset");
	const auto otherSong =
	  timedReplay(chart, 1.0, onTime, clockRecordedWith(0.5, 0.0, 1.0));
	allFull(percentsOf(otherSong, 1.0), label + "another song offset");
	auto otherSongRead = otherSong;
	otherSongRead.songOffsetSeconds = qNaN;
	anyBelow(percentsOf(otherSongRead, 1.0),
			 label + "another song offset, read as the chart's own");

	// Offsets that are not finite fall back as the engine does: the song offset
	// to the chart's own, the global offset to 0, on events lying on the
	// chart's clock.
	for (const double bad : { qNaN, inf, -inf }) {
		auto badSong = base;
		badSong.songOffsetSeconds = bad;
		allFull(percentsOf(badSong, 1.0),
				label + "a song offset that is not finite");
		auto badGlobal = base;
		badGlobal.globalOffsetSeconds = bad;
		allFull(percentsOf(badGlobal, 1.0),
				label + "a global offset that is not finite");
	}
}

// The overall percent is the points of both halves over their maximum, so it is
// the mean of the half percents weighted by each half's maximum. Over random
// plays (several rates, early and late releases, drops, second presses,
// missing presses and missing releases) that holds, and the result equals one
// engine run over the whole hand.
double
wholeHandPercent(const Benchmark::Chart& chart,
				 const std::string& hand,
				 const Replay& replay,
				 double rate)
{
	const auto columns = handColumns(chart, hand, "left");
	const auto onHand = [&](int column) {
		return std::find(columns.begin(), columns.end(), column) !=
			   columns.end();
	};
	std::vector<RulesetEngine::ChartNote> notes;
	for (const auto& n : chart.layout->notes) {
		if (!onHand(n.col)) {
			continue;
		}
		RulesetEngine::ChartNote note;
		note.col = n.col;
		note.head_sec = rowSeconds(n.noteRow, chart.bpm);
		note.is_hold = n.durationNoteRows > 0;
		note.tail_sec =
		  note.is_hold ? rowSeconds(n.noteRow + n.durationNoteRows, chart.bpm)
					   : note.head_sec;
		notes.push_back(note);
	}
	std::vector<RulesetEngine::InputSample> inputs;
	for (const auto& e : replay.events) {
		if (onHand(e.column)) {
			inputs.push_back({ e.column, e.musicSeconds, e.isPress });
		}
	}
	const auto spec = RulesetEngine::RulesetSpec{
		RulesetEngine::Family::Wife3Ln, 4, 8.0, true
	};
	return RulesetEngine::EvaluateReplay(notes, inputs, rate, spec.od, spec)
	  .accuracy;
}

void
testTimedReleasePercentsAgree(const TimedFamily& spec)
{
	const std::string label = std::string("[timed ") + spec.label + "] ";
	const auto chart = timedChart(spec);
	Rng rng(20261206 + static_cast<std::uint64_t>(spec.pillar[0]));
	const double rates[] = { 1.0, 1.2, 0.9 };
	int judged = 0;
	int unjudged = 0;

	for (int round = 0; round < 150; ++round) {
		const auto rate = rates[rng.below(3)];
		const auto replay =
		  timedReplay(chart, rate, [&](const Benchmark::NotePos& n, int) {
			  NoteBehavior b;
			  b.pressed = rng.below(20) != 0;
			  b.headOffsetSec = (rng.unit() * 2.0 - 1.0) * 0.07;
			  if (n.durationNoteRows == 0) {
				  return b;
			  }
			  const auto kind = rng.below(10);
			  if (kind < 5) {
				  b.releaseOffsetSec = (rng.unit() * 2.0 - 1.0) * 0.08;
			  } else if (kind < 6) {
				  b.releaseOffsetSec = 0.10 + rng.unit() * 0.25;
			  } else if (kind < 8) {
				  b.releaseOffsetSec = -(0.10 + rng.unit() * 0.50);
			  } else if (kind < 9) {
				  b.releaseOffsetSec = -(0.10 + rng.unit() * 0.15);
				  b.repressAfterSec = 0.03 + rng.unit() * 0.12;
			  } else {
				  b.released = false;
			  }
			  return b;
		  });
		const auto play = timedFacts(chart, rate);
		for (const auto hand : handsForChart(spec.hand)) {
			const auto at = label + "random play " + std::to_string(round) +
							" " + std::string(hand) + ": ";
			const auto a =
			  evaluateHandAttempt(play, chart, hand, replay, portPoints);
			const auto columns = handColumns(chart, std::string(hand), "left");
			const auto hasRelease = std::any_of(
			  replay.events.begin(), replay.events.end(), [&](const auto& e) {
				  return !e.isPress &&
						 std::find(columns.begin(), columns.end(), e.column) !=
						   columns.end();
			  });
			if (!hasRelease) {
				check(std::isnan(a.overallWife), at + "no release, no percent");
				++unjudged;
				continue;
			}
			++judged;
			const auto shape = shapeOf(chart, std::string(hand));
			const auto max1 = maxPointsOf(shape.half[0]);
			const auto max2 = maxPointsOf(shape.half[1]);
			const auto fromHalves =
			  (a.half1.wifePercent * max1 + a.half2.wifePercent * max2) /
			  (max1 + max2);
			checkNear(
			  a.overallWife, fromHalves, 1e-9, at + "overall from the halves");
			checkNear(a.overallWife,
					  wholeHandPercent(chart, std::string(hand), replay, rate),
					  1e-9,
					  at + "overall from one run over the hand");
			check(a.half1.wifePercent <= 100.0 + 1e-9 &&
					a.half2.wifePercent <= 100.0 + 1e-9 &&
					a.overallWife <= 100.0 + 1e-9,
				  at + "at most 100 percent");
		}
	}
	check(judged > 100, label + "the random plays were judged");
	checkEqual(unjudged, 0, label + "every random play holds a release");
}

// A chart with taps only, scored with timed releases, gives the percent of the
// tap path: the two readings of one replay meet, which also holds the time of
// every note row against the recorded offsets.
void
testTimedReleasesOnTapOnlyChart()
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	auto tapChart = catalogChart(catalog, "trill", "left", 120);
	tapChart.scoring = RulesetEngine::Family::Wife3;
	auto timedChartCopy = tapChart;
	timedChartCopy.scoring = RulesetEngine::Family::Wife3Ln;
	Rng rng(3040506);
	const auto play = facts("S_taponly", 0.97, "Tier03", tapChart.totalNotes);
	for (int round = 0; round < 20; ++round) {
		Replay replay;
		for (const auto& n : tapChart.layout->notes) {
			const auto offset = (rng.unit() * 2.0 - 1.0) * 0.08;
			const auto at = rowSeconds(n.noteRow, tapChart.bpm) + offset;
			replay.events.push_back(press(n.col, at, n.noteRow, offset));
			replay.events.push_back(release(n.col, at + 0.03, n.noteRow, 0.0));
		}
		const auto tap =
		  evaluateHandAttempt(play, tapChart, "left", replay, portPoints);
		const auto timed =
		  evaluateHandAttempt(play, timedChartCopy, "left", replay, portPoints);
		const auto at =
		  "[timed tap-only chart] random play " + std::to_string(round);
		checkNear(timed.overallWife, tap.overallWife, 1e-3, at + " overall");
		checkNear(
		  timed.half1.wifePercent, tap.half1.wifePercent, 1e-3, at + " half 1");
		checkNear(
		  timed.half2.wifePercent, tap.half2.wifePercent, 1e-3, at + " half 2");
	}
}

// Every chart of the catalog that is scored with timed releases can have its
// halves told apart at the highest rate a play counts at: at every tempo, the
// one rest bar between a half's last release and the next half's first press is
// wider than twice the reach of a judgment, and the chart at the top tempo is
// the one that decides it. A chart scored on presses alone is not asked.
void
testCatalogTimedReleaseHalvesAreSeparable()
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });
	std::size_t timed = 0;
	std::size_t pressOnly = 0;
	for (const auto& chart : catalog) {
		if (chart.scoring != RulesetEngine::Family::Wife3Ln) {
			++pressOnly;
			continue;
		}
		++timed;
		check(halvesSeparable(chart, 1.0 + rateTolerance),
			  "the halves of " + chart.title + " can be told apart");
	}
	// 160 of the 222 families hold long notes and 62 do not, 53 charts each.
	checkEqual(timed, std::size_t{ 0 }, "charts scored with timed releases");
	checkEqual(
	  pressOnly, std::size_t{ 5194 }, "charts scored on presses alone");
}

void
testTimedReleases()
{
	testCatalogTimedReleaseHalvesAreSeparable();
	for (const auto& spec : timedFamilies) {
		testTimedReleasesOnTimeAndLate(spec);
		testTimedReleasesDroppedAndCapped(spec);
		testTimedReleasesBadOnlyInTheSecondHalf(spec);
		testTimedReleasesNotJudgeable(spec);
		testTimedReleasesAtRate(spec);
		testTimedReleasesOnTheReplayClock(spec);
		testTimedReleasesAtTheChangeOfHalf(spec);
		testTimedReleasePercentsAgree(spec);
	}
	testTimedReleasesHalvesTooClose();
	testTimedReleasesOnTapOnlyChart();
}

void
testTrackScoringAcrossJudges(const PointsFn& points, const std::string& label)
{
	auto chart = makeChart(
	  "trill",
	  "left",
	  120,
	  4,
	  { section(1, 0, 24), section(2, 24, 48) },
	  { note(0, 0, 1), note(1, 12, 1), note(0, 24, 2), note(1, 36, 2) });
	chart.scoring = RulesetEngine::Family::OsuManiaLazer;
	Replay replay;
	// 5ms, 12ms, 20ms, 50ms separate OD 9 1.0x, OD 9 HR, and OD 9 0.5x:
	//   1.0x: 305 + 305 + 300 + 200 = 1110 / 1220
	//   HR  : 305 + 300 + 300 + 200 = 1105 / 1220
	//   0.5x: 305 + 300 + 200 + 100 =  905 / 1220
	replay.events = { press(0, 1.005, 0, 0.005),
					  press(1, 1.132, 12, 0.012),
					  press(0, 1.270, 24, 0.020),
					  press(1, 1.400, 36, 0.050) };
	auto playFacts = facts("S_lazer", 0.99, "Tier04", 4);
	playFacts.judgeScale = 0.75;
	const auto attempts = evaluatePlay(playFacts, chart, replay, points);
	checkEqual(
	  attempts.size(), std::size_t{ 3 }, label + " three Lazer track attempts");
	if (attempts.size() == 3) {
		checkEqual(
		  attempts[0].trackId, std::string("osu_lazer:od9"), label + " od9 id");
		checkEqual(attempts[1].trackId,
				   std::string("osu_lazer:od9:hr"),
				   label + " hr id");
		checkEqual(attempts[2].trackId,
				   std::string("osu_lazer:od9:x05"),
				   label + " x05 id");
		checkNear(attempts[0].overallWife,
				  (1110.0 / 1220.0) * 100.0,
				  1e-9,
				  label + " od9 overall");
		checkNear(attempts[1].overallWife,
				  (1105.0 / 1220.0) * 100.0,
				  1e-9,
				  label + " hr overall");
		checkNear(attempts[2].overallWife,
				  (905.0 / 1220.0) * 100.0,
				  1e-9,
				  label + " x05 overall");
		checkNear(
		  attempts[0].half1.wifePercent, 100.0, 1e-9, label + " od9 half1");
		checkNear(attempts[1].half1.wifePercent,
				  (605.0 / 610.0) * 100.0,
				  1e-9,
				  label + " hr half1");
		checkNear(attempts[2].half2.wifePercent,
				  (300.0 / 610.0) * 100.0,
				  1e-9,
				  label + " x05 half2");
		check(attempts[2].overallWife < attempts[1].overallWife &&
				attempts[1].overallWife < attempts[0].overallWife,
			  label + " stricter tracks score strictly lower");
		for (std::size_t i = 1; i < 3; ++i) {
			checkEqual(attempts[i].columns[1].cbCount,
					   attempts[0].columns[1].cbCount,
					   label + " 45ms cb window stays invariant");
			checkBits(attempts[i].fingerSpreadGapMs,
					  attempts[0].fingerSpreadGapMs,
					  label + " finger spread gap stays invariant");
		}
	}

	// Without a replay, only the default track is emitted using savedWife.
	const auto fallback = evaluatePlay(playFacts, chart, std::nullopt, points);
	checkEqual(fallback.size(), std::size_t{ 1 }, label + " no-replay count");
	if (fallback.size() == 1) {
		checkEqual(fallback[0].trackId,
				   std::string("osu_lazer:od9"),
				   label + " no-replay defaults to od9");
		checkNear(fallback[0].overallWife, 99.0, 1e-9, label + " savedWife");
	}
}

} // namespace

int
main()
{
	testPointsFunctions();
	testCountedPlays();
	testHands();
	testHandColumns();
	testTimedReleases();

	const std::pair<const char*, PointsFn> functions[] = {
#ifdef __GLIBCXX__
		{ "[engine points]", enginePoints },
#endif
		{ "[port points]", portPoints },
	};
	for (const auto& [label, points] : functions) {
		testReplayAndMetrics(points, label);
		testTrackScoringAcrossJudges(points, label);
		testHandoffBothHands(points, label);
		testNonFiniteOffsetAndNoReplay(points, label);
		testOrderSwapRule(points, label);
		testHandWithoutNotes(points, label);
		testChartWithoutLayout(points, label);
		testGeneratedCases(points, label);
		testCatalogChart(points, label);
		testFamilyNameFollowsTheVersion(points, label);
		testUnknownKeyModeGivesNoAttempts(points, label);
		testSevenKeySingleHand(points, label);
		testSevenKeyBothHands(points, label);
		testFourKeyIgnoresCenterKeyHand(points, label);
		testAttemptsCarryTheCenterKeyHand(points, label);
		testPaddingChangesNothing(points, label);
	}

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
