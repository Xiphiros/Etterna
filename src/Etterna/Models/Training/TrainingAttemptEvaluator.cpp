#include "TrainingAttemptEvaluator.h"

#include "TrainingScoring.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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

auto
lazerPercentFromPoints(double points, int noteCount) -> double
{
	if (noteCount <= 0) {
		return 0.0;
	}
	return (points / (static_cast<double>(noteCount) * kLazerMaxPoints)) *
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

auto
withinOneOf(double value, double tolerance) -> bool
{
	return std::isfinite(value) && std::fabs(value - 1.0) <= tolerance;
}

// Plays scored with timed releases.

// 192 note rows make a measure of four beats.
constexpr double noteRowsPerBeat = 192.0 / 4.0;

// The time of a note row on the clock the replay was recorded on, in seconds
// of the song. A row sits at its place in the constant-tempo chart, counted
// from its first beat with no offset, plus the shift between that clock and the
// chart's. The ruleset engine takes these times before the play's rate and
// scales the offsets between a note and an event itself.
struct NoteClock
{
	int bpm = 0;
	double shift = 0.0;

	auto at(int row) const -> double
	{
		// Rounded before the shift is added, as the engine adds the shift to a
		// time it has already computed.
		const volatile double fromBeatZero =
		  (static_cast<double>(row) / noteRowsPerBeat) *
		  (60.0 / static_cast<double>(bpm));
		return fromBeatZero + shift;
	}
};

// The shift of the notes onto the replay's clock, as the engine moves the notes
// of a saved play before it judges them again: the chart's beat-0 offset less
// the song offset the play was recorded with, less the global offset scaled by
// the rate. A song offset that is not known is the chart's own and a global
// offset that is not known is 0; a rate that is not a positive number is 1.
auto
noteShift(const Replay& replay, double rate) -> double
{
	const auto safeRate = std::isfinite(rate) && rate > 0.0 ? rate : 1.0;
	const auto songOffset = std::isfinite(replay.songOffsetSeconds)
							  ? replay.songOffsetSeconds
							  : chartBeatZeroOffsetSeconds;
	const auto globalOffset = std::isfinite(replay.globalOffsetSeconds)
								? replay.globalOffsetSeconds
								: 0.0;
	// The product is rounded before it is subtracted: a fused multiply-add
	// would change the last bit of every note time.
	const volatile double scaledGlobal = safeRate * globalOffset;
	return (chartBeatZeroOffsetSeconds - songOffset) - scaledGlobal;
}

auto
scoresTimedReleases(const Benchmark::Chart& chart) -> bool
{
	return chart.scoring == RulesetEngine::Family::Wife3Ln;
}

// The longest time on the song clock between a note and an event that is judged
// against it: a release is judged up to 1.5 hit windows after its tail and a
// press up to one hit window before its head, scaled by the rate. The product
// is rounded here, not fused into a comparison.
auto
judgmentReachSeconds(double rate) -> double
{
	const auto safeRate = std::isfinite(rate) && rate > 0.0 ? rate : 1.0;
	const volatile double reach =
	  RulesetEngine::kWife3LnReleaseFactor * replayHitWindowSeconds * safeRate;
	return reach;
}

// Which half owns each stretch of a hand's play. The notes are walked in
// order of their rows; where the half changes, the cut lies half way between
// the end of everything before it (the latest tail or head) and the head that
// starts the new half. cuts is ascending and halves has one more entry than
// cuts.
//
// The cut gives each event to the half of the notes it is judged against, which
// holds only when the rest between the halves is wider than the reach of a
// judgment on both sides: an event lands up to reachSeconds from its note, so a
// cut closer than that to either side could hand the event to the other half,
// where the key it belongs to is not held or the note it hits is not there.
// separated is false when any change of half is that close, which includes a
// long note that spans the change; the halves of such a play cannot be judged
// apart.
struct HalfSplit
{
	std::vector<double> cuts;
	std::vector<int> halves;
	bool separated = true;
};

auto
splitByHalf(std::vector<Benchmark::NotePos> notes,
			const NoteClock& clock,
			double reachSeconds) -> HalfSplit
{
	std::sort(notes.begin(), notes.end(), [](const auto& a, const auto& b) {
		if (a.noteRow != b.noteRow) {
			return a.noteRow < b.noteRow;
		}
		return a.col < b.col;
	});
	HalfSplit split;
	double latestEnd = 0.0;
	for (std::size_t i = 0; i < notes.size(); ++i) {
		const auto& note = notes[i];
		const auto half = note.half == 2 ? 2 : 1;
		const auto head = clock.at(note.noteRow);
		if (i == 0) {
			split.halves.push_back(half);
			latestEnd = head;
		} else if (half != split.halves.back()) {
			// The earlier end can lie past this head when a long note spans the
			// change; the rest is then empty and the cut stays at the head.
			const auto gapStart = std::min(latestEnd, head);
			const auto cut = (gapStart + head) / 2.0;
			if (!(cut - gapStart > reachSeconds && head - cut > reachSeconds)) {
				split.separated = false;
			}
			split.cuts.push_back(cut);
			split.halves.push_back(half);
		}
		const auto end =
		  clock.at(note.noteRow + std::max(0, note.durationNoteRows));
		latestEnd = std::max(latestEnd, end);
	}
	return split;
}

auto
halfAt(const HalfSplit& split, double seconds) -> int
{
	if (split.halves.empty()) {
		return 1;
	}
	const auto index = static_cast<std::size_t>(
	  std::upper_bound(split.cuts.begin(), split.cuts.end(), seconds) -
	  split.cuts.begin());
	return split.halves[index];
}

// What the ruleset engine scored one half with: points and the most the half
// could score.
struct HalfPoints
{
	double points = 0.0;
	double maxPoints = 0.0;
};

// Judges one half's notes against its events under the scoring family of the
// chart. Every note is judged by the end of the run: a tap by one judgment, a
// long note by two (head and release), each worth at most kWifeMaxPoints, so
// the maximum is that weight times the number of judgments the engine counted.
// The engine reports an accuracy percent and no points, so the points are
// rebuilt from the two. Both products go through a volatile so they are rounded
// before they are summed, as a fused multiply-add would change the last bit of
// a value that is compared against a threshold.
auto
judgeHalf(const std::vector<Benchmark::NotePos>& notes,
		  const std::vector<RulesetEngine::InputSample>& inputs,
		  const Benchmark::Chart& chart,
		  const NoteClock& clock,
		  double rate,
		  std::string_view trackId) -> HalfPoints
{
	if (notes.empty()) {
		return {};
	}
	std::vector<RulesetEngine::ChartNote> chartNotes;
	chartNotes.reserve(notes.size());
	for (const auto& note : notes) {
		RulesetEngine::ChartNote chartNote;
		chartNote.col = note.col;
		chartNote.head_sec = clock.at(note.noteRow);
		chartNote.is_hold = note.durationNoteRows > 0;
		chartNote.tail_sec = chartNote.is_hold
							   ? clock.at(note.noteRow + note.durationNoteRows)
							   : chartNote.head_sec;
		chartNotes.push_back(chartNote);
	}
	const auto spec = trainingPlayScoring(chart.scoring, trackId, true);
	const auto result =
	  RulesetEngine::EvaluateReplay(chartNotes, inputs, rate, spec.od, spec);
	if (!result.valid) {
		return {};
	}
	std::int64_t judgments = 0;
	for (const auto count : result.counts) {
		judgments += count;
	}
	const volatile double maxPoints =
	  RulesetEngine::kWifeMaxPoints * static_cast<double>(judgments);
	const double maxScore = maxPoints;
	const volatile double points = (result.accuracy / 100.0) * maxScore;
	return { points, maxScore };
}

auto
percentOfPoints(double points, double maxPoints) -> double
{
	if (maxPoints <= 0.0) {
		return 0.0;
	}
	return (points / maxPoints) * 100.0;
}

struct TimedReleasePercents
{
	double overall = 0.0;
	double half1 = 0.0;
	double half2 = 0.0;
};

// The percents of one hand's play under timed releases, or nothing when the
// play cannot be judged: the chart has no usable tempo, its halves cannot be
// told apart (see HalfSplit), or the replay holds no release event at all, so
// there is nothing to time a release with. A hand with no events of its own in
// a replay that holds releases is judged, with every note missed. The overall
// percent is the points of both halves over their maximum together, so it is
// the weighted mean of the two half percents; a half with no notes scores 0.
auto
timedReleasePercents(const Benchmark::Chart& chart,
					 const std::vector<Benchmark::NotePos>& handNotes,
					 const std::vector<int>& active,
					 const Replay& replay,
					 double rate,
					 std::string_view trackId)
  -> std::optional<TimedReleasePercents>
{
	if (chart.bpm <= 0) {
		return std::nullopt;
	}
	const NoteClock clock{ chart.bpm, noteShift(replay, rate) };
	const auto split =
	  splitByHalf(handNotes, clock, judgmentReachSeconds(rate));
	if (!split.separated) {
		return std::nullopt;
	}
	std::vector<Benchmark::NotePos> half1Notes;
	std::vector<Benchmark::NotePos> half2Notes;
	for (const auto& note : handNotes) {
		(note.half == 2 ? half2Notes : half1Notes).push_back(note);
	}

	std::vector<RulesetEngine::InputSample> half1Inputs;
	std::vector<RulesetEngine::InputSample> half2Inputs;
	bool hasRelease = false;
	for (const auto& event : replay.events) {
		if (!std::isfinite(event.musicSeconds)) {
			continue;
		}
		hasRelease = hasRelease || !event.isPress;
		if (std::find(active.begin(), active.end(), event.column) ==
			active.end()) {
			continue;
		}
		const RulesetEngine::InputSample sample{ event.column,
												 event.musicSeconds,
												 event.isPress };
		(halfAt(split, event.musicSeconds) == 2 ? half2Inputs : half1Inputs)
		  .push_back(sample);
	}
	if (!hasRelease) {
		return std::nullopt;
	}

	const auto half1 =
	  judgeHalf(half1Notes, half1Inputs, chart, clock, rate, trackId);
	const auto half2 =
	  judgeHalf(half2Notes, half2Inputs, chart, clock, rate, trackId);
	const double points = half1.points + half2.points;
	const double maxPoints = half1.maxPoints + half2.maxPoints;
	return TimedReleasePercents{ percentOfPoints(points, maxPoints),
								 percentOfPoints(half1.points, half1.maxPoints),
								 percentOfPoints(half2.points,
												 half2.maxPoints) };
}

// A play that cannot be judged carries no percent: NaN is the value the rules
// already ignore, so the play is listed and neither passes nor demotes.
void
markNotJudgeable(ScoreAttempt& attempt)
{
	const auto none = std::numeric_limits<double>::quiet_NaN();
	attempt.overallWife = none;
	attempt.half1.wifePercent = none;
	attempt.half2.wifePercent = none;
}

} // namespace

auto
halvesSeparable(const Benchmark::Chart& chart, double rate) -> bool
{
	if (chart.layout == nullptr) {
		return true;
	}
	if (chart.bpm <= 0) {
		return false;
	}
	const NoteClock clock{ chart.bpm, 0.0 };
	// The halves are the ones a play is judged in: a note whose half the layout
	// leaves open takes its section's.
	auto notes = chart.layout->notes;
	for (auto& note : notes) {
		note.half = resolveNoteHalf(note, chart.layout->sections);
	}
	return splitByHalf(std::move(notes), clock, judgmentReachSeconds(rate))
	  .separated;
}

auto
isCountedPlay(const PlayFacts& facts) -> bool
{
	return withinOneOf(facts.groupRate, rateTolerance) &&
		   withinOneOf(facts.rate, rateTolerance) &&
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
					std::string_view playerCenterKeyHand,
					std::string_view trackId) -> ScoreAttempt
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
	attempt.scoring = chart.scoring;
	// The family of the chart's own version: a play of an earlier version keeps
	// the name that version had.
	if (const auto* family =
		  Benchmark::familyOfChart(Benchmark::families(), chart)) {
		attempt.familyName = family->titleStem;
	}
	attempt.hand = std::string(hand);
	attempt.bpm = chart.bpm;
	attempt.dateTime = facts.dateTime;
	attempt.overallWife = savedWife;
	attempt.xmlWife = savedWife;
	const auto& track = trackOrDefault(trackId);
	attempt.rate = facts.rate;
	attempt.judgeScale = facts.judgeScale;
	attempt.trackId = std::string(track.id);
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

	const auto timedReleases = scoresTimedReleases(chart);
	if (!attempt.hasReplay) {
		attempt.completion =
		  computeCompletion(facts, chart, handNoteCount, 0, false);
		// The saved accuracy knows nothing about the releases, so without a
		// replay there is no percent to trust.
		if (timedReleases) {
			markNotJudgeable(attempt);
		}
		return attempt;
	}

	std::set<NoteKey> handKeys;
	for (const auto& note : handNotes) {
		handKeys.insert(noteKey(note.col, note.noteRow));
	}
	const auto claims = claimsOf(*replay, handKeys);
	const bool lazerScoring =
	  chart.scoring == RulesetEngine::Family::OsuManiaLazer;
	const auto lazerWindowsMs =
	  lazerScoring ? lazerTapWindowsMs(track.od, track.windowScale)
				   : std::array<double, 6>{};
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
			  lazerScoring
				? lazerTapWeight(hit.offsetSeconds, lazerWindowsMs)
				: static_cast<double>(
					pointsFn(static_cast<float>(hit.offsetSeconds), 1.0F));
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
			const double points =
			  lazerScoring ? 0.0 : static_cast<double>(wife3MissPoints);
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

	attempt.overallWife =
	  lazerScoring ? lazerPercentFromPoints(overallPoints, handNoteCount)
				   : wifePercentFromPoints(overallPoints, handNoteCount);
	attempt.half1.hits = half1Hits;
	attempt.half1.wifePercent =
	  lazerScoring ? lazerPercentFromPoints(half1Points, half1Total)
				   : wifePercentFromPoints(half1Points, half1Total);
	attempt.half2.hits = half2Hits;
	attempt.half2.wifePercent =
	  lazerScoring ? lazerPercentFromPoints(half2Points, half2Total)
				   : wifePercentFromPoints(half2Points, half2Total);
	// The percents above come from presses alone. Under timed releases the
	// engine judges the hand again with its releases and replaces the three
	// percents; every other measure below stays measured from presses.
	if (timedReleases) {
		if (const auto percents = timedReleasePercents(
			  chart, handNotes, active, *replay, facts.rate, track.id)) {
			attempt.overallWife = percents->overall;
			attempt.half1.wifePercent = percents->half1;
			attempt.half2.wifePercent = percents->half2;
		} else {
			markNotJudgeable(attempt);
		}
	}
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
		auto first = evaluateHandAttempt(facts,
										 chart,
										 hand,
										 replay,
										 pointsFn,
										 playerCenterKeyHand,
										 tracks[0].id);
		const bool emitAllTracks =
		  first.hasReplay &&
		  chart.scoring == RulesetEngine::Family::OsuManiaLazer;
		attempts.push_back(std::move(first));
		if (emitAllTracks) {
			for (std::size_t i = 1; i < tracks.size(); ++i) {
				attempts.push_back(evaluateHandAttempt(facts,
													   chart,
													   hand,
													   replay,
													   pointsFn,
													   playerCenterKeyHand,
													   tracks[i].id));
			}
		}
	}
	return attempts;
}

} // namespace Training
