// sources: src/Etterna/Models/Training/TrainingAttemptEvaluator.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the attempt evaluator: what one saved play of a benchmark
// chart measured for each hand. It holds the engine's accuracy function against
// a single-precision port of the published curve, small plays with every
// result spelled out, generated plays whose expected numbers were produced by a
// separate implementation of the same rules, which saved plays count, and a
// seeded property run over replays padded with presses that must change
// nothing. Every scenario runs once with the engine's own points function
// (only with libstdc++, where it equals the port exactly; see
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
#include "sha1_for_tests.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
		{ 1.0, 1.0, 0.84, 0.98, "k", false },
		{ 1.0, 1.0, 0.9949, 0.98, "k", false },
		{ 1.0, 1.0, 0.995, 0.98, "k", false },
		{ 1.0, 1.0, 1.004, 0.98, "k", true },
		{ 1.0, 1.0, 1.0049, 0.98, "k", true },
		{ 1.0, 1.0, 1.006, 0.98, "k", false },
		{ 1.0, 1.0, inf, 0.98, "k", false },
		{ 1.0, 1.0, qNaN, 0.98, "k", false },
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
	badJudge.judgeScale = 0.84;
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

	check(evaluatePlay(badJudge, chart, replay, points).empty(),
		  label + " a judge scale of 0.84 does not count");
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

// The measurement is built for four columns, so a play of a chart of another
// key mode gives no attempts, whatever the replay holds. The same facts and
// replay shape give attempts for a four-key chart, so the empty result is the
// key mode's doing and not the facts'.
void
testSevenKeyPlayGivesNoAttempts(const PointsFn& points,
								const std::string& label)
{
	const auto catalog = Benchmark::buildCatalog(
	  [](const std::string& s) { return sha1_for_tests::sha1Hex(s); });

	const auto replayOf = [](const Benchmark::Chart& chart) {
		Replay replay;
		double seconds = 1.0;
		for (const auto& n : chart.layout->notes) {
			replay.events.push_back(press(n.col, seconds, n.noteRow, 0.001));
			seconds += 0.1;
		}
		return replay;
	};

	const auto& trill = catalogChart(catalog, "trill", "left", 120);
	const auto& handoff = catalogChart(catalog, "handoff", "both", 120);
	const auto control = facts("S_control", 0.99, "Tier02", 8);
	check(!evaluatePlay(control, trill, replayOf(trill), points).empty(),
		  label + " a four-key play with a replay gives attempts");
	check(!evaluatePlay(control, trill, std::nullopt, points).empty(),
		  label + " a four-key play without a replay gives attempts");
	checkEqual(evaluatePlay(control, handoff, replayOf(handoff), points).size(),
			   std::size_t{ 2 },
			   label + " a four-key play of both hands gives two attempts");

	std::size_t sevenKeyCharts = 0;
	for (const auto& chart : catalog) {
		if (chart.keyMode == "4k" || chart.bpm != 60) {
			continue;
		}
		++sevenKeyCharts;
		check(evaluatePlay(control, chart, replayOf(chart), points).empty(),
			  label + " no attempts with a replay for " + chart.title);
		check(evaluatePlay(control, chart, std::nullopt, points).empty(),
			  label + " no attempts without a replay for " + chart.title);
	}
	checkEqual(sevenKeyCharts,
			   std::size_t{ 5 },
			   label + " seven-key charts at 60 BPM");

	// The guard reads the key mode alone: the same four-key chart marked as
	// seven-key gives nothing.
	auto relabeled = trill;
	relabeled.keyMode = "7k";
	check(evaluatePlay(control, relabeled, replayOf(trill), points).empty(),
		  label + " a chart of the seven-key mode gives no attempts");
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
	checkEqual(perfect.size(), std::size_t{ 1 }, label + " catalog count");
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
	checkEqual(cut.size(), std::size_t{ 1 }, label + " cut count");
	if (!cut.empty()) {
		const auto& a = cut[0];
		checkBits(a.half1.wifePercent, 100.0, label + " cut half 1");
		// Every note of the second half is a miss: -5.5 points of a best of 2.
		checkBits(a.half2.wifePercent, -275.0, label + " cut half 2");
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
	checkEqual(withMisses.size(), std::size_t{ 1 }, label + " listed count");
	if (!withMisses.empty()) {
		checkBits(
		  withMisses[0].completion, 1.0, label + " listed misses are judged");
	}
	const auto unlisted = evaluatePlay(unknown, chart, firstHalf, points);
	checkEqual(unlisted.size(), std::size_t{ 1 }, label + " unlisted count");
	if (!unlisted.empty()) {
		checkBits(unlisted[0].completion,
				  0.5,
				  label + " unlisted misses are not judged");
	}

	const auto handoff = catalogChart(catalog, "handoff", "both", 120);
	const auto both = evaluatePlay(f, handoff, std::nullopt, points);
	checkEqual(both.size(), std::size_t{ 2 }, label + " handoff attempts");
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

} // namespace

int
main()
{
	testPointsFunctions();
	testCountedPlays();
	testHands();

	const std::pair<const char*, PointsFn> functions[] = {
#ifdef __GLIBCXX__
		{ "[engine points]", enginePoints },
#endif
		{ "[port points]", portPoints },
	};
	for (const auto& [label, points] : functions) {
		testReplayAndMetrics(points, label);
		testHandoffBothHands(points, label);
		testNonFiniteOffsetAndNoReplay(points, label);
		testOrderSwapRule(points, label);
		testHandWithoutNotes(points, label);
		testChartWithoutLayout(points, label);
		testGeneratedCases(points, label);
		testCatalogChart(points, label);
		testSevenKeyPlayGivesNoAttempts(points, label);
		testPaddingChangesNothing(points, label);
	}

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
