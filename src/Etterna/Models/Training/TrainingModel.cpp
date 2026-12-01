#include "TrainingModel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <utility>

namespace Training {

namespace {

bool
isFinite(double v)
{
	return std::isfinite(v);
}

// std::max and std::fmax drop a NaN operand. These return NaN when either
// operand is NaN, so a non-finite measurement can never satisfy or hide a
// threshold comparison.
double
maxPropagatingNan(double a, double b)
{
	if (std::isnan(a) || std::isnan(b)) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	return a > b ? a : b;
}

double
minPropagatingNan(double a, double b)
{
	if (std::isnan(a) || std::isnan(b)) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	return a < b ? a : b;
}

// Byte length of the Unicode white-space character that starts s, or 0. The
// date and grade text come from files that may carry padding of any kind, so
// the set is the full Unicode White_Space property in UTF-8, spelled out
// instead of asking the C library, whose answer depends on the locale.
std::size_t
leadingSpaceLength(std::string_view s)
{
	if (s.empty()) {
		return 0;
	}
	auto at = [&](std::size_t i) -> unsigned char {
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
std::size_t
trailingSpaceLength(std::string_view s)
{
	for (std::size_t len = 1; len <= 3 && len <= s.size(); ++len) {
		if (leadingSpaceLength(s.substr(s.size() - len)) == len) {
			return len;
		}
	}
	return 0;
}

std::string_view
trimSpace(std::string_view s)
{
	while (const std::size_t n = leadingSpaceLength(s)) {
		s.remove_prefix(n);
	}
	while (const std::size_t n = trailingSpaceLength(s)) {
		s.remove_suffix(n);
	}
	return s;
}

bool
isFailedGrade(std::string_view grade)
{
	constexpr std::string_view failed = "failed";
	const std::string_view g = trimSpace(grade);
	if (g.size() != failed.size()) {
		return false;
	}
	for (std::size_t i = 0; i < g.size(); ++i) {
		char c = g[i];
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		if (c != failed[i]) {
			return false;
		}
	}
	return true;
}

// The calendar day of a "YYYY-MM-DD HH:MM:SS" text: its first ten bytes after
// trimming. Shorter text is its own day.
std::string
extractDateDay(const std::string& dateTime)
{
	const std::string_view s = trimSpace(dateTime);
	return std::string(s.substr(0, 10));
}

void
addUniqueDay(std::vector<std::string>& days, const std::string& day)
{
	if (day.empty()) {
		return;
	}
	if (std::find(days.begin(), days.end(), day) != days.end()) {
		return;
	}
	days.push_back(day);
}

// The ratchet state of one hand while a pillar is replayed. Only progress
// leaves this unit.
struct HandState
{
	HandProgress progress;
	int consecutiveSoftFails = 0;
	// The hand has earned its next step; it takes it as soon as the other hand
	// allows. A hand that is ready has a cause.
	bool readyToAdvance = false;
	std::optional<EpochCause> readyCause;
};

HandState
newHandState(std::string_view hand)
{
	HandState state;
	state.progress.hand = std::string(hand);
	return state;
}

bool
hasFiniteMetrics(const ScoreAttempt& a)
{
	if (!isFinite(a.completion) || !isFinite(a.overallWife) ||
		!isFinite(a.half1.wifePercent) || !isFinite(a.half2.wifePercent)) {
		return false;
	}
	if (a.hasReplay) {
		if (!isFinite(a.fingerSpreadGapMs) || !isFinite(a.maxFingerCbShare)) {
			return false;
		}
		for (const ColumnMetric& c : a.columns) {
			if (c.hits > 0 && !isFinite(c.sdMs)) {
				return false;
			}
		}
	}
	return true;
}

// A finger spread gap fails a play only when one of the hand's two fingers is
// also noisy: two steady fingers with different means are a stable play. When
// neither finger has hits (synthetic input), the gap alone decides. A column
// with no hits may carry a NaN deviation; the NaN-propagating maximum then
// makes the comparison false, so such a play is not failed on the gap.
bool
exceedsSpreadGapGate(const ScoreAttempt& a)
{
	if (!a.hasReplay || a.fingerSpreadGapMs <= maxCleanSpreadGapMs) {
		return false;
	}
	const std::size_t first = a.hand == handRight ? 2 : 0;
	const ColumnMetric& cA = a.columns[first];
	const ColumnMetric& cB = a.columns[first + 1];
	if (cA.hits > 0 || cB.hits > 0) {
		return maxPropagatingNan(cA.sdMs, cB.sdMs) > cleanSpreadSdCeilingMs;
	}
	return true;
}

PassCheck
checkCleanPass(const ScoreAttempt& a)
{
	if (!hasFiniteMetrics(a)) {
		return PassCheck::NonFiniteMetrics;
	}
	if (isFailedGrade(a.grade)) {
		return PassCheck::FailedGrade;
	}
	if (!a.etternaValid) {
		return PassCheck::InvalidatedScore;
	}
	if (a.completion < minCompletionRatio) {
		return PassCheck::IncompletePlay;
	}
	if (a.tensionFlagged) {
		return PassCheck::TensionFlagged;
	}
	if (a.overallWife < cleanPassWifeMin ||
		a.half1.wifePercent < cleanPassWifeMin ||
		a.half2.wifePercent < cleanPassWifeMin) {
		return PassCheck::BelowWifeFloor;
	}
	if (a.hasReplay) {
		if (exceedsSpreadGapGate(a)) {
			return PassCheck::SpreadGapExceeded;
		}
		if (a.maxFingerCbShare >= maxCleanCbShare) {
			return PassCheck::CbShareExceeded;
		}
		if (a.orderSwaps != 0) {
			return PassCheck::OrderSwapsDetected;
		}
	}
	return PassCheck::CleanPass;
}

// Hard demotion looks only at accuracy and finger errors. Grade and validity
// are not demotion triggers: they only withhold a pass.
std::optional<EpochCause>
checkHardDemote(const ScoreAttempt& a)
{
	if (a.overallWife < demoteOverallWifeMin) {
		return EpochCause::OverallWifeLow;
	}
	if (a.half1.wifePercent < demoteHalfWifeMin) {
		return EpochCause::Half1WifeLow;
	}
	if (a.half2.wifePercent < demoteHalfWifeMin) {
		return EpochCause::Half2WifeLow;
	}
	if (a.hasReplay && a.orderSwaps >= demoteOrderSwapsMin) {
		return EpochCause::OrderSwaps;
	}
	if (a.hasReplay && a.maxFingerCbShare > demoteMaxCbShare) {
		return EpochCause::CbShareHigh;
	}
	return std::nullopt;
}

void
resetHandOnDemote(HandState& h,
				  int fromBpm,
				  int toBpm,
				  const std::string& at,
				  const std::string& scoreKey,
				  EpochCause cause,
				  const std::string& causeHand,
				  int causeBpm)
{
	h.progress.workingBpm = toBpm;
	h.progress.currentEpoch++;
	h.progress.epochStartedAt = at;
	h.progress.passDaysAtWorking.clear();
	h.progress.cappedByOtherHand = false;
	h.readyToAdvance = false;
	h.readyCause.reset();
	h.consecutiveSoftFails = 0;

	EpochEvent event;
	event.epochIndex = h.progress.currentEpoch;
	event.startedAt = at;
	event.fromBpm = fromBpm;
	event.toBpm = toBpm;
	event.type = EpochEventType::Demote;
	event.scoreKey = scoreKey;
	event.cause = cause;
	event.causeHand = causeHand;
	event.causeBpm = causeBpm;
	h.progress.epochs.push_back(std::move(event));
}

// Demotes cur one step and pulls other down to within one step of it, so the
// hands never drift more than one step apart.
void
applyDemote(HandState& cur,
			HandState& other,
			const ScoreAttempt& a,
			EpochCause cause)
{
	const int fromBpm = cur.progress.workingBpm;
	const int toBpm = std::max(minBpm, fromBpm - bpmStep);
	resetHandOnDemote(
	  cur, fromBpm, toBpm, a.dateTime, a.scoreKey, cause, std::string(), 0);

	const int maxOther = toBpm + bpmStep;
	if (other.progress.workingBpm > maxOther) {
		resetHandOnDemote(other,
						  other.progress.workingBpm,
						  maxOther,
						  a.dateTime,
						  a.scoreKey,
						  EpochCause::OtherHandDemoted,
						  cur.progress.hand,
						  toBpm);
	}
}

bool
tryAdvance(HandState& cur,
		   const HandState& other,
		   const std::string& at,
		   const std::string& scoreKey,
		   EpochCause cause,
		   const std::string& causeHand,
		   int causeBpm)
{
	if (cur.progress.workingBpm >= maxBpm) {
		cur.readyToAdvance = false;
		cur.progress.cappedByOtherHand = false;
		return false;
	}
	if (cur.progress.workingBpm >= other.progress.workingBpm + bpmStep) {
		cur.progress.cappedByOtherHand = true;
		return false;
	}
	const int fromBpm = cur.progress.workingBpm;
	const int toBpm = std::min(maxBpm, fromBpm + bpmStep);
	cur.progress.workingBpm = toBpm;
	if (toBpm > cur.progress.peakVerifiedBpm) {
		cur.progress.peakVerifiedBpm = toBpm;
	}
	cur.progress.cappedByOtherHand = false;
	cur.readyToAdvance = false;
	cur.readyCause.reset();
	cur.progress.passDaysAtWorking.clear();
	cur.consecutiveSoftFails = 0;

	EpochEvent event;
	event.epochIndex = cur.progress.currentEpoch;
	event.startedAt = at;
	event.fromBpm = fromBpm;
	event.toBpm = toBpm;
	event.type = EpochEventType::Advance;
	event.scoreKey = scoreKey;
	event.cause = cause;
	event.causeHand = causeHand;
	event.causeBpm = causeBpm;
	cur.progress.epochs.push_back(std::move(event));
	return true;
}

// A hand that earned its step and waits behind the other hand takes it the
// moment the other hand catches up.
void
unlockOtherHand(HandState& other,
				const HandState& advanced,
				const std::string& at,
				const std::string& scoreKey)
{
	if (!other.readyToAdvance || !other.progress.cappedByOtherHand) {
		return;
	}
	tryAdvance(other,
			   advanced,
			   at,
			   scoreKey,
			   EpochCause::OtherHandAdvanced,
			   advanced.progress.hand,
			   advanced.progress.workingBpm);
}

void
recordCleanPass(HandState& cur, HandState& other, ScoreAttempt& a)
{
	addUniqueDay(cur.progress.passDaysAtWorking, extractDateDay(a.dateTime));

	const bool fastTrack = a.overallWife >= fastTrackWifeMin &&
						   a.half1.wifePercent >= fastTrackWifeMin &&
						   a.half2.wifePercent >= fastTrackWifeMin;
	const int passDays =
	  static_cast<int>(cur.progress.passDaysAtWorking.size());
	const bool twoDays = passDays >= passDaysToAdvance;

	if (cur.progress.workingBpm >= maxBpm) {
		a.verdict.kind = VerdictKind::CleanPassAtMaxBpm;
		return;
	}
	if (!fastTrack && !twoDays && !cur.readyToAdvance) {
		a.verdict.kind = VerdictKind::CleanPassProgress;
		a.verdict.passDays = passDays;
		a.verdict.workingBpm = cur.progress.workingBpm;
		return;
	}

	// A hand that is already ready keeps the cause that made it ready.
	EpochCause cause = EpochCause::TwoPassDays;
	if (fastTrack) {
		cause = EpochCause::FastTrack;
	} else if (!twoDays && cur.readyCause) {
		cause = *cur.readyCause;
	}
	cur.readyToAdvance = true;
	cur.readyCause = cause;

	if (tryAdvance(
		  cur, other, a.dateTime, a.scoreKey, cause, std::string(), 0)) {
		a.verdict.kind = VerdictKind::Advanced;
		a.verdict.cause = cause;
		a.verdict.workingBpm = cur.progress.workingBpm;
		unlockOtherHand(other, cur, a.dateTime, a.scoreKey);
		return;
	}
	a.verdict.kind = VerdictKind::CappedByOtherHand;
	a.verdict.workingBpm = cur.progress.workingBpm;
	a.verdict.otherHand = other.progress.hand;
	a.verdict.otherHandBpm = other.progress.workingBpm;
}

ScoreAttempt
applyAttempt(const ScoreAttempt& attempt, HandState& cur, HandState& other)
{
	ScoreAttempt a = attempt;

	// The latest values are display state and are kept for every attempt with a
	// usable number, whether or not the attempt counts toward the ratchet.
	if (isFinite(a.half1.wifePercent)) {
		cur.progress.latestHalf1Wife = a.half1.wifePercent;
	}
	if (isFinite(a.half2.wifePercent)) {
		cur.progress.latestHalf2Wife = a.half2.wifePercent;
	}
	if (a.hasReplay && isFinite(a.fingerSpreadGapMs)) {
		cur.progress.latestSpreadGapMs = a.fingerSpreadGapMs;
	}

	const PassCheck check = checkCleanPass(a);
	const bool pass = check == PassCheck::CleanPass;
	a.qualifiesPass = pass;
	a.triggersDemote = false;
	a.verdict = AttemptVerdict();

	if (!hasFiniteMetrics(a)) {
		a.verdict.kind = VerdictKind::NonFiniteIgnored;
		return a;
	}

	// A play at another tempo says nothing about the working tempo; it leaves
	// the soft-fail streak and the pass days alone.
	if (a.bpm != cur.progress.workingBpm) {
		a.verdict.kind = VerdictKind::OffWorkingBpm;
		a.verdict.passCheck = check;
		a.verdict.workingBpm = cur.progress.workingBpm;
		return a;
	}

	if (a.completion < minCompletionRatio) {
		a.verdict.kind = VerdictKind::IncompleteIgnored;
		return a;
	}

	if (const std::optional<EpochCause> cause = checkHardDemote(a)) {
		a.triggersDemote = true;
		a.verdict.kind = VerdictKind::Demoted;
		a.verdict.cause = *cause;
		applyDemote(cur, other, a, *cause);
		return a;
	}

	const bool softFail = a.tensionFlagged || exceedsSpreadGapGate(a);
	if (softFail) {
		cur.consecutiveSoftFails++;
		if (cur.consecutiveSoftFails >= softFailStreakLimit) {
			a.triggersDemote = true;
			a.verdict.kind = VerdictKind::Demoted;
			a.verdict.cause = EpochCause::SoftFailStreak;
			applyDemote(cur, other, a, EpochCause::SoftFailStreak);
			return a;
		}
		a.verdict.kind = VerdictKind::SoftFailWarning;
		a.verdict.passCheck = check;
		return a;
	}
	cur.consecutiveSoftFails = 0;

	if (!pass) {
		a.verdict.kind = VerdictKind::NotPassed;
		a.verdict.passCheck = check;
		return a;
	}

	recordCleanPass(cur, other, a);
	return a;
}

void
finalizeHandProgress(HandState& cur)
{
	HandProgress& p = cur.progress;
	if (p.workingBpm >= maxBpm) {
		p.progressToNext = 1.0;
		p.nextGate = NextGateKind::Mastered;
		return;
	}
	if (p.cappedByOtherHand) {
		p.progressToNext = 1.0;
		p.nextGate = NextGateKind::LockedByOtherHand;
		return;
	}
	const double days = static_cast<double>(p.passDaysAtWorking.size());
	p.progressToNext =
	  std::min(1.0, days / static_cast<double>(passDaysToAdvance));
	p.nextGate = NextGateKind::PassDays;
}

GatingKind
buildGatingKind(const HandProgress& left,
				const HandProgress& right,
				int unlocked)
{
	if (left.cappedByOtherHand) {
		return GatingKind::LeftCapped;
	}
	if (right.cappedByOtherHand) {
		return GatingKind::RightCapped;
	}
	if (left.workingBpm < right.workingBpm) {
		return GatingKind::LeftPacing;
	}
	if (right.workingBpm < left.workingBpm) {
		return GatingKind::RightPacing;
	}
	if (unlocked >= maxBpm) {
		return GatingKind::BothMastered;
	}
	return GatingKind::Balanced;
}

std::pair<PillarSummary, std::vector<ScoreAttempt>>
evaluatePillar(std::string_view pillarId,
			   const std::vector<ScoreAttempt>& attempts)
{
	HandState left = newHandState(handLeft);
	HandState right = newHandState(handRight);
	std::vector<ScoreAttempt> annotated;
	annotated.reserve(attempts.size());

	for (const ScoreAttempt& a : attempts) {
		if (a.hand == handRight) {
			annotated.push_back(applyAttempt(a, right, left));
		} else {
			annotated.push_back(applyAttempt(a, left, right));
		}
	}

	finalizeHandProgress(left);
	finalizeHandProgress(right);

	const int unlocked =
	  std::min(left.progress.workingBpm, right.progress.workingBpm);
	const int peak =
	  std::min(left.progress.peakVerifiedBpm, right.progress.peakVerifiedBpm);

	PillarSummary summary;
	summary.id = std::string(pillarId);
	summary.left = left.progress;
	summary.right = right.progress;
	summary.unlockedWorkingBpm = unlocked;
	summary.peakVerifiedBpm = peak;
	summary.workingRating = bpmToRating(static_cast<double>(unlocked));
	summary.peakRating = bpmToRating(static_cast<double>(peak));
	summary.rankIndex = rankForRating(summary.workingRating).index;
	summary.gating = buildGatingKind(left.progress, right.progress, unlocked);
	summary.totalAttempts = static_cast<int>(annotated.size());
	return { std::move(summary), std::move(annotated) };
}

} // namespace

double
bpmToRating(double bpm)
{
	const RatingAnchor& first = ratingAnchors.front();
	const RatingAnchor& last = ratingAnchors.back();
	const double clamped =
	  maxPropagatingNan(static_cast<double>(first.bpm),
						minPropagatingNan(static_cast<double>(last.bpm), bpm));

	std::size_t segment = 0;
	while (segment + 2 < ratingAnchors.size() &&
		   clamped > static_cast<double>(ratingAnchors[segment + 1].bpm)) {
		++segment;
	}
	const RatingAnchor& lo = ratingAnchors[segment];
	const RatingAnchor& hi = ratingAnchors[segment + 1];
	// One division for the slope, then one multiply and one add, in this
	// order: the rounding of the result depends on it.
	const double slope =
	  (hi.rating - lo.rating) / static_cast<double>(hi.bpm - lo.bpm);
	return lo.rating + (clamped - static_cast<double>(lo.bpm)) * slope;
}

RankPosition
rankForRating(double rating)
{
	int index = 0;
	for (std::size_t i = 0; i < rankTiers.size(); ++i) {
		if (rating >= rankTiers[i].minRating) {
			index = static_cast<int>(i);
		}
	}
	const RankTier& cur = rankTiers[static_cast<std::size_t>(index)];
	RankPosition pos;
	pos.index = index;
	if (static_cast<std::size_t>(index) + 1 == rankTiers.size()) {
		pos.nextIndex = index;
		pos.nextRating = cur.minRating;
		pos.progress = 1.0;
		return pos;
	}
	const RankTier& next = rankTiers[static_cast<std::size_t>(index) + 1];
	pos.nextIndex = index + 1;
	pos.nextRating = next.minRating;
	const double span = next.minRating - cur.minRating;
	if (span <= 0.0) {
		pos.progress = 1.0;
		return pos;
	}
	const double pct = (rating - cur.minRating) / span;
	pos.progress = maxPropagatingNan(0.0, minPropagatingNan(1.0, pct));
	return pos;
}

RatingSummary
computeRatingSummary(const std::vector<PillarSummary>& pillars)
{
	RatingSummary out;
	if (pillars.empty()) {
		const double floorRating = ratingAnchors.front().rating;
		const RankPosition pos = rankForRating(floorRating);
		out.workingRating = floorRating;
		out.peakRating = floorRating;
		out.workingHarmonicBpm = static_cast<double>(minBpm);
		out.peakHarmonicBpm = static_cast<double>(minBpm);
		out.rankIndex = pos.index;
		out.nextRankIndex = pos.nextIndex;
		out.nextRankRating = pos.nextRating;
		out.progressToNextRank = pos.progress;
		return out;
	}

	double invWork = 0.0;
	double invPeak = 0.0;
	for (const PillarSummary& p : pillars) {
		const double w = std::max(static_cast<double>(minBpm),
								  static_cast<double>(p.unlockedWorkingBpm));
		const double pk = std::max(w, static_cast<double>(p.peakVerifiedBpm));
		invWork += 1.0 / w;
		invPeak += 1.0 / pk;
	}

	const double n = static_cast<double>(pillars.size());
	out.workingHarmonicBpm = n / invWork;
	out.peakHarmonicBpm = n / invPeak;
	out.workingRating = bpmToRating(out.workingHarmonicBpm);
	out.peakRating = bpmToRating(out.peakHarmonicBpm);
	const RankPosition pos = rankForRating(out.workingRating);
	out.rankIndex = pos.index;
	out.nextRankIndex = pos.nextIndex;
	out.nextRankRating = pos.nextRating;
	out.progressToNextRank = pos.progress;
	return out;
}

void
sortAttemptsChronologically(std::vector<ScoreAttempt>& attempts)
{
	std::stable_sort(attempts.begin(),
					 attempts.end(),
					 [](const ScoreAttempt& a, const ScoreAttempt& b) {
						 if (a.dateTime != b.dateTime) {
							 return a.dateTime < b.dateTime;
						 }
						 if (a.scoreKey != b.scoreKey) {
							 return a.scoreKey < b.scoreKey;
						 }
						 return a.hand < b.hand;
					 });
}

EvaluationResult
evaluateAll(const std::vector<ScoreAttempt>& attempts)
{
	std::map<std::string, std::vector<ScoreAttempt>> byPillar;
	for (std::string_view id : pillarIds) {
		byPillar[std::string(id)];
	}
	for (const ScoreAttempt& a : attempts) {
		const auto it = byPillar.find(a.pillarId);
		if (it != byPillar.end()) {
			it->second.push_back(a);
		}
	}

	EvaluationResult result;
	result.pillars.reserve(pillarIds.size());
	for (std::string_view id : pillarIds) {
		std::vector<ScoreAttempt>& list = byPillar[std::string(id)];
		sortAttemptsChronologically(list);
		auto [summary, annotated] = evaluatePillar(id, list);
		result.pillars.push_back(std::move(summary));
		result.attemptsByPillar[std::string(id)] = std::move(annotated);
	}
	result.rating = computeRatingSummary(result.pillars);
	return result;
}

} // namespace Training
