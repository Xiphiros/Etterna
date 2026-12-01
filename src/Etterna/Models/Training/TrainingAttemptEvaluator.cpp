#include "TrainingAttemptEvaluator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

namespace Training {

namespace {

constexpr int columnCount = Benchmark::columnCount;

using NoteKey = std::pair<int, int>; // column, note row

NoteKey
noteKey(int column, int noteRow)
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

bool
isColumn(int column)
{
	return column >= 0 && column < columnCount;
}

ReplayClaims
claimsOf(const Replay& replay)
{
	ReplayClaims claims;
	for (const auto& miss : replay.misses) {
		if (isColumn(miss.column)) {
			claims.misses.insert(noteKey(miss.column, miss.noteRow));
		}
	}
	for (const auto& event : replay.events) {
		if (!event.isPress || !isColumn(event.column) ||
			!std::isfinite(event.musicSeconds) ||
			!std::isfinite(event.offsetSeconds) ||
			std::fabs(event.offsetSeconds) > replayHitWindowSeconds) {
			continue;
		}
		// A second press on a claimed note changes nothing: the first press is
		// the one the engine judged.
		claims.hits.emplace(noteKey(event.column, event.noteRow),
							Hit{ event.musicSeconds, event.offsetSeconds });
	}
	return claims;
}

// The columns a hand plays, lower first.
std::array<int, 2>
activeColumns(std::string_view hand)
{
	if (hand == handRight) {
		return { 2, 3 };
	}
	return { 0, 1 };
}

// A note's half when the layout marks it 1 or 2, else the half of the section
// holding its row, else 1.
int
resolveNoteHalf(const Benchmark::NotePos& note,
				const std::vector<Benchmark::SectionSpan>& sections)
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

double
wifePercentFromPoints(double points, int noteCount)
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
MeanAndSd
meanAndPopulationSd(const std::vector<double>& values)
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
		squares += d * d;
	}
	return { mean, std::sqrt(squares / static_cast<double>(values.size())) };
}

bool
equalsIgnoreAsciiCase(std::string_view text, std::string_view lowerWord)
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

double
computeCompletion(const PlayFacts& facts,
				  const Benchmark::Chart& chart,
				  int handNoteCount,
				  int handJudged,
				  bool hasReplay)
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
int
countOrderSwaps(const std::vector<Benchmark::NotePos>& handNotes,
				const std::map<NoteKey, Hit>& hits)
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

std::array<ColumnMetric, columnCount>
finalizeColumns(const std::array<std::vector<double>, columnCount>& offsets,
				const std::array<int, columnCount>& hits,
				const std::array<int, columnCount>& misses,
				const std::array<int, columnCount>& comboBreaks)
{
	std::array<ColumnMetric, columnCount> columns{};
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

const Benchmark::FamilyDef*
familyOf(const Benchmark::Chart& chart)
{
	for (const auto& family : Benchmark::families()) {
		if (family.pillarId == chart.pillarId && family.hand == chart.hand) {
			return &family;
		}
	}
	return nullptr;
}

bool
withinOneOf(double value, double tolerance)
{
	return std::isfinite(value) && std::fabs(value - 1.0) <= tolerance;
}

} // namespace

bool
isCountedPlay(const PlayFacts& facts)
{
	const auto judgeOk =
	  std::isfinite(facts.judgeScale) &&
	  (facts.judgeScale == 0.0 ||
	   std::fabs(facts.judgeScale - 1.0) <= judgeScaleTolerance);
	return withinOneOf(facts.groupRate, rateTolerance) &&
		   withinOneOf(facts.rate, rateTolerance) && judgeOk &&
		   std::isfinite(facts.wifeScore) && !facts.scoreKey.empty();
}

std::vector<std::string_view>
handsForChart(std::string_view chartHand)
{
	if (chartHand == handBoth) {
		return { handLeft, handRight };
	}
	if (chartHand == handRight) {
		return { handRight };
	}
	return { handLeft };
}

ScoreAttempt
evaluateHandAttempt(const PlayFacts& facts,
					const Benchmark::Chart& chart,
					std::string_view hand,
					const std::optional<Replay>& replay,
					const PointsFn& pointsFn)
{
	const auto active = activeColumns(hand);
	const auto& layout = *chart.layout;

	std::vector<Benchmark::NotePos> handNotes;
	handNotes.reserve(layout.notes.size());
	int half1Total = 0;
	int half2Total = 0;
	for (auto note : layout.notes) {
		if (note.col != active[0] && note.col != active[1]) {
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
	for (auto c = 0; c < columnCount; ++c) {
		attempt.columns[static_cast<std::size_t>(c)].col = c;
	}

	if (!attempt.hasReplay) {
		attempt.completion =
		  computeCompletion(facts, chart, handNoteCount, 0, false);
		return attempt;
	}

	const auto claims = claimsOf(*replay);
	double overallPoints = 0.0;
	double half1Points = 0.0;
	double half2Points = 0.0;
	int half1Hits = 0;
	int half2Hits = 0;
	int judged = 0;
	std::array<std::vector<double>, columnCount> offsetsMs;
	std::array<int, columnCount> columnHits{};
	std::array<int, columnCount> columnMisses{};
	std::array<int, columnCount> comboBreaks{};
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

	const auto first = static_cast<std::size_t>(active[0]);
	const auto second = static_cast<std::size_t>(active[1]);
	if (columnHits[first] + columnMisses[first] > 0 &&
		columnHits[second] + columnMisses[second] > 0) {
		attempt.fingerSpreadGapMs =
		  std::fabs(attempt.columns[first].sdMs - attempt.columns[second].sdMs);
	}
	attempt.maxFingerCbShare =
	  std::max(attempt.columns[first].cbShare, attempt.columns[second].cbShare);
	attempt.orderSwaps = countOrderSwaps(handNotes, claims.hits);
	attempt.completion =
	  computeCompletion(facts, chart, handNoteCount, judged, true);
	return attempt;
}

std::vector<ScoreAttempt>
evaluatePlay(const PlayFacts& facts,
			 const Benchmark::Chart& chart,
			 const std::optional<Replay>& replay,
			 const PointsFn& pointsFn)
{
	std::vector<ScoreAttempt> attempts;
	if (!isCountedPlay(facts)) {
		return attempts;
	}
	for (const auto hand : handsForChart(chart.hand)) {
		attempts.push_back(
		  evaluateHandAttempt(facts, chart, hand, replay, pointsFn));
	}
	return attempts;
}

} // namespace Training
