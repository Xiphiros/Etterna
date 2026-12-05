#include "TrainingAttemptEvaluator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

namespace Training {

namespace {

using NoteKey = std::pair<int, int>; // column, note row

auto
noteKey(int column, int noteRow) -> NoteKey
{
	return { column, noteRow };
}

struct Hit
{
	double musicSeconds = 0.0;
	double offsetSeconds = 0.0;
};

// What the replay claims, reduced from its raw events.
struct ReplayClaims
{
	std::map<NoteKey, Hit> hits;
	std::set<NoteKey> misses;
};

// Only claims on notes of the hand are kept, which also drops events with a
// column outside the chart and bounds the result by the chart, not by the
// length of the replay.
auto
claimsOf(const Replay& replay, const std::set<NoteKey>& handKeys)
  -> ReplayClaims
{
	ReplayClaims claims;
	for (const auto& miss : replay.misses) {
		const auto key = noteKey(miss.column, miss.noteRow);
		if (handKeys.count(key) > 0) {
			claims.misses.insert(key);
		}
	}
	for (const auto& event : replay.events) {
		const auto key = noteKey(event.column, event.noteRow);
		if (!event.isPress || handKeys.count(key) == 0 ||
			!std::isfinite(event.musicSeconds) ||
			!std::isfinite(event.offsetSeconds) ||
			std::fabs(event.offsetSeconds) > replayHitWindowSeconds) {
			continue;
		}
		// A second press on a claimed note changes nothing: the first press is
		// the one the engine judged.
		claims.hits.emplace(key,
							Hit{ event.musicSeconds, event.offsetSeconds });
	}
	return claims;
}

// A note's half when the layout marks it 1 or 2, else the half of the section
// holding its row, else 1.
auto
resolveNoteHalf(const Benchmark::NotePos& note,
				const std::vector<Benchmark::SectionSpan>& sections) -> int
{
	if (note.half == 1 || note.half == 2) {
		return note.half;
	}
	for (const auto& section : sections) {
		if (note.noteRow >= section.startNoteRow &&
			note.noteRow < section.endNoteRow) {
			return section.half;
		}
	}
	return 1;
}

auto
wifePercentFromPoints(double points, int noteCount) -> double
{
	if (noteCount <= 0) {
		return 0.0;
	}
	return (points / (static_cast<double>(noteCount) *
					  static_cast<double>(wife3MaxPoints))) *
		   100.0;
}

struct MeanAndSd
{
	double mean = 0.0;
	double sd = 0.0;
};

// Sums run in the order of the values: the last bit of the result depends on
// it.
auto
meanAndPopulationSd(const std::vector<double>& values) -> MeanAndSd
{
	if (values.empty()) {
		return {};
	}
	double sum = 0.0;
	for (const auto v : values) {
		sum += v;
	}
	const auto mean = sum / static_cast<double>(values.size());
	double squares = 0.0;
	for (const auto v : values) {
		const auto d = v - mean;
		// The square passes through a volatile so it is rounded before the add:
		// a fused multiply-add rounds once and can change the last bit of the
		// deviation, which the rules compare against thresholds.
		const volatile double square = d * d;
		squares += square;
	}
	return { mean, std::sqrt(squares / static_cast<double>(values.size())) };
}

auto
equalsIgnoreAsciiCase(std::string_view text, std::string_view lowerWord) -> bool
{
	if (text.size() != lowerWord.size()) {
		return false;
	}
	for (std::size_t i = 0; i < text.size(); ++i) {
		auto c = text[i];
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		if (c != lowerWord[i]) {
			return false;
		}
	}
	return true;
}

auto
computeCompletion(const PlayFacts& facts,
				  const Benchmark::Chart& chart,
				  int handNoteCount,
				  int handJudged,
				  bool hasReplay) -> double
{
	if (facts.judgedTaps > 0 && chart.totalNotes > 0) {
		return std::min(1.0,
						static_cast<double>(facts.judgedTaps) /
						  static_cast<double>(chart.totalNotes));
	}
	if (hasReplay && handNoteCount > 0) {
		return std::min(1.0,
						static_cast<double>(handJudged) /
						  static_cast<double>(handNoteCount));
	}
	if (!equalsIgnoreAsciiCase(facts.grade, "failed")) {
		return 1.0;
	}
	return 0.0;
}

// Counts hits on a single-note row of the hand that arrive no later than the
// previous such hit although they sit on a later row and another column.
auto
countOrderSwaps(const std::vector<Benchmark::NotePos>& handNotes,
				const std::map<NoteKey, Hit>& hits) -> int
{
	if (handNotes.size() < 2) {
		return 0;
	}
	auto sorted = handNotes;
	std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
		if (a.noteRow != b.noteRow) {
			return a.noteRow < b.noteRow;
		}
		return a.col < b.col;
	});

	int swaps = 0;
	bool hasPrevious = false;
	int previousRow = 0;
	int previousColumn = 0;
	double previousSeconds = 0.0;
	for (std::size_t i = 0; i < sorted.size();) {
		std::size_t j = i + 1;
		while (j < sorted.size() && sorted[j].noteRow == sorted[i].noteRow) {
			++j;
		}
		// Rows with several notes of the hand take no part: their notes have
		// no fixed order.
		if (j - i == 1) {
			const auto& note = sorted[i];
			const auto found = hits.find(noteKey(note.col, note.noteRow));
			if (found != hits.end()) {
				const auto& hit = found->second;
				if (hasPrevious && previousRow < note.noteRow &&
					previousColumn != note.col &&
					hit.musicSeconds <= previousSeconds) {
					++swaps;
				}
				previousRow = note.noteRow;
				previousColumn = note.col;
				previousSeconds = hit.musicSeconds;
				hasPrevious = true;
			}
		}
		i = j;
	}
	return swaps;
}

// One entry per column of the key mode; the four vectors have that length.
auto
finalizeColumns(const std::vector<std::vector<double>>& offsets,
				const std::vector<int>& hits,
				const std::vector<int>& misses,
				const std::vector<int>& comboBreaks)
  -> std::vector<ColumnMetric>
{
	const auto columnCount = static_cast<int>(offsets.size());
	std::vector<ColumnMetric> columns(offsets.size());
	for (auto c = 0; c < columnCount; ++c) {
		const auto i = static_cast<std::size_t>(c);
		const auto stats = meanAndPopulationSd(offsets[i]);
		const auto total = hits[i] + misses[i];
		double share = 0.0;
		if (total > 0) {
			share = (static_cast<double>(comboBreaks[i]) /
					 static_cast<double>(total)) *
					100.0;
		}
		columns[i].col = c;
		columns[i].hits = hits[i];
		columns[i].misses = misses[i];
		columns[i].meanMs = stats.mean;
		columns[i].sdMs = stats.sd;
		columns[i].cbCount = comboBreaks[i];
		columns[i].cbShare = share;
	}
	return columns;
}

// The family a chart was built from. Families of one pillar and hand can
// differ only in the center-key hand they name, so the chart's own
// center-key hand is part of the match; an empty one matches only a family
// that names none.
auto
familyOf(const Benchmark::Chart& chart) -> const Benchmark::FamilyDef*
{
	for (const auto& family : Benchmark::families()) {
		if (family.pillarId == chart.pillarId && family.hand == chart.hand &&
			family.centerKeyHand == chart.centerKeyHand) {
			return &family;
		}
	}
	return nullptr;
}

auto
withinOneOf(double value, double tolerance) -> bool
{
	return std::isfinite(value) && std::fabs(value - 1.0) <= tolerance;
}

} // namespace

auto
isCountedPlay(const PlayFacts& facts) -> bool
{
	const auto judgeOk =
	  std::isfinite(facts.judgeScale) &&
	  (facts.judgeScale == 0.0 ||
	   std::fabs(facts.judgeScale - 1.0) <= judgeScaleTolerance);
	return withinOneOf(facts.groupRate, rateTolerance) &&
		   withinOneOf(facts.rate, rateTolerance) && judgeOk &&
		   std::isfinite(facts.wifeScore) && !facts.scoreKey.empty();
}

auto
handsForChart(std::string_view chartHand) -> std::vector<std::string_view>
{
	if (chartHand == handBoth) {
		return { handLeft, handRight };
	}
	if (chartHand == handRight) {
		return { handRight };
	}
	return { handLeft };
}

auto
centerKeyOwner(const Benchmark::Chart& chart,
			   std::string_view playerCenterKeyHand) -> std::string
{
	// A chart carries the center-key hand of the family it was built from, so
	// its own text is the family's decision.
	if (chart.centerKeyHand == centerKeyHandLeft ||
		chart.centerKeyHand == centerKeyHandRight) {
		return chart.centerKeyHand;
	}
	return validCenterKeyHand(playerCenterKeyHand);
}

auto
handColumns(const Benchmark::Chart& chart,
			std::string_view hand,
			std::string_view playerCenterKeyHand) -> std::vector<int>
{
	const auto* mode = Benchmark::findKeyMode(chart.keyMode);
	if (mode == nullptr) {
		return {};
	}
	const auto side = hand == handRight ? handRight : handLeft;
	auto columns = side == handRight ? mode->rightColumns : mode->leftColumns;
	if (mode->centerColumn >= 0 &&
		centerKeyOwner(chart, playerCenterKeyHand) == side) {
		columns.push_back(mode->centerColumn);
	}
	std::sort(columns.begin(), columns.end());
	return columns;
}

auto
evaluateHandAttempt(const PlayFacts& facts,
					const Benchmark::Chart& chart,
					std::string_view hand,
					const std::optional<Replay>& replay,
					const PointsFn& pointsFn,
					std::string_view playerCenterKeyHand) -> ScoreAttempt
{
	const auto active = handColumns(chart, hand, playerCenterKeyHand);
	const auto* keyMode = Benchmark::findKeyMode(chart.keyMode);
	const auto columnCount =
	  keyMode != nullptr ? static_cast<std::size_t>(keyMode->columns) : 0;
	// A chart without a layout has no notes; the saved accuracy and the
	// completion still apply.
	const Benchmark::Layout noLayout{};
	const auto& layout = chart.layout != nullptr ? *chart.layout : noLayout;

	std::vector<Benchmark::NotePos> handNotes;
	handNotes.reserve(layout.notes.size());
	int half1Total = 0;
	int half2Total = 0;
	for (auto note : layout.notes) {
		if (std::find(active.begin(), active.end(), note.col) == active.end()) {
			continue;
		}
		note.half = resolveNoteHalf(note, layout.sections);
		handNotes.push_back(note);
		if (note.half == 2) {
			++half2Total;
		} else {
			++half1Total;
		}
	}
	const auto handNoteCount = static_cast<int>(handNotes.size());

	const auto savedWife = facts.wifeScore * 100.0;
	ScoreAttempt attempt;
	attempt.scoreKey = facts.scoreKey;
	attempt.chartKey = facts.chartKey;
	attempt.pillarId = chart.pillarId;
	attempt.centerKeyHand = chart.centerKeyHand;
	if (const auto* family = familyOf(chart)) {
		attempt.familyName = family->titleStem;
	}
	attempt.hand = std::string(hand);
	attempt.bpm = chart.bpm;
	attempt.dateTime = facts.dateTime;
	attempt.overallWife = savedWife;
	attempt.xmlWife = savedWife;
	attempt.rate = facts.rate;
	attempt.judgeScale = facts.judgeScale;
	attempt.etternaValid = facts.valid;
	attempt.grade = facts.grade;
	attempt.hasReplay = replay.has_value() && handNoteCount > 0;
	attempt.tensionFlagged = facts.tensionFlagged;
	attempt.half1.half = 1;
	attempt.half1.totalNotes = half1Total;
	attempt.half1.wifePercent = savedWife;
	attempt.half2.half = 2;
	attempt.half2.totalNotes = half2Total;
	attempt.half2.wifePercent = savedWife;
	// The finger measures compare the two fingers of a hand, so they exist only
	// for a hand with two columns.
	const auto measuresFingers = active.size() == 2;
	attempt.hasFingerMeasures = measuresFingers;
	attempt.columns.assign(columnCount, ColumnMetric{});
	for (std::size_t c = 0; c < columnCount; ++c) {
		attempt.columns[c].col = static_cast<int>(c);
	}

	if (!attempt.hasReplay) {
		attempt.completion =
		  computeCompletion(facts, chart, handNoteCount, 0, false);
		return attempt;
	}

	std::set<NoteKey> handKeys;
	for (const auto& note : handNotes) {
		handKeys.insert(noteKey(note.col, note.noteRow));
	}
	const auto claims = claimsOf(*replay, handKeys);
	double overallPoints = 0.0;
	double half1Points = 0.0;
	double half2Points = 0.0;
	int half1Hits = 0;
	int half2Hits = 0;
	int judged = 0;
	std::vector<std::vector<double>> offsetsMs(columnCount);
	std::vector<int> columnHits(columnCount, 0);
	std::vector<int> columnMisses(columnCount, 0);
	std::vector<int> comboBreaks(columnCount, 0);
	for (const auto& note : handNotes) {
		const auto key = noteKey(note.col, note.noteRow);
		const auto c = static_cast<std::size_t>(note.col);
		const auto found = claims.hits.find(key);
		if (found != claims.hits.end()) {
			const auto& hit = found->second;
			const double points =
			  pointsFn(static_cast<float>(hit.offsetSeconds), 1.F);
			overallPoints += points;
			++judged;
			if (note.half == 2) {
				half2Points += points;
				++half2Hits;
			} else {
				half1Points += points;
				++half1Hits;
			}
			const auto offsetMs = hit.offsetSeconds * 1000.0;
			++columnHits[c];
			offsetsMs[c].push_back(offsetMs);
			if (std::fabs(offsetMs) > comboBreakWindowMs) {
				++comboBreaks[c];
			}
		} else {
			const double points = wife3MissPoints;
			overallPoints += points;
			if (claims.misses.count(key) > 0) {
				++judged;
			}
			if (note.half == 2) {
				half2Points += points;
			} else {
				half1Points += points;
			}
			++columnMisses[c];
			++comboBreaks[c];
		}
	}

	attempt.overallWife = wifePercentFromPoints(overallPoints, handNoteCount);
	attempt.half1.hits = half1Hits;
	attempt.half1.wifePercent = wifePercentFromPoints(half1Points, half1Total);
	attempt.half2.hits = half2Hits;
	attempt.half2.wifePercent = wifePercentFromPoints(half2Points, half2Total);
	attempt.columns =
	  finalizeColumns(offsetsMs, columnHits, columnMisses, comboBreaks);

	if (measuresFingers) {
		const auto first = static_cast<std::size_t>(active[0]);
		const auto second = static_cast<std::size_t>(active[1]);
		if (columnHits[first] + columnMisses[first] > 0 &&
			columnHits[second] + columnMisses[second] > 0) {
			attempt.fingerSpreadGapMs = std::fabs(attempt.columns[first].sdMs -
												  attempt.columns[second].sdMs);
		}
		attempt.maxFingerCbShare = std::max(attempt.columns[first].cbShare,
											attempt.columns[second].cbShare);
		attempt.orderSwaps = countOrderSwaps(handNotes, claims.hits);
	}
	attempt.completion =
	  computeCompletion(facts, chart, handNoteCount, judged, true);
	return attempt;
}

auto
evaluatePlay(const PlayFacts& facts,
			 const Benchmark::Chart& chart,
			 const std::optional<Replay>& replay,
			 const PointsFn& pointsFn,
			 std::string_view playerCenterKeyHand) -> std::vector<ScoreAttempt>
{
	std::vector<ScoreAttempt> attempts;
	if (!isCountedPlay(facts) ||
		Benchmark::findKeyMode(chart.keyMode) == nullptr) {
		return attempts;
	}
	for (const auto hand : handsForChart(chart.hand)) {
		attempts.push_back(evaluateHandAttempt(
		  facts, chart, hand, replay, pointsFn, playerCenterKeyHand));
	}
	return attempts;
}

} // namespace Training
