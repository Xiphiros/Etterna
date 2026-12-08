#include "TrainingModel.h"

#include "CenterKeyHand.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <utility>

namespace Training {

namespace {

auto
isFinite(double v) -> bool
{
	return std::isfinite(v);
}

// std::fmax drops a NaN operand; std::max keeps or drops it depending on the
// argument order. These return NaN when either operand is NaN, so a non-finite
// measurement can never satisfy or hide a threshold comparison.
auto
maxPropagatingNan(double a, double b) -> double
{
	if (std::isnan(a) || std::isnan(b)) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	return a > b ? a : b;
}

auto
minPropagatingNan(double a, double b) -> double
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
auto
leadingSpaceLength(std::string_view s) -> std::size_t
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

// The value of the len ASCII digits of s starting at at, or -1 when the range
// is out of bounds or holds any other byte.
auto
digitsValue(std::string_view s, std::size_t at, std::size_t len) -> int
{
	if (at > s.size() || len > s.size() - at) {
		return -1;
	}
	int value = 0;
	for (std::size_t i = at; i < at + len; ++i) {
		if (s[i] < '0' || s[i] > '9') {
			return -1;
		}
		value = value * 10 + (s[i] - '0');
	}
	return value;
}

auto
daysInMonth(int year, int month) -> int
{
	constexpr std::array<int, 12> lengths = { 31, 28, 31, 30, 31, 30,
											  31, 31, 30, 31, 30, 31 };
	const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
	if (month == 2 && leap) {
		return 29;
	}
	return lengths[static_cast<std::size_t>(month - 1)];
}

// "YYYY-MM-DD" of a year 0 to 9999, built byte by byte so the text cannot
// depend on the locale.
auto
formatDate(int year, int month, int day) -> std::string
{
	std::string out = "0000-00-00";
	out[0] = static_cast<char>('0' + year / 1000 % 10);
	out[1] = static_cast<char>('0' + year / 100 % 10);
	out[2] = static_cast<char>('0' + year / 10 % 10);
	out[3] = static_cast<char>('0' + year % 10);
	out[5] = static_cast<char>('0' + month / 10);
	out[6] = static_cast<char>('0' + month % 10);
	out[8] = static_cast<char>('0' + day / 10);
	out[9] = static_cast<char>('0' + day % 10);
	return out;
}

} // namespace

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

auto
playDayOf(std::string_view dateTime, int dayStartHour) -> std::string
{
	const std::string_view text = trimSpace(dateTime);
	std::string own(text.substr(0, 10));

	const int startHour = clampDayStartHour(dayStartHour);
	// "YYYY-MM-DD HH" is the shortest text that carries an hour.
	if (startHour == 0 || text.size() < 13 || text[4] != '-' ||
		text[7] != '-' || text[10] != ' ') {
		return own;
	}
	int year = digitsValue(text, 0, 4);
	int month = digitsValue(text, 5, 2);
	int day = digitsValue(text, 8, 2);
	const int hour = digitsValue(text, 11, 2);
	if (year < 0 || month < 1 || month > 12 || day < 1 ||
		day > daysInMonth(year, month) || hour < 0 || hour >= startHour) {
		return own;
	}

	if (day > 1) {
		--day;
	} else if (month > 1) {
		--month;
		day = daysInMonth(year, month);
	} else if (year > 0) {
		--year;
		month = 12;
		day = 31;
	} else {
		// Year 0000 has no earlier date to format.
		return own;
	}
	return formatDate(year, month, day);
}

namespace {

auto
isFailedGrade(std::string_view grade) -> bool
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
	// Set while the hand has earned its next step and waits for the other hand
	// to allow it; the value is what earned it.
	std::optional<EpochCause> readyCause;
};

auto
newHandState(std::string_view hand) -> HandState
{
	HandState state;
	state.progress.hand = std::string(hand);
	return state;
}

// The three finger fields are read only when the attempt was measured from a
// replay and its hand has finger measures. A hand without them (a seven-key
// hand has three or four columns) counts on the overall percent and both
// halves alone, and its column list is never read as a pair of fingers.
auto
usesFingerMeasures(const ScoreAttempt& a) -> bool
{
	return a.hasReplay && a.hasFingerMeasures;
}

auto
hasFiniteMetrics(const ScoreAttempt& a) -> bool
{
	if (!isFinite(a.completion) || !isFinite(a.overallWife) ||
		!isFinite(a.half1.wifePercent) || !isFinite(a.half2.wifePercent)) {
		return false;
	}
	if (usesFingerMeasures(a) &&
		(!isFinite(a.fingerSpreadGapMs) || !isFinite(a.maxFingerCbShare))) {
		return false;
	}
	if (a.hasReplay) {
		for (const ColumnMetric& c : a.columns) {
			if (c.hits > 0 && !isFinite(c.sdMs)) {
				return false;
			}
		}
	}
	return true;
}

// A finger spread gap fails a play only when one of the hand's two fingers is
// also noisy: two steady fingers whose deviations differ are a stable play.
// When neither finger has hits (synthetic input), the gap alone decides. A
// column with no hits may carry a NaN deviation; the NaN-propagating maximum
// then makes the comparison false, so such a play is not failed on the gap.
// The two fingers are columns 0 and 1 for the left hand and 2 and 3 for the
// right, which holds for a four-key attempt only; an attempt without finger
// measures never reaches the column lookup.
auto
exceedsSpreadGapGate(const ScoreAttempt& a) -> bool
{
	if (!usesFingerMeasures(a) || a.fingerSpreadGapMs <= maxCleanSpreadGapMs) {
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

auto
checkCleanPass(const ScoreAttempt& a) -> PassCheck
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
	const double cleanPass = passThresholdsFor(a.scoring).cleanPass;
	if (a.overallWife < cleanPass || a.half1.wifePercent < cleanPass ||
		a.half2.wifePercent < cleanPass) {
		return PassCheck::BelowWifeFloor;
	}
	if (usesFingerMeasures(a)) {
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
auto
checkHardDemote(const ScoreAttempt& a) -> std::optional<EpochCause>
{
	const PassThresholds thresholds = passThresholdsFor(a.scoring);
	if (a.overallWife < thresholds.demoteOverall) {
		return EpochCause::OverallWifeLow;
	}
	if (a.half1.wifePercent < thresholds.demoteHalf) {
		return EpochCause::Half1WifeLow;
	}
	if (a.half2.wifePercent < thresholds.demoteHalf) {
		return EpochCause::Half2WifeLow;
	}
	if (usesFingerMeasures(a) && a.orderSwaps >= demoteOrderSwapsMin) {
		return EpochCause::OrderSwaps;
	}
	if (usesFingerMeasures(a) && a.maxFingerCbShare > demoteMaxCbShare) {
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

// How many tempo steps a hard failure moves a hand down. The overall score
// alone decides, whichever check named the failure. It is compared with the
// constant directly, with no derived sum, so the edge is exact.
auto
hardDemoteSteps(const ScoreAttempt& a) -> int
{
	return a.overallWife < passThresholdsFor(a.scoring).veryRough
			 ? demoteStepsVeryRough
			 : demoteStepsHard;
}

// Demotes cur by the given number of steps, never below minBpm, and pulls
// other down to within one step of it, so the hands never drift more than one
// step apart. The attempt's verdict states cur's tempo after the move, and
// names other with its tempo after the pull only when other was pulled.
void
applyDemote(HandState& cur,
			HandState& other,
			ScoreAttempt& a,
			EpochCause cause,
			int steps)
{
	const int fromBpm = cur.progress.workingBpm;
	const int toBpm = std::max(minBpm, fromBpm - steps * bpmStep);
	resetHandOnDemote(
	  cur, fromBpm, toBpm, a.dateTime, a.scoreKey, cause, std::string(), 0);
	a.verdict.workingBpm = toBpm;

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
		a.verdict.otherHand = other.progress.hand;
		a.verdict.otherHandBpm = other.progress.workingBpm;
	}
}

auto
tryAdvance(HandState& cur,
		   const HandState& other,
		   const std::string& at,
		   const std::string& scoreKey,
		   EpochCause cause,
		   const std::string& causeHand,
		   int causeBpm) -> bool
{
	if (cur.progress.workingBpm >= maxBpm) {
		cur.readyCause.reset();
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

// Closes the hand for the play day of its miss. An attempt with no usable play
// day closes nothing. resetHandOnDemote does not call this, so a pull by the
// other hand leaves the closed day as it was.
void
closeDay(HandState& h, const std::string& day)
{
	if (!day.empty()) {
		h.progress.closedDay = day;
	}
}

// A hand that earned its step and waits behind the other hand takes it the
// moment the other hand catches up. Returns whether the waiting hand moved up.
auto
unlockOtherHand(HandState& other,
				const HandState& advanced,
				const std::string& at,
				const std::string& scoreKey) -> bool
{
	if (!other.readyCause || !other.progress.cappedByOtherHand) {
		return false;
	}
	return tryAdvance(other,
					  advanced,
					  at,
					  scoreKey,
					  EpochCause::OtherHandAdvanced,
					  advanced.progress.hand,
					  advanced.progress.workingBpm);
}

void
recordCleanPass(HandState& cur,
				HandState& other,
				ScoreAttempt& a,
				int dayStartHour)
{
	addUniqueDay(cur.progress.passDaysAtWorking,
				 playDayOf(a.dateTime, dayStartHour));

	const double fastTrackMin = passThresholdsFor(a.scoring).fastTrack;
	const bool fastTrack = a.overallWife >= fastTrackMin &&
						   a.half1.wifePercent >= fastTrackMin &&
						   a.half2.wifePercent >= fastTrackMin;
	const int passDays =
	  static_cast<int>(cur.progress.passDaysAtWorking.size());
	const bool twoDays = passDays >= passDaysToAdvance;

	if (cur.progress.workingBpm >= maxBpm) {
		a.verdict.kind = VerdictKind::CleanPassAtMaxBpm;
		return;
	}
	if (!fastTrack && !twoDays && !cur.readyCause) {
		a.verdict.kind = VerdictKind::CleanPassProgress;
		a.verdict.passDays = passDays;
		a.verdict.workingBpm = cur.progress.workingBpm;
		return;
	}

	// A pass that is neither a fast track nor the deciding pass day advances an
	// already-ready hand with the cause that made it ready.
	EpochCause cause = EpochCause::TwoPassDays;
	if (fastTrack) {
		cause = EpochCause::FastTrack;
	} else if (!twoDays && cur.readyCause) {
		cause = *cur.readyCause;
	}
	cur.readyCause = cause;

	if (tryAdvance(
		  cur, other, a.dateTime, a.scoreKey, cause, std::string(), 0)) {
		a.verdict.kind = VerdictKind::Advanced;
		a.verdict.cause = cause;
		a.verdict.workingBpm = cur.progress.workingBpm;
		if (unlockOtherHand(other, cur, a.dateTime, a.scoreKey)) {
			a.verdict.otherHand = other.progress.hand;
			a.verdict.otherHandBpm = other.progress.workingBpm;
		}
		return;
	}
	a.verdict.kind = VerdictKind::CappedByOtherHand;
	a.verdict.workingBpm = cur.progress.workingBpm;
	a.verdict.otherHand = other.progress.hand;
	a.verdict.otherHandBpm = other.progress.workingBpm;
}

// Applies one attempt to the hand it was played with and fills in the
// attempt's own verdict fields.
void
applyAttempt(ScoreAttempt& a,
			 HandState& cur,
			 HandState& other,
			 int dayStartHour)
{
	// The latest values are display state and are kept for every attempt with a
	// usable number, whether or not the attempt counts toward the ratchet.
	if (isFinite(a.half1.wifePercent)) {
		cur.progress.latestHalf1Wife = a.half1.wifePercent;
	}
	if (isFinite(a.half2.wifePercent)) {
		cur.progress.latestHalf2Wife = a.half2.wifePercent;
	}
	if (usesFingerMeasures(a) && isFinite(a.fingerSpreadGapMs)) {
		cur.progress.latestSpreadGapMs = a.fingerSpreadGapMs;
	}

	const PassCheck check = checkCleanPass(a);
	const bool pass = check == PassCheck::CleanPass;
	a.qualifiesPass = pass;
	a.triggersDemote = false;
	a.verdict = AttemptVerdict();

	if (!hasFiniteMetrics(a)) {
		a.verdict.kind = VerdictKind::NonFiniteIgnored;
		return;
	}

	// The closed-day check precedes the tempo, completion and failure checks,
	// so every attempt of a closed play day reads ClosedForDay: one at the
	// tempo the miss moved the hand to, and one at the old tempo, which would
	// otherwise read OffWorkingBpm.
	const std::string day = playDayOf(a.dateTime, dayStartHour);
	if (!day.empty() && day == cur.progress.closedDay) {
		a.verdict.kind = VerdictKind::ClosedForDay;
		a.verdict.passCheck = check;
		a.verdict.workingBpm = cur.progress.workingBpm;
		return;
	}

	// A play at another tempo says nothing about the working tempo; it leaves
	// the soft-fail streak and the pass days alone.
	if (a.bpm != cur.progress.workingBpm) {
		a.verdict.kind = VerdictKind::OffWorkingBpm;
		a.verdict.passCheck = check;
		a.verdict.workingBpm = cur.progress.workingBpm;
		return;
	}

	if (a.completion < minCompletionRatio) {
		a.verdict.kind = VerdictKind::IncompleteIgnored;
		return;
	}

	if (const std::optional<EpochCause> cause = checkHardDemote(a)) {
		a.triggersDemote = true;
		a.verdict.kind = VerdictKind::Demoted;
		a.verdict.cause = *cause;
		applyDemote(cur, other, a, *cause, hardDemoteSteps(a));
		closeDay(cur, day);
		return;
	}

	const bool softFail = a.tensionFlagged || exceedsSpreadGapGate(a);
	if (softFail) {
		cur.consecutiveSoftFails++;
		closeDay(cur, day);
		if (cur.consecutiveSoftFails >= softFailStreakLimit) {
			a.triggersDemote = true;
			a.verdict.kind = VerdictKind::Demoted;
			a.verdict.cause = EpochCause::SoftFailStreak;
			applyDemote(
			  cur, other, a, EpochCause::SoftFailStreak, demoteStepsSoftStreak);
			return;
		}
		a.verdict.kind = VerdictKind::SoftFailWarning;
		a.verdict.passCheck = check;
		return;
	}
	cur.consecutiveSoftFails = 0;

	if (!pass) {
		a.verdict.kind = VerdictKind::NotPassed;
		a.verdict.passCheck = check;
		return;
	}

	recordCleanPass(cur, other, a, dayStartHour);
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

auto
buildGatingKind(const HandProgress& left,
				const HandProgress& right,
				int unlocked) -> GatingKind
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

// Replays one pillar's attempts, already in evaluation order, and returns its
// summary together with the same attempts annotated in place.
auto
evaluatePillar(std::string_view pillarId,
			   std::vector<ScoreAttempt> attempts,
			   int dayStartHour)
  -> std::pair<PillarSummary, std::vector<ScoreAttempt>>
{
	HandState left = newHandState(handLeft);
	HandState right = newHandState(handRight);

	for (ScoreAttempt& a : attempts) {
		if (a.hand == handRight) {
			applyAttempt(a, right, left, dayStartHour);
		} else {
			applyAttempt(a, left, right, dayStartHour);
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
	summary.totalAttempts = static_cast<int>(attempts.size());
	return { std::move(summary), std::move(attempts) };
}

// The pillar summaries that count toward the overall rating. Every pillar
// counts, so a pillar the player never played stands at the lowest tempo and
// holds the rating down. This is the one place that decides which pillars
// count: a rule that skips unplayed pillars, or counts a fixed subset, changes
// only this function.
auto
pillarsForRating(const std::vector<PillarSummary>& pillars)
  -> std::vector<PillarSummary>
{
	return pillars;
}

using AttemptBuckets = std::map<std::string, std::vector<ScoreAttempt>>;

// An empty bucket for every entry, so an entry without attempts has a list.
template<std::size_t N>
void
openBuckets(const std::array<LayoutPillarDef, N>& defs, AttemptBuckets& buckets)
{
	for (const LayoutPillarDef& def : defs) {
		buckets[layoutPillarId(def.pillarId, def.centerKeyHand)];
	}
}

// Moves the attempt into the bucket of the entry its pillar id and center-key
// hand name. Returns false, leaving the attempt alone, when no entry does.
template<std::size_t N>
auto
routeToEntry(ScoreAttempt& a,
			 const std::array<LayoutPillarDef, N>& defs,
			 AttemptBuckets& buckets) -> bool
{
	for (const LayoutPillarDef& def : defs) {
		if (a.pillarId == def.pillarId &&
			a.centerKeyHand == def.centerKeyHand) {
			buckets[layoutPillarId(def.pillarId, def.centerKeyHand)].push_back(
			  std::move(a));
			return true;
		}
	}
	return false;
}

// Replays the attempts of every entry as one pillar and appends the summaries,
// in the order of defs, to summaries and the annotated attempts to annotated.
template<std::size_t N>
void
evaluateEntries(const std::array<LayoutPillarDef, N>& defs,
				AttemptBuckets& buckets,
				int dayStartHour,
				std::vector<PillarSummary>& summaries,
				AttemptBuckets& annotated)
{
	summaries.reserve(defs.size());
	for (const LayoutPillarDef& def : defs) {
		const std::string id = layoutPillarId(def.pillarId, def.centerKeyHand);
		std::vector<ScoreAttempt> list = std::move(buckets[id]);
		sortAttemptsChronologically(list);
		auto [summary, annotatedList] =
		  evaluatePillar(id, std::move(list), dayStartHour);
		summary.centerKeyHand = std::string(def.centerKeyHand);
		summaries.push_back(std::move(summary));
		annotated[id] = std::move(annotatedList);
	}
}

} // namespace

auto
bpmToRating(double bpm) -> double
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
	const double slope =
	  (hi.rating - lo.rating) / static_cast<double>(hi.bpm - lo.bpm);
	// The product passes through a volatile so it is rounded before the add.
	// A compiler that fuses a multiply and an add (gcc and clang on targets
	// with FMA, such as arm64) rounds once and can change the last bit, and
	// rank boundaries compare that bit.
	const volatile double rise =
	  (clamped - static_cast<double>(lo.bpm)) * slope;
	return lo.rating + rise;
}

auto
rankForRating(double rating) -> RankPosition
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
	// The ranks ascend strictly (static_assert in the header), so the span is
	// positive.
	const double span = next.minRating - cur.minRating;
	const double pct = (rating - cur.minRating) / span;
	pos.progress = maxPropagatingNan(0.0, minPropagatingNan(1.0, pct));
	return pos;
}

auto
computeRatingSummary(const std::vector<PillarSummary>& pillars) -> RatingSummary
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

	// Only divisions and additions feed the means: no product is added to
	// anything, so a fused multiply-add cannot change a result here.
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

auto
evaluateAll(std::vector<ScoreAttempt> attempts, int dayStartHour)
  -> EvaluationResult
{
	std::map<std::string, std::vector<ScoreAttempt>> byPillar;
	for (std::string_view id : pillarIds) {
		byPillar[std::string(id)];
	}
	AttemptBuckets byLayout;
	openBuckets(layoutPillarDefs, byLayout);
	AttemptBuckets byUnrated;
	openBuckets(unratedPillarDefs, byUnrated);
	for (ScoreAttempt& a : attempts) {
		const auto it = byPillar.find(a.pillarId);
		if (it != byPillar.end()) {
			it->second.push_back(std::move(a));
			continue;
		}
		if (!routeToEntry(a, layoutPillarDefs, byLayout)) {
			routeToEntry(a, unratedPillarDefs, byUnrated);
		}
	}

	EvaluationResult result;
	result.pillars.reserve(pillarIds.size());
	for (std::string_view id : pillarIds) {
		std::vector<ScoreAttempt> list = std::move(byPillar[std::string(id)]);
		sortAttemptsChronologically(list);
		auto [summary, annotated] =
		  evaluatePillar(id, std::move(list), dayStartHour);
		result.pillars.push_back(std::move(summary));
		result.attemptsByPillar[std::string(id)] = std::move(annotated);
	}
	result.rating = computeRatingSummary(pillarsForRating(result.pillars));

	evaluateEntries(layoutPillarDefs,
					byLayout,
					dayStartHour,
					result.layoutPillars,
					result.attemptsByLayout);

	evaluateEntries(unratedPillarDefs,
					byUnrated,
					dayStartHour,
					result.unratedPillars,
					result.attemptsByUnrated);
	return result;
}

auto
layoutRatingSummary(const EvaluationResult& result,
					std::string_view centerKeyHand) -> RatingSummary
{
	const std::string hand = validCenterKeyHand(centerKeyHand);
	std::vector<PillarSummary> inUse;
	for (const PillarSummary& entry : result.layoutPillars) {
		if (entry.centerKeyHand.empty() || entry.centerKeyHand == hand) {
			inUse.push_back(entry);
		}
	}
	return computeRatingSummary(inUse);
}

auto
longNoteRatingSummary(const EvaluationResult& result,
					  std::string_view keyMode,
					  std::string_view centerKeyHand) -> RatingSummary
{
	const std::string hand = validCenterKeyHand(centerKeyHand);
	std::vector<PillarSummary> inUse;
	for (std::size_t i = 0;
		 i < result.unratedPillars.size() && i < unratedPillarDefs.size();
		 ++i) {
		const UnratedPillarDef& def = unratedPillarDefs[i];
		if (def.keyMode != keyMode) {
			continue;
		}
		if (def.centerKeyHand.empty() || def.centerKeyHand == hand) {
			inUse.push_back(result.unratedPillars[i]);
		}
	}
	return computeRatingSummary(inUse);
}

} // namespace Training
