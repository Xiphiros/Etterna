// sources: src/Etterna/Models/Training/TrainingModel.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the training rules: when a hand moves up or down, how
// far one hand may lead the other, and the overall rating. It holds fixed
// scenarios with every result field spelled out, the exact edges of each
// threshold, and seeded property runs over random attempt streams. Run from
// the repository root.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingModel.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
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

template<typename E>
void
checkEnum(E got, E want, const std::string& what)
{
	checkEqual(static_cast<int>(got), static_cast<int>(want), what);
}

std::string
sformat(const char* format, ...)
{
	char buf[1024];
	std::va_list args;
	va_start(args, format);
	std::vsnprintf(buf, sizeof buf, format, args);
	va_end(args);
	return buf;
}

const double qnan = std::numeric_limits<double>::quiet_NaN();
const double pinf = std::numeric_limits<double>::infinity();

// SplitMix64: a fixed, portable generator, so a failing run replays exactly
// on every platform. The standard distributions are not portable.
struct Rng
{
	std::uint64_t state;
	explicit Rng(std::uint64_t seed)
	  : state(seed)
	{
	}
	std::uint64_t next()
	{
		state += 0x9E3779B97F4A7C15ULL;
		std::uint64_t z = state;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}
	// Uniform in [0, n).
	int intn(int n)
	{
		return static_cast<int>(next() % static_cast<std::uint64_t>(n));
	}
	// Uniform in [0, 1).
	double unit()
	{
		return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
	}
};

// Days since 1970-01-01 of a civil date (proleptic Gregorian).
std::int64_t
daysFromCivil(std::int64_t y, int m, int d)
{
	y -= m <= 2;
	const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
	const std::int64_t yoe = y - era * 400;
	const std::int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

void
civilFromDays(std::int64_t z, std::int64_t& y, int& m, int& d)
{
	z += 719468;
	const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const std::int64_t doe = z - era * 146097;
	const std::int64_t yoe =
	  (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const std::int64_t mp = (5 * doy + 2) / 153;
	d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
	m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
	y += m <= 2;
}

// Seconds since 1970-01-01 00:00:00 of a UTC time.
std::int64_t
epochSeconds(int y, int mo, int d, int h, int mi, int s)
{
	return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}

std::string
formatTime(std::int64_t secs)
{
	std::int64_t days = secs / 86400;
	std::int64_t rem = secs % 86400;
	if (rem < 0) {
		rem += 86400;
		--days;
	}
	std::int64_t y = 0;
	int m = 0;
	int d = 0;
	civilFromDays(days, y, m, d);
	return sformat("%04d-%02d-%02d %02d:%02d:%02d",
				   static_cast<int>(y),
				   m,
				   d,
				   static_cast<int>(rem / 3600),
				   static_cast<int>(rem % 3600 / 60),
				   static_cast<int>(rem % 60));
}

int
absInt(int x)
{
	return x < 0 ? -x : x;
}

ScoreAttempt
makeAttempt(std::string_view pillar,
			std::string_view hand,
			int bpm,
			const std::string& dateTime,
			const std::string& key,
			double wife)
{
	ScoreAttempt a;
	a.scoreKey = key;
	a.chartKey = sformat("X_%s_%s_%d",
						 std::string(pillar).c_str(),
						 std::string(hand).c_str(),
						 bpm);
	a.pillarId = std::string(pillar);
	a.hand = std::string(hand);
	a.bpm = bpm;
	a.dateTime = dateTime;
	a.overallWife = wife;
	a.xmlWife = wife;
	a.rate = 1.0;
	a.judgeScale = 1.0;
	a.etternaValid = true;
	a.grade = "Tier03";
	a.completion = 1.0;
	a.hasReplay = true;
	a.half1.half = 1;
	a.half1.wifePercent = wife;
	a.half2.half = 2;
	a.half2.wifePercent = wife;
	return a;
}

const PillarSummary&
pillarById(const EvaluationResult& r, std::string_view id)
{
	for (const PillarSummary& p : r.pillars) {
		if (p.id == id) {
			return p;
		}
	}
	check(false, "pillar not found: " + std::string(id));
	return r.pillars.front();
}

// The overall rating over the first six pillars of the result. The golden
// rating values below were produced over those six pillars, so they stay a
// proof of the mapping and of the harmonic mean whatever the overall rating
// covers.
constexpr std::size_t goldenRatingPillars = 6;

RatingSummary
ratingOverGoldenPillars(const EvaluationResult& r)
{
	if (r.pillars.size() < goldenRatingPillars) {
		check(false, "fewer pillars than the golden rating values cover");
		return RatingSummary();
	}
	const std::vector<PillarSummary> six(
	  r.pillars.begin(),
	  r.pillars.begin() + static_cast<std::ptrdiff_t>(goldenRatingPillars));
	return computeRatingSummary(six);
}

const std::vector<ScoreAttempt>&
attemptsOf(const EvaluationResult& r, std::string_view id)
{
	static const std::vector<ScoreAttempt> none;
	const auto it = r.attemptsByPillar.find(std::string(id));
	if (it == r.attemptsByPillar.end()) {
		check(false, "attempt list not found: " + std::string(id));
		return none;
	}
	return it->second;
}

// What a hand's progress must be, every field. Defaults are the state of a
// hand that has not been touched.
struct HandWant
{
	int working = minBpm;
	int peak = minBpm;
	bool capped = false;
	int epoch = 0;
	std::string startedAt;
	std::vector<std::string> days;
	double progress = 0.0;
	NextGateKind gate = NextGateKind::PassDays;
	double latestHalf1 = 0.0;
	double latestHalf2 = 0.0;
	double latestGap = 0.0;
	std::size_t events = 0;
};

void
checkHand(const HandProgress& h,
		  const char* hand,
		  const HandWant& w,
		  const std::string& what)
{
	const std::string p = what + " " + hand + ": ";
	checkEqual(h.hand, std::string(hand), p + "hand");
	checkEqual(h.workingBpm, w.working, p + "workingBpm");
	checkEqual(h.peakVerifiedBpm, w.peak, p + "peakVerifiedBpm");
	checkEqual(h.cappedByOtherHand, w.capped, p + "cappedByOtherHand");
	checkEqual(h.currentEpoch, w.epoch, p + "currentEpoch");
	checkEqual(h.epochStartedAt, w.startedAt, p + "epochStartedAt");
	check(h.passDaysAtWorking == w.days, p + "passDaysAtWorking");
	checkBits(h.progressToNext, w.progress, p + "progressToNext");
	checkEnum(h.nextGate, w.gate, p + "nextGate");
	checkBits(h.latestHalf1Wife, w.latestHalf1, p + "latestHalf1Wife");
	checkBits(h.latestHalf2Wife, w.latestHalf2, p + "latestHalf2Wife");
	checkBits(h.latestSpreadGapMs, w.latestGap, p + "latestSpreadGapMs");
	checkEqual(h.epochs.size(), w.events, p + "epoch count");
}

void
checkEvent(const HandProgress& h,
		   std::size_t index,
		   int epochIndex,
		   const std::string& startedAt,
		   int fromBpm,
		   int toBpm,
		   EpochEventType type,
		   const std::string& scoreKey,
		   EpochCause cause,
		   const std::string& causeHand,
		   int causeBpm,
		   const std::string& what)
{
	if (index >= h.epochs.size()) {
		check(false, what + ": missing epoch event");
		return;
	}
	const EpochEvent& e = h.epochs[index];
	checkEqual(e.epochIndex, epochIndex, what + " epochIndex");
	checkEqual(e.startedAt, startedAt, what + " startedAt");
	checkEqual(e.fromBpm, fromBpm, what + " fromBpm");
	checkEqual(e.toBpm, toBpm, what + " toBpm");
	checkEnum(e.type, type, what + " type");
	checkEqual(e.scoreKey, scoreKey, what + " scoreKey");
	checkEnum(e.cause, cause, what + " cause");
	checkEqual(e.causeHand, causeHand, what + " causeHand");
	checkEqual(e.causeBpm, causeBpm, what + " causeBpm");
}

// Every verdict field, with the defaults of fields the kind does not use.
void
checkVerdict(const ScoreAttempt& a,
			 bool pass,
			 bool demote,
			 VerdictKind kind,
			 const std::string& what,
			 PassCheck passCheck = PassCheck::CleanPass,
			 EpochCause cause = EpochCause::FastTrack,
			 int workingBpm = 0,
			 int passDays = 0,
			 const std::string& otherHand = std::string(),
			 int otherHandBpm = 0)
{
	checkEqual(a.qualifiesPass, pass, what + " qualifiesPass");
	checkEqual(a.triggersDemote, demote, what + " triggersDemote");
	checkEnum(a.verdict.kind, kind, what + " verdict kind");
	checkEnum(a.verdict.passCheck, passCheck, what + " verdict passCheck");
	checkEnum(a.verdict.cause, cause, what + " verdict cause");
	checkEqual(a.verdict.workingBpm, workingBpm, what + " verdict workingBpm");
	checkEqual(a.verdict.passDays, passDays, what + " verdict passDays");
	checkEqual(a.verdict.otherHand, otherHand, what + " verdict otherHand");
	checkEqual(
	  a.verdict.otherHandBpm, otherHandBpm, what + " verdict otherHandBpm");
}

// ---------------------------------------------------------------------------
// Fixed scenarios.

void
testAdvanceAndCrossHandAutoUnlock()
{
	std::vector<ScoreAttempt> attempts = {
		// Two passes on the same day at 97.5% do not advance.
		makeAttempt(
		  pillarTrill, handLeft, 60, "2026-11-01 10:00:00", "S1", 97.5),
		makeAttempt(
		  pillarTrill, handLeft, 60, "2026-11-01 11:00:00", "S2", 97.8),
		// A second distinct day advances Left 60 -> 65.
		makeAttempt(
		  pillarTrill, handLeft, 60, "2026-11-02 10:00:00", "S3", 97.4),
		// A fast-track 98.6% on Left at 65 is capped because Right is still 60.
		makeAttempt(
		  pillarTrill, handLeft, 65, "2026-11-02 10:05:00", "S4", 98.6),
	};

	EvaluationResult r = evaluateAll(attempts);
	const PillarSummary& trill = pillarById(r, pillarTrill);
	check(trill.left.workingBpm == 65 && trill.left.cappedByOtherHand,
		  "advance: Left capped at 65");
	check(trill.right.workingBpm == 60 && trill.unlockedWorkingBpm == 60,
		  "advance: Right 60 and unlocked 60");

	// Right fast-tracks 60 -> 65; Left promotes 65 -> 70 at once.
	attempts.push_back(makeAttempt(
	  pillarTrill, handRight, 60, "2026-11-02 10:10:00", "S5", 98.7));
	r = evaluateAll(attempts);
	const PillarSummary& trill2 = pillarById(r, pillarTrill);
	checkEqual(trill2.right.workingBpm, 65, "unlock: Right working");
	check(trill2.left.workingBpm == 70 && !trill2.left.cappedByOtherHand,
		  "unlock: Left promoted to 70 and uncapped");
	check(trill2.unlockedWorkingBpm == 65 && trill2.left.peakVerifiedBpm == 70,
		  "unlock: unlocked 65 and Left peak 70");
}

void
testDemoteAndConsecutiveSoftFail()
{
	// Advance Left and Right to 65 first.
	ScoreAttempt a1 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-01 10:00:00", "S1", 98.8);
	ScoreAttempt a2 = makeAttempt(
	  pillarDouble, handRight, 60, "2026-11-01 10:01:00", "S2", 98.8);
	// One pass day on Left at 65, then one tension failure: not a demotion yet.
	ScoreAttempt a3 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-01 10:05:00", "S3", 97.4);
	ScoreAttempt a4 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-01 10:06:00", "S4", 97.6);
	a4.tensionFlagged = true;
	// The rest happens on the next play day: the first failure closed Left for
	// the first day.
	// An incomplete play does not break the streak and does not demote.
	ScoreAttempt a5 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-02 10:07:00", "S5", 80.0);
	a5.completion = 0.50;
	// The second tension or spread-gap failure in a row demotes 65 -> 60.
	ScoreAttempt a6 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-02 10:08:00", "S6", 97.6);
	a6.fingerSpreadGapMs = 3.5;
	// Right takes a hard demotion through two order swaps.
	ScoreAttempt a7 = makeAttempt(
	  pillarDouble, handRight, 65, "2026-11-02 10:09:00", "S7", 97.6);
	a7.orderSwaps = 2;

	const EvaluationResult r = evaluateAll({ a1, a2, a3, a4, a5, a6, a7 });
	const PillarSummary& dbl = pillarById(r, pillarDouble);
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);

	check(dbl.left.workingBpm == 60 && dbl.left.peakVerifiedBpm == 65 &&
			dbl.left.currentEpoch == 1,
		  "demote: Left after demotion");
	check(dbl.left.passDaysAtWorking.empty(), "demote: pass days cleared");
	check(dbl.right.workingBpm == 60 && dbl.right.peakVerifiedBpm == 65 &&
			dbl.right.currentEpoch == 1,
		  "demote: Right after demotion");
	if (list.size() == 7) {
		check(list[5].triggersDemote && list[6].triggersDemote,
			  "demote: S6 and S7 mark triggersDemote");
		checkVerdict(list[3],
					 false,
					 false,
					 VerdictKind::SoftFailWarning,
					 "demote: S4",
					 PassCheck::TensionFlagged);
		checkVerdict(list[4],
					 false,
					 false,
					 VerdictKind::IncompleteIgnored,
					 "demote: S5",
					 PassCheck::CleanPass);
		checkVerdict(list[5],
					 false,
					 true,
					 VerdictKind::Demoted,
					 "demote: S6",
					 PassCheck::CleanPass,
					 EpochCause::SoftFailStreak,
					 60);
		checkVerdict(list[6],
					 false,
					 true,
					 VerdictKind::Demoted,
					 "demote: S7",
					 PassCheck::CleanPass,
					 EpochCause::OrderSwaps,
					 60);
	} else {
		check(false, "demote: expected 7 annotated attempts");
	}
}

void
testRatingAndRanks()
{
	check(std::fabs(bpmToRating(60) - 100.0) <= 1e-9, "bpmToRating(60) is 100");
	check(std::fabs(bpmToRating(300) - 1200.0) <= 1e-9,
		  "bpmToRating(300) is 1200");

	// The result of the mapping to the last bit.
	checkBits(bpmToRating(60), 100.0, "bpmToRating(60) bits");
	checkBits(bpmToRating(65), 122.91666666666666, "bpmToRating(65) bits");
	checkBits(bpmToRating(100), 283.33333333333331, "bpmToRating(100) bits");
	checkBits(bpmToRating(150), 512.5, "bpmToRating(150) bits");
	checkBits(
	  bpmToRating(299.5), 1197.7083333333333, "bpmToRating(299.5) bits");
	checkBits(bpmToRating(300), 1200.0, "bpmToRating(300) bits");
	checkBits(bpmToRating(59), 100.0, "bpmToRating below the first anchor");
	checkBits(bpmToRating(400), 1200.0, "bpmToRating above the last anchor");
	check(std::isnan(bpmToRating(qnan)), "bpmToRating(NaN) is NaN");

	struct TierCheck
	{
		double rating;
		const char* want;
	};
	const TierCheck tiers[] = {
		{ 100, "iron" },	   { 200, "bronze" },	{ 300, "silver" },
		{ 450, "gold" },	   { 600, "platinum" }, { 750, "diamond" },
		{ 900, "jade" },	   { 1025, "master" },	{ 1125, "grandmaster" },
		{ 1200, "celestial" },
	};
	for (const TierCheck& t : tiers) {
		const RankPosition pos = rankForRating(t.rating);
		checkEqual(
		  std::string(rankTiers[static_cast<std::size_t>(pos.index)].name),
		  std::string(t.want),
		  sformat("rank at %g", t.rating));
	}

	RankPosition pos = rankForRating(199.99);
	checkEqual(pos.index, 0, "rank 199.99 index");
	checkEqual(pos.nextIndex, 1, "rank 199.99 next");
	checkBits(pos.nextRating, 200.0, "rank 199.99 next rating");
	checkBits(pos.progress, 0.99990000000000012, "rank 199.99 progress");
	pos = rankForRating(250);
	checkBits(pos.progress, 0.5, "rank 250 progress");
	pos = rankForRating(1199);
	checkEqual(pos.index, 8, "rank 1199 index");
	checkBits(pos.progress, 0.98666666666666669, "rank 1199 progress");
	pos = rankForRating(1500);
	checkEqual(pos.index, 9, "rank 1500 index");
	checkEqual(pos.nextIndex, 9, "rank 1500 next is itself");
	checkBits(pos.nextRating, 1200.0, "rank 1500 next rating");
	checkBits(pos.progress, 1.0, "rank 1500 progress");
	pos = rankForRating(50);
	checkEqual(pos.index, 0, "rank below the floor is the first");
	checkBits(pos.progress, 0.0, "rank below the floor progress");
	pos = rankForRating(qnan);
	checkEqual(pos.index, 0, "rank of NaN is the first");
	check(std::isnan(pos.progress), "rank of NaN has NaN progress");

	// 5 pillars at 120 BPM + 1 at 60 BPM: harmonic tempo 6 / (5/120 + 1/60).
	std::vector<PillarSummary> pillars(6);
	for (int i = 0; i < 5; ++i) {
		pillars[static_cast<std::size_t>(i)].unlockedWorkingBpm = 120;
		pillars[static_cast<std::size_t>(i)].peakVerifiedBpm = 180;
	}
	pillars[5].unlockedWorkingBpm = 60;
	pillars[5].peakVerifiedBpm = 60;
	const RatingSummary es = computeRatingSummary(pillars);
	check(std::fabs(es.workingHarmonicBpm - 720.0 / 7.0) <= 1e-9,
		  "harmonic working tempo is 720/7");
	check(es.peakRating >= es.workingRating, "peak rating is at least working");

	const RatingSummary empty = computeRatingSummary({});
	checkBits(empty.workingRating, 100.0, "empty working rating");
	checkBits(empty.peakRating, 100.0, "empty peak rating");
	checkBits(empty.workingHarmonicBpm, 60.0, "empty working tempo");
	checkBits(empty.peakHarmonicBpm, 60.0, "empty peak tempo");
	checkEqual(empty.rankIndex, 0, "empty rank");
	checkEqual(empty.nextRankIndex, 1, "empty next rank");
	checkBits(empty.nextRankRating, 200.0, "empty next rank rating");
	checkBits(empty.progressToNextRank, 0.0, "empty progress");

	// The mapping and the rank table are consistent: ranks ascend and the
	// first rank starts at the floor of the mapping.
	checkBits(rankTiers.front().minRating,
			  ratingAnchors.front().rating,
			  "first rank starts at the mapping floor");
	for (std::size_t i = 1; i < rankTiers.size(); ++i) {
		check(rankTiers[i].minRating > rankTiers[i - 1].minRating,
			  "ranks ascend");
	}
}

// Ratings at rank edges, pinned to the last bit: an edge tempo lands in its
// rank and a rating one unit in the last place below an edge does not.
void
testRankBoundaryRounding()
{
	// 136.36363636363637 is 6 / (5/125 + 1/250), the harmonic tempo of five
	// pillars at 125 BPM and one at 250 BPM.
	checkBits(bpmToRating(136.36363636363637), 450.0, "tempo of the gold edge");
	checkEqual(rankForRating(bpmToRating(136.36363636363637)).index,
			   3,
			   "the gold edge is gold");
	checkBits(
	  bpmToRating(169.09090909090909), 600.0, "tempo of the platinum edge");
	checkBits(
	  bpmToRating(261.81818181818181), 1025.0, "tempo of the master edge");
	checkBits(
	  bpmToRating(283.63636363636363), 1125.0, "tempo of the grandmaster edge");
	// Tempos whose mapped rating sits one unit in the last place below the
	// edge stay in the lower rank.
	checkBits(bpmToRating(81.818181818181813),
			  199.99999999999997,
			  "below the bronze edge");
	checkEqual(rankForRating(bpmToRating(81.818181818181813)).index,
			   0,
			   "below the bronze edge is iron");

	std::vector<PillarSummary> pillars(6);
	for (std::size_t i = 0; i < pillars.size(); ++i) {
		const int bpm = i == 5 ? 250 : 125;
		pillars[i].unlockedWorkingBpm = bpm;
		pillars[i].peakVerifiedBpm = bpm;
	}
	const RatingSummary r = computeRatingSummary(pillars);
	checkBits(
	  r.workingHarmonicBpm, 136.36363636363637, "boundary harmonic tempo");
	checkBits(r.workingRating, 450.0, "boundary rating");
	checkBits(r.peakRating, 450.0, "boundary peak rating");
	checkEqual(r.rankIndex, 3, "boundary rank");
	checkEqual(r.nextRankIndex, 4, "boundary next rank");
	checkBits(r.nextRankRating, 600.0, "boundary next rank rating");
	checkBits(r.progressToNextRank, 0.0, "boundary progress");
}

// The catalog and the rules describe the same ladder and the same pillars and
// hands, so a family the rules would ignore fails here.
void
testCatalogAgreement()
{
	// The catalog's charts start at the lowest chart tempo, below the ladder
	// that counted progress uses; the top and the step are the ladder's own.
	const Benchmark::TempoRange& range = Benchmark::tempoRange();
	checkEqual(range.minBpm, lowestChartBpm, "catalog min tempo");
	checkEqual(range.maxBpm, maxBpm, "catalog max tempo");
	checkEqual(range.stepBpm, bpmStep, "catalog tempo step");
	check(range.minBpm < minBpm, "the catalog has charts below the ladder");
	checkEqual((minBpm - range.minBpm) % range.stepBpm,
			   0,
			   "the ladder lies on the catalog's tempo grid");

	check(!Benchmark::families().empty(), "the catalog has families");
	for (const Benchmark::FamilyDef& family : Benchmark::families()) {
		bool knownPillar = false;
		for (std::string_view id : pillarIds) {
			knownPillar = knownPillar || family.pillarId == id;
		}
		bool unratedPillar = false;
		for (const UnratedPillarDef& def : unratedPillarDefs) {
			unratedPillar = unratedPillar || family.pillarId == def.pillarId;
		}
		// The pillar list holds the rated four-key pillars only, so the other
		// families must stay out of it: the seven-key families count in the
		// layout entries (testLayoutEntriesAgreeWithTheCatalog) and the
		// families that hold long notes in the unrated entries
		// (testUnratedEntriesAgreeWithTheCatalog).
		const bool holdsLongNotes =
		  family.scoring == RulesetEngine::Family::Wife3Ln;
		if (family.keyMode == Benchmark::fourKeyModeId && !holdsLongNotes) {
			check(knownPillar, "pillar of " + family.titleStem + " is known");
		} else {
			check(!knownPillar,
				  "the pillar list does not hold the pillar of " +
					family.titleStem);
		}
		checkEqual(unratedPillar,
				   holdsLongNotes,
				   "the unrated entries hold the pillar of " +
					 family.titleStem + " exactly when it holds long notes");
		// A family played by both hands yields one attempt per hand.
		check(family.hand == handLeft || family.hand == handRight ||
				family.hand == handBoth,
			  "hand of " + family.titleStem + " is known");
	}
	for (std::string_view id : pillarIds) {
		bool used = false;
		for (const Benchmark::FamilyDef& family : Benchmark::families()) {
			used = used || family.pillarId == id;
		}
		check(used, "pillar " + std::string(id) + " has a family");
	}
}

void
testDemoteClampsOtherHandCrossHandLock()
{
	// Left climbs to 70 while Right is 65, then Right demotes 65 -> 60.
	const std::vector<ScoreAttempt> attempts = {
		makeAttempt(
		  pillarTrill, handLeft, 60, "2026-01-01 10:00:00", "S1", 99.0),
		makeAttempt(
		  pillarTrill, handRight, 60, "2026-01-01 10:01:00", "S2", 99.0),
		makeAttempt(
		  pillarTrill, handLeft, 65, "2026-01-01 10:02:00", "S3", 99.0),
		makeAttempt(
		  pillarTrill, handRight, 65, "2026-01-01 10:03:00", "S4", 90.0),
	};

	const EvaluationResult r = evaluateAll(attempts);
	const PillarSummary& trill = pillarById(r, pillarTrill);
	check(trill.right.workingBpm == 60 && trill.left.workingBpm == 65,
		  "clamp: Left 65 and Right 60");
	check(trill.left.currentEpoch == 1 &&
			trill.left.epochStartedAt == "2026-01-01 10:03:00",
		  "clamp: Left epoch incremented on the clamp");
	check(!trill.left.epochs.empty() &&
			trill.left.epochs.back().type == EpochEventType::Demote,
		  "clamp: Left has a demote event");
	checkEqual(trill.left.peakVerifiedBpm, 70, "clamp: Left peak preserved");
}

void
testNonFiniteMetricsRejected()
{
	ScoreAttempt nanAttempt = makeAttempt(
	  pillarTrill, handLeft, 60, "2026-01-01 10:00:00", "S_nan", qnan);
	nanAttempt.half1.wifePercent = qnan;
	nanAttempt.fingerSpreadGapMs = pinf;

	ScoreAttempt infComp = makeAttempt(
	  pillarTrill, handLeft, 60, "2026-01-01 10:01:00", "S_inf", 99.0);
	infComp.completion = qnan;

	const EvaluationResult r = evaluateAll({ nanAttempt, infComp });
	const PillarSummary& trill = pillarById(r, pillarTrill);
	check(trill.left.workingBpm == 60 && trill.left.passDaysAtWorking.empty(),
		  "non-finite attempts changed the working state");
	check(!std::isnan(trill.left.latestHalf1Wife) &&
			!std::isinf(trill.left.latestSpreadGapMs),
		  "non-finite metrics leaked into the hand progress");
	for (const ScoreAttempt& a : attemptsOf(r, pillarTrill)) {
		check(!a.qualifiesPass && !a.triggersDemote,
			  "non-finite attempt " + a.scoreKey + " must not pass or demote");
		checkEnum(a.verdict.kind,
				  VerdictKind::NonFiniteIgnored,
				  "non-finite attempt " + a.scoreKey + " verdict");
	}
}

void
testSpreadGapMarvelousSdCeilingGuard()
{
	// Left 60 BPM with both fingers at or under 16.0 ms passes and fast-tracks
	// 60 -> 65 despite a 3.13 ms gap.
	ScoreAttempt leftClean = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "S_LD_CLEAN", 99.48);
	leftClean.half1.wifePercent = 99.51;
	leftClean.half2.wifePercent = 99.46;
	leftClean.columns[0].col = 0;
	leftClean.columns[0].hits = 512;
	leftClean.columns[0].sdMs = 15.63;
	leftClean.columns[1].col = 1;
	leftClean.columns[1].hits = 512;
	leftClean.columns[1].sdMs = 12.50;
	leftClean.fingerSpreadGapMs = 3.13;

	// Right uses columns 2 and 3.
	ScoreAttempt rightClean = makeAttempt(
	  pillarDouble, handRight, 60, "2026-11-10 10:02:00", "S_RD_CLEAN", 99.48);
	rightClean.half1.wifePercent = 99.51;
	rightClean.half2.wifePercent = 99.46;
	rightClean.columns[2].col = 2;
	rightClean.columns[2].hits = 512;
	rightClean.columns[2].sdMs = 12.50;
	rightClean.columns[3].col = 3;
	rightClean.columns[3].hits = 512;
	rightClean.columns[3].sdMs = 15.63;
	rightClean.fingerSpreadGapMs = 3.13;

	EvaluationResult r = evaluateAll({ leftClean, rightClean });
	PillarSummary dbl = pillarById(r, pillarDouble);
	check(dbl.left.workingBpm == 65 && dbl.right.workingBpm == 65,
		  "spread: both hands fast-tracked to 65");
	for (const ScoreAttempt& a : attemptsOf(r, pillarDouble)) {
		check(a.qualifiesPass && !a.triggersDemote,
			  "spread: sub-16 ms play " + a.scoreKey + " passes");
	}

	// A 19.5 ms finger with a 4.5 ms gap fails the gate; the second failure in
	// a row, on the next play day, demotes.
	ScoreAttempt bad1 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-10 10:05:00", "S_LD_BAD1", 98.9);
	bad1.columns[0].col = 0;
	bad1.columns[0].hits = 512;
	bad1.columns[0].sdMs = 19.5;
	bad1.columns[1].col = 1;
	bad1.columns[1].hits = 512;
	bad1.columns[1].sdMs = 15.0;
	bad1.fingerSpreadGapMs = 4.5;

	ScoreAttempt bad2 = makeAttempt(
	  pillarDouble, handLeft, 65, "2026-11-11 10:06:00", "S_LD_BAD2", 98.9);
	bad2.columns[0].col = 0;
	bad2.columns[0].hits = 512;
	bad2.columns[0].sdMs = 19.5;
	bad2.columns[1].col = 1;
	bad2.columns[1].hits = 512;
	bad2.columns[1].sdMs = 15.0;
	bad2.fingerSpreadGapMs = 4.5;

	// A NaN deviation on a column with hits is rejected.
	ScoreAttempt nanCol = makeAttempt(
	  pillarDouble, handRight, 65, "2026-11-11 10:07:00", "S_RD_NANCOL", 99.2);
	nanCol.columns[2].col = 2;
	nanCol.columns[2].hits = 512;
	nanCol.columns[2].sdMs = qnan;
	nanCol.columns[3].col = 3;
	nanCol.columns[3].hits = 512;
	nanCol.columns[3].sdMs = 12.0;
	nanCol.fingerSpreadGapMs = 3.5;

	r = evaluateAll({ leftClean, rightClean, bad1, bad2, nanCol });
	dbl = pillarById(r, pillarDouble);
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	check(dbl.left.workingBpm == 60 && dbl.left.currentEpoch == 1,
		  "spread: Left demoted 65 -> 60 after two high-SD failures");
	if (list.size() == 5) {
		check(!list[2].qualifiesPass && !list[2].triggersDemote,
			  "spread: first high-SD failure does not demote");
		check(!list[3].qualifiesPass && list[3].triggersDemote,
			  "spread: second high-SD failure demotes");
		check(dbl.right.workingBpm == 65 && !list[4].qualifiesPass,
			  "spread: NaN column deviation rejected");
	} else {
		check(false, "spread: expected 5 annotated attempts");
	}
}

// ---------------------------------------------------------------------------
// Scenarios with every field spelled out.

// A zero-hit column may carry a NaN deviation. The spread gate takes the larger
// of the two deviations, which is then NaN and never above the ceiling, so such
// a play is not failed on the gap even beside a 20 ms finger.
void
testSpreadGateWithNanZeroHitColumn()
{
	ScoreAttempt a = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "G1a", 99.0);
	a.fingerSpreadGapMs = 5.0;
	a.columns[0].hits = 512;
	a.columns[0].sdMs = 20;
	a.columns[1].hits = 0;
	a.columns[1].sdMs = qnan;
	ScoreAttempt b = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-10 10:01:00", "G1b", 99.0);
	b.fingerSpreadGapMs = 5.0;
	b.columns[0].hits = 512;
	b.columns[0].sdMs = 20;
	b.columns[1].hits = 0;
	b.columns[1].sdMs = 10;

	const EvaluationResult r = evaluateAll({ b, a });
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	if (list.size() != 2) {
		check(false, "G1: expected 2 attempts");
		return;
	}
	checkVerdict(list[0],
				 true,
				 false,
				 VerdictKind::Advanced,
				 "G1 a",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65);
	// b is checked after the hand moved to 65, so it is off the working tempo;
	// its pass check fails on the spread gate because its second finger is a
	// real 10 ms.
	checkVerdict(list[1],
				 false,
				 false,
				 VerdictKind::OffWorkingBpm,
				 "G1 b",
				 PassCheck::SpreadGapExceeded,
				 EpochCause::FastTrack,
				 65);

	const PillarSummary& p = pillarById(r, pillarDouble);
	HandWant left;
	left.working = 65;
	left.peak = 65;
	left.latestHalf1 = 99.0;
	left.latestHalf2 = 99.0;
	left.latestGap = 5.0;
	left.events = 1;
	checkHand(p.left, "left", left, "G1");
	checkEvent(p.left,
			   0,
			   0,
			   "2026-11-10 10:00:00",
			   60,
			   65,
			   EpochEventType::Advance,
			   "G1a",
			   EpochCause::FastTrack,
			   "",
			   0,
			   "G1 event");
	checkHand(p.right, "right", HandWant(), "G1");
	checkEqual(p.unlockedWorkingBpm, 60, "G1 unlocked");
	checkEqual(p.peakVerifiedBpm, 60, "G1 peak");
	checkEnum(p.gating, GatingKind::RightPacing, "G1 gating");
	checkEqual(p.totalAttempts, 2, "G1 total");
	checkBits(p.workingRating, 100.0, "G1 working rating");
	const RatingSummary g1 = ratingOverGoldenPillars(r);
	checkBits(g1.workingRating, 100.00000000000003, "G1 overall rating");
	checkBits(g1.workingHarmonicBpm, 60.000000000000007, "G1 harmonic tempo");
	checkBits(g1.progressToNextRank,
			  2.8421709430404008e-16,
			  "G1 progress to the next rank");

	// Without the NaN column, the 20 ms finger decides and the gap fails the
	// play.
	const EvaluationResult r2 = evaluateAll({ b });
	checkVerdict(attemptsOf(r2, pillarDouble)[0],
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "G1 b alone",
				 PassCheck::SpreadGapExceeded);
}

// Grade text is compared after trimming white space and ignoring case. Failed
// and invalid plays withhold a pass but never demote, and any play at the
// working tempo that is not a soft failure resets the soft-fail streak. Every
// play has its own play day, because a soft failure closes the hand for its
// day.
void
testFailedGradeInvalidAndStreakReset()
{
	ScoreAttempt f1 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "G2a", 99.0);
	f1.grade = " failed ";
	ScoreAttempt t1 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-11 10:01:00", "G2b", 97.5);
	t1.tensionFlagged = true;
	ScoreAttempt f2 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-12 10:02:00", "G2c", 99.0);
	f2.grade = "FAILED\xC2\xA0";
	ScoreAttempt t2 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-13 10:03:00", "G2d", 97.5);
	t2.tensionFlagged = true;
	ScoreAttempt inv = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-14 10:04:00", "G2e", 99.0);
	inv.etternaValid = false;
	ScoreAttempt t3 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-15 10:05:00", "G2f", 97.5);
	t3.tensionFlagged = true;
	ScoreAttempt t4 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-16 10:06:00", "G2g", 97.5);
	t4.tensionFlagged = true;

	const EvaluationResult r = evaluateAll({ f1, t1, f2, t2, inv, t3, t4 });
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	if (list.size() != 7) {
		check(false, "G2: expected 7 attempts");
		return;
	}
	checkVerdict(list[0],
				 false,
				 false,
				 VerdictKind::NotPassed,
				 "G2 a",
				 PassCheck::FailedGrade);
	checkVerdict(list[1],
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "G2 b",
				 PassCheck::TensionFlagged);
	checkVerdict(list[2],
				 false,
				 false,
				 VerdictKind::NotPassed,
				 "G2 c",
				 PassCheck::FailedGrade);
	checkVerdict(list[3],
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "G2 d",
				 PassCheck::TensionFlagged);
	checkVerdict(list[4],
				 false,
				 false,
				 VerdictKind::NotPassed,
				 "G2 e",
				 PassCheck::InvalidatedScore);
	checkVerdict(list[5],
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "G2 f",
				 PassCheck::TensionFlagged);
	checkVerdict(list[6],
				 false,
				 true,
				 VerdictKind::Demoted,
				 "G2 g",
				 PassCheck::CleanPass,
				 EpochCause::SoftFailStreak,
				 60);

	const PillarSummary& p = pillarById(r, pillarDouble);
	HandWant left;
	left.epoch = 1;
	left.startedAt = "2026-11-16 10:06:00";
	left.latestHalf1 = 97.5;
	left.latestHalf2 = 97.5;
	left.events = 1;
	checkHand(p.left, "left", left, "G2");
	// A demotion at the floor still counts as an epoch and logs 60 -> 60.
	checkEvent(p.left,
			   0,
			   1,
			   "2026-11-16 10:06:00",
			   60,
			   60,
			   EpochEventType::Demote,
			   "G2g",
			   EpochCause::SoftFailStreak,
			   "",
			   0,
			   "G2 event");
	checkHand(p.right, "right", HandWant(), "G2");
	checkEnum(p.gating, GatingKind::Balanced, "G2 gating");
	checkEqual(p.totalAttempts, 7, "G2 total");
}

// A hand other than "right" is the left hand. Attempts equal on date and key
// are ordered by hand text.
void
testBothHandAndTieOrder()
{
	ScoreAttempt x1 = makeAttempt(
	  pillarDouble, handBoth, 60, "2026-11-10 10:00:00", "G3a", 99.0);
	ScoreAttempt x2 = makeAttempt(
	  pillarDouble, handRight, 60, "2026-11-10 10:00:00", "G3b", 99.0);
	ScoreAttempt x3 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "G3b", 97.0);
	x3.half1.wifePercent = 96.99;

	const EvaluationResult r = evaluateAll({ x2, x3, x1 });
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	if (list.size() != 3) {
		check(false, "G3: expected 3 attempts");
		return;
	}
	checkEqual(list[0].scoreKey, std::string("G3a"), "G3 order 0");
	checkEqual(list[1].scoreKey, std::string("G3b"), "G3 order 1 key");
	checkEqual(list[1].hand, std::string("left"), "G3 order 1 hand");
	checkEqual(list[2].hand, std::string("right"), "G3 order 2 hand");
	checkEqual(list[0].hand, std::string("both"), "G3 hand is echoed");
	checkVerdict(list[0],
				 true,
				 false,
				 VerdictKind::Advanced,
				 "G3 a",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65);
	checkVerdict(list[1],
				 false,
				 false,
				 VerdictKind::OffWorkingBpm,
				 "G3 b left",
				 PassCheck::BelowWifeFloor,
				 EpochCause::FastTrack,
				 65);
	checkVerdict(list[2],
				 true,
				 false,
				 VerdictKind::Advanced,
				 "G3 b right",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65);

	const PillarSummary& p = pillarById(r, pillarDouble);
	HandWant left;
	left.working = 65;
	left.peak = 65;
	left.latestHalf1 = 96.99;
	left.latestHalf2 = 97.0;
	left.events = 1;
	checkHand(p.left, "left", left, "G3");
	HandWant right;
	right.working = 65;
	right.peak = 65;
	right.latestHalf1 = 99.0;
	right.latestHalf2 = 99.0;
	right.events = 1;
	checkHand(p.right, "right", right, "G3");
	checkEnum(p.gating, GatingKind::Balanced, "G3 gating");
	checkBits(p.workingRating, 122.91666666666666, "G3 pillar rating");
	const RatingSummary g3 = ratingOverGoldenPillars(r);
	checkBits(g3.workingRating, 103.57142857142857, "G3 overall rating");
	checkBits(g3.workingHarmonicBpm, 60.779220779220779, "G3 harmonic tempo");
	checkBits(g3.progressToNextRank,
			  0.035714285714285691,
			  "G3 progress to the next rank");
}

struct EdgeCase
{
	const char* name;
	std::function<void(ScoreAttempt&)> change;
	bool pass;
	bool demote;
	VerdictKind kind;
	PassCheck passCheck;
	EpochCause cause;
	int verdictWorking;
	int verdictPassDays;
	int leftWorking;
	int leftEpoch;
	std::size_t leftDays;
};

// Each threshold at its exact edge, on a single 97.0% play at 60 BPM.
void
testThresholdEdges()
{
	const PassCheck cp = PassCheck::CleanPass;
	const EpochCause ft = EpochCause::FastTrack;
	const VerdictKind progress = VerdictKind::CleanPassProgress;
	const VerdictKind notPassed = VerdictKind::NotPassed;
	const VerdictKind soft = VerdictKind::SoftFailWarning;
	const VerdictKind demoted = VerdictKind::Demoted;
	const auto setWife = [](double overall, double h1, double h2) {
		return [=](ScoreAttempt& a) {
			a.overallWife = overall;
			a.half1.wifePercent = h1;
			a.half2.wifePercent = h2;
		};
	};

	const std::vector<EdgeCase> cases = {
		{ "wife 97.0",
		  setWife(97.0, 97.0, 97.0),
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "wife 96.99",
		  setWife(96.99, 97.0, 97.0),
		  false,
		  false,
		  notPassed,
		  PassCheck::BelowWifeFloor,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "wife 98.5",
		  setWife(98.5, 98.5, 98.5),
		  true,
		  false,
		  VerdictKind::Advanced,
		  cp,
		  ft,
		  65,
		  0,
		  65,
		  0,
		  0 },
		{ "half 98.49",
		  setWife(98.5, 98.49, 98.5),
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "overall 95.5",
		  setWife(95.5, 97.0, 97.0),
		  false,
		  false,
		  notPassed,
		  PassCheck::BelowWifeFloor,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "overall 95.49",
		  setWife(95.49, 97.0, 97.0),
		  false,
		  true,
		  demoted,
		  cp,
		  EpochCause::OverallWifeLow,
		  60,
		  0,
		  60,
		  1,
		  0 },
		{ "half1 95.0",
		  setWife(97.0, 95.0, 97.0),
		  false,
		  false,
		  notPassed,
		  PassCheck::BelowWifeFloor,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "half2 94.99",
		  setWife(97.0, 97.0, 94.99),
		  false,
		  true,
		  demoted,
		  cp,
		  EpochCause::Half2WifeLow,
		  60,
		  0,
		  60,
		  1,
		  0 },
		{ "half1 94.99",
		  setWife(97.0, 94.99, 97.0),
		  false,
		  true,
		  demoted,
		  cp,
		  EpochCause::Half1WifeLow,
		  60,
		  0,
		  60,
		  1,
		  0 },
		{ "half2 96.99",
		  setWife(97.0, 97.0, 96.99),
		  false,
		  false,
		  notPassed,
		  PassCheck::BelowWifeFloor,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "overall 98.49",
		  setWife(98.49, 98.5, 98.5),
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "half2 98.49",
		  setWife(98.5, 98.5, 98.49),
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "half2 95.0",
		  setWife(97.0, 97.0, 95.0),
		  false,
		  false,
		  notPassed,
		  PassCheck::BelowWifeFloor,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "cb 1.5",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 1.5; },
		  false,
		  false,
		  notPassed,
		  PassCheck::CbShareExceeded,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "cb 1.49",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 1.49; },
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "cb 3.0",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 3.0; },
		  false,
		  false,
		  notPassed,
		  PassCheck::CbShareExceeded,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "cb 3.01",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 3.01; },
		  false,
		  true,
		  demoted,
		  cp,
		  EpochCause::CbShareHigh,
		  60,
		  0,
		  60,
		  1,
		  0 },
		{ "swaps 1",
		  [](ScoreAttempt& a) { a.orderSwaps = 1; },
		  false,
		  false,
		  notPassed,
		  PassCheck::OrderSwapsDetected,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "swaps 2",
		  [](ScoreAttempt& a) { a.orderSwaps = 2; },
		  false,
		  true,
		  demoted,
		  cp,
		  EpochCause::OrderSwaps,
		  60,
		  0,
		  60,
		  1,
		  0 },
		{ "gap 3.0 sd 20",
		  [](ScoreAttempt& a) {
			  a.fingerSpreadGapMs = 3.0;
			  a.columns[0].hits = 9;
			  a.columns[0].sdMs = 20;
		  },
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "gap 3.01 sd 20",
		  [](ScoreAttempt& a) {
			  a.fingerSpreadGapMs = 3.01;
			  a.columns[0].hits = 9;
			  a.columns[0].sdMs = 20;
		  },
		  false,
		  false,
		  soft,
		  PassCheck::SpreadGapExceeded,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "gap 3.01 sd 16.0",
		  [](ScoreAttempt& a) {
			  a.fingerSpreadGapMs = 3.01;
			  a.columns[0].hits = 9;
			  a.columns[0].sdMs = 16.0;
		  },
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "gap 3.01 no hits",
		  [](ScoreAttempt& a) { a.fingerSpreadGapMs = 3.01; },
		  false,
		  false,
		  soft,
		  PassCheck::SpreadGapExceeded,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "completion 0.75",
		  [](ScoreAttempt& a) { a.completion = 0.75; },
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "completion 0.74",
		  [](ScoreAttempt& a) { a.completion = 0.74; },
		  false,
		  false,
		  VerdictKind::IncompleteIgnored,
		  cp,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
		{ "no replay ignores finger fields",
		  [](ScoreAttempt& a) {
			  a.hasReplay = false;
			  a.orderSwaps = 5;
			  a.maxFingerCbShare = 9;
			  a.fingerSpreadGapMs = 9;
		  },
		  true,
		  false,
		  progress,
		  cp,
		  ft,
		  60,
		  1,
		  60,
		  0,
		  1 },
		{ "no replay keeps tension",
		  [](ScoreAttempt& a) {
			  a.hasReplay = false;
			  a.tensionFlagged = true;
		  },
		  false,
		  false,
		  soft,
		  PassCheck::TensionFlagged,
		  ft,
		  0,
		  0,
		  60,
		  0,
		  0 },
	};

	for (const EdgeCase& c : cases) {
		ScoreAttempt a = makeAttempt(
		  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "T", 97.0);
		c.change(a);
		const EvaluationResult r = evaluateAll({ a });
		const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
		const std::string what = std::string("edge ") + c.name;
		if (list.size() != 1) {
			check(false, what + ": expected 1 attempt");
			continue;
		}
		checkVerdict(list[0],
					 c.pass,
					 c.demote,
					 c.kind,
					 what,
					 c.passCheck,
					 c.cause,
					 c.verdictWorking,
					 c.verdictPassDays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		checkEqual(p.left.workingBpm, c.leftWorking, what + " left working");
		checkEqual(p.left.currentEpoch, c.leftEpoch, what + " left epoch");
		checkEqual(p.left.passDaysAtWorking.size(), c.leftDays, what + " days");
		checkEqual(p.right.currentEpoch, 0, what + " right epoch");
	}
}

void
testDemoteAtFloorLogsEvent()
{
	const EvaluationResult r = evaluateAll({ makeAttempt(
	  pillarDouble, handRight, 60, "2026-11-10 10:00:00", "G6", 90.0) });
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkHand(p.left, "left", HandWant(), "G6");
	HandWant right;
	right.epoch = 1;
	right.startedAt = "2026-11-10 10:00:00";
	right.latestHalf1 = 90.0;
	right.latestHalf2 = 90.0;
	right.events = 1;
	checkHand(p.right, "right", right, "G6");
	checkEvent(p.right,
			   0,
			   1,
			   "2026-11-10 10:00:00",
			   60,
			   60,
			   EpochEventType::Demote,
			   "G6",
			   EpochCause::OverallWifeLow,
			   "",
			   0,
			   "G6 event");
	checkVerdict(attemptsOf(r, pillarDouble)[0],
				 false,
				 true,
				 VerdictKind::Demoted,
				 "G6",
				 PassCheck::CleanPass,
				 EpochCause::OverallWifeLow,
				 60);
}

// A pass day is the first ten bytes of the trimmed date text, but attempts are
// ordered by the untrimmed text: a leading space sorts first, a leading
// no-break space sorts after every digit.
void
testPassDayExtraction()
{
	ScoreAttempt q1 = makeAttempt(pillarDouble,
								  handLeft,
								  60,
								  " \xC2\xA0"
								  "2026-03-04 09:00:00",
								  "G7d",
								  97.5);
	ScoreAttempt q2 = makeAttempt(
	  pillarDouble, handLeft, 60, "2026-03-04 10:00:00", "G7e", 97.5);
	ScoreAttempt q3 =
	  makeAttempt(pillarDouble, handLeft, 60, "2026-03-05", "G7f", 97.5);

	EvaluationResult r = evaluateAll({ q3, q2, q1 });
	std::vector<ScoreAttempt> list = attemptsOf(r, pillarDouble);
	if (list.size() == 3) {
		checkEqual(list[0].scoreKey, std::string("G7d"), "G7 order 0");
		checkVerdict(list[0],
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "G7 d",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 60,
					 1);
		checkVerdict(list[1],
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "G7 e",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 60,
					 1);
		checkVerdict(list[2],
					 true,
					 false,
					 VerdictKind::Advanced,
					 "G7 f",
					 PassCheck::CleanPass,
					 EpochCause::TwoPassDays,
					 65);
	} else {
		check(false, "G7: expected 3 attempts");
	}
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkEvent(p.left,
			   0,
			   0,
			   "2026-03-05",
			   60,
			   65,
			   EpochEventType::Advance,
			   "G7f",
			   EpochCause::TwoPassDays,
			   "",
			   0,
			   "G7 event");

	// A leading no-break space sorts last, so the same attempt arrives after
	// the hand has moved on.
	ScoreAttempt n1 = makeAttempt(pillarDouble,
								  handLeft,
								  60,
								  "\xC2\xA0"
								  "2026-03-04 09:00:00",
								  "G7a",
								  97.5);
	r = evaluateAll({ n1, q2, q3 });
	list = attemptsOf(r, pillarDouble);
	if (list.size() == 3) {
		checkEqual(list[2].scoreKey, std::string("G7a"), "G7 nbsp sorts last");
		checkVerdict(list[2],
					 true,
					 false,
					 VerdictKind::OffWorkingBpm,
					 "G7 a",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 65);
	} else {
		check(false, "G7: expected 3 attempts in the second run");
	}
}

// The day of a text with the day starting at midnight, as a plain reading of
// the rule: the first ten bytes of the trimmed text.
std::string
calendarDayOf(const std::string& text)
{
	return std::string(trimSpace(text).substr(0, 10));
}

void
testPlayDayOfTable()
{
	struct Case
	{
		const char* name;
		std::string text;
		int hour;
		std::string want;
	};
	const std::string nbsp = "\xC2\xA0";
	const std::vector<Case> cases = {
		{ "just before the start", "2026-03-15 03:59:59", 4, "2026-03-14" },
		{ "at the start", "2026-03-15 04:00:00", 4, "2026-03-15" },
		{ "midnight at hour 4", "2026-03-15 00:00:00", 4, "2026-03-14" },
		{ "end of day at hour 4", "2026-03-15 23:59:59", 4, "2026-03-15" },
		{ "hour 0 early", "2026-03-15 00:00:00", 0, "2026-03-15" },
		{ "hour 0 late", "2026-03-15 23:59:59", 0, "2026-03-15" },
		{ "hour 23 before", "2026-03-15 22:59:59", 23, "2026-03-14" },
		{ "hour 23 at", "2026-03-15 23:00:00", 23, "2026-03-15" },
		{ "first of a month", "2026-04-01 02:00:00", 4, "2026-03-31" },
		{ "first of March, leap year", "2024-03-01 00:30:00", 4, "2024-02-29" },
		{ "first of March, common year",
		  "2026-03-01 00:30:00",
		  4,
		  "2026-02-28" },
		{ "first of March, century", "1900-03-01 00:00:00", 4, "1900-02-28" },
		{ "first of March, fourth century",
		  "2000-03-01 00:00:00",
		  4,
		  "2000-02-29" },
		{ "first of January", "2026-01-01 00:30:00", 4, "2025-12-31" },
		{ "first of 0001", "0001-01-01 00:00:00", 4, "0000-12-31" },
		{ "first of March 0000", "0000-03-01 01:00:00", 4, "0000-02-29" },
		{ "first instant of 0000", "0000-01-01 01:00:00", 4, "0000-01-01" },
		{ "hour -1 is 0", "2026-03-15 00:00:00", -1, "2026-03-15" },
		{ "hour 24 is 23 before", "2026-03-15 22:59:59", 24, "2026-03-14" },
		{ "hour 24 is 23 at", "2026-03-15 23:00:00", 24, "2026-03-15" },
		{ "hour 1000 is 23", "2026-03-15 22:00:00", 1000, "2026-03-14" },
		{ "padded with spaces", " \t2026-03-15 01:00:00 \n", 4, "2026-03-14" },
		{ "padded with no-break spaces",
		  nbsp + "2026-03-15 01:00:00" + nbsp,
		  4,
		  "2026-03-14" },
		{ "hour only", "2026-03-15 01", 4, "2026-03-14" },
		{ "date only", "2026-03-15", 4, "2026-03-15" },
		{ "padded date only", "  2026-03-15  ", 4, "2026-03-15" },
		{ "empty", "", 4, "" },
		{ "white space only", " \t ", 4, "" },
		{ "short text", "abc", 4, "abc" },
		{ "single-digit month", "2026-3-15 01:00:00", 4, "2026-3-15 " },
		{ "slashes", "2026/03/15 01:00:00", 4, "2026/03/15" },
		{ "letter T separator", "2026-03-15T01:00:00", 4, "2026-03-15" },
		{ "no hour digits", "2026-03-15 ab:00:00", 4, "2026-03-15" },
		{ "one-digit hour", "2026-03-15 1:00:00", 4, "2026-03-15" },
		{ "hour of 99", "2026-03-15 99:00:00", 4, "2026-03-15" },
		{ "no date, only an hour", "xxxx-xx-xx 01:00:00", 4, "xxxx-xx-xx" },
		{ "day 30 of February", "2026-02-30 01:00:00", 4, "2026-02-30" },
		{ "day 29 of February, common year",
		  "2026-02-29 01:00:00",
		  4,
		  "2026-02-29" },
		{ "month 13", "2026-13-01 01:00:00", 4, "2026-13-01" },
		{ "month 00", "2026-00-10 01:00:00", 4, "2026-00-10" },
		{ "day 00", "2026-03-00 01:00:00", 4, "2026-03-00" },
		{ "text before the date", "x2026-03-15 01:00:00", 4, "x2026-03-1" },
	};
	for (const Case& c : cases) {
		checkEqual(playDayOf(c.text, c.hour),
				   c.want,
				   std::string("playDayOf ") + c.name);
	}
}

// With the day starting at midnight the play day is the first ten bytes of the
// trimmed text, for every text. The generated texts start as valid date-times
// and are then damaged, padded and cut, plus raw random bytes.
void
testPlayDayOfHourZeroIsCalendarDay()
{
	Rng rng(20261201);
	const std::string padding[] = {
		"", " ", "\t\n", "\xC2\xA0", "\xE3\x80\x80", "\xE2\x80\xAF"
	};
	const char alphabet[] = "0123456789-: Tx/\t\n\xC2\xA0";
	for (int run = 0; run < 20000; ++run) {
		std::string text =
		  formatTime(static_cast<std::int64_t>(rng.next() % 4102444800ULL));
		const int damage = rng.intn(4);
		for (int k = 0; k < damage; ++k) {
			const std::size_t at =
			  static_cast<std::size_t>(rng.intn(static_cast<int>(text.size())));
			const int pick = rng.intn(static_cast<int>(sizeof alphabet) - 1);
			text[at] = alphabet[pick];
		}
		if (rng.intn(3) == 0) {
			text.resize(static_cast<std::size_t>(
			  rng.intn(static_cast<int>(text.size()) + 1)));
		}
		text = padding[rng.intn(6)] + text + padding[rng.intn(6)];
		if (run % 10 == 0) {
			text.clear();
			const int length = rng.intn(24);
			for (int i = 0; i < length; ++i) {
				text.push_back(static_cast<char>(rng.next() & 0xFF));
			}
		}
		const std::string want = calendarDayOf(text);
		if (playDayOf(text, 0) != want) {
			check(
			  false,
			  sformat("hour 0 differs from the calendar day at run %d", run));
			return;
		}
	}
}

// For every valid date-time and every start hour, the play day is the calendar
// date of the instant a start-hour-sized shift earlier: one day back when the
// hour of the text is below the start hour. The reference is the independent
// civil-date arithmetic of this file. The years 1600 to 2499 cross the century
// years 1700, 1800, 1900 (not leap) and 2000, 2400 (leap); odd runs start on
// the first of January or March, where the previous date crosses a year or a
// February end.
void
testPlayDayOfAgainstCivilArithmetic()
{
	Rng rng(731);
	const std::int64_t first = epochSeconds(1600, 1, 1, 0, 0, 0);
	const std::int64_t last = epochSeconds(2500, 1, 1, 0, 0, 0);
	for (int run = 0; run < 40000; ++run) {
		std::int64_t secs =
		  first + static_cast<std::int64_t>(
					rng.next() % static_cast<std::uint64_t>(last - first));
		if (run % 2 == 1) {
			secs = epochSeconds(1600 + rng.intn(900),
								rng.intn(2) == 0 ? 1 : 3,
								1,
								rng.intn(6),
								rng.intn(60),
								rng.intn(60));
		}
		const int startHour = rng.intn(24);
		const std::string text = formatTime(secs);
		const int hourOfText = static_cast<int>((secs - first) % 86400 / 3600);
		const std::int64_t shifted =
		  hourOfText < startHour ? secs - 86400 : secs;
		const std::string want = formatTime(shifted).substr(0, 10);
		if (playDayOf(text, startHour) != want) {
			check(false,
				  sformat("play day of %s at hour %d differs from the civil "
						  "date %s",
						  text.c_str(),
						  startHour,
						  want.c_str()));
			return;
		}
	}
}

// Two clean passes at 23:50 and 00:10 of the next date are one pass day when
// the day starts at 4 and two when it starts at midnight; two passes at 03:00
// and 05:00 of one date are two pass days at 4 and one at midnight.
void
testPassDaysFollowThePlayDay()
{
	const auto run = [](const std::string& first,
						const std::string& second,
						int hour,
						bool useDefault) {
		const std::vector<ScoreAttempt> attempts = {
			makeAttempt(pillarDouble, handLeft, 60, first, "H1", 97.5),
			makeAttempt(pillarDouble, handLeft, 60, second, "H2", 97.5),
		};
		return useDefault ? evaluateAll(attempts) : evaluateAll(attempts, hour);
	};

	const std::string late = "2026-03-10 23:50:00";
	const std::string early = "2026-03-11 00:10:00";

	EvaluationResult r = run(late, early, 4, false);
	checkEqual(pillarById(r, pillarDouble).left.workingBpm,
			   60,
			   "night play at hour 4 stays at the working tempo");
	check(pillarById(r, pillarDouble).left.passDaysAtWorking ==
			std::vector<std::string>{ "2026-03-10" },
		  "night play at hour 4 is one pass day");
	checkEnum(attemptsOf(r, pillarDouble)[1].verdict.kind,
			  VerdictKind::CleanPassProgress,
			  "night play at hour 4: the second pass has not advanced");

	r = run(late, early, 0, false);
	checkEqual(pillarById(r, pillarDouble).left.workingBpm,
			   65,
			   "night play at hour 0 advances");
	checkEnum(attemptsOf(r, pillarDouble)[1].verdict.kind,
			  VerdictKind::Advanced,
			  "night play at hour 0: the second pass advances");

	r = run(late, early, 0, true);
	checkEqual(pillarById(r, pillarDouble).left.workingBpm,
			   65,
			   "no hour given counts calendar days");

	const std::string three = "2026-03-11 03:00:00";
	const std::string five = "2026-03-11 05:00:00";
	r = run(three, five, 4, false);
	checkEqual(pillarById(r, pillarDouble).left.workingBpm,
			   65,
			   "03:00 and 05:00 at hour 4 are two pass days");
	r = run(three, five, 0, false);
	checkEqual(pillarById(r, pillarDouble).left.workingBpm,
			   60,
			   "03:00 and 05:00 at hour 0 are one pass day");
	check(pillarById(r, pillarDouble).left.passDaysAtWorking ==
			std::vector<std::string>{ "2026-03-11" },
		  "03:00 and 05:00 at hour 0 share one pass day");
}

// The plays of the waiting-hand scenario on one pillar: Left fast-tracks, then
// passes twice at 65 while Right is still at 60, then Right advances on its
// second pass day. The keys are keyPrefix followed by a to e.
std::vector<ScoreAttempt>
releaseScript(std::string_view pillar, const std::string& keyPrefix)
{
	return {
		makeAttempt(
		  pillar, handLeft, 60, "2026-11-10 10:00:00", keyPrefix + "a", 99.0),
		makeAttempt(
		  pillar, handLeft, 65, "2026-11-10 10:01:00", keyPrefix + "b", 99.0),
		makeAttempt(
		  pillar, handLeft, 65, "2026-11-11 10:01:00", keyPrefix + "c", 97.5),
		makeAttempt(
		  pillar, handRight, 60, "2026-11-12 10:01:00", keyPrefix + "d", 97.5),
		makeAttempt(
		  pillar, handRight, 60, "2026-11-13 10:01:00", keyPrefix + "e", 97.5),
	};
}

// Every field of one pillar's summary after releaseScript(): Left at 70 after
// being released, Right at 65, the pillar held at 65 by Right.
void
checkReleaseOutcome(const PillarSummary& p,
					const std::string& keyPrefix,
					const std::string& what)
{
	HandWant left;
	left.working = 70;
	left.peak = 70;
	left.latestHalf1 = 97.5;
	left.latestHalf2 = 97.5;
	left.events = 2;
	checkHand(p.left, "left", left, what);
	checkEvent(p.left,
			   0,
			   0,
			   "2026-11-10 10:00:00",
			   60,
			   65,
			   EpochEventType::Advance,
			   keyPrefix + "a",
			   EpochCause::FastTrack,
			   "",
			   0,
			   what + " left event 0");
	checkEvent(p.left,
			   1,
			   0,
			   "2026-11-13 10:01:00",
			   65,
			   70,
			   EpochEventType::Advance,
			   keyPrefix + "e",
			   EpochCause::OtherHandAdvanced,
			   "right",
			   65,
			   what + " left event 1");
	HandWant right;
	right.working = 65;
	right.peak = 65;
	right.latestHalf1 = 97.5;
	right.latestHalf2 = 97.5;
	right.events = 1;
	checkHand(p.right, "right", right, what);
	checkEvent(p.right,
			   0,
			   0,
			   "2026-11-13 10:01:00",
			   60,
			   65,
			   EpochEventType::Advance,
			   keyPrefix + "e",
			   EpochCause::TwoPassDays,
			   "",
			   0,
			   what + " right event");
	checkEqual(p.unlockedWorkingBpm, 65, what + " unlocked");
	checkEqual(p.peakVerifiedBpm, 65, what + " peak");
	checkEnum(p.gating, GatingKind::RightPacing, what + " gating");
	checkBits(p.workingRating, 122.91666666666666, what + " working rating");
	checkBits(p.peakRating, 122.91666666666666, what + " peak rating");
	checkEqual(p.totalAttempts, 5, what + " total attempts");
}

// A hand that earned its step while the other hand is behind keeps waiting;
// when the other hand advances, the waiting hand takes its step at once with
// a cause that names the other hand.
void
testWaitingHandIsReleased()
{
	const EvaluationResult r = evaluateAll(releaseScript(pillarDouble, "G8"));
	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	if (list.size() != 5) {
		check(false, "G8: expected 5 attempts");
		return;
	}
	checkVerdict(list[0],
				 true,
				 false,
				 VerdictKind::Advanced,
				 "G8 a",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65);
	checkVerdict(list[1],
				 true,
				 false,
				 VerdictKind::CappedByOtherHand,
				 "G8 b",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65,
				 0,
				 "right",
				 60);
	checkVerdict(list[2],
				 true,
				 false,
				 VerdictKind::CappedByOtherHand,
				 "G8 c",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 65,
				 0,
				 "right",
				 60);
	checkVerdict(list[3],
				 true,
				 false,
				 VerdictKind::CleanPassProgress,
				 "G8 d",
				 PassCheck::CleanPass,
				 EpochCause::FastTrack,
				 60,
				 1);
	checkVerdict(list[4],
				 true,
				 false,
				 VerdictKind::Advanced,
				 "G8 e",
				 PassCheck::CleanPass,
				 EpochCause::TwoPassDays,
				 65,
				 0,
				 "left",
				 70);

	checkReleaseOutcome(pillarById(r, pillarDouble), "G8", "G8");
}

// The ids are spelled out here, apart from the constants, so a misspelt id or
// a changed order fails this check; the catalog test fails too, because it
// compares every family's pillar with these ids.
void
testPillarIdList()
{
	const char* want[] = { "trill",		 "triples",	  "double",
						   "paradiddle", "bracket",	  "handoff",
						   "anchor",	 "jumptrill", "twohandtrill",
						   "chordroll",	 "chordjack" };
	checkEqual(pillarIds.size(), sizeof want / sizeof want[0], "pillar count");
	for (std::size_t i = 0; i < pillarIds.size() && i < 11; ++i) {
		checkEqual(std::string(pillarIds[i]),
				   std::string(want[i]),
				   sformat("pillar id %zu", i));
	}
}

void
checkRatingEqual(const RatingSummary& got,
				 const RatingSummary& want,
				 const std::string& what)
{
	checkBits(got.workingRating, want.workingRating, what + " workingRating");
	checkBits(got.peakRating, want.peakRating, what + " peakRating");
	checkBits(
	  got.workingHarmonicBpm, want.workingHarmonicBpm, what + " working tempo");
	checkBits(got.peakHarmonicBpm, want.peakHarmonicBpm, what + " peak tempo");
	checkEqual(got.rankIndex, want.rankIndex, what + " rankIndex");
	checkEqual(got.nextRankIndex, want.nextRankIndex, what + " nextRankIndex");
	checkBits(
	  got.nextRankRating, want.nextRankRating, what + " nextRankRating");
	checkBits(got.progressToNextRank,
			  want.progressToNextRank,
			  what + " progressToNextRank");
}

// A player with attempts only in the first six pillars: those summaries are
// the ones the same attempts give with no other pillar present, the later
// pillars sit at the starting state, and the overall rating covers all of
// them, the unplayed ones at the lowest tempo.
void
testUnplayedPillarsAndUnchangedOriginals()
{
	std::vector<ScoreAttempt> attempts;
	for (std::size_t i = 0; i < goldenRatingPillars; ++i) {
		const std::vector<ScoreAttempt> script =
		  releaseScript(pillarIds[i], sformat("P%zu", i));
		attempts.insert(attempts.end(), script.begin(), script.end());
	}
	const EvaluationResult r = evaluateAll(attempts);
	checkEqual(r.pillars.size(), pillarIds.size(), "summary count");
	if (r.pillars.size() != pillarIds.size()) {
		return;
	}

	for (std::size_t i = 0; i < pillarIds.size(); ++i) {
		const PillarSummary& p = r.pillars[i];
		const std::string what = "pillar " + std::string(pillarIds[i]);
		checkEqual(p.id, std::string(pillarIds[i]), what + " id");
		if (i < goldenRatingPillars) {
			checkReleaseOutcome(p, sformat("P%zu", i), what);
			continue;
		}
		checkHand(p.left, "left", HandWant(), what);
		checkHand(p.right, "right", HandWant(), what);
		checkEqual(p.unlockedWorkingBpm, minBpm, what + " unlocked");
		checkEqual(p.peakVerifiedBpm, minBpm, what + " peak");
		checkBits(p.workingRating, 100.0, what + " working rating");
		checkBits(p.peakRating, 100.0, what + " peak rating");
		checkEqual(p.rankIndex, 0, what + " rank");
		checkEnum(p.gating, GatingKind::Balanced, what + " gating");
		checkEqual(p.totalAttempts, 0, what + " total attempts");
		check(attemptsOf(r, pillarIds[i]).empty(), what + " has no attempts");
	}

	checkRatingEqual(r.rating, computeRatingSummary(r.pillars), "overall");

	// Over the six played pillars alone, all at 65 BPM, the rating is the
	// fixed value of the golden rating checks; the three unplayed pillars pull
	// it down.
	const RatingSummary six = ratingOverGoldenPillars(r);
	checkBits(six.workingHarmonicBpm, 65.0, "six pillars harmonic tempo");
	checkBits(six.workingRating, 122.91666666666666, "six pillars rating");
	checkBits(
	  six.progressToNextRank, 0.22916666666666657, "six pillars progress");
	check(r.rating.workingRating < six.workingRating,
		  "unplayed pillars lower the overall rating");
}

// Every pillar, the three played with both hands on one chart included, gives
// the same result for the same plays: the rules do not look at the pillar.
void
testEveryPillarFollowsTheSameRules()
{
	std::vector<ScoreAttempt> attempts;
	for (std::size_t i = 0; i < pillarIds.size(); ++i) {
		const std::vector<ScoreAttempt> script =
		  releaseScript(pillarIds[i], sformat("P%zu", i));
		attempts.insert(attempts.end(), script.begin(), script.end());
	}
	const EvaluationResult r = evaluateAll(attempts);
	for (std::size_t i = 0; i < pillarIds.size() && i < r.pillars.size(); ++i) {
		checkReleaseOutcome(r.pillars[i],
							sformat("P%zu", i),
							"pillar " + std::string(pillarIds[i]));
	}
	checkRatingEqual(r.rating, computeRatingSummary(r.pillars), "all played");
}

// The cap mid-climb: the gating and the waiting state before release.
void
testCappedStateBeforeRelease()
{
	const EvaluationResult r = evaluateAll(
	  { makeAttempt(
		  pillarDouble, handLeft, 60, "2026-11-10 10:00:00", "C1", 99.0),
		makeAttempt(
		  pillarDouble, handLeft, 65, "2026-11-10 10:01:00", "C2", 99.0) });
	const PillarSummary& p = pillarById(r, pillarDouble);
	HandWant left;
	left.working = 65;
	left.peak = 65;
	left.capped = true;
	left.days = { "2026-11-10" };
	left.progress = 1.0;
	left.gate = NextGateKind::LockedByOtherHand;
	left.latestHalf1 = 99.0;
	left.latestHalf2 = 99.0;
	left.events = 1;
	checkHand(p.left, "left", left, "capped");
	checkEnum(p.gating, GatingKind::LeftCapped, "capped gating");
	checkEqual(p.unlockedWorkingBpm, 60, "capped unlocked");
}

void
testClimbToTheTopAndMastery()
{
	std::vector<ScoreAttempt> climb;
	for (int s = 0; s <= 48; ++s) {
		const int bpm = minBpm + s * bpmStep;
		climb.push_back(makeAttempt(
		  pillarDouble,
		  handLeft,
		  bpm,
		  sformat("2026-%02d-%02d 10:00:00", 1 + s / 28, 1 + s % 28),
		  sformat("C%02dL", s),
		  99.0));
		climb.push_back(makeAttempt(
		  pillarDouble,
		  handRight,
		  bpm,
		  sformat("2026-%02d-%02d 11:00:00", 1 + s / 28, 1 + s % 28),
		  sformat("C%02dR", s),
		  99.0));
	}
	const EvaluationResult r = evaluateAll(climb);
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkEqual(p.left.workingBpm, 300, "climb Left top");
	checkEqual(p.right.workingBpm, 300, "climb Right top");
	check(!p.left.cappedByOtherHand && !p.right.cappedByOtherHand,
		  "climb: nothing capped at the top");
	checkEqual(
	  p.left.epochs.size(), static_cast<std::size_t>(48), "climb Left events");
	checkEqual(p.right.epochs.size(),
			   static_cast<std::size_t>(48),
			   "climb Right events");
	checkEnum(p.left.nextGate, NextGateKind::Mastered, "climb Left gate");
	checkEnum(p.right.nextGate, NextGateKind::Mastered, "climb Right gate");
	checkBits(p.left.progressToNext, 1.0, "climb Left progress");
	checkEnum(p.gating, GatingKind::BothMastered, "climb gating");
	checkEqual(p.totalAttempts, 98, "climb total");
	checkBits(p.workingRating, 1200.0, "climb pillar rating");
	checkBits(p.peakRating, 1200.0, "climb pillar peak rating");
	checkEqual(p.rankIndex, 9, "climb pillar rank");
	const RatingSummary golden = ratingOverGoldenPillars(r);
	checkBits(golden.workingRating, 142.30769230769235, "climb overall rating");
	checkBits(
	  golden.workingHarmonicBpm, 69.230769230769241, "climb harmonic tempo");
	checkEqual(golden.rankIndex, 0, "climb overall rank");

	const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
	if (list.size() == 98) {
		checkVerdict(list[92],
					 true,
					 false,
					 VerdictKind::Advanced,
					 "climb 295",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 295);
		checkVerdict(list[94],
					 true,
					 false,
					 VerdictKind::Advanced,
					 "climb 300",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 300);
		checkVerdict(list[96],
					 true,
					 false,
					 VerdictKind::CleanPassAtMaxBpm,
					 "climb max Left");
		checkVerdict(list[97],
					 true,
					 false,
					 VerdictKind::CleanPassAtMaxBpm,
					 "climb max Right");
	} else {
		check(false, "climb: expected 98 attempts");
	}

	// The input order does not matter.
	std::vector<ScoreAttempt> reversed(climb.rbegin(), climb.rend());
	const EvaluationResult r2 = evaluateAll(reversed);
	check(pillarById(r2, pillarDouble).left.epochs.size() == 48 &&
			pillarById(r2, pillarDouble).right.workingBpm == 300,
		  "climb: reversed input gives the same result");

	// Every pillar at the top gives the top rating and rank.
	std::vector<ScoreAttempt> all;
	for (std::string_view id : pillarIds) {
		for (ScoreAttempt a : climb) {
			a.pillarId = std::string(id);
			a.scoreKey = std::string(id) + a.scoreKey;
			all.push_back(a);
		}
	}
	const EvaluationResult full = evaluateAll(all);
	checkBits(full.rating.workingRating, 1200.0, "all top: rating");
	checkBits(full.rating.peakRating, 1200.0, "all top: peak rating");
	checkBits(full.rating.workingHarmonicBpm, 300.0, "all top: tempo");
	checkEqual(full.rating.rankIndex, 9, "all top: rank");
	checkEqual(full.rating.nextRankIndex, 9, "all top: next rank");
	checkBits(full.rating.nextRankRating, 1200.0, "all top: next rating");
	checkBits(full.rating.progressToNextRank, 1.0, "all top: progress");
}

void
testResultShapeAndOverwrittenFields()
{
	// Attempts of an unknown pillar are dropped; every known pillar is present.
	const EvaluationResult r = evaluateAll({ makeAttempt(
	  "nope", handLeft, 60, "2026-11-10 10:00:00", "G10", 99.0) });
	checkEqual(r.pillars.size(), pillarIds.size(), "G10 pillar count");
	checkEqual(r.attemptsByPillar.size(), pillarIds.size(), "G10 list count");
	for (std::size_t i = 0; i < pillarIds.size(); ++i) {
		checkEqual(r.pillars[i].id, std::string(pillarIds[i]), "pillar order");
		checkEqual(r.pillars[i].totalAttempts, 0, "G10 no attempts");
		checkEnum(r.pillars[i].gating, GatingKind::Balanced, "G10 gating");
	}
	checkBits(ratingOverGoldenPillars(r).workingRating,
			  100.00000000000003,
			  "G10 rating");

	const EvaluationResult none = evaluateAll({});
	checkEqual(
	  none.pillars.size(), pillarIds.size(), "empty input pillar count");

	// The verdict fields of the input never survive.
	ScoreAttempt a =
	  makeAttempt(pillarTrill, handLeft, 60, "2026-11-10 10:00:00", "S", qnan);
	a.qualifiesPass = true;
	a.triggersDemote = true;
	a.verdict.kind = VerdictKind::Advanced;
	a.verdict.workingBpm = 99;
	a.verdict.otherHand = "right";
	const EvaluationResult r2 = evaluateAll({ a });
	checkVerdict(attemptsOf(r2, pillarTrill)[0],
				 false,
				 false,
				 VerdictKind::NonFiniteIgnored,
				 "overwritten verdict");
}

// Sorting by text: padded numbers order as text, so "K10" comes before "K2".
void
testSortOrder()
{
	std::vector<ScoreAttempt> v;
	v.push_back(
	  makeAttempt(pillarTrill, handLeft, 60, "2026-01-02 00:00:00", "A", 99));
	v.push_back(
	  makeAttempt(pillarTrill, handLeft, 60, "2026-01-01 00:00:00", "K2", 99));
	v.push_back(
	  makeAttempt(pillarTrill, handLeft, 60, "2026-01-01 00:00:00", "K10", 99));
	v.push_back(makeAttempt(
	  pillarTrill, handRight, 60, "2026-01-01 00:00:00", "K10", 99));
	v.push_back(
	  makeAttempt(pillarTrill, handBoth, 60, "2026-01-01 00:00:00", "K10", 99));
	sortAttemptsChronologically(v);
	const char* wantKeys[] = { "K10", "K10", "K10", "K2", "A" };
	const char* wantHands[] = { "both", "left", "right", "left", "left" };
	for (std::size_t i = 0; i < v.size(); ++i) {
		checkEqual(
		  v[i].scoreKey, std::string(wantKeys[i]), sformat("sort key %zu", i));
		checkEqual(
		  v[i].hand, std::string(wantHands[i]), sformat("sort hand %zu", i));
	}
}

// ---------------------------------------------------------------------------
// Property runs over seeded random streams.

std::vector<std::string>
pillarIdStrings()
{
	std::vector<std::string> out;
	for (std::string_view id : pillarIds) {
		out.emplace_back(id);
	}
	return out;
}

// False for a NaN or infinite rating.
bool
ratingBoundsHold(double workE, double peakE)
{
	return std::isfinite(workE) && std::isfinite(peakE) &&
		   workE >= 100.0 - 1e-9 && peakE <= 1200.0 + 1e-9 &&
		   workE <= peakE + 1e-9;
}

// Counts the epoch events of both hands of every pillar, so a property run can
// show that it reached advances and demotions at all.
void
countEpochEvents(const EvaluationResult& r, int& advances, int& demotions)
{
	for (const PillarSummary& p : r.pillars) {
		for (const HandProgress* h : { &p.left, &p.right }) {
			for (const EpochEvent& e : h->epochs) {
				if (e.type == EpochEventType::Advance) {
					++advances;
				} else {
					++demotions;
				}
			}
		}
	}
}

void
testEpochRatchetInvariantsProperty()
{
	int advances = 0;
	int demotions = 0;
	Rng rng(42);
	const std::vector<std::string> ids = pillarIdStrings();
	const std::string hands[] = { std::string(handLeft),
								  std::string(handRight) };

	for (int trial = 0; trial < 40; ++trial) {
		const int n = 10 + rng.intn(80);
		std::vector<ScoreAttempt> attempts;
		for (int i = 0; i < n; ++i) {
			const std::string& pid = ids[static_cast<std::size_t>(
			  rng.intn(static_cast<int>(ids.size())))];
			const std::string& hand = hands[rng.intn(2)];
			// Half of the plays are at the starting tempo, the working tempo
			// of every fresh hand.
			const int bpm =
			  rng.intn(2) == 0 ? minBpm : minBpm + rng.intn(10) * bpmStep;
			const int day = 1 + rng.intn(25);
			const std::string dt = sformat("2026-11-%02d %02d:%02d:%02d",
										   day,
										   i % 24,
										   (i * 3) % 60,
										   (i * 7) % 60);
			const double wife = 93.0 + rng.unit() * 6.8;
			ScoreAttempt a = makeAttempt(
			  pid, hand, bpm, dt, sformat("S_%d_%d", trial, i), wife);
			a.half1.wifePercent = 93.0 + rng.unit() * 6.8;
			a.half2.wifePercent = 93.0 + rng.unit() * 6.8;
			a.fingerSpreadGapMs = rng.unit() * 4.5;
			a.maxFingerCbShare = rng.unit() * 4.0;
			a.orderSwaps = rng.intn(3);
			a.tensionFlagged = rng.intn(6) == 0;
			// A third of the plays are clean, so the hands do reach advances.
			if (rng.intn(3) == 0) {
				const double clean = 98.6 + rng.unit() * 1.3;
				a.overallWife = clean;
				a.half1.wifePercent = clean;
				a.half2.wifePercent = clean;
				a.fingerSpreadGapMs = 0.0;
				a.maxFingerCbShare = 0.0;
				a.orderSwaps = 0;
				a.tensionFlagged = false;
			}
			if (rng.intn(8) == 0) {
				a.completion = 0.4;
			}
			attempts.push_back(a);
		}

		const EvaluationResult r = evaluateAll(attempts);
		const std::string t = sformat("trial %d: ", trial);
		if (r.pillars.size() != pillarIds.size()) {
			check(false, t + "expected one summary per pillar id");
			continue;
		}
		countEpochEvents(r, advances, demotions);
		check(ratingBoundsHold(r.rating.workingRating, r.rating.peakRating),
			  t + "invalid rating summary");
		for (const PillarSummary& p : r.pillars) {
			const std::string tp = t + p.id + ": ";
			check(p.left.workingBpm >= minBpm && p.left.workingBpm <= maxBpm &&
					p.right.workingBpm >= minBpm &&
					p.right.workingBpm <= maxBpm,
				  tp + "tempo out of bounds");
			check(p.left.peakVerifiedBpm >= p.left.workingBpm &&
					p.right.peakVerifiedBpm >= p.right.workingBpm,
				  tp + "peak below working");
			check(absInt(p.left.workingBpm - p.right.workingBpm) <= bpmStep,
				  tp + "cross-hand gap exceeds one step");
			check(p.unlockedWorkingBpm ==
					std::min(p.left.workingBpm, p.right.workingBpm),
				  tp + "unlocked tempo mismatch");
			check(r.attemptsByPillar.count(p.id) == 1,
				  tp + "missing attempt list");
		}
	}
	check(advances > 0, "property run produced no advance");
	check(demotions > 0, "property run produced no demotion");
}

bool
validBpmGrid(int bpm)
{
	return bpm >= minBpm && bpm <= maxBpm && (bpm - minBpm) % bpmStep == 0;
}

const HandProgress&
handForAttempt(const PillarSummary& p, const std::string& hand)
{
	return hand == handRight ? p.right : p.left;
}

// The steps a demoted attempt moves its hand down, written from the rule and
// not from the engine's constants: one for a soft-fail streak, two for a hard
// failure, three for a hard failure under 90.0 overall.
int
expectedDemoteSteps(const ScoreAttempt& demoted)
{
	if (demoted.verdict.cause == EpochCause::SoftFailStreak) {
		return 1;
	}
	return demoted.overallWife < 90.0 ? 3 : 2;
}

std::string
verifyTransitionInvariants(std::size_t idx,
						   const ScoreAttempt& lastEval,
						   const PillarSummary& pPrev,
						   const PillarSummary& pCur,
						   const std::vector<ScoreAttempt>& prefix)
{
	const HandProgress& hPrev = handForAttempt(pPrev, lastEval.hand);
	const HandProgress& hCur = handForAttempt(pCur, lastEval.hand);
	const std::string at =
	  sformat("step %zu (%s): ", idx, lastEval.scoreKey.c_str());

	if (lastEval.tensionFlagged) {
		if (lastEval.qualifiesPass) {
			return at + "tension-flagged run marked qualifiesPass";
		}
		if (hCur.workingBpm > hPrev.workingBpm) {
			return at + sformat("tension-flagged run promoted %d -> %d",
								hPrev.workingBpm,
								hCur.workingBpm);
		}
		if (hCur.passDaysAtWorking.size() > hPrev.passDaysAtWorking.size()) {
			return at + "tension-flagged run added a pass day";
		}
		if (!hPrev.cappedByOtherHand && hCur.cappedByOtherHand) {
			return at + "tension-flagged run armed the cap";
		}
	}

	if (hCur.workingBpm < hPrev.workingBpm) {
		if (lastEval.verdict.kind != VerdictKind::Demoted) {
			return at + "a hand moved down without a demoted verdict";
		}
		const int wantBpm = std::max(
		  minBpm, hPrev.workingBpm - expectedDemoteSteps(lastEval) * bpmStep);
		if (hCur.workingBpm != wantBpm) {
			return at + sformat("demoted %d -> %d, want %d",
								hPrev.workingBpm,
								hCur.workingBpm,
								wantBpm);
		}
		if (!hCur.passDaysAtWorking.empty() || hCur.cappedByOtherHand) {
			return at + "demotion retained pass days or the cap";
		}
		// One non-fast-track pass at the lower tempo after a demotion must not
		// combine with passes from before it.
		const ScoreAttempt probe = makeAttempt(lastEval.pillarId,
											   lastEval.hand,
											   wantBpm,
											   "2026-12-31 23:59:59",
											   lastEval.scoreKey + "_probe",
											   97.4);
		std::vector<ScoreAttempt> withProbe = prefix;
		withProbe.push_back(probe);
		const EvaluationResult probeResult = evaluateAll(withProbe);
		for (const PillarSummary& pp : probeResult.pillars) {
			if (pp.id == lastEval.pillarId) {
				const HandProgress& hp = handForAttempt(pp, lastEval.hand);
				if (hp.workingBpm != wantBpm) {
					return at + sformat("a single 97.4%% pass after demotion "
										"re-promoted %d -> %d",
										wantBpm,
										hp.workingBpm);
				}
			}
		}
	}
	return std::string();
}

// Empty when every invariant holds for every prefix of the stream.
std::string
verifyAttemptStreamInvariants(const std::vector<ScoreAttempt>& stream)
{
	std::vector<ScoreAttempt> sorted = stream;
	sortAttemptsChronologically(sorted);

	std::map<std::string, PillarSummary> prevPillars;
	bool havePrev = false;
	for (std::size_t step = 1; step <= sorted.size(); ++step) {
		const std::vector<ScoreAttempt> prefix(
		  sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(step));
		const EvaluationResult r = evaluateAll(prefix);
		const std::string at = sformat("step %zu: ", step - 1);
		if (!ratingBoundsHold(r.rating.workingRating, r.rating.peakRating)) {
			return at + sformat("invalid overall rating work=%.4f peak=%.4f",
								r.rating.workingRating,
								r.rating.peakRating);
		}

		std::map<std::string, PillarSummary> curMap;
		for (const PillarSummary& p : r.pillars) {
			curMap[p.id] = p;
			const std::string ap = at + "(" + p.id + "): ";
			if (!validBpmGrid(p.left.workingBpm) ||
				!validBpmGrid(p.right.workingBpm)) {
				return ap + "off-grid working tempo";
			}
			if (!validBpmGrid(p.left.peakVerifiedBpm) ||
				!validBpmGrid(p.right.peakVerifiedBpm)) {
				return ap + "off-grid peak tempo";
			}
			if (absInt(p.left.workingBpm - p.right.workingBpm) > bpmStep) {
				return ap + sformat("cross-hand gap above one step (%d, %d)",
									p.left.workingBpm,
									p.right.workingBpm);
			}
			if (p.unlockedWorkingBpm !=
				std::min(p.left.workingBpm, p.right.workingBpm)) {
				return ap + "unlocked tempo is not the minimum";
			}
			if (!ratingBoundsHold(p.workingRating, p.peakRating)) {
				return ap + sformat("invalid pillar rating work=%.4f peak=%.4f",
									p.workingRating,
									p.peakRating);
			}
		}

		const ScoreAttempt& last = sorted[step - 1];
		const auto cur = curMap.find(last.pillarId);
		if (cur != curMap.end() && havePrev) {
			const PillarSummary& pPrev = prevPillars[last.pillarId];
			const std::vector<ScoreAttempt>& annotated =
			  r.attemptsByPillar.at(last.pillarId);
			const std::string msg = verifyTransitionInvariants(
			  step - 1, annotated.back(), pPrev, cur->second, prefix);
			if (!msg.empty()) {
				return msg;
			}
		}
		prevPillars = curMap;
		havePrev = true;
	}
	return std::string();
}

// Removes single attempts while the violation persists, so a failure prints a
// minimal stream.
std::vector<ScoreAttempt>
shrinkAttemptStream(const std::vector<ScoreAttempt>& stream,
					std::string& lastMsg)
{
	std::vector<ScoreAttempt> cur = stream;
	lastMsg = verifyAttemptStreamInvariants(cur);
	if (lastMsg.empty()) {
		return cur;
	}
	bool changed = true;
	while (changed && cur.size() > 1) {
		changed = false;
		for (std::size_t i = 0; i < cur.size(); ++i) {
			std::vector<ScoreAttempt> cand = cur;
			cand.erase(cand.begin() + static_cast<std::ptrdiff_t>(i));
			const std::string msg = verifyAttemptStreamInvariants(cand);
			if (!msg.empty()) {
				cur = cand;
				lastMsg = msg;
				changed = true;
				break;
			}
		}
	}
	return cur;
}

std::string
formatStream(const std::vector<ScoreAttempt>& stream)
{
	std::string out;
	for (std::size_t i = 0; i < stream.size(); ++i) {
		const ScoreAttempt& a = stream[i];
		out += sformat("  [%zu] key=%s pillar=%s hand=%s bpm=%d dt=\"%s\" "
					   "wife=%.2f h1=%.2f h2=%.2f comp=%.2f tension=%d "
					   "gap=%.2f cb=%.2f swaps=%d valid=%d grade=%s\n",
					   i,
					   a.scoreKey.c_str(),
					   a.pillarId.c_str(),
					   a.hand.c_str(),
					   a.bpm,
					   a.dateTime.c_str(),
					   a.overallWife,
					   a.half1.wifePercent,
					   a.half2.wifePercent,
					   a.completion,
					   a.tensionFlagged ? 1 : 0,
					   a.fingerSpreadGapMs,
					   a.maxFingerCbShare,
					   a.orderSwaps,
					   a.etternaValid ? 1 : 0,
					   a.grade.c_str());
	}
	return out;
}

std::vector<ScoreAttempt>
generateMultiMonthStream(Rng& rng, int trial)
{
	const std::vector<std::string> ids = pillarIdStrings();
	const std::string primaryPillar =
	  ids[static_cast<std::size_t>(trial) % ids.size()];
	const int count = 12 + rng.intn(9);
	std::vector<ScoreAttempt> stream;

	int approxBpm[2] = { minBpm, minBpm };
	std::int64_t curTime = epochSeconds(2026, 1, 1, 9, 0, 0);

	for (int i = 0; i < count; ++i) {
		curTime += static_cast<std::int64_t>(12 + rng.intn(144)) * 3600;
		const int handIdx = rng.intn(2);
		const std::string hand =
		  handIdx == 1 ? std::string(handRight) : std::string(handLeft);
		std::string pid = primaryPillar;
		if (rng.intn(8) == 0) {
			pid = ids[static_cast<std::size_t>(
			  rng.intn(static_cast<int>(ids.size())))];
		}

		int bpm = approxBpm[handIdx];
		if (rng.intn(5) == 0) {
			const int delta = (rng.intn(5) - 2) * bpmStep;
			bpm = std::max(minBpm, std::min(maxBpm, bpm + delta));
		}

		const int mode = rng.intn(10);
		double wife = 97.4 + rng.unit() * 0.9;
		if (mode < 3) {
			wife = 98.6 + rng.unit() * 1.3;
		} else if (mode == 8) {
			wife = 90.0 + rng.unit() * 5.2;
		} else if (mode == 9) {
			wife = 95.8 + rng.unit() * 1.0;
		}

		ScoreAttempt a = makeAttempt(pid,
									 hand,
									 bpm,
									 formatTime(curTime),
									 sformat("ADV_%d_%03d", trial, i),
									 wife);
		a.half1.wifePercent = std::max(85.0, wife + (rng.unit() - 0.5) * 0.8);
		a.half2.wifePercent = std::max(85.0, wife + (rng.unit() - 0.5) * 0.8);
		a.fingerSpreadGapMs = rng.unit() * 2.6;
		a.maxFingerCbShare = rng.unit() * 1.2;
		if (rng.intn(7) == 0) {
			a.tensionFlagged = true;
		}
		if (rng.intn(9) == 0) {
			a.fingerSpreadGapMs = 3.2 + rng.unit() * 2.0;
		}
		if (rng.intn(12) == 0) {
			a.orderSwaps = 1 + rng.intn(3);
		}
		if (rng.intn(14) == 0) {
			a.maxFingerCbShare = 3.2 + rng.unit() * 4.0;
		}
		if (rng.intn(16) == 0) {
			a.completion = 0.45;
		}

		if (pid == primaryPillar && bpm == approxBpm[handIdx] &&
			a.completion >= 0.75) {
			if (wife >= 98.5 && !a.tensionFlagged &&
				a.fingerSpreadGapMs <= 3.0 && a.orderSwaps == 0 &&
				a.maxFingerCbShare < 1.5) {
				if (approxBpm[handIdx] < approxBpm[1 - handIdx] + bpmStep) {
					approxBpm[handIdx] =
					  std::min(maxBpm, approxBpm[handIdx] + bpmStep);
				}
			} else if (wife < 95.5 || a.orderSwaps >= 2 ||
					   a.maxFingerCbShare > 3.0) {
				const int downSteps = wife < 90.0 ? 3 : 2;
				approxBpm[handIdx] =
				  std::max(minBpm, approxBpm[handIdx] - downSteps * bpmStep);
				if (approxBpm[1 - handIdx] > approxBpm[handIdx] + bpmStep) {
					approxBpm[1 - handIdx] = approxBpm[handIdx] + bpmStep;
				}
			}
		}
		stream.push_back(a);
	}
	return stream;
}

void
testAdversarialMultiMonthStreamInvariants()
{
	int advances = 0;
	int demotions = 0;
	Rng rng(20261127);
	for (int trial = 0; trial < 1000; ++trial) {
		const std::vector<ScoreAttempt> stream =
		  generateMultiMonthStream(rng, trial);
		countEpochEvents(evaluateAll(stream), advances, demotions);
		const std::string msg = verifyAttemptStreamInvariants(stream);
		if (!msg.empty()) {
			std::string shrunkMsg;
			const std::vector<ScoreAttempt> shrunk =
			  shrinkAttemptStream(stream, shrunkMsg);
			check(false,
				  sformat(
					"multi-month trial %d invariant violated: %s\n"
					"minimal shrunk counterexample (%zu/%zu attempts): %s\n%s",
					trial,
					msg.c_str(),
					shrunk.size(),
					stream.size(),
					shrunkMsg.c_str(),
					formatStream(shrunk).c_str()));
			return;
		}
	}
	check(advances > 0, "multi-month run produced no advance");
	check(demotions > 0, "multi-month run produced no demotion");
}

void
testAdversarialDemotionEpochAndTensionChaos()
{
	Rng rng(9918273);
	const std::vector<std::string> ids = pillarIdStrings();

	for (int trial = 0; trial < 1000; ++trial) {
		const std::string& pid =
		  ids[static_cast<std::size_t>(trial) % ids.size()];
		const int stepsUp = 1 + rng.intn(48);
		std::vector<ScoreAttempt> stream;
		std::int64_t curDate = epochSeconds(2026, 1, 1, 10, 0, 0);
		const std::int64_t day = 24 * 3600;
		const std::string t = sformat("chaos trial %d: ", trial);

		if (trial % 2 == 0) {
			for (int s = 0; s < stepsUp; ++s) {
				const int bpm = minBpm + s * bpmStep;
				// Two distinct pass days at the target tempo before advancing.
				if (s == stepsUp - 1) {
					const std::string d1 = formatTime(curDate);
					curDate += day;
					const std::string d2 = formatTime(curDate);
					stream.push_back(makeAttempt(
					  pid, handLeft, bpm, d1, sformat("P_%d_L1", trial), 97.6));
					stream.push_back(makeAttempt(
					  pid, handLeft, bpm, d2, sformat("P_%d_L2", trial), 97.7));
					stream.push_back(makeAttempt(
					  pid, handRight, bpm, d2, sformat("P_%d_R", trial), 99.1));
				} else {
					const std::string dt = formatTime(curDate);
					stream.push_back(makeAttempt(pid,
												 handLeft,
												 bpm,
												 dt,
												 sformat("C_%d_%d_L", trial, s),
												 99.2));
					stream.push_back(makeAttempt(pid,
												 handRight,
												 bpm,
												 dt,
												 sformat("C_%d_%d_R", trial, s),
												 99.2));
				}
				curDate += day;
			}
			const int topBpm = minBpm + stepsUp * bpmStep;
			// A play at 92.0 fails hard but is not very rough: two steps down,
			// and not below the lowest tempo.
			const int downBpm = std::max(minBpm, topBpm - 2 * bpmStep);
			// Extra off-tempo passes at the tempo the hand moves down to, then
			// a demotion, then one pass at that tempo.
			stream.push_back(makeAttempt(pid,
										 handLeft,
										 downBpm,
										 formatTime(curDate),
										 sformat("OFF_%d", trial),
										 99.5));
			curDate += day;
			const ScoreAttempt dem = makeAttempt(pid,
												 handLeft,
												 topBpm,
												 formatTime(curDate),
												 sformat("DEM_%d", trial),
												 92.0);
			curDate += day;
			const ScoreAttempt repass = makeAttempt(pid,
													handLeft,
													downBpm,
													formatTime(curDate),
													sformat("REP_%d", trial),
													97.6);
			stream.push_back(dem);
			stream.push_back(repass);

			const EvaluationResult r = evaluateAll(stream);
			const PillarSummary& p = pillarById(r, pid);
			if (p.left.workingBpm != downBpm ||
				p.left.passDaysAtWorking.size() != 1 ||
				!ratingBoundsHold(r.rating.workingRating,
								  r.rating.peakRating)) {
				check(false,
					  t +
						sformat("stepsUp=%d expected Left=%d with one pass day "
								"after the demotion, got Left=%d with %zu days",
								stepsUp,
								downBpm,
								p.left.workingBpm,
								p.left.passDaysAtWorking.size()));
				return;
			}
		} else {
			// Tension-flagged and non-finite plays never promote above the
			// floor.
			for (int k = 0; k < 12; ++k) {
				ScoreAttempt a = makeAttempt(pid,
											 handLeft,
											 minBpm,
											 formatTime(curDate),
											 sformat("T_%d_%d", trial, k),
											 99.9);
				if (k % 4 == 3) {
					a.overallWife = qnan;
				} else {
					a.tensionFlagged = true;
				}
				stream.push_back(a);
				curDate += day;
			}
			const EvaluationResult r = evaluateAll(stream);
			const PillarSummary& p = pillarById(r, pid);
			if (p.left.workingBpm != minBpm ||
				!p.left.passDaysAtWorking.empty() ||
				!ratingBoundsHold(r.rating.workingRating,
								  r.rating.peakRating)) {
				check(
				  false,
				  t + "tension and NaN stream promoted or corrupted the state");
				return;
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Move-down sizes: two steps for a hard failure, three when its overall score
// is below 90.0, one for a soft-fail streak, never below the lowest tempo.

// A script of plays on one pillar, one second apart, on one play day until
// nextDay() is called.
struct Script
{
	std::vector<ScoreAttempt> plays;
	std::int64_t at = epochSeconds(2026, 3, 1, 10, 0, 0);

	// Appends a play and returns it so the caller can set more fields. The
	// reference is valid until the next call.
	ScoreAttempt& play(std::string_view hand,
					   int bpm,
					   double wife,
					   const std::string& key)
	{
		plays.push_back(
		  makeAttempt(pillarDouble, hand, bpm, formatTime(at), key, wife));
		at += 1;
		return plays.back();
	}

	void nextDay() { at += 24 * 3600; }

	// Both hands climb from the lowest tempo to bpm, one fast-track play each
	// per step, so each hand ends with stepsFromFloor(bpm) advance events.
	void climbTo(int bpm)
	{
		for (int b = minBpm; b < bpm; b += bpmStep) {
			play(handLeft, b, 99.0, sformat("UL%d", b));
			play(handRight, b, 99.0, sformat("UR%d", b));
		}
	}
};

int
stepsFromFloor(int bpm)
{
	return (bpm - minBpm) / bpmStep;
}

const ScoreAttempt&
playByKey(const EvaluationResult& r, const std::string& key)
{
	static const ScoreAttempt none;
	for (const ScoreAttempt& a : attemptsOf(r, pillarDouble)) {
		if (a.scoreKey == key) {
			return a;
		}
	}
	check(false, "play not found: " + key);
	return none;
}

void
checkHandMoves(const HandProgress& h,
			   int working,
			   int peak,
			   int epoch,
			   int events,
			   const std::string& what)
{
	checkEqual(h.workingBpm, working, what + " working");
	checkEqual(h.peakVerifiedBpm, peak, what + " peak");
	checkEqual(h.currentEpoch, epoch, what + " epoch");
	checkEqual(static_cast<int>(h.epochs.size()), events, what + " events");
}

struct MoveDownCase
{
	const char* name;
	std::function<void(ScoreAttempt&)> change;
	// 0 when the play does not fail hard.
	int steps;
	EpochCause cause;
	// The verdict's tempo for the left hand, and the right hand's tempo it
	// names after the pull, when both hands work at 100 BPM before the play.
	int verdictBpm;
	int verdictOtherBpm;
};

// Both hands work at 100 BPM; the left hand then plays one failing play. Every
// cause of a hard failure moves it down two steps, three when the overall
// score is below 90.0, and the right hand ends one step above it.
void
testMoveDownSizeByCause()
{
	const auto setWife = [](double overall, double h1, double h2) {
		return [=](ScoreAttempt& a) {
			a.overallWife = overall;
			a.half1.wifePercent = h1;
			a.half2.wifePercent = h2;
		};
	};
	const EpochCause unused = EpochCause::FastTrack;

	const std::vector<MoveDownCase> cases = {
		{ "overall 95.5", setWife(95.5, 97.0, 97.0), 0, unused, 0, 0 },
		{ "overall 95.49",
		  setWife(95.49, 97.0, 97.0),
		  2,
		  EpochCause::OverallWifeLow,
		  90,
		  95 },
		{ "overall 94.0",
		  setWife(94.0, 97.0, 97.0),
		  2,
		  EpochCause::OverallWifeLow,
		  90,
		  95 },
		{ "overall 90.01",
		  setWife(90.01, 97.0, 97.0),
		  2,
		  EpochCause::OverallWifeLow,
		  90,
		  95 },
		{ "overall 90.0",
		  setWife(90.0, 97.0, 97.0),
		  2,
		  EpochCause::OverallWifeLow,
		  90,
		  95 },
		{ "overall 89.99",
		  setWife(89.99, 97.0, 97.0),
		  3,
		  EpochCause::OverallWifeLow,
		  85,
		  90 },
		{ "overall 80.0",
		  setWife(80.0, 97.0, 97.0),
		  3,
		  EpochCause::OverallWifeLow,
		  85,
		  90 },
		{ "half1 95.0", setWife(97.0, 95.0, 97.0), 0, unused, 0, 0 },
		{ "half1 94.99",
		  setWife(97.0, 94.99, 97.0),
		  2,
		  EpochCause::Half1WifeLow,
		  90,
		  95 },
		{ "half1 85.0 with overall 97.0",
		  setWife(97.0, 85.0, 97.0),
		  2,
		  EpochCause::Half1WifeLow,
		  90,
		  95 },
		{ "half2 95.0", setWife(97.0, 97.0, 95.0), 0, unused, 0, 0 },
		{ "half2 94.99",
		  setWife(97.0, 97.0, 94.99),
		  2,
		  EpochCause::Half2WifeLow,
		  90,
		  95 },
		{ "half2 50.0 with overall 95.6",
		  setWife(95.6, 97.0, 50.0),
		  2,
		  EpochCause::Half2WifeLow,
		  90,
		  95 },
		{ "swaps 1",
		  [](ScoreAttempt& a) { a.orderSwaps = 1; },
		  0,
		  unused,
		  0,
		  0 },
		{ "swaps 2",
		  [](ScoreAttempt& a) { a.orderSwaps = 2; },
		  2,
		  EpochCause::OrderSwaps,
		  90,
		  95 },
		{ "cb 3.0",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 3.0; },
		  0,
		  unused,
		  0,
		  0 },
		{ "cb 3.01",
		  [](ScoreAttempt& a) { a.maxFingerCbShare = 3.01; },
		  2,
		  EpochCause::CbShareHigh,
		  90,
		  95 },
		{ "swaps 2 with overall 90.0",
		  [](ScoreAttempt& a) {
			  a.overallWife = 90.0;
			  a.orderSwaps = 2;
		  },
		  2,
		  EpochCause::OverallWifeLow,
		  90,
		  95 },
		{ "every cause with overall 89.99",
		  [](ScoreAttempt& a) {
			  a.overallWife = 89.99;
			  a.half1.wifePercent = 80.0;
			  a.half2.wifePercent = 80.0;
			  a.orderSwaps = 3;
			  a.maxFingerCbShare = 9.0;
		  },
		  3,
		  EpochCause::OverallWifeLow,
		  85,
		  90 },
	};

	const int start = 100;
	const int advances = stepsFromFloor(start);
	for (const MoveDownCase& c : cases) {
		Script s;
		s.climbTo(start);
		c.change(s.play(handLeft, start, 97.0, "F"));
		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		const ScoreAttempt& f = playByKey(r, "F");
		const std::string what = std::string("move down ") + c.name;

		if (c.steps == 0) {
			check(!f.triggersDemote, what + ": no move down flag");
			check(f.verdict.kind != VerdictKind::Demoted,
				  what + ": no demoted verdict");
			checkHandMoves(p.left, start, start, 0, advances, what + " left");
			checkHandMoves(p.right, start, start, 0, advances, what + " right");
			continue;
		}

		const int to = start - c.steps * bpmStep;
		checkVerdict(f,
					 false,
					 true,
					 VerdictKind::Demoted,
					 what,
					 PassCheck::CleanPass,
					 c.cause,
					 c.verdictBpm,
					 0,
					 "right",
					 c.verdictOtherBpm);
		checkHandMoves(p.left, to, start, 1, advances + 1, what + " left");
		checkEqual(p.left.epochStartedAt, f.dateTime, what + " left started");
		check(p.left.passDaysAtWorking.empty(), what + " left pass days");
		checkEvent(p.left,
				   static_cast<std::size_t>(advances),
				   1,
				   f.dateTime,
				   start,
				   to,
				   EpochEventType::Demote,
				   "F",
				   c.cause,
				   "",
				   0,
				   what + " left event");
		checkHandMoves(
		  p.right, to + bpmStep, start, 1, advances + 1, what + " right");
		checkEvent(p.right,
				   static_cast<std::size_t>(advances),
				   1,
				   f.dateTime,
				   start,
				   to + bpmStep,
				   EpochEventType::Demote,
				   "F",
				   EpochCause::OtherHandDemoted,
				   std::string(handLeft),
				   to,
				   what + " right event");
	}
}

// The second soft failure in a row moves the hand down one step, whatever its
// score, and the streak starts again after the move.
void
testSoftFailStreakMovesOneStep()
{
	const int start = 100;
	const int advances = stepsFromFloor(start);
	Script s;
	s.climbTo(start);
	s.play(handLeft, start, 97.5, "W1").tensionFlagged = true;
	s.nextDay();
	s.play(handLeft, start, 97.5, "W2").tensionFlagged = true;
	s.nextDay();
	s.play(handLeft, start - bpmStep, 97.5, "W3").tensionFlagged = true;
	const EvaluationResult r = evaluateAll(s.plays);
	const PillarSummary& p = pillarById(r, pillarDouble);

	checkVerdict(playByKey(r, "W1"),
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "soft streak W1",
				 PassCheck::TensionFlagged);
	checkVerdict(playByKey(r, "W2"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "soft streak W2",
				 PassCheck::CleanPass,
				 EpochCause::SoftFailStreak,
				 95);
	checkVerdict(playByKey(r, "W3"),
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "soft streak W3",
				 PassCheck::TensionFlagged);

	// One step down: 100 to 95. The right hand is already within one step.
	checkHandMoves(p.left, 95, start, 1, advances + 1, "soft streak left");
	checkEvent(p.left,
			   static_cast<std::size_t>(advances),
			   1,
			   playByKey(r, "W2").dateTime,
			   100,
			   95,
			   EpochEventType::Demote,
			   "W2",
			   EpochCause::SoftFailStreak,
			   "",
			   0,
			   "soft streak left event");
	check(p.left.passDaysAtWorking.empty(), "soft streak left pass days");
	checkHandMoves(p.right, 100, start, 0, advances, "soft streak right");
}

// From 60, 65 and 70 BPM a move down of either size ends at 60, with the real
// tempos in the epoch event, and the right hand stays within one step.
void
testMoveDownStopsAtTheLowestTempo()
{
	for (const int start : { 60, 65, 70 }) {
		for (const double overall : { 92.0, 85.0 }) {
			const std::string what =
			  sformat("floor from %d at %.1f", start, overall);
			const int advances = stepsFromFloor(start);
			Script s;
			s.climbTo(start);
			s.play(handLeft, start, overall, "F");
			const EvaluationResult r = evaluateAll(s.plays);
			const PillarSummary& p = pillarById(r, pillarDouble);
			const ScoreAttempt& f = playByKey(r, "F");

			checkVerdict(f,
						 false,
						 true,
						 VerdictKind::Demoted,
						 what,
						 PassCheck::CleanPass,
						 EpochCause::OverallWifeLow,
						 60,
						 0,
						 std::string(start == 70 ? "right" : ""),
						 start == 70 ? 65 : 0);
			checkHandMoves(p.left, 60, start, 1, advances + 1, what + " left");
			checkEvent(p.left,
					   static_cast<std::size_t>(advances),
					   1,
					   f.dateTime,
					   start,
					   60,
					   EpochEventType::Demote,
					   "F",
					   EpochCause::OverallWifeLow,
					   "",
					   0,
					   what + " left event");

			if (start == 70) {
				checkHandMoves(
				  p.right, 65, start, 1, advances + 1, what + " right");
				checkEvent(p.right,
						   static_cast<std::size_t>(advances),
						   1,
						   f.dateTime,
						   70,
						   65,
						   EpochEventType::Demote,
						   "F",
						   EpochCause::OtherHandDemoted,
						   std::string(handLeft),
						   60,
						   what + " right event");
			} else {
				checkHandMoves(
				  p.right, start, start, 0, advances, what + " right");
			}
		}
	}
}

// After a move down the other hand ends at most one step above the hand that
// moved, whatever it was doing before.
void
testMoveDownPullsTheOtherHand()
{
	// The other hand is one step below the mover: nothing to pull.
	{
		Script s;
		s.climbTo(95);
		s.play(handLeft, 95, 99.0, "A1");
		s.play(handLeft, 100, 92.0, "F");
		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		checkHandMoves(p.left, 90, 100, 1, 9, "below left");
		checkHandMoves(p.right, 95, 95, 0, 7, "below right");
	}

	// The other hand advanced after the mover and is one step above it: it ends
	// at the mover's new tempo plus one step, with its own event.
	{
		Script s;
		s.climbTo(100);
		s.play(handRight, 100, 99.0, "E1");
		s.play(handLeft, 100, 85.0, "F");
		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		const ScoreAttempt& f = playByKey(r, "F");
		checkHandMoves(p.left, 85, 100, 1, 9, "above left");
		checkHandMoves(p.right, 90, 105, 1, 10, "above right");
		checkEvent(p.right,
				   9,
				   1,
				   f.dateTime,
				   105,
				   90,
				   EpochEventType::Demote,
				   "F",
				   EpochCause::OtherHandDemoted,
				   std::string(handLeft),
				   85,
				   "above right event");
	}

	// The other hand earned its step and waits behind the mover. The pull ends
	// the wait: no cap, no pass days, no ready cause, so one clean play of
	// 97.5 counts as the first pass day and does not advance it.
	{
		Script s;
		s.climbTo(100);
		s.play(handRight, 100, 99.0, "C1");
		s.play(handRight, 105, 99.0, "C2");
		s.play(handLeft, 100, 92.0, "F");
		s.play(handRight, 95, 97.5, "C3");
		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		const ScoreAttempt& f = playByKey(r, "F");
		checkVerdict(playByKey(r, "C2"),
					 true,
					 false,
					 VerdictKind::CappedByOtherHand,
					 "waiting C2",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 105,
					 0,
					 std::string(handLeft),
					 100);
		checkHandMoves(p.left, 90, 100, 1, 9, "waiting left");
		checkHandMoves(p.right, 95, 105, 1, 10, "waiting right");
		checkEvent(p.right,
				   9,
				   1,
				   f.dateTime,
				   105,
				   95,
				   EpochEventType::Demote,
				   "F",
				   EpochCause::OtherHandDemoted,
				   std::string(handLeft),
				   90,
				   "waiting right event");
		check(!p.right.cappedByOtherHand, "waiting right is not capped");
		checkVerdict(playByKey(r, "C3"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "waiting C3",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 95,
					 1);
		check(p.right.passDaysAtWorking.size() == 1,
			  "waiting right has one pass day");
	}
}

// After a move down the pass days and the soft-fail streak are empty, and the
// hand climbs one step per counted pass as before.
void
testMoveDownThenClimb()
{
	const int start = 100;
	const int advances = stepsFromFloor(start);

	// A pass day and one soft failure before the move down do not carry over.
	{
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 97.5, "P1");
		s.play(handLeft, start, 97.5, "S1").tensionFlagged = true;
		const std::vector<ScoreAttempt> beforeMove = s.plays;
		// Each failure has a play day of its own, because a failure closes the
		// hand for its day.
		s.nextDay();
		s.play(handLeft, start, 92.0, "F");
		const std::vector<ScoreAttempt> atMove = s.plays;
		s.nextDay();
		s.play(handLeft, 90, 97.5, "S2").tensionFlagged = true;
		s.nextDay();
		s.play(handLeft, 90, 99.0, "U1");
		s.play(handLeft, 95, 99.0, "U2");
		s.play(handLeft, 100, 99.0, "U3");

		const EvaluationResult before = evaluateAll(beforeMove);
		check(pillarById(before, pillarDouble).left.passDaysAtWorking.size() ==
				1,
			  "climb: one pass day before the move down");

		const EvaluationResult at = evaluateAll(atMove);
		const PillarSummary& moved = pillarById(at, pillarDouble);
		checkHandMoves(
		  moved.left, 90, start, 1, advances + 1, "climb moved left");
		check(moved.left.passDaysAtWorking.empty(),
			  "climb: no pass days after the move down");
		checkHandMoves(
		  moved.right, 95, start, 1, advances + 1, "climb moved right");

		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		checkVerdict(playByKey(r, "S2"),
					 false,
					 false,
					 VerdictKind::SoftFailWarning,
					 "climb S2",
					 PassCheck::TensionFlagged);
		checkVerdict(playByKey(r, "U1"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 "climb U1",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 95);
		checkVerdict(playByKey(r, "U2"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 "climb U2",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 100);
		checkVerdict(playByKey(r, "U3"),
					 true,
					 false,
					 VerdictKind::CappedByOtherHand,
					 "climb U3",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 100,
					 0,
					 std::string(handRight),
					 95);
		checkEqual(p.left.workingBpm, 100, "climb left back at 100");
		check(p.left.cappedByOtherHand, "climb left waits for the right hand");
	}

	// Two clean plays on one day count as one pass day; the next day's play
	// is the second and moves the hand up one step.
	{
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 92.0, "F");
		s.nextDay();
		s.play(handLeft, 90, 97.5, "T1");
		s.play(handLeft, 90, 97.5, "T2");
		s.nextDay();
		s.play(handLeft, 90, 97.5, "T3");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "T1"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "days T1",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 90,
					 1);
		checkVerdict(playByKey(r, "T2"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "days T2",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 90,
					 1);
		checkVerdict(playByKey(r, "T3"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 "days T3",
					 PassCheck::CleanPass,
					 EpochCause::TwoPassDays,
					 95);
		checkEqual(
		  pillarById(r, pillarDouble).left.workingBpm, 95, "days: left at 95");
	}
}

// A play at another tempo, or with less than the least share of the chart
// played, moves nothing; a play with exactly the least share counts.
void
testMoveDownIgnoresOtherTemposAndShortPlays()
{
	const int start = 100;
	const int advances = stepsFromFloor(start);
	Script s;
	s.climbTo(start);
	s.play(handLeft, 95, 80.0, "O1");
	s.play(handLeft, start, 80.0, "O2").completion = 0.74;
	s.play(handRight, 105, 80.0, "O3");
	const std::vector<ScoreAttempt> ignored = s.plays;
	s.play(handLeft, start, 85.0, "O4").completion = 0.75;

	const EvaluationResult r = evaluateAll(ignored);
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkVerdict(playByKey(r, "O1"),
				 false,
				 false,
				 VerdictKind::OffWorkingBpm,
				 "ignored O1",
				 PassCheck::BelowWifeFloor,
				 EpochCause::FastTrack,
				 100);
	check(!playByKey(r, "O2").triggersDemote &&
			playByKey(r, "O2").verdict.kind == VerdictKind::IncompleteIgnored,
		  "ignored O2: a short play is left out");
	check(!playByKey(r, "O3").triggersDemote &&
			playByKey(r, "O3").verdict.kind == VerdictKind::OffWorkingBpm,
		  "ignored O3: a play at another tempo is left out");
	checkHandMoves(p.left, start, start, 0, advances, "ignored left");
	checkHandMoves(p.right, start, start, 0, advances, "ignored right");

	const EvaluationResult r2 = evaluateAll(s.plays);
	const PillarSummary& q = pillarById(r2, pillarDouble);
	checkVerdict(playByKey(r2, "O4"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "counted O4",
				 PassCheck::CleanPass,
				 EpochCause::OverallWifeLow,
				 85,
				 0,
				 "right",
				 90);
	checkHandMoves(q.left, 85, start, 1, advances + 1, "counted left");
	checkHandMoves(q.right, 90, start, 1, advances + 1, "counted right");
}

struct VerdictTempoCase
{
	const char* name;
	// Both hands work at this tempo before the leader plays.
	int base;
	// The hand that plays one fast-track step first and so ends one step above
	// the left hand; empty when neither does.
	std::string_view leader;
	// The overall score of the failing play, or of both plays of a streak.
	double overall;
	bool streak;
	EpochCause cause;
	int verdictBpm;
	std::string verdictOtherHand;
	int verdictOtherBpm;
};

// The verdict of a move down states the left hand's tempo after the move and
// names the right hand with its tempo after the pull exactly when the pull
// moved it.
void
testMoveDownVerdictTempos()
{
	const EpochCause low = EpochCause::OverallWifeLow;
	const EpochCause soft = EpochCause::SoftFailStreak;
	const std::vector<VerdictTempoCase> cases = {
		{ "same tempo, two steps", 100, "", 90.0, false, low, 90, "right", 95 },
		{ "same tempo, three steps",
		  100,
		  "",
		  89.99,
		  false,
		  low,
		  85,
		  "right",
		  90 },
		{ "same tempo, one step", 100, "", 97.5, true, soft, 95, "", 0 },
		{ "other one above, two steps",
		  95,
		  "right",
		  90.0,
		  false,
		  low,
		  85,
		  "right",
		  90 },
		{ "other one above, three steps",
		  95,
		  "right",
		  89.99,
		  false,
		  low,
		  80,
		  "right",
		  85 },
		{ "other one above, one step",
		  95,
		  "right",
		  97.5,
		  true,
		  soft,
		  90,
		  "right",
		  95 },
		{ "other one below, two steps",
		  95,
		  "left",
		  90.0,
		  false,
		  low,
		  90,
		  "",
		  0 },
		{ "other one below, three steps",
		  95,
		  "left",
		  89.99,
		  false,
		  low,
		  85,
		  "right",
		  90 },
		{ "other one below, one step",
		  95,
		  "left",
		  97.5,
		  true,
		  soft,
		  95,
		  "",
		  0 },
		{ "at the lowest tempo, other one above",
		  60,
		  "right",
		  89.99,
		  false,
		  low,
		  60,
		  "",
		  0 },
		{ "at the lowest tempo, same tempo",
		  60,
		  "",
		  97.5,
		  true,
		  soft,
		  60,
		  "",
		  0 },
	};

	for (const VerdictTempoCase& c : cases) {
		Script s;
		s.climbTo(c.base);
		int leftBpm = c.base;
		if (!c.leader.empty()) {
			s.play(c.leader, c.base, 99.0, "L");
			if (c.leader == handLeft) {
				leftBpm = c.base + bpmStep;
			}
		}
		if (c.streak) {
			s.play(handLeft, leftBpm, c.overall, "F1").tensionFlagged = true;
			s.nextDay();
			s.play(handLeft, leftBpm, c.overall, "F2").tensionFlagged = true;
		} else {
			s.play(handLeft, leftBpm, c.overall, "F2");
		}
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "F2"),
					 false,
					 true,
					 VerdictKind::Demoted,
					 std::string("verdict tempos ") + c.name,
					 PassCheck::CleanPass,
					 c.cause,
					 c.verdictBpm,
					 0,
					 c.verdictOtherHand,
					 c.verdictOtherBpm);
	}
}

// A move up names the other hand only when the same play released it. Every
// other kind keeps its own fields.
void
testVerdictFieldsByKind()
{
	// Both hands at 100: the left hand advances alone, waits for the right
	// hand, and the right hand's advance releases it in the same step.
	{
		Script s;
		s.climbTo(100);
		s.play(handLeft, 100, 99.0, "R1");
		s.play(handLeft, 105, 99.0, "R2");
		s.play(handRight, 100, 99.0, "R3");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "R1"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 "release R1",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 105);
		checkVerdict(playByKey(r, "R2"),
					 true,
					 false,
					 VerdictKind::CappedByOtherHand,
					 "release R2",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 105,
					 0,
					 "right",
					 100);
		checkVerdict(playByKey(r, "R3"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 "release R3",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 105,
					 0,
					 "left",
					 110);
	}

	// Kinds that neither move a hand nor cap it.
	{
		Script s;
		s.climbTo(100);
		s.play(handLeft, 95, 97.5, "K1");
		s.play(handLeft, 100, 97.5, "K2").completion = 0.5;
		s.play(handLeft, 100, 96.0, "K3");
		s.play(handLeft, 100, 97.5, "K4").tensionFlagged = true;
		s.nextDay();
		s.play(handLeft, 100, 97.5, "K5");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "K1"),
					 true,
					 false,
					 VerdictKind::OffWorkingBpm,
					 "kinds K1",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 100);
		checkVerdict(playByKey(r, "K2"),
					 false,
					 false,
					 VerdictKind::IncompleteIgnored,
					 "kinds K2");
		checkVerdict(playByKey(r, "K3"),
					 false,
					 false,
					 VerdictKind::NotPassed,
					 "kinds K3",
					 PassCheck::BelowWifeFloor);
		checkVerdict(playByKey(r, "K4"),
					 false,
					 false,
					 VerdictKind::SoftFailWarning,
					 "kinds K4",
					 PassCheck::TensionFlagged);
		checkVerdict(playByKey(r, "K5"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "kinds K5",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 100,
					 1);
	}

	// A clean pass at the top of the ladder.
	{
		Script s;
		s.climbTo(maxBpm);
		s.play(handLeft, maxBpm, 97.5, "M1");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "M1"),
					 true,
					 false,
					 VerdictKind::CleanPassAtMaxBpm,
					 "kinds M1");
	}
}

// The verdicts are a function of the attempts alone: the same history gives
// the same verdicts, field by field, on every evaluation.
void
testVerdictsRepeatExactly()
{
	const std::vector<ScoreAttempt> plays = releaseScript(pillarDouble, "H");
	const EvaluationResult first = evaluateAll(plays);
	const EvaluationResult second = evaluateAll(plays);
	const std::vector<ScoreAttempt>& a = attemptsOf(first, pillarDouble);
	const std::vector<ScoreAttempt>& b = attemptsOf(second, pillarDouble);
	checkEqual(a.size(), b.size(), "repeat: attempt count");
	for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
		const std::string what = sformat("repeat: attempt %zu", i);
		checkEnum(a[i].verdict.kind, b[i].verdict.kind, what + " kind");
		checkEnum(
		  a[i].verdict.passCheck, b[i].verdict.passCheck, what + " passCheck");
		checkEnum(a[i].verdict.cause, b[i].verdict.cause, what + " cause");
		checkEqual(
		  a[i].verdict.workingBpm, b[i].verdict.workingBpm, what + " bpm");
		checkEqual(
		  a[i].verdict.passDays, b[i].verdict.passDays, what + " passDays");
		checkEqual(
		  a[i].verdict.otherHand, b[i].verdict.otherHand, what + " otherHand");
		checkEqual(a[i].verdict.otherHandBpm,
				   b[i].verdict.otherHandBpm,
				   what + " otherHandBpm");
	}

	std::vector<ScoreAttempt> down;
	{
		Script s;
		s.climbTo(100);
		s.play(handLeft, 100, 89.0, "D1");
		down = s.plays;
	}
	const EvaluationResult d1 = evaluateAll(down);
	const EvaluationResult d2 = evaluateAll(down);
	const ScoreAttempt& x = playByKey(d1, "D1");
	const ScoreAttempt& y = playByKey(d2, "D1");
	checkEqual(x.verdict.workingBpm, y.verdict.workingBpm, "repeat: down bpm");
	checkEqual(x.verdict.otherHand, y.verdict.otherHand, "repeat: down hand");
	checkEqual(
	  x.verdict.otherHandBpm, y.verdict.otherHandBpm, "repeat: down hand bpm");
}

// ---------------------------------------------------------------------------
// One counted miss per hand per play day.

// An attempt of a closed hand changes nothing and states the hand's tempo at
// that moment; its pass check and qualifiesPass describe the play itself.
void
checkClosed(const ScoreAttempt& a,
			bool pass,
			PassCheck passCheck,
			int workingBpm,
			const std::string& what)
{
	checkVerdict(a,
				 pass,
				 false,
				 VerdictKind::ClosedForDay,
				 what,
				 passCheck,
				 EpochCause::FastTrack,
				 workingBpm);
}

// A hard failure closes the hand for the play day. Every later attempt of that
// day is closed, at the new tempo, at the old tempo, clean or failing, and the
// tempo, the pass days, the streak and the other hand stay as the miss left
// them. The next play day counts again.
void
testHardMissClosesTheDay()
{
	const int start = 100;
	const int advances = stepsFromFloor(start);
	const int moved = start - demoteStepsHard * bpmStep;
	Script s;
	s.climbTo(start);
	s.play(handLeft, start, 92.0, "M1");
	// A soft failure at the new tempo: the order of the checks decides this
	// one, because the tempo already differs from the miss's tempo and a
	// counted play would add to the streak.
	s.play(handLeft, moved, 97.5, "C1").tensionFlagged = true;
	s.play(handLeft, start, 97.5, "C2");
	s.play(handLeft, moved, 99.0, "C3");
	s.play(handLeft, moved, 92.0, "C4");
	s.nextDay();
	s.play(handLeft, moved, 97.5, "N1").tensionFlagged = true;
	s.play(handLeft, moved, 97.5, "N2").tensionFlagged = true;
	const EvaluationResult r = evaluateAll(s.plays);
	const PillarSummary& p = pillarById(r, pillarDouble);

	checkVerdict(playByKey(r, "M1"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "closed M1",
				 PassCheck::CleanPass,
				 EpochCause::OverallWifeLow,
				 moved,
				 0,
				 std::string(handRight),
				 moved + bpmStep);
	checkClosed(
	  playByKey(r, "C1"), false, PassCheck::TensionFlagged, moved, "closed C1");
	checkClosed(
	  playByKey(r, "C2"), true, PassCheck::CleanPass, moved, "closed C2");
	checkClosed(
	  playByKey(r, "C3"), true, PassCheck::CleanPass, moved, "closed C3");
	checkClosed(
	  playByKey(r, "C4"), false, PassCheck::BelowWifeFloor, moved, "closed C4");
	checkVerdict(playByKey(r, "N1"),
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "closed N1",
				 PassCheck::TensionFlagged);
	checkClosed(
	  playByKey(r, "N2"), false, PassCheck::TensionFlagged, moved, "closed N2");

	checkHandMoves(p.left, moved, start, 1, advances + 1, "closed left");
	check(p.left.passDaysAtWorking.empty(), "closed left pass days");
	checkEqual(p.left.closedDay, std::string("2026-03-02"), "closed left day");
	checkHandMoves(
	  p.right, moved + bpmStep, start, 1, advances + 1, "closed right");
	checkEqual(p.right.closedDay, std::string(), "closed right day");
}

// A soft failure closes the hand too: the second one of the same play day does
// not count towards the streak, and one on the next play day does.
void
testSoftMissClosesTheDay()
{
	const int start = 100;
	const int advances = stepsFromFloor(start);
	Script s;
	s.climbTo(start);
	s.play(handLeft, start, 97.5, "W1").tensionFlagged = true;
	s.play(handLeft, start, 97.5, "W2").tensionFlagged = true;
	const std::vector<ScoreAttempt> sameDay = s.plays;
	s.nextDay();
	s.play(handLeft, start, 97.5, "W3").tensionFlagged = true;

	const EvaluationResult closed = evaluateAll(sameDay);
	checkVerdict(playByKey(closed, "W1"),
				 false,
				 false,
				 VerdictKind::SoftFailWarning,
				 "soft closed W1",
				 PassCheck::TensionFlagged);
	checkClosed(playByKey(closed, "W2"),
				false,
				PassCheck::TensionFlagged,
				start,
				"soft closed W2");
	checkHandMoves(pillarById(closed, pillarDouble).left,
				   start,
				   start,
				   0,
				   advances,
				   "soft closed left");

	const EvaluationResult r = evaluateAll(s.plays);
	checkVerdict(playByKey(r, "W3"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "soft next day W3",
				 PassCheck::CleanPass,
				 EpochCause::SoftFailStreak,
				 start - bpmStep);
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkHandMoves(
	  p.left, start - bpmStep, start, 1, advances + 1, "soft next day left");
	checkEqual(
	  p.left.closedDay, std::string("2026-03-02"), "soft next day closed day");
}

// A pass does not close the hand, so a miss after it counts and closes. A play
// that is only not a pass does not close it either.
void
testPassDoesNotCloseTheDay()
{
	const int start = 100;
	{
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 97.5, "P1");
		s.play(handLeft, start, 92.0, "X1");
		s.play(handLeft, start - 2 * bpmStep, 97.5, "X2");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "P1"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "pass then miss P1",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 start,
					 1);
		checkVerdict(playByKey(r, "X1"),
					 false,
					 true,
					 VerdictKind::Demoted,
					 "pass then miss X1",
					 PassCheck::CleanPass,
					 EpochCause::OverallWifeLow,
					 start - 2 * bpmStep,
					 0,
					 std::string(handRight),
					 start - bpmStep);
		checkClosed(playByKey(r, "X2"),
					true,
					PassCheck::CleanPass,
					start - 2 * bpmStep,
					"pass then miss X2");
		const PillarSummary& p = pillarById(r, pillarDouble);
		check(p.left.passDaysAtWorking.empty(),
			  "pass then miss: pass days cleared and kept empty");
		checkEqual(p.left.closedDay,
				   std::string("2026-03-01"),
				   "pass then miss closed day");
	}
	{
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 96.0, "Q1");
		s.play(handLeft, start, 97.5, "Q2");
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "Q1"),
					 false,
					 false,
					 VerdictKind::NotPassed,
					 "not passed then pass Q1",
					 PassCheck::BelowWifeFloor);
		checkVerdict(playByKey(r, "Q2"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "not passed then pass Q2",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 start,
					 1);
		checkEqual(pillarById(r, pillarDouble).left.closedDay,
				   std::string(),
				   "not passed then pass closed day");
	}
}

// A move down caused by the other hand neither closes the pulled hand nor
// reopens it.
void
testPullDoesNotChangeTheClosedDay()
{
	const int start = 100;
	const int moved = start - demoteStepsHard * bpmStep;
	{
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 92.0, "L1");
		// The right hand was pulled to moved + bpmStep and plays on its own.
		s.play(handRight, moved + bpmStep, 97.5, "R1").tensionFlagged = true;
		s.play(handRight, moved + bpmStep, 97.5, "R2").tensionFlagged = true;
		const EvaluationResult r = evaluateAll(s.plays);
		checkVerdict(playByKey(r, "R1"),
					 false,
					 false,
					 VerdictKind::SoftFailWarning,
					 "pulled R1",
					 PassCheck::TensionFlagged);
		checkClosed(playByKey(r, "R2"),
					false,
					PassCheck::TensionFlagged,
					moved + bpmStep,
					"pulled R2");
		const PillarSummary& p = pillarById(r, pillarDouble);
		checkEqual(p.left.closedDay, std::string("2026-03-01"), "pulled left");
		checkEqual(
		  p.right.closedDay, std::string("2026-03-01"), "pulled right");
	}
	{
		Script s;
		s.climbTo(start);
		s.play(handRight, start, 97.5, "R1").tensionFlagged = true;
		s.play(handLeft, start, 92.0, "L1");
		s.play(handRight, moved + bpmStep, 97.5, "R2").tensionFlagged = true;
		const EvaluationResult r = evaluateAll(s.plays);
		checkClosed(playByKey(r, "R2"),
					false,
					PassCheck::TensionFlagged,
					moved + bpmStep,
					"closed then pulled R2");
		const PillarSummary& p = pillarById(r, pillarDouble);
		checkHandMoves(p.right,
					   moved + bpmStep,
					   start,
					   1,
					   stepsFromFloor(start) + 1,
					   "closed then pulled right");
		checkEqual(p.right.closedDay,
				   std::string("2026-03-01"),
				   "closed then pulled right day");
	}
	{
		// The pulled hand is not closed by the pull alone.
		Script s;
		s.climbTo(start);
		s.play(handLeft, start, 92.0, "L1");
		const EvaluationResult r = evaluateAll(s.plays);
		checkEqual(pillarById(r, pillarDouble).right.closedDay,
				   std::string(),
				   "pulled hand is not closed");
	}
}

// The day starts at the hour the caller passes: a miss at 03:00 and a miss at
// 05:00 of one calendar date are two play days when the day starts at 4 and
// one play day when it starts at midnight.
void
testClosedDayFollowsTheDayStartHour()
{
	const std::vector<ScoreAttempt> plays = {
		makeAttempt(
		  pillarDouble, handLeft, 60, "2026-03-11 03:00:00", "D1", 92.0),
		makeAttempt(
		  pillarDouble, handLeft, 60, "2026-03-11 05:00:00", "D2", 92.0),
	};

	EvaluationResult r = evaluateAll(plays, 4);
	checkEnum(attemptsOf(r, pillarDouble)[1].verdict.kind,
			  VerdictKind::Demoted,
			  "day start 4: the 05:00 miss counts");
	checkEqual(pillarById(r, pillarDouble).left.closedDay,
			   std::string("2026-03-11"),
			   "day start 4: closed day");
	checkEqual(pillarById(r, pillarDouble).left.currentEpoch,
			   2,
			   "day start 4: two misses counted");

	r = evaluateAll(plays, 0);
	checkEnum(attemptsOf(r, pillarDouble)[1].verdict.kind,
			  VerdictKind::ClosedForDay,
			  "day start 0: the 05:00 miss is closed");
	checkEqual(pillarById(r, pillarDouble).left.currentEpoch,
			   1,
			   "day start 0: one miss counted");
}

// One sitting of five plays of the right hand, both hands at 80: only the first
// failure counts, and the tempos stay where it left them.
void
testOneSittingCountsOneMiss()
{
	Script s;
	s.climbTo(80);
	s.play(handRight, 80, 94.13, "S1");
	s.play(handRight, 70, 97.5, "S2").tensionFlagged = true;
	s.play(handRight, 70, 97.5, "S3").tensionFlagged = true;
	s.play(handRight, 65, 97.5, "S4").tensionFlagged = true;
	s.play(handRight, 65, 97.5, "S5").tensionFlagged = true;
	const EvaluationResult r = evaluateAll(s.plays);
	checkVerdict(playByKey(r, "S1"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "sitting S1",
				 PassCheck::CleanPass,
				 EpochCause::OverallWifeLow,
				 70,
				 0,
				 std::string(handLeft),
				 75);
	for (const char* key : { "S2", "S3", "S4", "S5" }) {
		checkClosed(playByKey(r, key),
					false,
					PassCheck::TensionFlagged,
					70,
					std::string("sitting ") + key);
	}
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkEqual(p.right.workingBpm, 70, "sitting right");
	checkEqual(p.left.workingBpm, 75, "sitting left");
	checkEqual(p.right.currentEpoch, 1, "sitting right epoch");
	checkEqual(p.left.currentEpoch, 1, "sitting left epoch");
}

// An attempt with no usable date neither closes a hand nor is closed.
void
testUnusableDateNeitherClosesNorIsClosed()
{
	const std::string blank = " ";
	// Trims to nothing and sorts after every real date.
	const std::string spaceLast = "\xC2\xA0";
	const std::vector<ScoreAttempt> plays = {
		makeAttempt(pillarDouble, handLeft, 60, blank, "U1", 92.0),
		makeAttempt(
		  pillarDouble, handLeft, 60, "2026-03-01 10:00:00", "U2", 92.0),
		makeAttempt(
		  pillarDouble, handLeft, 60, "2026-03-01 10:01:00", "U3", 92.0),
		makeAttempt(pillarDouble, handLeft, 60, spaceLast, "U4", 92.0),
	};
	const EvaluationResult r = evaluateAll(plays);
	checkEnum(playByKey(r, "U1").verdict.kind,
			  VerdictKind::Demoted,
			  "no date U1 counts");
	checkEnum(playByKey(r, "U2").verdict.kind,
			  VerdictKind::Demoted,
			  "no date U2 counts: U1 closed nothing");
	checkEnum(playByKey(r, "U3").verdict.kind,
			  VerdictKind::ClosedForDay,
			  "no date U3 is closed by U2");
	checkEnum(playByKey(r, "U4").verdict.kind,
			  VerdictKind::Demoted,
			  "no date U4 counts: it is never closed");
	const PillarSummary& p = pillarById(r, pillarDouble);
	checkEqual(p.left.currentEpoch, 3, "no date epochs");
	checkEqual(p.left.closedDay, std::string("2026-03-01"), "no date day");
}

// ---------------------------------------------------------------------------
// Hands without finger measures. A hand that does not have exactly two columns
// (a seven-key hand has three or four) has no finger fields, so the rules
// count its overall percent and both halves only.

// A passing play at the lowest tempo whose finger fields are set by the
// caller. The columns are the four of a four-key chart, with no hits.
ScoreAttempt
fingerFieldPlay(std::string_view hand,
				const std::string& key,
				bool measures,
				double gap,
				double cb,
				int swaps)
{
	ScoreAttempt a =
	  makeAttempt(pillarDouble, hand, 60, "2026-03-01 10:00:00", key, 97.5);
	a.hasFingerMeasures = measures;
	a.fingerSpreadGapMs = gap;
	a.maxFingerCbShare = cb;
	a.orderSwaps = swaps;
	return a;
}

// One set of finger fields and the verdict an attempt with finger measures
// gets for it.
struct FingerFieldCase
{
	const char* name;
	double gap;
	double cb;
	int swaps;
	bool pass;
	bool demote;
	VerdictKind kind;
	PassCheck passCheck;
	EpochCause cause;
	int workingBpm;
};

const FingerFieldCase fingerFieldCases[] = {
	{ "gap",
	  50.0,
	  0.0,
	  0,
	  false,
	  false,
	  VerdictKind::SoftFailWarning,
	  PassCheck::SpreadGapExceeded,
	  EpochCause::FastTrack,
	  0 },
	{ "clean cb share",
	  0.0,
	  2.0,
	  0,
	  false,
	  false,
	  VerdictKind::NotPassed,
	  PassCheck::CbShareExceeded,
	  EpochCause::FastTrack,
	  0 },
	{ "clean order swap",
	  0.0,
	  0.0,
	  1,
	  false,
	  false,
	  VerdictKind::NotPassed,
	  PassCheck::OrderSwapsDetected,
	  EpochCause::FastTrack,
	  0 },
	{ "hard order swaps",
	  0.0,
	  0.0,
	  5,
	  false,
	  true,
	  VerdictKind::Demoted,
	  PassCheck::CleanPass,
	  EpochCause::OrderSwaps,
	  minBpm },
	{ "hard cb share",
	  0.0,
	  10.0,
	  0,
	  false,
	  true,
	  VerdictKind::Demoted,
	  PassCheck::CleanPass,
	  EpochCause::CbShareHigh,
	  minBpm },
	{ "every field",
	  50.0,
	  10.0,
	  5,
	  false,
	  true,
	  VerdictKind::Demoted,
	  PassCheck::CleanPass,
	  EpochCause::OrderSwaps,
	  minBpm },
	{ "NaN gap",
	  qnan,
	  0.0,
	  0,
	  false,
	  false,
	  VerdictKind::NonFiniteIgnored,
	  PassCheck::CleanPass,
	  EpochCause::FastTrack,
	  0 },
	{ "NaN cb share",
	  0.0,
	  qnan,
	  0,
	  false,
	  false,
	  VerdictKind::NonFiniteIgnored,
	  PassCheck::CleanPass,
	  EpochCause::FastTrack,
	  0 },
	{ "NaN gap and cb share",
	  qnan,
	  qnan,
	  3,
	  false,
	  false,
	  VerdictKind::NonFiniteIgnored,
	  PassCheck::CleanPass,
	  EpochCause::FastTrack,
	  0 },
};

// Finger fields that would fail a finger check change nothing for an
// attempt without finger measures: it is a clean pass, never a finger-caused
// demotion, and its finger fields are not kept as the hand's latest gap. The
// same attempt with finger measures gets the verdict of its finger fields.
void
testNoFingerMeasuresSkipsTheFingerChecks()
{
	int n = 0;
	for (const std::string_view hand : { handLeft, handRight }) {
		for (const FingerFieldCase& c : fingerFieldCases) {
			++n;
			const std::string what = std::string("no measures ") + c.name +
									 " " + std::string(hand) + ": ";
			const std::string key = sformat("FM%d", n);

			const EvaluationResult off = evaluateAll(
			  { fingerFieldPlay(hand, key, false, c.gap, c.cb, c.swaps) });
			const std::vector<ScoreAttempt>& offList =
			  attemptsOf(off, pillarDouble);
			if (offList.size() != 1) {
				check(false, what + "expected 1 attempt");
				continue;
			}
			checkVerdict(offList[0],
						 true,
						 false,
						 VerdictKind::CleanPassProgress,
						 what + "verdict",
						 PassCheck::CleanPass,
						 EpochCause::FastTrack,
						 minBpm,
						 1);
			const PillarSummary& offPillar = pillarById(off, pillarDouble);
			const HandProgress& offHand =
			  hand == handRight ? offPillar.right : offPillar.left;
			checkEqual(offHand.workingBpm, minBpm, what + "working tempo");
			checkEqual(offHand.currentEpoch, 0, what + "no epoch");
			checkEqual(offHand.epochs.size(),
					   static_cast<std::size_t>(0),
					   what + "no epoch event");
			checkBits(offHand.latestSpreadGapMs, 0.0, what + "latest gap");

			const std::string onWhat = std::string("measures ") + c.name + " " +
									   std::string(hand) + ": ";
			const EvaluationResult on = evaluateAll(
			  { fingerFieldPlay(hand, key, true, c.gap, c.cb, c.swaps) });
			const std::vector<ScoreAttempt>& onList =
			  attemptsOf(on, pillarDouble);
			if (onList.size() != 1) {
				check(false, onWhat + "expected 1 attempt");
				continue;
			}
			checkVerdict(onList[0],
						 c.pass,
						 c.demote,
						 c.kind,
						 onWhat + "verdict",
						 c.passCheck,
						 c.cause,
						 c.workingBpm);
		}
	}
}

// A seven-key attempt lists the seven columns of its chart, and a hand plays
// three or four of them, so the pair the spread-gap rule reads (0 and 1 for
// the left hand, 2 and 3 for the right) is not that hand's two fingers.
// Without finger measures the rule does not fire, whatever that pair holds;
// the per-column deviations still have to be finite.
void
testSevenColumnHandIsNotReadAsFingers()
{
	for (const std::string_view hand : { handLeft, handRight }) {
		const std::string h(hand);
		ScoreAttempt a = fingerFieldPlay(hand, "S7_" + h, false, 50.0, 0, 0);
		a.columns = std::vector<ColumnMetric>(7);
		for (std::size_t i = 0; i < a.columns.size(); ++i) {
			a.columns[i].col = static_cast<int>(i);
			a.columns[i].hits = 512;
			a.columns[i].sdMs = 12.0;
		}
		// The columns the rule reads as a hand's two fingers when it has
		// finger measures, 0 and 1 for the left and 2 and 3 for the right,
		// hold a noisy and a steady finger.
		a.columns[0].sdMs = 30.0;
		a.columns[1].sdMs = 5.0;
		a.columns[2].sdMs = 30.0;
		a.columns[3].sdMs = 5.0;

		const EvaluationResult r = evaluateAll({ a });
		const std::vector<ScoreAttempt>& list = attemptsOf(r, pillarDouble);
		if (list.size() != 1) {
			check(false, "seven columns " + h + ": expected 1 attempt");
			continue;
		}
		checkVerdict(list[0],
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 "seven columns " + h,
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 minBpm,
					 1);

		// With finger measures the same columns do fire the rule, so the
		// result above comes from the missing measures and not from the
		// column values.
		ScoreAttempt withMeasures = a;
		withMeasures.scoreKey = "S7M_" + h;
		withMeasures.hasFingerMeasures = true;
		const EvaluationResult rm = evaluateAll({ withMeasures });
		const std::vector<ScoreAttempt>& listM = attemptsOf(rm, pillarDouble);
		if (listM.size() != 1) {
			check(false, "seven columns measured " + h + ": expected 1");
			continue;
		}
		checkVerdict(listM[0],
					 false,
					 false,
					 VerdictKind::SoftFailWarning,
					 "seven columns measured " + h,
					 PassCheck::SpreadGapExceeded);

		ScoreAttempt nanColumn = a;
		nanColumn.scoreKey = "S7N_" + h;
		nanColumn.columns[5].sdMs = qnan;
		const EvaluationResult rn = evaluateAll({ nanColumn });
		const std::vector<ScoreAttempt>& listN = attemptsOf(rn, pillarDouble);
		if (listN.size() != 1) {
			check(false, "seven columns NaN " + h + ": expected 1");
			continue;
		}
		checkVerdict(listN[0],
					 false,
					 false,
					 VerdictKind::NonFiniteIgnored,
					 "seven columns NaN " + h);
	}
}

// The latest spread gap of a hand is display state of the finger measures, so
// an attempt without them leaves it alone, whatever order the plays came in.
void
testLatestSpreadGapIgnoresHandsWithoutMeasures()
{
	ScoreAttempt measured =
	  fingerFieldPlay(handLeft, "LG_MEASURED", true, 2.0, 0.0, 0);
	ScoreAttempt unmeasured =
	  fingerFieldPlay(handLeft, "LG_UNMEASURED", false, 50.0, 0.0, 0);

	measured.dateTime = "2026-03-01 10:00:00";
	unmeasured.dateTime = "2026-03-02 10:00:00";
	EvaluationResult r = evaluateAll({ measured, unmeasured });
	checkBits(pillarById(r, pillarDouble).left.latestSpreadGapMs,
			  2.0,
			  "latest gap: a later play without measures");

	measured.dateTime = "2026-03-02 10:00:00";
	unmeasured.dateTime = "2026-03-01 10:00:00";
	r = evaluateAll({ measured, unmeasured });
	checkBits(pillarById(r, pillarDouble).left.latestSpreadGapMs,
			  2.0,
			  "latest gap: an earlier play without measures");

	r = evaluateAll({ unmeasured });
	checkBits(pillarById(r, pillarDouble).left.latestSpreadGapMs,
			  0.0,
			  "latest gap: only plays without measures");

	r = evaluateAll({ measured });
	checkBits(pillarById(r, pillarDouble).left.latestSpreadGapMs,
			  2.0,
			  "latest gap: a play with measures");
}

// ---------------------------------------------------------------------------
// Seven-key layout entries. A seven-key attempt counts in the entry of its
// pillar and center-key hand, kept apart from the four-key pillars.

// The ids are spelled out here, apart from the constants, so a misspelt id or a
// changed order fails this check. The first three entries are the first layout
// entries; the tests of the rules read those three.
const char* const layoutIds[] = {
	"bracket7k-center-left",
	"bracket7k-center-right",
	"twohandbracket7k",
	"trill7k-center-left",
	"trill7k-center-right",
	"twohandtrill7k-center-left",
	"twohandtrill7k-center-right",
	"splitjumptrill7k-center-left",
	"splitjumptrill7k-center-right",
	"rotatinganchor7k-center-left",
	"rotatinganchor7k-center-right",
	"thumbanchor7k",
	"bracketother7k-center-left",
	"bracketother7k-center-right",
	"jackstays7k-center-left",
	"jackstays7k-center-right",
	"jackpairs7k-center-left",
	"jackpairs7k-center-right",
	"chordladder7k",
	"threekeyslide7k",
	"thumbblocks7k",
	"pairsalone7k-center-left",
	"pairsalone7k-center-right",
	"roll7k",
	"rolleveryother7k",
	"fullstair7k",
	"chordroll7k",
	"jumphands7k-center-left",
	"jumphands7k-center-right",
	"jumpouter7k",
	"jumpstream7k",
};
constexpr std::size_t layoutEntryCount = 31;
constexpr std::size_t firstLayoutEntryCount = 3;

// The center-key hand a spelled-out entry id names: the text after
// "-center-", or empty for an id without it.
std::string
ownerOfSpelledId(const std::string& id)
{
	const std::string marker = "-center-";
	const auto at = id.find(marker);
	return at == std::string::npos ? std::string()
								   : id.substr(at + marker.size());
}

// The tempos of the layout entries a hand's setting reads, in the order of the
// entries: the one-hand and both-hands entries of its owner and the entries
// that name no owner. tempoOf gives each entry's tempo by its index.
template<typename TempoOf>
std::vector<int>
tempoOfEntriesInUse(const std::string& hand, TempoOf tempoOf)
{
	std::vector<int> tempos;
	for (std::size_t i = 0; i < layoutEntryCount; ++i) {
		const std::string owner = ownerOfSpelledId(layoutIds[i]);
		if (owner.empty() || owner == hand) {
			tempos.push_back(tempoOf(i));
		}
	}
	return tempos;
}

// The harmonic mean of tempos, summed in order like the rating's.
double
harmonicMeanOf(const std::vector<int>& tempos)
{
	double inverse = 0.0;
	for (const int bpm : tempos) {
		inverse += 1.0 / static_cast<double>(bpm);
	}
	return static_cast<double>(tempos.size()) / inverse;
}

// A seven-key attempt: seven column entries and no finger measures, the way
// the attempt evaluator reports a hand that plays three or four columns.
ScoreAttempt
layoutAttempt(std::string_view pillar,
			  std::string_view centerKeyHand,
			  std::string_view hand,
			  int bpm,
			  const std::string& dateTime,
			  const std::string& key,
			  double wife)
{
	ScoreAttempt a = makeAttempt(pillar, hand, bpm, dateTime, key, wife);
	a.centerKeyHand = std::string(centerKeyHand);
	a.hasFingerMeasures = false;
	a.columns = std::vector<ColumnMetric>(7);
	return a;
}

const PillarSummary&
layoutById(const EvaluationResult& r, std::string_view id)
{
	for (const PillarSummary& p : r.layoutPillars) {
		if (p.id == id) {
			return p;
		}
	}
	check(false, "layout entry not found: " + std::string(id));
	return r.layoutPillars.front();
}

const std::vector<ScoreAttempt>&
layoutAttemptsOf(const EvaluationResult& r, std::string_view id)
{
	static const std::vector<ScoreAttempt> none;
	const auto it = r.attemptsByLayout.find(std::string(id));
	if (it == r.attemptsByLayout.end()) {
		check(false, "layout attempt list not found: " + std::string(id));
		return none;
	}
	return it->second;
}

const ScoreAttempt&
layoutPlayByKey(const EvaluationResult& r,
				std::string_view id,
				const std::string& key)
{
	static const ScoreAttempt none;
	for (const ScoreAttempt& a : layoutAttemptsOf(r, id)) {
		if (a.scoreKey == key) {
			return a;
		}
	}
	check(false, "layout play not found: " + key);
	return none;
}

std::vector<std::string>
scoreKeysOf(const std::vector<ScoreAttempt>& list)
{
	std::vector<std::string> keys;
	for (const ScoreAttempt& a : list) {
		keys.push_back(a.scoreKey);
	}
	return keys;
}

// A script of plays on the layout entries, one second apart, on one play day
// until nextDay() is called. An entry is an index into layoutPillarDefs.
struct LayoutScript
{
	std::vector<ScoreAttempt> plays;
	std::int64_t at = epochSeconds(2026, 3, 1, 10, 0, 0);

	ScoreAttempt& play(std::size_t entry,
					   std::string_view hand,
					   int bpm,
					   double wife,
					   const std::string& key)
	{
		const LayoutPillarDef& def = layoutPillarDefs[entry];
		plays.push_back(layoutAttempt(def.pillarId,
									  def.centerKeyHand,
									  hand,
									  bpm,
									  formatTime(at),
									  key,
									  wife));
		at += 1;
		return plays.back();
	}

	void nextDay() { at += 24 * 3600; }

	// Both hands of the entry climb from the lowest tempo to bpm, one
	// fast-track play each per step.
	void climbTo(std::size_t entry, int bpm)
	{
		for (int b = minBpm; b < bpm; b += bpmStep) {
			play(entry, handLeft, b, 99.0, sformat("UL%zu_%d", entry, b));
			play(entry, handRight, b, 99.0, sformat("UR%zu_%d", entry, b));
		}
	}
};

void
checkSameHand(const HandProgress& got,
			  const HandProgress& want,
			  const std::string& what)
{
	checkEqual(got.hand, want.hand, what + " hand");
	checkEqual(got.workingBpm, want.workingBpm, what + " workingBpm");
	checkEqual(got.cappedByOtherHand,
			   want.cappedByOtherHand,
			   what + " cappedByOtherHand");
	checkEqual(
	  got.peakVerifiedBpm, want.peakVerifiedBpm, what + " peakVerifiedBpm");
	checkEqual(got.currentEpoch, want.currentEpoch, what + " currentEpoch");
	checkEqual(
	  got.epochStartedAt, want.epochStartedAt, what + " epochStartedAt");
	check(got.passDaysAtWorking == want.passDaysAtWorking,
		  what + " passDaysAtWorking");
	checkEqual(got.closedDay, want.closedDay, what + " closedDay");
	checkBits(got.progressToNext, want.progressToNext, what + " progress");
	checkEnum(got.nextGate, want.nextGate, what + " nextGate");
	checkBits(got.latestHalf1Wife, want.latestHalf1Wife, what + " half 1");
	checkBits(got.latestHalf2Wife, want.latestHalf2Wife, what + " half 2");
	checkBits(
	  got.latestSpreadGapMs, want.latestSpreadGapMs, what + " spread gap");
	checkEqual(got.epochs.size(), want.epochs.size(), what + " epoch count");
	for (std::size_t i = 0; i < got.epochs.size() && i < want.epochs.size();
		 ++i) {
		const EpochEvent& g = got.epochs[i];
		const EpochEvent& w = want.epochs[i];
		const std::string at = what + sformat(" epoch %zu ", i);
		checkEqual(g.epochIndex, w.epochIndex, at + "epochIndex");
		checkEqual(g.startedAt, w.startedAt, at + "startedAt");
		checkEqual(g.fromBpm, w.fromBpm, at + "fromBpm");
		checkEqual(g.toBpm, w.toBpm, at + "toBpm");
		checkEnum(g.type, w.type, at + "type");
		checkEqual(g.scoreKey, w.scoreKey, at + "scoreKey");
		checkEnum(g.cause, w.cause, at + "cause");
		checkEqual(g.causeHand, w.causeHand, at + "causeHand");
		checkEqual(g.causeBpm, w.causeBpm, at + "causeBpm");
	}
}

void
checkSamePillar(const PillarSummary& got,
				const PillarSummary& want,
				const std::string& what)
{
	checkEqual(got.id, want.id, what + " id");
	checkEqual(got.centerKeyHand, want.centerKeyHand, what + " centerKeyHand");
	checkSameHand(got.left, want.left, what + " left");
	checkSameHand(got.right, want.right, what + " right");
	checkEqual(got.unlockedWorkingBpm,
			   want.unlockedWorkingBpm,
			   what + " unlockedWorkingBpm");
	checkEqual(
	  got.peakVerifiedBpm, want.peakVerifiedBpm, what + " peakVerifiedBpm");
	checkBits(got.workingRating, want.workingRating, what + " workingRating");
	checkBits(got.peakRating, want.peakRating, what + " peakRating");
	checkEqual(got.rankIndex, want.rankIndex, what + " rankIndex");
	checkEnum(got.gating, want.gating, what + " gating");
	checkEqual(got.totalAttempts, want.totalAttempts, what + " totalAttempts");
}

void
checkSameAttempts(const std::vector<ScoreAttempt>& got,
				  const std::vector<ScoreAttempt>& want,
				  const std::string& what)
{
	checkEqual(got.size(), want.size(), what + " attempt count");
	for (std::size_t i = 0; i < got.size() && i < want.size(); ++i) {
		const std::string at = what + sformat(" attempt %zu ", i);
		checkEqual(got[i].scoreKey, want[i].scoreKey, at + "scoreKey");
		checkEqual(got[i].hand, want[i].hand, at + "hand");
		checkEqual(got[i].qualifiesPass, want[i].qualifiesPass, at + "pass");
		checkEqual(
		  got[i].triggersDemote, want[i].triggersDemote, at + "demote");
		checkEnum(got[i].verdict.kind, want[i].verdict.kind, at + "kind");
		checkEnum(
		  got[i].verdict.passCheck, want[i].verdict.passCheck, at + "check");
		checkEnum(got[i].verdict.cause, want[i].verdict.cause, at + "cause");
		checkEqual(got[i].verdict.workingBpm,
				   want[i].verdict.workingBpm,
				   at + "workingBpm");
		checkEqual(
		  got[i].verdict.passDays, want[i].verdict.passDays, at + "passDays");
		checkEqual(got[i].verdict.otherHand,
				   want[i].verdict.otherHand,
				   at + "otherHand");
		checkEqual(got[i].verdict.otherHandBpm,
				   want[i].verdict.otherHandBpm,
				   at + "otherHandBpm");
	}
}

// The entry table and the catalog describe the same seven-key families: each
// family maps to exactly one entry; an entry with a center-key hand holds
// either one left and one right family or one family of both hands, and an
// entry without one holds one family of both hands.
void
testLayoutEntriesAgreeWithTheCatalog()
{
	for (const Benchmark::FamilyDef& family : Benchmark::families()) {
		// The families that hold long notes have unrated entries.
		if (family.keyMode == Benchmark::fourKeyModeId ||
			family.scoring == RulesetEngine::Family::Wife3Ln) {
			continue;
		}
		int entries = 0;
		for (const LayoutPillarDef& def : layoutPillarDefs) {
			if (family.pillarId == def.pillarId &&
				family.centerKeyHand == def.centerKeyHand) {
				++entries;
				checkEqual(family.keyMode,
						   std::string(def.keyMode),
						   "entry key mode of " + family.titleStem);
			}
		}
		checkEqual(entries, 1, "entries of " + family.titleStem);
	}

	for (const LayoutPillarDef& def : layoutPillarDefs) {
		const std::string id = layoutPillarId(def.pillarId, def.centerKeyHand);
		int left = 0;
		int right = 0;
		int both = 0;
		int other = 0;
		for (const Benchmark::FamilyDef& family : Benchmark::families()) {
			if (family.pillarId != def.pillarId ||
				family.centerKeyHand != def.centerKeyHand) {
				continue;
			}
			if (family.hand == handLeft) {
				++left;
			} else if (family.hand == handRight) {
				++right;
			} else if (family.hand == handBoth) {
				++both;
			} else {
				++other;
			}
		}
		checkEqual(other, 0, "entry " + id + " families of another hand");
		if (def.centerKeyHand.empty()) {
			checkEqual(both, 1, "entry " + id + " both-hands families");
			checkEqual(left + right, 0, "entry " + id + " one-hand families");
		} else {
			const bool pair = left == 1 && right == 1 && both == 0;
			const bool together = left == 0 && right == 0 && both == 1;
			check(pair || together,
				  "entry " + id + " holds a pair or a family of both hands");
		}
	}
}

// The entry ids are fixed, distinct, and never in pillarIds; the pillar list
// holds the eleven rated four-key pillars.
void
testLayoutEntryIds()
{
	checkEqual(layoutPillarDefs.size(), layoutEntryCount, "entry count");
	checkEqual(sizeof layoutIds / sizeof layoutIds[0],
			   layoutEntryCount,
			   "spelled out entry ids");
	for (std::size_t i = 0; i < layoutPillarDefs.size() && i < layoutEntryCount;
		 ++i) {
		const std::string id = layoutPillarId(
		  layoutPillarDefs[i].pillarId, layoutPillarDefs[i].centerKeyHand);
		checkEqual(id, std::string(layoutIds[i]), sformat("entry id %zu", i));
		for (std::string_view pillar : pillarIds) {
			check(id != pillar, "entry id " + id + " is not a pillar id");
		}
		for (std::size_t j = 0; j < i; ++j) {
			check(id != layoutIds[j], "entry id " + id + " is unique");
		}
	}
	for (std::string_view pillar : pillarIds) {
		check(pillar.find('-') == std::string_view::npos,
			  "pillar id " + std::string(pillar) + " holds no hyphen");
		check(pillar != pillarBracket7k && pillar != pillarTwoHandBracket7k,
			  "a seven-key pillar is not in the pillar list");
	}
	checkEqual(pillarIds.size(), std::size_t{ 11 }, "pillar count");
	checkEqual(layoutPillarId(pillarBracket7k, ""),
			   std::string("bracket7k"),
			   "entry id without a center-key hand");
}

// An attempt lands in the entry of its pillar and center-key hand; one that
// matches no entry and no pillar is dropped.
void
testLayoutRouting()
{
	const std::vector<ScoreAttempt> plays = {
		layoutAttempt(pillarBracket7k,
					  "left",
					  handLeft,
					  60,
					  "2026-03-01 10:00:00",
					  "R_CL1",
					  97.5),
		layoutAttempt(pillarBracket7k,
					  "left",
					  handRight,
					  60,
					  "2026-03-01 10:00:02",
					  "R_CL2",
					  97.5),
		layoutAttempt(pillarBracket7k,
					  "right",
					  handRight,
					  60,
					  "2026-03-01 10:00:01",
					  "R_CR",
					  97.5),
		layoutAttempt(pillarTwoHandBracket7k,
					  "",
					  handLeft,
					  60,
					  "2026-03-01 10:00:03",
					  "R_TH",
					  97.5),
		layoutAttempt(pillarBracket7k,
					  "",
					  handLeft,
					  60,
					  "2026-03-01 10:00:04",
					  "D_NO_HAND",
					  97.5),
		layoutAttempt(pillarBracket7k,
					  "junk",
					  handLeft,
					  60,
					  "2026-03-01 10:00:05",
					  "D_JUNK",
					  97.5),
		layoutAttempt(pillarTwoHandBracket7k,
					  "left",
					  handLeft,
					  60,
					  "2026-03-01 10:00:06",
					  "D_BOTH_LEFT",
					  97.5),
		layoutAttempt("bracket7k-center-left",
					  "",
					  handLeft,
					  60,
					  "2026-03-01 10:00:07",
					  "D_ENTRY_ID",
					  97.5),
		layoutAttempt("nosuchpillar",
					  "left",
					  handLeft,
					  60,
					  "2026-03-01 10:00:08",
					  "D_UNKNOWN",
					  97.5),
		makeAttempt(
		  pillarTrill, handLeft, 60, "2026-03-01 10:00:09", "R_TRILL", 97.5),
	};
	const EvaluationResult r = evaluateAll(plays);

	checkEqual(r.attemptsByLayout.size(), layoutEntryCount, "routed entries");
	check(scoreKeysOf(layoutAttemptsOf(r, layoutIds[0])) ==
			std::vector<std::string>({ "R_CL1", "R_CL2" }),
		  "routed to bracket7k-center-left");
	check(scoreKeysOf(layoutAttemptsOf(r, layoutIds[1])) ==
			std::vector<std::string>({ "R_CR" }),
		  "routed to bracket7k-center-right");
	check(scoreKeysOf(layoutAttemptsOf(r, layoutIds[2])) ==
			std::vector<std::string>({ "R_TH" }),
		  "routed to twohandbracket7k");
	checkEqual(r.layoutPillars.size(), layoutEntryCount, "routed summaries");
	checkEqual(layoutById(r, layoutIds[0]).totalAttempts, 2, "total 0");
	checkEqual(layoutById(r, layoutIds[1]).totalAttempts, 1, "total 1");
	checkEqual(layoutById(r, layoutIds[2]).totalAttempts, 1, "total 2");

	checkEqual(r.attemptsByPillar.size(), std::size_t{ 11 }, "pillar lists");
	check(r.attemptsByPillar.count("bracket7k") == 0,
		  "a seven-key pillar has no pillar list");
	check(scoreKeysOf(attemptsOf(r, pillarTrill)) ==
			std::vector<std::string>({ "R_TRILL" }),
		  "a four-key attempt stays in its pillar");
	checkEqual(r.pillars.size(), std::size_t{ 11 }, "pillar summaries");
}

// An attempt of a four-key tap pillar added later counts in that pillar and in
// the four-key rating; one of a seven-key tap pillar counts in the layout entry
// of its owner of the center key and in that owner's rating only.
void
testAddedTapPillarsRoute()
{
	// The pillar's place in the pillar list is its place in the rating's sum.
	const std::pair<const char*, std::size_t> added[] = { { "chordroll", 9 },
														  { "chordjack", 10 } };
	for (const auto& [id, place] : added) {
		Script climb;
		climb.climbTo(90);
		for (ScoreAttempt& a : climb.plays) {
			a.pillarId = id;
		}
		const EvaluationResult r = evaluateAll(climb.plays);
		checkEqual(pillarById(r, id).totalAttempts,
				   2 * stepsFromFloor(90),
				   std::string(id) + " counts in its pillar");
		checkEqual(pillarById(r, id).left.workingBpm,
				   90,
				   std::string(id) + " left hand climbed");
		checkEqual(pillarById(r, id).right.workingBpm,
				   90,
				   std::string(id) + " right hand climbed");
		checkEqual(attemptsOf(r, id).size(),
				   static_cast<std::size_t>(2 * stepsFromFloor(90)),
				   std::string(id) + " attempt list");
		std::vector<int> tempos(11, minBpm);
		tempos[place] = 90;
		checkBits(r.rating.workingHarmonicBpm,
				  harmonicMeanOf(tempos),
				  std::string(id) + " rating counts the pillar at its tempo");
		check(r.rating.workingRating > evaluateAll({}).rating.workingRating,
			  std::string(id) + " raises the rating");
		for (const PillarSummary& p : r.layoutPillars) {
			checkEqual(p.totalAttempts, 0, std::string(id) + " not in layouts");
		}
		for (const PillarSummary& p : r.unratedPillars) {
			checkEqual(p.totalAttempts, 0, std::string(id) + " not unrated");
		}
	}

	// Each owner of a seven-key tap pillar has its own entry and its own
	// rating; the entry of the other owner and every other entry stay at the
	// floor.
	for (const char* owner : { "left", "right" }) {
		const std::string entry = std::string("trill7k-center-") + owner;
		std::size_t index = layoutEntryCount;
		for (std::size_t i = 0; i < layoutEntryCount; ++i) {
			if (entry == layoutIds[i]) {
				index = i;
			}
		}
		check(index < layoutEntryCount, "the entry " + entry + " is listed");
		if (index == layoutEntryCount) {
			continue;
		}
		LayoutScript climb;
		climb.climbTo(index, 90);
		const EvaluationResult r = evaluateAll(climb.plays);
		checkEqual(layoutById(r, entry).left.workingBpm,
				   90,
				   entry + " left hand climbed");
		checkEqual(layoutById(r, entry).totalAttempts,
				   2 * stepsFromFloor(90),
				   entry + " counts its attempts");
		for (std::size_t i = 0; i < layoutEntryCount; ++i) {
			if (layoutIds[i] != entry) {
				checkEqual(layoutById(r, layoutIds[i]).totalAttempts,
						   0,
						   entry + " plays stay out of " + layoutIds[i]);
			}
		}
		const auto atEntry = [&](std::size_t i) {
			return std::string(layoutIds[i]) == entry ? 90 : minBpm;
		};
		for (const char* hand : { "left", "right" }) {
			const auto tempos = tempoOfEntriesInUse(hand, atEntry);
			checkEqual(tempos.size(), std::size_t{ 21 }, "entries in use");
			checkBits(layoutRatingSummary(r, hand).workingHarmonicBpm,
					  harmonicMeanOf(tempos),
					  entry + " rating under the " + hand + " setting");
		}
		for (const PillarSummary& p : r.pillars) {
			checkEqual(p.totalAttempts, 0, entry + " not in " + p.id);
		}
		for (const PillarSummary& p : r.unratedPillars) {
			checkEqual(p.totalAttempts, 0, entry + " not in " + p.id);
		}
	}

	// An entry whose charts name no owner takes the attempts that name none,
	// and not those that name one.
	const EvaluationResult none =
	  evaluateAll({ layoutAttempt(pillarRoll7k,
								  "",
								  handLeft,
								  60,
								  "2026-03-01 10:00:00",
								  "A_NO_OWNER",
								  99.0),
					layoutAttempt(pillarRoll7k,
								  "left",
								  handLeft,
								  60,
								  "2026-03-01 10:00:01",
								  "D_OWNER",
								  99.0) });
	checkEqual(layoutById(none, "roll7k").totalAttempts, 1, "roll7k attempts");
	for (const PillarSummary& p : none.layoutPillars) {
		if (p.id != "roll7k") {
			checkEqual(p.totalAttempts, 0, "roll7k plays stay out of " + p.id);
		}
	}
}

// Each layout of a one-hand pillar has its own tempo: plays on the layout
// played with the center key on the left hand raise that entry only.
void
testLayoutTemposAreSeparate()
{
	LayoutScript s;
	s.play(0, handLeft, 60, 99.0, "T1");
	const EvaluationResult r = evaluateAll(s.plays);

	const PillarSummary& centerLeft = layoutById(r, layoutIds[0]);
	checkEqual(centerLeft.left.workingBpm, 65, "center-left left tempo");
	checkEqual(centerLeft.right.workingBpm, minBpm, "center-left right tempo");
	checkEnum(layoutPlayByKey(r, layoutIds[0], "T1").verdict.kind,
			  VerdictKind::Advanced,
			  "center-left play advanced");
	for (const char* id : { layoutIds[1], layoutIds[2] }) {
		const PillarSummary& p = layoutById(r, id);
		checkEqual(p.left.workingBpm, minBpm, std::string(id) + " left tempo");
		checkEqual(
		  p.right.workingBpm, minBpm, std::string(id) + " right tempo");
		checkEqual(p.totalAttempts, 0, std::string(id) + " attempts");
	}
	for (const PillarSummary& p : r.pillars) {
		checkEqual(p.left.workingBpm, minBpm, p.id + " left tempo");
		checkEqual(p.right.workingBpm, minBpm, p.id + " right tempo");
	}
}

// A hard failure in one entry pulls the paired hand of that entry down to
// within one step, and leaves every other entry alone.
void
testLayoutDemotionPullsItsPairOnly()
{
	LayoutScript s;
	for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
		s.climbTo(entry, 90);
	}
	s.play(0, handLeft, 90, 92.0, "DEMOTE");
	const EvaluationResult r = evaluateAll(s.plays);

	const PillarSummary& hit = layoutById(r, layoutIds[0]);
	checkEqual(hit.left.workingBpm, 90 - demoteStepsHard * bpmStep, "left");
	checkEqual(hit.right.workingBpm, 85, "the paired right hand is pulled");
	checkVerdict(layoutPlayByKey(r, layoutIds[0], "DEMOTE"),
				 false,
				 true,
				 VerdictKind::Demoted,
				 "demotion",
				 PassCheck::CleanPass,
				 EpochCause::OverallWifeLow,
				 90 - demoteStepsHard * bpmStep,
				 0,
				 std::string(handRight),
				 85);
	for (const char* id : { layoutIds[1], layoutIds[2] }) {
		const PillarSummary& p = layoutById(r, id);
		checkEqual(p.left.workingBpm, 90, std::string(id) + " left tempo");
		checkEqual(p.right.workingBpm, 90, std::string(id) + " right tempo");
		checkEqual(p.left.currentEpoch, 0, std::string(id) + " left epoch");
		checkEqual(p.right.currentEpoch, 0, std::string(id) + " right epoch");
	}
}

// A counted miss closes the play day for its entry and hand only. Later plays
// of the same day on the closed hand change nothing, while the other hand of
// the entry and the other entries still count.
void
testLayoutDayRuleIsPerEntryAndHand()
{
	LayoutScript s;
	for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
		s.climbTo(entry, 70);
	}
	s.nextDay();
	s.play(0, handLeft, 70, 92.0, "MISS0");
	s.play(0, handLeft, 60, 99.0, "AFTER_MISS0");
	s.play(0, handRight, 65, 97.5, "OTHER_HAND");
	s.play(1, handLeft, 70, 97.5, "OTHER_ENTRY");
	s.play(1, handLeft, 70, 92.0, "MISS1");
	s.play(2, handLeft, 70, 92.0, "MISS2");
	const EvaluationResult r = evaluateAll(s.plays);

	checkEnum(layoutPlayByKey(r, layoutIds[0], "MISS0").verdict.kind,
			  VerdictKind::Demoted,
			  "first miss counts");
	checkEnum(layoutPlayByKey(r, layoutIds[0], "AFTER_MISS0").verdict.kind,
			  VerdictKind::ClosedForDay,
			  "the closed hand ignores the rest of the day");
	checkEnum(layoutPlayByKey(r, layoutIds[0], "OTHER_HAND").verdict.kind,
			  VerdictKind::CleanPassProgress,
			  "the other hand of the entry is open");
	checkEnum(layoutPlayByKey(r, layoutIds[1], "OTHER_ENTRY").verdict.kind,
			  VerdictKind::CleanPassProgress,
			  "another entry is open");
	checkEnum(layoutPlayByKey(r, layoutIds[1], "MISS1").verdict.kind,
			  VerdictKind::Demoted,
			  "another entry counts its own miss");
	checkEnum(layoutPlayByKey(r, layoutIds[2], "MISS2").verdict.kind,
			  VerdictKind::Demoted,
			  "the both-hands entry counts its own miss");

	// Every entry that took a miss closed its left hand for the day; the other
	// entries had no miss and are open.
	const std::string day = "2026-03-02";
	for (std::size_t i = 0; i < layoutEntryCount; ++i) {
		const std::string id = layoutIds[i];
		const PillarSummary& p = layoutById(r, id);
		checkEqual(p.left.closedDay,
				   i < firstLayoutEntryCount ? day : std::string(),
				   id + " left day");
		checkEqual(p.right.closedDay, std::string(), id + " right day");
	}
}

// With no seven-key attempts every entry stands at the lowest tempo, and every
// entry has an empty attempt list.
void
testLayoutStartingEntries()
{
	const EvaluationResult r = evaluateAll({});
	checkEqual(r.layoutPillars.size(), layoutEntryCount, "starting entries");
	checkEqual(
	  r.attemptsByLayout.size(), layoutEntryCount, "starting attempt lists");
	for (std::size_t i = 0; i < r.layoutPillars.size() && i < layoutEntryCount;
		 ++i) {
		const PillarSummary& p = r.layoutPillars[i];
		const std::string at = std::string("starting ") + layoutIds[i];
		checkEqual(p.id, std::string(layoutIds[i]), at + " id");
		checkEqual(p.centerKeyHand,
				   ownerOfSpelledId(layoutIds[i]),
				   at + " center-key hand");
		checkHand(p.left, "left", HandWant(), at);
		checkHand(p.right, "right", HandWant(), at);
		checkEqual(p.unlockedWorkingBpm, minBpm, at + " unlocked");
		checkEqual(p.peakVerifiedBpm, minBpm, at + " peak");
		checkBits(p.workingRating, 100.0, at + " working rating");
		checkEqual(p.totalAttempts, 0, at + " attempts");
		check(layoutAttemptsOf(r, layoutIds[i]).empty(),
			  at + " attempt list is empty");
	}
	for (const PillarSummary& p : r.pillars) {
		checkEqual(p.centerKeyHand, std::string(), p.id + " center-key hand");
	}
}

// Seven-key attempts of every entry change nothing in the four-key result: the
// pillars, the rating and every pillar's attempts are bit-identical to the
// result of the four-key attempts alone; the mixed input lists the seven-key
// attempts first.
void
testSevenKeyAttemptsLeaveFourKeyResultsUnchanged()
{
	Script four;
	four.climbTo(100);
	four.play(handLeft, 100, 92.0, "M1");
	four.play(handLeft, 90, 97.5, "C1").tensionFlagged = true;
	four.nextDay();
	four.play(handLeft, 90, 97.5, "N1").tensionFlagged = true;
	four.play(handRight, 95, 98.0, "N2");
	four.nextDay();
	four.play(handLeft, 90, 98.0, "P1");
	std::vector<ScoreAttempt> fourKey = four.plays;
	fourKey.push_back(fingerFieldPlay(handLeft, "F1", true, 50.0, 10.0, 5));
	fourKey.push_back(
	  makeAttempt(pillarTrill, handLeft, 60, "2026-03-01 10:00:00", "T1", 99));
	fourKey.push_back(
	  makeAttempt(pillarTrill, handRight, 60, "2026-03-01 10:00:01", "T2", 99));

	LayoutScript seven;
	for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
		seven.climbTo(entry, 90);
	}
	seven.play(0, handLeft, 90, 92.0, "S_DEMOTE");
	seven.play(1, handRight, 90, 97.5, "S_PASS").tensionFlagged = true;
	seven.play(2, handLeft, 90, 97.5, "S_TH");
	std::vector<ScoreAttempt> sevenKey = seven.plays;
	sevenKey.push_back(layoutAttempt(pillarBracket7k,
									 "junk",
									 handLeft,
									 60,
									 "2026-03-01 10:00:00",
									 "S_DROPPED",
									 99.0));

	const EvaluationResult alone = evaluateAll(fourKey);
	std::vector<ScoreAttempt> mixed = sevenKey;
	mixed.insert(mixed.end(), fourKey.begin(), fourKey.end());
	const EvaluationResult both = evaluateAll(mixed);

	checkEqual(both.pillars.size(), alone.pillars.size(), "pillar count");
	for (std::size_t i = 0; i < both.pillars.size() && i < alone.pillars.size();
		 ++i) {
		checkSamePillar(both.pillars[i], alone.pillars[i], alone.pillars[i].id);
	}
	checkBits(
	  both.rating.workingRating, alone.rating.workingRating, "rating working");
	checkBits(both.rating.peakRating, alone.rating.peakRating, "rating peak");
	checkBits(both.rating.workingHarmonicBpm,
			  alone.rating.workingHarmonicBpm,
			  "rating working harmonic tempo");
	checkBits(both.rating.peakHarmonicBpm,
			  alone.rating.peakHarmonicBpm,
			  "rating peak harmonic tempo");
	checkEqual(both.rating.rankIndex, alone.rating.rankIndex, "rating rank");
	checkEqual(both.rating.nextRankIndex,
			   alone.rating.nextRankIndex,
			   "rating next rank");
	checkBits(both.rating.nextRankRating,
			  alone.rating.nextRankRating,
			  "rating next rank rating");
	checkBits(both.rating.progressToNextRank,
			  alone.rating.progressToNextRank,
			  "rating progress");
	checkEqual(both.attemptsByPillar.size(),
			   alone.attemptsByPillar.size(),
			   "pillar list count");
	for (const auto& [id, list] : alone.attemptsByPillar) {
		checkSameAttempts(attemptsOf(both, id), list, id);
	}

	// The seven-key attempts did count in their entries.
	checkEqual(layoutById(both, layoutIds[0]).left.workingBpm,
			   90 - demoteStepsHard * bpmStep,
			   "the seven-key demotion counted");
	checkEqual(layoutById(alone, layoutIds[0]).left.workingBpm,
			   minBpm,
			   "without seven-key attempts the entry is untouched");
}

void
checkSameRating(const RatingSummary& got,
				const RatingSummary& want,
				const std::string& what)
{
	checkBits(got.workingRating, want.workingRating, what + " working");
	checkBits(got.peakRating, want.peakRating, what + " peak");
	checkBits(
	  got.workingHarmonicBpm, want.workingHarmonicBpm, what + " harmonic");
	checkBits(
	  got.peakHarmonicBpm, want.peakHarmonicBpm, what + " peak harmonic");
	checkEqual(got.rankIndex, want.rankIndex, what + " rank");
	checkEqual(got.nextRankIndex, want.nextRankIndex, what + " next rank");
	checkBits(got.nextRankRating, want.nextRankRating, what + " next rating");
	checkBits(
	  got.progressToNextRank, want.progressToNextRank, what + " progress");
}

// With no seven-key attempts the rating is the one of the starting entries of
// the hand's layout: the entries of its owner and the entries that name none,
// at the lowest tempo.
void
testLayoutRatingStartsAtTheFloor()
{
	const EvaluationResult r = evaluateAll({});
	for (const char* hand : { "left", "right" }) {
		const std::string at = std::string("floor ") + hand + " ";
		const RatingSummary got = layoutRatingSummary(r, hand);
		std::vector<PillarSummary> inUse;
		for (std::size_t i = 0; i < layoutEntryCount; ++i) {
			const std::string owner = ownerOfSpelledId(layoutIds[i]);
			if (owner.empty() || owner == hand) {
				inUse.push_back(layoutById(r, layoutIds[i]));
			}
		}
		checkEqual(inUse.size(), std::size_t{ 21 }, at + "entries in use");
		checkSameRating(got, computeRatingSummary(inUse), at + "entries");
		// The mean of 21 equal tempos is the lowest tempo up to the rounding
		// of the sum, so the rating is 100 up to that rounding.
		const double floorTempo = harmonicMeanOf(std::vector<int>(21, minBpm));
		checkBits(got.workingHarmonicBpm, floorTempo, at + "tempo");
		checkBits(got.workingRating, bpmToRating(floorTempo), at + "rating");
		check(std::fabs(got.workingRating - 100.0) < 1e-9,
			  at + "rating is 100 up to rounding");
	}
}

// The rating reads the one-hand entry in use and the both-hands entry, and
// never the other one-hand entry. Every entry that is not played stands at the
// lowest tempo and counts in the mean.
void
testLayoutRatingReadsTheEntriesInUse()
{
	LayoutScript s;
	s.climbTo(0, 90);
	s.climbTo(1, 70);
	s.climbTo(2, 80);
	const EvaluationResult r = evaluateAll(s.plays);

	const std::map<std::size_t, int> played = { { 0, 90 },
												{ 1, 70 },
												{ 2, 80 } };
	const auto tempoOf = [&](std::size_t i) {
		const auto it = played.find(i);
		return it == played.end() ? minBpm : it->second;
	};
	const double left = harmonicMeanOf(tempoOfEntriesInUse("left", tempoOf));
	const double right = harmonicMeanOf(tempoOfEntriesInUse("right", tempoOf));
	const RatingSummary withLeft = layoutRatingSummary(r, "left");
	const RatingSummary withRight = layoutRatingSummary(r, "right");
	checkBits(withLeft.workingHarmonicBpm, left, "left setting tempo");
	checkBits(withRight.workingHarmonicBpm, right, "right setting tempo");
	checkBits(withLeft.workingRating, bpmToRating(left), "left setting rating");
	checkBits(
	  withRight.workingRating, bpmToRating(right), "right setting rating");
	check(withLeft.workingRating != withRight.workingRating,
		  "the two settings give different ratings");
	// The 21 entries a hand reads, written out: 90 and 80 against 19 at 60.
	check(std::fabs(left - 21.0 / (1.0 / 90.0 + 1.0 / 80.0 + 19.0 / 60.0)) <
			1e-9,
		  "left setting tempo from the formula");
	check(std::fabs(right - 21.0 / (1.0 / 70.0 + 1.0 / 80.0 + 19.0 / 60.0)) <
			1e-9,
		  "right setting tempo from the formula");

	// Reading every entry would put the other owner's entries in the mean.
	std::vector<int> every;
	for (std::size_t i = 0; i < layoutEntryCount; ++i) {
		every.push_back(tempoOf(i));
	}
	check(withLeft.workingHarmonicBpm != harmonicMeanOf(every) &&
			withRight.workingHarmonicBpm != harmonicMeanOf(every),
		  "the other one-hand entries are not read");
}

// The both-hands entry counts under either setting.
void
testLayoutRatingAlwaysCountsTheBothHandsEntry()
{
	LayoutScript base;
	base.climbTo(0, 80);
	base.climbTo(1, 80);
	LayoutScript more = base;
	more.climbTo(2, 100);
	const EvaluationResult without = evaluateAll(base.plays);
	const EvaluationResult with = evaluateAll(more.plays);
	const auto tempoOf = [](std::size_t i) {
		return i < 2 ? 80 : i == 2 ? 100 : minBpm;
	};
	for (const char* hand : { "left", "right" }) {
		const RatingSummary a = layoutRatingSummary(without, hand);
		const RatingSummary b = layoutRatingSummary(with, hand);
		check(b.workingRating > a.workingRating,
			  std::string("both-hands entry raises the rating, ") + hand);
		checkBits(b.workingHarmonicBpm,
				  harmonicMeanOf(tempoOfEntriesInUse(hand, tempoOf)),
				  std::string("both-hands entry tempo, ") + hand);
	}
}

// A hand other than "left" or "right" reads as the default hand.
void
testLayoutRatingInvalidHandReadsAsTheDefault()
{
	LayoutScript s;
	s.climbTo(0, 90);
	s.climbTo(1, 70);
	const EvaluationResult r = evaluateAll(s.plays);
	const RatingSummary byDefault = layoutRatingSummary(r, "left");
	check(byDefault.workingRating !=
			layoutRatingSummary(r, "right").workingRating,
		  "the default hand is told apart from the other one");
	for (const char* hand : { "", "junk", "LEFT", " left", "right " }) {
		const RatingSummary got = layoutRatingSummary(r, hand);
		checkSameRating(
		  got, byDefault, std::string("invalid hand [") + hand + "]");
	}
}

// The four-key rating is the same with and without seven-key attempts, and
// the seven-key rating is the same with and without four-key attempts.
void
testLayoutRatingAndFourKeyRatingStayApart()
{
	Script four;
	four.climbTo(100);
	four.play(handLeft, 100, 92.0, "M1");
	LayoutScript seven;
	for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
		seven.climbTo(entry, 85);
	}

	const EvaluationResult fourOnly = evaluateAll(four.plays);
	const EvaluationResult sevenOnly = evaluateAll(seven.plays);
	std::vector<ScoreAttempt> mixed = seven.plays;
	mixed.insert(mixed.end(), four.plays.begin(), four.plays.end());
	const EvaluationResult both = evaluateAll(mixed);

	checkSameRating(both.rating, fourOnly.rating, "four-key rating");
	for (const char* hand : { "left", "right" }) {
		checkSameRating(layoutRatingSummary(both, hand),
						layoutRatingSummary(sevenOnly, hand),
						std::string("seven-key rating ") + hand);
		checkSameRating(layoutRatingSummary(fourOnly, hand),
						layoutRatingSummary(evaluateAll({}), hand),
						std::string("seven-key rating of four-key plays ") +
						  hand);
	}
	checkBits(layoutRatingSummary(both, "left").workingHarmonicBpm,
			  harmonicMeanOf(std::vector<int>(21, 85)),
			  "seven-key tempo");
}

// ---------------------------------------------------------------------------
// Plays below the ladder. Charts exist from lowestChartBpm up, but a hand's
// working tempo starts at minBpm and never drops under it, so a play on a
// slower chart is never at the working tempo and counts for nothing.

static_assert(lowestChartBpm < minBpm,
			  "the chart tempos reach below the ladder");

const int slowTempos[] = { lowestChartBpm, 45, 50, 55 };

// A clean play of each hand at every slow tempo and one hard miss.
constexpr int slowPlayCount = 9;

// The plays of the four-key pillar of Script, as one script of plays.
struct SlowFourKey
{
	Script script;

	ScoreAttempt& play(std::string_view hand,
					   int bpm,
					   double wife,
					   const std::string& key)
	{
		return script.play(hand, bpm, wife, key);
	}
	void nextDay() { script.nextDay(); }
	void skip(int seconds) { script.at += seconds; }
	const std::vector<ScoreAttempt>& plays() const { return script.plays; }
};

// The plays of one seven-key layout entry, as one script of plays.
struct SlowLayout
{
	LayoutScript script;
	std::size_t entry;

	explicit SlowLayout(std::size_t entryIndex)
	  : entry(entryIndex)
	{
	}
	ScoreAttempt& play(std::string_view hand,
					   int bpm,
					   double wife,
					   const std::string& key)
	{
		return script.play(entry, hand, bpm, wife, key);
	}
	void nextDay() { script.nextDay(); }
	void skip(int seconds) { script.at += seconds; }
	const std::vector<ScoreAttempt>& plays() const { return script.plays; }
};

bool
isSlowKey(const std::string& key)
{
	return key.rfind("SLOW", 0) == 0;
}

// Adds the slow plays, or only the time they take, so a script with and one
// without them put every other play at the same second.
template<typename Plays>
void
addSlowPlays(Plays& p, bool withSlow, const std::string& tag)
{
	if (!withSlow) {
		p.skip(slowPlayCount);
		return;
	}
	for (const int bpm : slowTempos) {
		for (const std::string_view hand : { handLeft, handRight }) {
			p.play(
			  hand,
			  bpm,
			  99.0,
			  sformat(
				"SLOW%s_%s_%d", tag.c_str(), std::string(hand).c_str(), bpm));
		}
	}
	p.play(handLeft, slowTempos[0], 50.0, "SLOW" + tag + "_MISS");
}

// Both hands climb to 100 BPM, then play days follow: a pass day (stage 1),
// a soft miss (stage 2) and a second soft miss that moves the left hand down
// because the streak is still open (stage 3). Slow plays come before each
// counted play of a day and on the day of the climb.
template<typename Plays>
void
buildSlowScenario(Plays& p, int stage, bool withSlow)
{
	for (int b = minBpm; b < 100; b += bpmStep) {
		p.play(handLeft, b, 99.0, sformat("UL%d", b));
		p.play(handRight, b, 99.0, sformat("UR%d", b));
	}
	addSlowPlays(p, withSlow, "A");
	p.nextDay();
	addSlowPlays(p, withSlow, "B");
	p.play(handLeft, 100, 97.5, "P1");
	if (stage >= 2) {
		p.nextDay();
		addSlowPlays(p, withSlow, "C");
		p.play(handLeft, 100, 97.5, "W1").tensionFlagged = true;
	}
	if (stage >= 3) {
		p.nextDay();
		addSlowPlays(p, withSlow, "D");
		p.play(handLeft, 100, 97.5, "W2").tensionFlagged = true;
	}
}

// The summary and the attempts of the result with the slow plays equal those
// without them, except for the attempts the slow plays add, and each slow play
// has the verdict of a play at another tempo. A hand's latest scores are shown
// for every attempt with a usable number, so the scenario gives its slow right
// hand plays the score of that hand's last counted play, and the slow left
// hand plays always come before a counted left hand play.
void
checkSlowPlaysChangeNothing(const PillarSummary& base,
							const std::vector<ScoreAttempt>& baseAttempts,
							const PillarSummary& with,
							const std::vector<ScoreAttempt>& withAttempts,
							int groups,
							const std::string& what)
{
	PillarSummary summary = with;
	checkEqual(summary.totalAttempts,
			   base.totalAttempts + groups * slowPlayCount,
			   what + " total attempts");
	summary.totalAttempts = base.totalAttempts;
	checkSamePillar(summary, base, what);

	std::vector<ScoreAttempt> counted;
	int slow = 0;
	for (const ScoreAttempt& a : withAttempts) {
		if (!isSlowKey(a.scoreKey)) {
			counted.push_back(a);
			continue;
		}
		++slow;
		checkEnum(a.verdict.kind,
				  VerdictKind::OffWorkingBpm,
				  what + " verdict of " + a.scoreKey);
		check(!a.triggersDemote, what + " no demotion by " + a.scoreKey);
		checkEqual(
		  a.verdict.workingBpm, 100, what + " working tempo at " + a.scoreKey);
	}
	checkEqual(slow, groups * slowPlayCount, what + " slow plays");
	checkSameAttempts(counted, baseAttempts, what);
}

// Clean plays and a hard miss at 40 to 55 BPM leave the working tempos, the
// peaks, the pass days, the open soft-fail streak, the closed day, the
// epochs and the rating exactly as they are without those plays.
void
testSlowPlaysChangeNothing()
{
	for (int stage = 1; stage <= 3; ++stage) {
		const std::string at = sformat(" at stage %d", stage);
		const int groups = stage + 1;

		SlowFourKey base;
		buildSlowScenario(base, stage, false);
		SlowFourKey with;
		buildSlowScenario(with, stage, true);
		const EvaluationResult rb = evaluateAll(base.plays());
		const EvaluationResult rw = evaluateAll(with.plays());
		checkSlowPlaysChangeNothing(pillarById(rb, pillarDouble),
									attemptsOf(rb, pillarDouble),
									pillarById(rw, pillarDouble),
									attemptsOf(rw, pillarDouble),
									groups,
									"four-key" + at);
		checkSameRating(rw.rating, rb.rating, "four-key rating" + at);
		checkEqual(pillarById(rw, pillarDouble).left.workingBpm,
				   stage == 3 ? 95 : 100,
				   "four-key left tempo" + at);
		if (stage == 1) {
			checkEqual(
			  pillarById(rw, pillarDouble).left.passDaysAtWorking.size(),
			  std::size_t{ 1 },
			  "four-key pass day kept" + at);
		}
		if (stage == 3) {
			checkEnum(playByKey(rw, "W2").verdict.kind,
					  VerdictKind::Demoted,
					  "the open streak still moves the hand down");
		}

		for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
			const std::string id = layoutIds[entry];
			SlowLayout layoutBase(entry);
			buildSlowScenario(layoutBase, stage, false);
			SlowLayout layoutWith(entry);
			buildSlowScenario(layoutWith, stage, true);
			const EvaluationResult lb = evaluateAll(layoutBase.plays());
			const EvaluationResult lw = evaluateAll(layoutWith.plays());
			checkSlowPlaysChangeNothing(layoutById(lb, id),
										layoutAttemptsOf(lb, id),
										layoutById(lw, id),
										layoutAttemptsOf(lw, id),
										groups,
										id + at);
			for (const char* hand : { "left", "right" }) {
				checkSameRating(layoutRatingSummary(lw, hand),
								layoutRatingSummary(lb, hand),
								id + " rating " + hand + at);
			}
			checkEqual(layoutById(lw, id).left.workingBpm,
					   stage == 3 ? 95 : 100,
					   id + " left tempo" + at);
			if (stage == 3) {
				checkEnum(layoutPlayByKey(lw, id, "W2").verdict.kind,
						  VerdictKind::Demoted,
						  id + " the open streak still moves the hand down");
			}
		}
	}
}

// With only slow plays, a profile reads as a fresh one: every hand at the
// lowest tempo of the ladder and the floor rating.
void
testSlowPlaysAloneStartAtTheLadderFloor()
{
	const EvaluationResult fresh = evaluateAll({});
	const auto checkFloor = [](const PillarSummary& p,
							   const std::vector<ScoreAttempt>& attempts,
							   const std::string& what) {
		for (const HandProgress* h : { &p.left, &p.right }) {
			const std::string hand = what + " " + h->hand;
			checkHandMoves(*h, minBpm, minBpm, 0, 0, hand);
			check(h->passDaysAtWorking.empty(), hand + " pass days");
			checkEnum(h->nextGate, NextGateKind::PassDays, hand + " gate");
			checkBits(h->progressToNext, 0.0, hand + " progress");
		}
		checkEqual(p.unlockedWorkingBpm, minBpm, what + " unlocked");
		checkEqual(p.peakVerifiedBpm, minBpm, what + " peak");
		checkBits(p.workingRating, 100.0, what + " working rating");
		checkBits(p.peakRating, 100.0, what + " peak rating");
		checkEqual(
		  attempts.size(), std::size_t(slowPlayCount), what + " plays");
		for (const ScoreAttempt& a : attempts) {
			checkEnum(a.verdict.kind,
					  VerdictKind::OffWorkingBpm,
					  what + " verdict of " + a.scoreKey);
			checkEqual(a.verdict.workingBpm,
					   minBpm,
					   what + " working tempo at " + a.scoreKey);
		}
	};

	SlowFourKey four;
	addSlowPlays(four, true, "A");
	const EvaluationResult r = evaluateAll(four.plays());
	checkFloor(
	  pillarById(r, pillarDouble), attemptsOf(r, pillarDouble), "four-key");
	checkSameRating(r.rating, fresh.rating, "four-key rating");

	for (std::size_t entry = 0; entry < layoutPillarDefs.size(); ++entry) {
		const std::string id = layoutIds[entry];
		SlowLayout seven(entry);
		addSlowPlays(seven, true, "A");
		const EvaluationResult l = evaluateAll(seven.plays());
		checkFloor(layoutById(l, id), layoutAttemptsOf(l, id), id);
		for (const char* hand : { "left", "right" }) {
			checkSameRating(layoutRatingSummary(l, hand),
							layoutRatingSummary(fresh, hand),
							id + " rating " + hand);
		}
	}
}

// A hard miss moves a hand down by up to several steps, and the move stops at
// the lowest tempo of the ladder, never at a tempo that only has charts.
void
testMoveDownStopsAtTheLadderFloorWithSlowCharts()
{
	for (const int start : { minBpm, minBpm + bpmStep }) {
		SlowFourKey s;
		for (int b = minBpm; b < start; b += bpmStep) {
			s.play(handLeft, b, 99.0, sformat("UL%d", b));
			s.play(handRight, b, 99.0, sformat("UR%d", b));
		}
		addSlowPlays(s, true, "A");
		s.play(handLeft, start, 50.0, "MISS");
		const EvaluationResult r = evaluateAll(s.plays());
		const PillarSummary& p = pillarById(r, pillarDouble);
		const std::string what = sformat("floor from %d", start);
		checkEnum(
		  playByKey(r, "MISS").verdict.kind, VerdictKind::Demoted, what);
		checkEqual(playByKey(r, "MISS").verdict.workingBpm,
				   minBpm,
				   what + " verdict tempo");
		checkEqual(p.left.workingBpm, minBpm, what + " left tempo");
		check(!p.left.epochs.empty() && p.left.epochs.back().toBpm == minBpm,
			  what + " event tempo");
		checkEqual(p.left.peakVerifiedBpm, start, what + " left peak");
	}
}

// ---------------------------------------------------------------------------
// Two sets of accuracy numbers, one per scoring family.

// The numbers are written out here, not read from the constants under test.
void
testPassThresholdSets()
{
	const PassThresholds tap = passThresholdsFor(RulesetEngine::Family::Wife3);
	checkBits(tap.cleanPass, 97.0, "tap set clean pass");
	checkBits(tap.fastTrack, 98.5, "tap set fast track");
	checkBits(tap.demoteOverall, 95.5, "tap set overall demotion");
	checkBits(tap.demoteHalf, 95.0, "tap set half demotion");
	checkBits(tap.veryRough, 90.0, "tap set very rough");

	const PassThresholds timed =
	  passThresholdsFor(RulesetEngine::Family::Wife3Ln);
	checkBits(timed.cleanPass, 95.0, "timed release set clean pass");
	checkBits(timed.fastTrack, 96.5, "timed release set fast track");
	checkBits(timed.demoteOverall, 92.0, "timed release set overall demotion");
	checkBits(timed.demoteHalf, 91.5, "timed release set half demotion");
	checkBits(timed.veryRough, 86.5, "timed release set very rough");

	// Only Wife3Ln has the timed release set.
	for (const auto family : { RulesetEngine::Family::OsuManiaV1,
							   RulesetEngine::Family::OsuManiaLazer,
							   RulesetEngine::Family::EtternaSC,
							   RulesetEngine::Family::Quaver }) {
		const PassThresholds other = passThresholdsFor(family);
		check(other.cleanPass == tap.cleanPass &&
				other.fastTrack == tap.fastTrack &&
				other.demoteOverall == tap.demoteOverall &&
				other.demoteHalf == tap.demoteHalf &&
				other.veryRough == tap.veryRough,
			  "another family reads the tap set");
	}

	// A default attempt is scored on presses alone.
	check(ScoreAttempt().scoring == RulesetEngine::Family::Wife3,
		  "a default attempt has the Wife3 scoring");

	// The two sets keep the order the rules rely on.
	for (const PassThresholds& set : { tap, timed }) {
		check(set.fastTrack >= set.cleanPass &&
				set.cleanPass >= set.demoteOverall &&
				set.demoteOverall >= set.demoteHalf &&
				set.demoteHalf >= set.veryRough,
			  "the numbers of a set descend");
	}
	// The timed release set sits below the tap set at every number.
	check(timed.cleanPass < tap.cleanPass && timed.fastTrack < tap.fastTrack &&
			timed.demoteOverall < tap.demoteOverall &&
			timed.demoteHalf < tap.demoteHalf &&
			timed.veryRough < tap.veryRough,
		  "the timed release set is the softer one");
}

struct SetCase
{
	const char* name;
	RulesetEngine::Family scoring;
	double overall;
	double half1;
	double half2;
	bool pass;
	bool demote;
	VerdictKind kind;
	// Read for NotPassed.
	PassCheck passCheck;
	// Read for Demoted.
	EpochCause cause;
	// The left hand's working tempo after the play, from 100 BPM.
	int leftBpm;
};

// One play of the left hand at its working tempo of 100 BPM, once for every
// boundary of each set: the set is the one of the attempt's scoring family at
// every number.
void
testPassThresholdsFollowTheScoringFamily()
{
	const RulesetEngine::Family tap = RulesetEngine::Family::Wife3;
	const RulesetEngine::Family timed = RulesetEngine::Family::Wife3Ln;
	const VerdictKind progress = VerdictKind::CleanPassProgress;
	const VerdictKind advanced = VerdictKind::Advanced;
	const VerdictKind notPassed = VerdictKind::NotPassed;
	const VerdictKind demoted = VerdictKind::Demoted;
	const PassCheck floor = PassCheck::BelowWifeFloor;
	const PassCheck anyCheck = PassCheck::CleanPass;
	const EpochCause anyCause = EpochCause::FastTrack;
	const EpochCause overallLow = EpochCause::OverallWifeLow;
	const EpochCause half1Low = EpochCause::Half1WifeLow;
	const EpochCause half2Low = EpochCause::Half2WifeLow;

	const std::vector<SetCase> cases = {
		// 96.0 passes with timed releases and fails as a tap play.
		{ "96.0 timed",
		  timed,
		  96.0,
		  96.0,
		  96.0,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "96.0 tap",
		  tap,
		  96.0,
		  96.0,
		  96.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		// 93.0 neither passes nor demotes with timed releases, and demotes as a
		// tap play.
		{ "93.0 timed",
		  timed,
		  93.0,
		  93.0,
		  93.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "93.0 tap",
		  tap,
		  93.0,
		  93.0,
		  93.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },

		// The clean pass number.
		{ "overall 95.0 timed",
		  timed,
		  95.0,
		  96.0,
		  96.0,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "overall 94.99 timed",
		  timed,
		  94.99,
		  96.0,
		  96.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half1 95.0 timed",
		  timed,
		  96.0,
		  95.0,
		  96.0,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "half1 94.99 timed",
		  timed,
		  96.0,
		  94.99,
		  96.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half2 95.0 timed",
		  timed,
		  96.0,
		  96.0,
		  95.0,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "half2 94.99 timed",
		  timed,
		  96.0,
		  96.0,
		  94.99,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "overall 97.0 tap",
		  tap,
		  97.0,
		  97.0,
		  97.0,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "overall 96.99 tap",
		  tap,
		  96.99,
		  97.0,
		  97.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },

		// The fast track number: one play advances the hand.
		{ "all 96.5 timed",
		  timed,
		  96.5,
		  96.5,
		  96.5,
		  true,
		  false,
		  advanced,
		  anyCheck,
		  anyCause,
		  105 },
		{ "overall 96.49 timed",
		  timed,
		  96.49,
		  96.5,
		  96.5,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "half1 96.49 timed",
		  timed,
		  96.5,
		  96.49,
		  96.5,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "half2 96.49 timed",
		  timed,
		  96.5,
		  96.5,
		  96.49,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },
		{ "all 96.5 tap",
		  tap,
		  96.5,
		  96.5,
		  96.5,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "all 98.5 tap",
		  tap,
		  98.5,
		  98.5,
		  98.5,
		  true,
		  false,
		  advanced,
		  anyCheck,
		  anyCause,
		  105 },
		{ "overall 98.49 tap",
		  tap,
		  98.49,
		  98.5,
		  98.5,
		  true,
		  false,
		  progress,
		  anyCheck,
		  anyCause,
		  100 },

		// The overall demotion number.
		{ "overall 92.0 timed",
		  timed,
		  92.0,
		  96.0,
		  96.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "overall 91.99 timed",
		  timed,
		  91.99,
		  96.0,
		  96.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },
		{ "overall 95.5 tap",
		  tap,
		  95.5,
		  97.0,
		  97.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "overall 95.49 tap",
		  tap,
		  95.49,
		  97.0,
		  97.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },

		// The half demotion number.
		{ "half1 91.5 timed",
		  timed,
		  96.0,
		  91.5,
		  96.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half1 91.49 timed",
		  timed,
		  96.0,
		  91.49,
		  96.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  half1Low,
		  90 },
		{ "half2 91.5 timed",
		  timed,
		  96.0,
		  96.0,
		  91.5,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half2 91.49 timed",
		  timed,
		  96.0,
		  96.0,
		  91.49,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  half2Low,
		  90 },
		{ "half1 95.0 tap",
		  tap,
		  97.0,
		  95.0,
		  97.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half1 94.99 tap",
		  tap,
		  97.0,
		  94.99,
		  97.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  half1Low,
		  90 },
		{ "half2 94.99 tap",
		  tap,
		  97.0,
		  97.0,
		  94.99,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  half2Low,
		  90 },
		// A half under the tap number but over the timed one.
		{ "half2 93.0 timed",
		  timed,
		  96.0,
		  96.0,
		  93.0,
		  false,
		  false,
		  notPassed,
		  floor,
		  anyCause,
		  100 },
		{ "half2 93.0 tap",
		  tap,
		  96.0,
		  96.0,
		  93.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  half2Low,
		  90 },

		// The very rough number: three steps below it, two above.
		{ "overall 86.5 timed",
		  timed,
		  86.5,
		  96.0,
		  96.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },
		{ "overall 86.49 timed",
		  timed,
		  86.49,
		  96.0,
		  96.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  85 },
		{ "overall 89.99 timed",
		  timed,
		  89.99,
		  96.0,
		  96.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },
		{ "overall 90.0 tap",
		  tap,
		  90.0,
		  97.0,
		  97.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  90 },
		{ "overall 89.99 tap",
		  tap,
		  89.99,
		  97.0,
		  97.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  85 },
		{ "overall 86.49 tap",
		  tap,
		  86.49,
		  97.0,
		  97.0,
		  false,
		  true,
		  demoted,
		  anyCheck,
		  overallLow,
		  85 },
	};

	const int start = 100;
	for (const SetCase& c : cases) {
		Script s;
		s.climbTo(start);
		ScoreAttempt& f = s.play(handLeft, start, c.overall, "F");
		f.half1.wifePercent = c.half1;
		f.half2.wifePercent = c.half2;
		f.scoring = c.scoring;
		const EvaluationResult r = evaluateAll(s.plays);
		const PillarSummary& p = pillarById(r, pillarDouble);
		const ScoreAttempt& got = playByKey(r, "F");
		const std::string what = std::string("set case ") + c.name;

		checkEqual(got.qualifiesPass, c.pass, what + " qualifiesPass");
		checkEqual(got.triggersDemote, c.demote, what + " triggersDemote");
		checkEnum(got.verdict.kind, c.kind, what + " verdict kind");
		if (c.kind == notPassed) {
			checkEnum(got.verdict.passCheck, c.passCheck, what + " pass check");
		}
		if (c.kind == demoted) {
			checkEnum(got.verdict.cause, c.cause, what + " cause");
		}
		checkEqual(p.left.workingBpm, c.leftBpm, what + " left tempo");
	}
}

// The set is the attempt's, whatever pillar or hand it was played in.
void
testPassThresholdsDoNotDependOnThePillar()
{
	for (const std::string_view pillar : pillarIds) {
		for (const std::string_view hand : { handLeft, handRight }) {
			for (const RulesetEngine::Family scoring :
				 { RulesetEngine::Family::Wife3,
				   RulesetEngine::Family::Wife3Ln }) {
				ScoreAttempt a = makeAttempt(
				  pillar, hand, minBpm, "2026-03-01 10:00:00", "P", 96.0);
				a.scoring = scoring;
				const EvaluationResult r = evaluateAll({ a });
				const ScoreAttempt& got = attemptsOf(r, pillar).front();
				const bool timed = scoring == RulesetEngine::Family::Wife3Ln;
				const std::string what =
				  std::string("96.0 on ") + std::string(pillar) + " " +
				  std::string(hand) + (timed ? " timed" : " tap");
				checkEqual(got.qualifiesPass, timed, what + " qualifiesPass");
				checkEqual(got.triggersDemote, false, what + " triggersDemote");
			}
		}
	}

	// A seven-key layout entry reads the set the same way.
	for (const RulesetEngine::Family scoring :
		 { RulesetEngine::Family::Wife3, RulesetEngine::Family::Wife3Ln }) {
		ScoreAttempt a = makeAttempt(
		  pillarBracket7k, handLeft, minBpm, "2026-03-01 10:00:00", "P7", 93.0);
		a.centerKeyHand = "left";
		a.scoring = scoring;
		const EvaluationResult r = evaluateAll({ a });
		const auto found =
		  r.attemptsByLayout.find(layoutPillarId(pillarBracket7k, "left"));
		check(found != r.attemptsByLayout.end() && !found->second.empty(),
			  "the seven-key attempt is in its layout entry");
		if (found != r.attemptsByLayout.end() && !found->second.empty()) {
			const bool timed = scoring == RulesetEngine::Family::Wife3Ln;
			checkEqual(found->second.front().triggersDemote,
					   !timed,
					   timed ? "93.0 seven-key timed" : "93.0 seven-key tap");
		}
	}
}

// ---------------------------------------------------------------------------
// Unrated entries. The long note pillars keep the progress of a rated pillar
// and have no rating; an attempt of theirs counts in the entry of its pillar
// and center-key hand.

// The ids are spelled out here, apart from the constants, so a misspelt id or a
// changed order fails this check.
const char* const unratedIds[] = {
	"release",
	"longchord",
	"staggeredrelease",
	"staggeredpress",
	"staggeredends",
	"release7k-center-left",
	"release7k-center-right",
	"longchord7k-center-left",
	"longchord7k-center-right",
	"staggeredrelease7k-center-left",
	"staggeredrelease7k-center-right",
	"staggeredpress7k-center-left",
	"staggeredpress7k-center-right",
	"staggeredends7k-center-left",
	"staggeredends7k-center-right",
	"holdandtap",
	"chordonestays",
	"holdinsidehold",
	"outerkeysheld",
	"onehandholds",
	"holdagain",
	"tapintohold",
	"tapafterhold",
	"holdhandoff",
	"taponrelease",
	"overlap",
	"lineacross",
	"invtrill",
	"invtwohandtrill",
	"invtriples",
	"invdouble",
	"invparadiddle",
	"invanchor",
	"invbracket",
	"invjumptrill",
	"invchordroll",
	"invchordjack",
	"invhandoff",
	"holdandtap7k-center-left",
	"holdandtap7k-center-right",
	"chordonestays7k-center-left",
	"chordonestays7k-center-right",
	"holdonetrilltwo7k-center-left",
	"holdonetrilltwo7k-center-right",
	"holdtwotapone7k-center-left",
	"holdtwotapone7k-center-right",
	"holdinsidehold7k-center-left",
	"holdinsidehold7k-center-right",
	"outerkeysheld7k-center-left",
	"outerkeysheld7k-center-right",
	"onehandholds7k-center-left",
	"onehandholds7k-center-right",
	"holdagain7k-center-left",
	"holdagain7k-center-right",
	"tapintohold7k-center-left",
	"tapintohold7k-center-right",
	"tapafterhold7k-center-left",
	"tapafterhold7k-center-right",
	"holdhandoff7k-center-left",
	"holdhandoff7k-center-right",
	"taponrelease7k-center-left",
	"taponrelease7k-center-right",
	"overlap7k-center-left",
	"overlap7k-center-right",
	"overlaproll7k-center-left",
	"overlaproll7k-center-right",
	"lineacross7k",
	"invtrill7k-center-left",
	"invtrill7k-center-right",
	"invtwohandtrill7k-center-left",
	"invtwohandtrill7k-center-right",
	"invsplitjumptrill7k-center-left",
	"invsplitjumptrill7k-center-right",
	"invrotatinganchor7k-center-left",
	"invrotatinganchor7k-center-right",
	"invthumbanchor7k",
	"invbracket7k-center-left",
	"invbracket7k-center-right",
	"invtwohandbracket7k",
	"invbracketother7k-center-left",
	"invbracketother7k-center-right",
	"invjackstays7k-center-left",
	"invjackstays7k-center-right",
	"invjackpairs7k-center-left",
	"invjackpairs7k-center-right",
	"invchordladder7k",
	"invthreekeyslide7k",
	"invthumbblocks7k",
	"invpairsalone7k-center-left",
	"invpairsalone7k-center-right",
	"invroll7k",
	"invrolleveryother7k",
	"invfullstair7k",
	"invchordroll7k",
	"invjumphands7k-center-left",
	"invjumphands7k-center-right",
	"invjumpouter7k",
	"invjumpstream7k",
};
constexpr std::size_t unratedEntryCount = 98;
// The first fifteen entries are the first long note pillars; the tests of the
// rules read those.
constexpr std::size_t firstUnratedEntryCount = 15;

const PillarSummary&
unratedById(const EvaluationResult& r, std::string_view id)
{
	for (const PillarSummary& p : r.unratedPillars) {
		if (p.id == id) {
			return p;
		}
	}
	check(false, "unrated entry not found: " + std::string(id));
	return r.unratedPillars.front();
}

const std::vector<ScoreAttempt>&
unratedAttemptsOf(const EvaluationResult& r, std::string_view id)
{
	static const std::vector<ScoreAttempt> none;
	const auto it = r.attemptsByUnrated.find(std::string(id));
	if (it == r.attemptsByUnrated.end()) {
		check(false, "unrated attempt list not found: " + std::string(id));
		return none;
	}
	return it->second;
}

const ScoreAttempt&
unratedPlayByKey(const EvaluationResult& r,
				 std::string_view id,
				 const std::string& key)
{
	static const ScoreAttempt none;
	for (const ScoreAttempt& a : unratedAttemptsOf(r, id)) {
		if (a.scoreKey == key) {
			return a;
		}
	}
	check(false, "unrated play not found: " + key);
	return none;
}

// One play of a long note chart of an entry, scored with timed releases. An
// entry is an index into unratedPillarDefs.
ScoreAttempt
unratedAttempt(std::size_t entry,
			   std::string_view hand,
			   int bpm,
			   const std::string& dateTime,
			   const std::string& key,
			   double wife)
{
	const UnratedPillarDef& def = unratedPillarDefs[entry];
	ScoreAttempt a =
	  def.keyMode == "7k"
		? layoutAttempt(
			def.pillarId, def.centerKeyHand, hand, bpm, dateTime, key, wife)
		: makeAttempt(def.pillarId, hand, bpm, dateTime, key, wife);
	a.scoring = RulesetEngine::Family::Wife3Ln;
	return a;
}

// A script of plays on the unrated entries, one second apart, on one play day
// until nextDay() is called.
struct UnratedScript
{
	std::vector<ScoreAttempt> plays;
	std::int64_t at = epochSeconds(2026, 3, 1, 10, 0, 0);

	ScoreAttempt& play(std::size_t entry,
					   std::string_view hand,
					   int bpm,
					   double wife,
					   const std::string& key)
	{
		plays.push_back(
		  unratedAttempt(entry, hand, bpm, formatTime(at), key, wife));
		at += 1;
		return plays.back();
	}

	void nextDay() { at += 24 * 3600; }

	// Both hands of the entry climb from the lowest tempo to bpm, one play
	// each per step at exactly the fast-track number of the timed release set,
	// which the tap set would not even pass.
	void climbTo(std::size_t entry, int bpm)
	{
		for (int b = minBpm; b < bpm; b += bpmStep) {
			play(entry,
				 handLeft,
				 b,
				 timedReleaseFastTrackWifeMin,
				 sformat("UL%zu_%d", entry, b));
			play(entry,
				 handRight,
				 b,
				 timedReleaseFastTrackWifeMin,
				 sformat("UR%zu_%d", entry, b));
		}
	}
};

void
testUnratedEntryIds()
{
	checkEqual(
	  unratedPillarDefs.size(), unratedEntryCount, "unrated entry count");
	checkEqual(sizeof unratedIds / sizeof unratedIds[0],
			   unratedEntryCount,
			   "spelled out unrated ids");
	for (std::size_t i = 0;
		 i < unratedPillarDefs.size() && i < unratedEntryCount;
		 ++i) {
		const UnratedPillarDef& def = unratedPillarDefs[i];
		const std::string id = layoutPillarId(def.pillarId, def.centerKeyHand);
		checkEqual(
		  id, std::string(unratedIds[i]), sformat("unrated id %zu", i));
		check(def.keyMode == "4k" || def.keyMode == "7k",
			  "key mode of unrated entry " + id);
		// A four-key entry has no owner of the center key; a seven-key entry
		// names one, or none when its charts depend on none.
		check(def.keyMode == "4k"
				? def.centerKeyHand.empty()
				: (def.centerKeyHand.empty() || def.centerKeyHand == "left" ||
				   def.centerKeyHand == "right"),
			  "center-key hand of unrated entry " + id);
		checkEqual(std::string(def.centerKeyHand),
				   ownerOfSpelledId(unratedIds[i]),
				   "center-key hand of unrated entry " + id + " as spelled");
		for (std::string_view pillar : pillarIds) {
			check(id != pillar,
				  "unrated id " + id + " is not a rated pillar id");
		}
		for (const char* layoutId : layoutIds) {
			check(id != layoutId, "unrated id " + id + " is not a layout id");
		}
		for (std::size_t j = 0; j < i; ++j) {
			check(id != unratedIds[j], "unrated id " + id + " is unique");
		}
	}
}

// The entry table and the catalog describe the same long note families: each
// family maps to exactly one entry, an entry holds either one left and one
// right family or one family of both hands, and no entry holds a tap family.
void
testUnratedEntriesAgreeWithTheCatalog()
{
	for (const Benchmark::FamilyDef& family : Benchmark::families()) {
		int entries = 0;
		for (const UnratedPillarDef& def : unratedPillarDefs) {
			if (family.pillarId == def.pillarId &&
				family.centerKeyHand == def.centerKeyHand) {
				++entries;
				checkEqual(family.keyMode,
						   std::string(def.keyMode),
						   "unrated entry key mode of " + family.titleStem);
			}
		}
		const bool holdsLongNotes =
		  family.scoring == RulesetEngine::Family::Wife3Ln;
		checkEqual(entries,
				   holdsLongNotes ? 1 : 0,
				   "unrated entries of " + family.titleStem);
	}

	for (const UnratedPillarDef& def : unratedPillarDefs) {
		const std::string id = layoutPillarId(def.pillarId, def.centerKeyHand);
		int left = 0;
		int right = 0;
		int both = 0;
		int other = 0;
		for (const Benchmark::FamilyDef& family : Benchmark::families()) {
			if (family.pillarId != def.pillarId ||
				family.centerKeyHand != def.centerKeyHand) {
				continue;
			}
			check(family.scoring == RulesetEngine::Family::Wife3Ln,
				  "entry " + id + " holds only long note families");
			if (family.hand == handLeft) {
				++left;
			} else if (family.hand == handRight) {
				++right;
			} else if (family.hand == handBoth) {
				++both;
			} else {
				++other;
			}
		}
		checkEqual(other, 0, "entry " + id + " families of another hand");
		const bool pair = left == 1 && right == 1 && both == 0;
		const bool together = left == 0 && right == 0 && both == 1;
		check(pair || together,
			  "entry " + id + " holds a pair or a family of both hands");
	}
}

// With no attempts every entry stands at the lowest tempo with an empty list
// and no rating.
void
testUnratedStartingEntries()
{
	const EvaluationResult r = evaluateAll({});
	checkEqual(r.unratedPillars.size(), unratedEntryCount, "starting entries");
	checkEqual(
	  r.attemptsByUnrated.size(), unratedEntryCount, "starting attempt lists");
	for (std::size_t i = 0;
		 i < r.unratedPillars.size() && i < unratedEntryCount;
		 ++i) {
		const PillarSummary& p = r.unratedPillars[i];
		const std::string at = std::string("starting ") + unratedIds[i];
		checkEqual(p.id, std::string(unratedIds[i]), at + " id");
		checkEqual(p.centerKeyHand,
				   std::string(unratedPillarDefs[i].centerKeyHand),
				   at + " center-key hand");
		checkHand(p.left, "left", HandWant(), at);
		checkHand(p.right, "right", HandWant(), at);
		checkEqual(p.unlockedWorkingBpm, minBpm, at + " unlocked");
		checkEqual(p.peakVerifiedBpm, minBpm, at + " peak");
		checkBits(p.workingRating, 100.0, at + " working rating");
		checkBits(p.peakRating, 100.0, at + " peak rating");
		checkEqual(p.rankIndex, 0, at + " rank");
		checkEqual(p.totalAttempts, 0, at + " attempts");
		check(unratedAttemptsOf(r, unratedIds[i]).empty(),
			  at + " attempt list is empty");
	}
}

// An attempt lands in the entry of its pillar and center-key hand; one that
// matches no pillar, no layout entry and no unrated entry is dropped.
void
testUnratedRouting()
{
	const std::string day = "2026-03-01 10:00:";
	std::vector<ScoreAttempt> plays = {
		unratedAttempt(0, handLeft, 60, day + "00", "R_REL1", 97.5),
		unratedAttempt(0, handRight, 60, day + "01", "R_REL2", 97.5),
		unratedAttempt(5, handLeft, 60, day + "02", "R_RL7_L", 97.5),
		unratedAttempt(5, handRight, 60, day + "03", "R_RL7_L2", 97.5),
		unratedAttempt(6, handRight, 60, day + "04", "R_RL7_R", 97.5),
		unratedAttempt(14, handLeft, 60, day + "05", "R_END7_R1", 97.5),
		unratedAttempt(14, handRight, 60, day + "06", "R_END7_R2", 97.5),
		makeAttempt(pillarTrill, handLeft, 60, day + "07", "R_TRILL", 97.5),
		layoutAttempt(
		  pillarBracket7k, "left", handLeft, 60, day + "08", "R_LAYOUT", 97.5),
		// Attempts that no entry takes.
		layoutAttempt(
		  pillarRelease7k, "", handLeft, 60, day + "09", "D_NO_OWNER", 97.5),
		layoutAttempt(
		  pillarRelease7k, "junk", handLeft, 60, day + "10", "D_JUNK", 97.5),
		layoutAttempt("release7k-center-left",
					  "",
					  handLeft,
					  60,
					  day + "11",
					  "D_ENTRY_ID",
					  97.5),
		layoutAttempt(
		  pillarStaggeredEnds7k, "", handLeft, 60, day + "12", "D_BOTH", 97.5),
		layoutAttempt(
		  "nosuchpillar", "left", handLeft, 60, day + "13", "D_NONE", 97.5),
	};
	// A four-key entry has no owner of the center key.
	plays.push_back(makeAttempt(
	  pillarRelease, handLeft, 60, day + "14", "D_FOUR_KEY_OWNER", 97.5));
	plays.back().centerKeyHand = "left";
	plays.back().scoring = RulesetEngine::Family::Wife3Ln;
	const EvaluationResult r = evaluateAll(plays);

	checkEqual(r.attemptsByUnrated.size(), unratedEntryCount, "routed lists");
	checkEqual(r.unratedPillars.size(), unratedEntryCount, "routed summaries");
	check(scoreKeysOf(unratedAttemptsOf(r, "release")) ==
			std::vector<std::string>({ "R_REL1", "R_REL2" }),
		  "routed to release");
	check(scoreKeysOf(unratedAttemptsOf(r, "release7k-center-left")) ==
			std::vector<std::string>({ "R_RL7_L", "R_RL7_L2" }),
		  "routed to release7k-center-left");
	check(scoreKeysOf(unratedAttemptsOf(r, "release7k-center-right")) ==
			std::vector<std::string>({ "R_RL7_R" }),
		  "routed to release7k-center-right");
	check(scoreKeysOf(unratedAttemptsOf(r, "staggeredends7k-center-right")) ==
			std::vector<std::string>({ "R_END7_R1", "R_END7_R2" }),
		  "routed to staggeredends7k-center-right");
	checkEqual(unratedById(r, "release").totalAttempts, 2, "total release");
	checkEqual(unratedById(r, "release7k-center-left").totalAttempts,
			   2,
			   "total release7k-center-left");
	checkEqual(unratedById(r, "release7k-center-right").totalAttempts,
			   1,
			   "total release7k-center-right");
	checkEqual(unratedById(r, "staggeredends7k-center-left").totalAttempts,
			   0,
			   "total staggeredends7k-center-left");

	// The rated pillars and the layout entries keep their own attempts.
	check(scoreKeysOf(attemptsOf(r, pillarTrill)) ==
			std::vector<std::string>({ "R_TRILL" }),
		  "a rated attempt stays in its pillar");
	check(scoreKeysOf(layoutAttemptsOf(r, layoutIds[0])) ==
			std::vector<std::string>({ "R_LAYOUT" }),
		  "a layout attempt stays in its entry");
	checkEqual(r.attemptsByPillar.size(), std::size_t{ 11 }, "pillar lists");
	checkEqual(r.attemptsByLayout.size(), layoutEntryCount, "layout lists");
	for (std::string_view id : pillarIds) {
		check(r.attemptsByUnrated.count(std::string(id)) == 0,
			  "a rated pillar id has no unrated list");
	}

	// An attempt in none of the three lists is dropped.
	std::size_t kept = 0;
	for (const auto* lists :
		 { &r.attemptsByPillar, &r.attemptsByLayout, &r.attemptsByUnrated }) {
		for (const auto& entry : *lists) {
			for (const ScoreAttempt& a : entry.second) {
				++kept;
				check(a.scoreKey.rfind("D_", 0) != 0,
					  "a dropped attempt is in no list: " + a.scoreKey);
			}
		}
	}
	checkEqual(kept, std::size_t{ 9 }, "kept attempts");
}

// An unrated entry follows the rules of a rated pillar with the numbers of its
// attempts' scoring family: the timed release set clean passes at 95.0, fast
// tracks at 96.5 and moves down under 92.0.
void
testUnratedEntriesFollowTheRules()
{
	// A four-key entry and a seven-key entry with the center key on the left
	// hand.
	for (const std::size_t entry : { std::size_t{ 0 }, std::size_t{ 5 } }) {
		const std::string id = unratedIds[entry];
		const std::string at = "entry " + id + ": ";

		// The tempo ladder: one fast-track play per hand per step.
		UnratedScript climb;
		climb.climbTo(entry, 90);
		const EvaluationResult climbed = evaluateAll(climb.plays);
		const PillarSummary& top = unratedById(climbed, id);
		checkEqual(top.left.workingBpm, 90, at + "left climbs to 90");
		checkEqual(top.right.workingBpm, 90, at + "right climbs to 90");
		checkEqual(top.unlockedWorkingBpm, 90, at + "unlocked");
		checkEqual(top.peakVerifiedBpm, 90, at + "peak");
		checkEqual(top.left.currentEpoch, 0, at + "no demotion yet");
		checkEqual(
		  top.totalAttempts, 2 * stepsFromFloor(90), at + "attempts counted");
		// Own rating on the tempo line, separate from tap ratings.
		const double wantRating = bpmToRating(90.0);
		checkBits(top.workingRating, wantRating, at + "working rating");
		checkBits(top.peakRating, wantRating, at + "peak rating");
		checkEqual(top.rankIndex, rankForRating(wantRating).index, at + "rank");
		checkEnum(unratedPlayByKey(climbed, id, sformat("UL%zu_60", entry))
					.verdict.kind,
				  VerdictKind::Advanced,
				  at + "the fast-track number advances");

		// The clean pass number: 95.0 passes, a hair under does not, and two
		// pass days advance.
		UnratedScript pass;
		pass.play(entry, handLeft, 60, timedReleaseCleanPassWifeMin, "P1");
		pass.play(
		  entry, handLeft, 60, timedReleaseCleanPassWifeMin - 0.01, "P2");
		pass.nextDay();
		pass.play(entry, handLeft, 60, timedReleaseCleanPassWifeMin, "P3");
		const EvaluationResult passed = evaluateAll(pass.plays);
		checkVerdict(unratedPlayByKey(passed, id, "P1"),
					 true,
					 false,
					 VerdictKind::CleanPassProgress,
					 at + "95.0 passes",
					 PassCheck::CleanPass,
					 EpochCause::FastTrack,
					 60,
					 1);
		checkVerdict(unratedPlayByKey(passed, id, "P2"),
					 false,
					 false,
					 VerdictKind::NotPassed,
					 at + "just under 95.0 does not pass",
					 PassCheck::BelowWifeFloor);
		checkVerdict(unratedPlayByKey(passed, id, "P3"),
					 true,
					 false,
					 VerdictKind::Advanced,
					 at + "two pass days advance",
					 PassCheck::CleanPass,
					 EpochCause::TwoPassDays,
					 65);
		checkEqual(
		  unratedById(passed, id).left.workingBpm, 65, at + "advanced");

		// The set is the attempt's, whatever its pillar: the same 96.0 passes
		// with timed releases and not as a tap play.
		UnratedScript sets;
		sets.play(entry, handLeft, 60, 96.0, "S_TAP").scoring =
		  RulesetEngine::Family::Wife3;
		sets.play(entry, handLeft, 60, 96.0, "S_TIMED");
		const EvaluationResult bySet = evaluateAll(sets.plays);
		checkEnum(unratedPlayByKey(bySet, id, "S_TAP").verdict.kind,
				  VerdictKind::NotPassed,
				  at + "96.0 as a tap play");
		checkEnum(unratedPlayByKey(bySet, id, "S_TIMED").verdict.kind,
				  VerdictKind::CleanPassProgress,
				  at + "96.0 with timed releases");

		// The move down number: 92.0 is not a miss, a hair under is, and the
		// first miss of a day closes the hand for that day.
		UnratedScript down;
		down.climbTo(entry, 90);
		down.nextDay();
		down.play(
		  entry, handLeft, 90, timedReleaseDemoteOverallWifeMin, "D_AT");
		down.nextDay();
		down.play(entry,
				  handLeft,
				  90,
				  timedReleaseDemoteOverallWifeMin - 0.01,
				  "D_UNDER");
		down.play(entry, handLeft, 80, 91.0, "D_LATER");
		down.play(entry, handLeft, 55, 99.0, "D_PRACTICE");
		const EvaluationResult moved = evaluateAll(down.plays);
		checkEnum(unratedPlayByKey(moved, id, "D_AT").verdict.kind,
				  VerdictKind::NotPassed,
				  at + "92.0 is not a miss");
		checkVerdict(unratedPlayByKey(moved, id, "D_UNDER"),
					 false,
					 true,
					 VerdictKind::Demoted,
					 at + "under 92.0 moves down",
					 PassCheck::CleanPass,
					 EpochCause::OverallWifeLow,
					 90 - demoteStepsHard * bpmStep,
					 0,
					 std::string(handRight),
					 85);
		checkEnum(unratedPlayByKey(moved, id, "D_LATER").verdict.kind,
				  VerdictKind::ClosedForDay,
				  at + "one counted miss a day");
		checkEnum(unratedPlayByKey(moved, id, "D_PRACTICE").verdict.kind,
				  VerdictKind::ClosedForDay,
				  at + "the closed day ignores a practice tempo");
		const PillarSummary& after = unratedById(moved, id);
		checkEqual(after.left.workingBpm, 80, at + "left moved down");
		checkEqual(after.right.workingBpm, 85, at + "right pulled down");
		checkEqual(after.left.peakVerifiedBpm, 90, at + "peak kept");
		checkEqual(
		  after.left.closedDay, std::string("2026-03-03"), at + "closed day");

		// A play below the ladder is a practice play and changes nothing.
		UnratedScript practice;
		practice.play(entry, handLeft, 55, 99.0, "L_SLOW");
		const EvaluationResult slow = evaluateAll(practice.plays);
		checkEnum(unratedPlayByKey(slow, id, "L_SLOW").verdict.kind,
				  VerdictKind::OffWorkingBpm,
				  at + "a practice tempo");
		checkEqual(
		  unratedById(slow, id).left.workingBpm, minBpm, at + "slow tempo");
	}
}

// The two entries of a seven-key pillar are told apart by the owner of the
// center key, and so are the entries of the other pillars.
void
testUnratedEntriesAreSeparate()
{
	UnratedScript s;
	s.climbTo(5, 80);
	s.play(6, handLeft, 60, timedReleaseFastTrackWifeMin, "ONLY_RIGHT_OWNER");
	const EvaluationResult r = evaluateAll(s.plays);
	checkEqual(unratedById(r, unratedIds[5]).left.workingBpm, 80, "owner left");
	checkEqual(unratedById(r, unratedIds[6]).left.workingBpm,
			   65,
			   "owner right: one step");
	checkEqual(unratedById(r, unratedIds[6]).right.workingBpm,
			   minBpm,
			   "owner right: other hand");
	for (std::size_t i = 0; i < unratedEntryCount; ++i) {
		if (i == 5 || i == 6) {
			continue;
		}
		const PillarSummary& p = unratedById(r, unratedIds[i]);
		checkEqual(
		  p.left.workingBpm, minBpm, std::string(unratedIds[i]) + " left");
		checkEqual(
		  p.right.workingBpm, minBpm, std::string(unratedIds[i]) + " right");
		checkEqual(
		  p.totalAttempts, 0, std::string(unratedIds[i]) + " attempts");
	}
	for (const PillarSummary& p : r.pillars) {
		checkEqual(p.left.workingBpm, minBpm, p.id + " left tempo");
		checkEqual(p.right.workingBpm, minBpm, p.id + " right tempo");
	}
}

// The plays of every layout entry and of every unrated entry reach the entry
// the spelled-out list names for that place, and nothing else: no other entry
// of either list, no rated pillar, and neither rating moves for an unrated
// entry.
void
testEveryEntryTakesOnlyItsOwnAttempts()
{
	const EvaluationResult fresh = evaluateAll({});
	for (std::size_t entry = 0; entry < layoutEntryCount; ++entry) {
		const std::string id = layoutIds[entry];
		LayoutScript climb;
		climb.climbTo(entry, 80);
		const EvaluationResult r = evaluateAll(climb.plays);
		checkEqual(layoutById(r, id).left.workingBpm, 80, id + " left hand");
		checkEqual(layoutById(r, id).right.workingBpm, 80, id + " right hand");
		checkEqual(layoutById(r, id).totalAttempts,
				   2 * stepsFromFloor(80),
				   id + " counts its attempts");
		int elsewhere = 0;
		for (const PillarSummary& p : r.layoutPillars) {
			elsewhere += p.id == id ? 0 : p.totalAttempts;
		}
		for (const PillarSummary& p : r.pillars) {
			elsewhere += p.totalAttempts;
		}
		for (const PillarSummary& p : r.unratedPillars) {
			elsewhere += p.totalAttempts;
		}
		checkEqual(elsewhere, 0, id + " plays count nowhere else");
		checkSameRating(r.rating, fresh.rating, id + " four-key rating");
	}

	for (std::size_t entry = 0; entry < unratedEntryCount; ++entry) {
		const std::string id = unratedIds[entry];
		UnratedScript climb;
		climb.climbTo(entry, 80);
		const EvaluationResult r = evaluateAll(climb.plays);
		checkEqual(unratedById(r, id).left.workingBpm, 80, id + " left hand");
		checkEqual(unratedById(r, id).right.workingBpm, 80, id + " right hand");
		checkEqual(unratedById(r, id).totalAttempts,
				   2 * stepsFromFloor(80),
				   id + " counts its attempts");
		checkBits(unratedById(r, id).workingRating,
				  bpmToRating(80.0),
				  id + " keeps own tempo rating");
		int elsewhere = 0;
		for (const PillarSummary& p : r.unratedPillars) {
			elsewhere += p.id == id ? 0 : p.totalAttempts;
		}
		for (const PillarSummary& p : r.pillars) {
			elsewhere += p.totalAttempts;
		}
		for (const PillarSummary& p : r.layoutPillars) {
			elsewhere += p.totalAttempts;
		}
		checkEqual(elsewhere, 0, id + " plays count nowhere else");
		checkSameRating(r.rating, fresh.rating, id + " four-key rating");
		for (const char* hand : { "left", "right" }) {
			checkSameRating(layoutRatingSummary(r, hand),
							layoutRatingSummary(fresh, hand),
							id + " seven-key rating " + hand);
		}
	}
}

// Attempts of the unrated entries change nothing in the rated pillars, the
// layout entries or any rating: every one of them is bit-identical to the
// result of the other attempts alone; the mixed input lists the unrated
// attempts first.
void
testUnratedAttemptsLeaveRatedResultsUnchanged()
{
	Script four;
	four.climbTo(100);
	four.play(handLeft, 100, 92.0, "M1");
	four.nextDay();
	four.play(handLeft, 90, 97.5, "N1").tensionFlagged = true;
	four.play(handRight, 95, 98.0, "N2");
	std::vector<ScoreAttempt> rated = four.plays;
	rated.push_back(
	  makeAttempt(pillarTrill, handLeft, 60, "2026-03-01 10:00:00", "T1", 99));

	LayoutScript layout;
	layout.climbTo(0, 90);
	layout.climbTo(2, 80);
	layout.play(0, handLeft, 90, 92.0, "L_DEMOTE");
	rated.insert(rated.end(), layout.plays.begin(), layout.plays.end());

	UnratedScript unrated;
	for (const std::size_t entry : { std::size_t{ 0 },
									 std::size_t{ 4 },
									 std::size_t{ 5 },
									 std::size_t{ 14 } }) {
		unrated.climbTo(entry, 90);
	}
	unrated.play(0, handLeft, 90, 91.0, "U_DEMOTE");
	unrated.play(5, handRight, 90, 99.0, "U_PASS");

	const EvaluationResult alone = evaluateAll(rated);
	std::vector<ScoreAttempt> mixed = unrated.plays;
	mixed.insert(mixed.end(), rated.begin(), rated.end());
	const EvaluationResult both = evaluateAll(mixed);

	checkEqual(both.pillars.size(), alone.pillars.size(), "pillar count");
	for (std::size_t i = 0; i < both.pillars.size() && i < alone.pillars.size();
		 ++i) {
		checkSamePillar(both.pillars[i], alone.pillars[i], alone.pillars[i].id);
	}
	checkSameRating(both.rating, alone.rating, "four-key rating");
	checkSameRating(both.rating,
					computeRatingSummary(both.pillars),
					"four-key rating over its own pillars");
	checkEqual(both.attemptsByPillar.size(),
			   alone.attemptsByPillar.size(),
			   "pillar list count");
	for (const auto& entry : alone.attemptsByPillar) {
		checkSameAttempts(
		  attemptsOf(both, entry.first), entry.second, entry.first);
	}
	checkEqual(both.layoutPillars.size(),
			   alone.layoutPillars.size(),
			   "layout entry count");
	for (std::size_t i = 0;
		 i < both.layoutPillars.size() && i < alone.layoutPillars.size();
		 ++i) {
		checkSamePillar(both.layoutPillars[i],
						alone.layoutPillars[i],
						alone.layoutPillars[i].id);
	}
	for (const auto& entry : alone.attemptsByLayout) {
		checkSameAttempts(
		  layoutAttemptsOf(both, entry.first), entry.second, entry.first);
	}
	for (const char* hand : { "left", "right" }) {
		checkSameRating(layoutRatingSummary(both, hand),
						layoutRatingSummary(alone, hand),
						std::string("seven-key rating, ") + hand);
	}

	// The unrated attempts did count in their entries.
	checkEqual(unratedById(both, unratedIds[0]).left.workingBpm,
			   90 - demoteStepsHard * bpmStep,
			   "the unrated demotion counted");
	checkEqual(unratedById(both, unratedIds[5]).right.workingBpm,
			   95,
			   "the unrated advance counted");
	checkEqual(unratedById(alone, unratedIds[0]).left.workingBpm,
			   minBpm,
			   "without unrated attempts the entry is untouched");
}

void
testLongNoteRatingSummary()
{
	const EvaluationResult fresh = evaluateAll({});
	for (const auto& [mode, count] :
		 { std::pair<const char*, std::size_t>{ "4k", 28 },
		   std::pair<const char*, std::size_t>{ "7k", 41 },
		   std::pair<const char*, std::size_t>{ "unknown", 0 } }) {
		const RatingSummary s = longNoteRatingSummary(fresh, mode, "left");
		const double wantTempo =
		  count == 0 ? static_cast<double>(minBpm)
					 : harmonicMeanOf(std::vector<int>(count, minBpm));
		checkBits(
		  s.workingRating, bpmToRating(wantTempo), std::string(mode) + " LN");
		checkBits(
		  s.peakRating, bpmToRating(wantTempo), std::string(mode) + " LN peak");
		check(std::fabs(s.workingRating - 100.0) < 1e-9,
			  std::string(mode) + " LN floor near 100");
		checkEqual(s.rankIndex, 0, std::string(mode) + " LN floor rank");
	}

	// Climbing one 4K LN pillar moves 4K LN rating over 28 pillars only.
	UnratedScript climb4k;
	climb4k.climbTo(0, 120);
	const EvaluationResult r4 = evaluateAll(climb4k.plays);
	const RatingSummary ln4 = longNoteRatingSummary(r4, "4k", "left");
	const double expectedH4 = 28.0 / (1.0 / 120.0 + 27.0 / 60.0);
	check(std::fabs(ln4.workingHarmonicBpm - expectedH4) <= 1e-12,
		  "4K LN harmonic bpm");
	checkBits(
	  ln4.workingRating, bpmToRating(ln4.workingHarmonicBpm), "4K LN rating");
	checkSameRating(longNoteRatingSummary(r4, "7k", "left"),
					longNoteRatingSummary(fresh, "7k", "left"),
					"4K LN play leaves 7K LN rating untouched");
	checkSameRating(r4.rating, fresh.rating, "4K LN leaves 4K tap untouched");

	// Climbing a 7K center-left LN pillar moves 7K LN under left (41 pillars)
	// and leaves right untouched.
	UnratedScript climb7k;
	climb7k.climbTo(5, 120);
	const EvaluationResult r7 = evaluateAll(climb7k.plays);
	const RatingSummary ln7L = longNoteRatingSummary(r7, "7k", "left");
	const RatingSummary ln7R = longNoteRatingSummary(r7, "7k", "right");
	const double expectedH7 = 41.0 / (1.0 / 120.0 + 40.0 / 60.0);
	check(std::fabs(ln7L.workingHarmonicBpm - expectedH7) <= 1e-12,
		  "7K LN left harmonic");
	checkBits(ln7L.workingRating,
			  bpmToRating(ln7L.workingHarmonicBpm),
			  "7K LN left rating");
	checkSameRating(ln7R,
					longNoteRatingSummary(fresh, "7k", "right"),
					"7K LN left layout leaves right LN rating untouched");
	checkSameRating(longNoteRatingSummary(r7, "7k", "invalid"),
					ln7L,
					"invalid center-key hand reads as default");
	checkSameRating(layoutRatingSummary(r7, "left"),
					layoutRatingSummary(fresh, "left"),
					"7K LN leaves 7K tap rating untouched");
}

} // namespace

int
main()
{
	testAdvanceAndCrossHandAutoUnlock();
	testDemoteAndConsecutiveSoftFail();
	testRatingAndRanks();
	testRankBoundaryRounding();
	testCatalogAgreement();
	testDemoteClampsOtherHandCrossHandLock();
	testNonFiniteMetricsRejected();
	testSpreadGapMarvelousSdCeilingGuard();
	testSpreadGateWithNanZeroHitColumn();
	testFailedGradeInvalidAndStreakReset();
	testBothHandAndTieOrder();
	testThresholdEdges();
	testDemoteAtFloorLogsEvent();
	testPassDayExtraction();
	testPlayDayOfTable();
	testPlayDayOfHourZeroIsCalendarDay();
	testPlayDayOfAgainstCivilArithmetic();
	testPassDaysFollowThePlayDay();
	testWaitingHandIsReleased();
	testPillarIdList();
	testUnplayedPillarsAndUnchangedOriginals();
	testEveryPillarFollowsTheSameRules();
	testCappedStateBeforeRelease();
	testClimbToTheTopAndMastery();
	testResultShapeAndOverwrittenFields();
	testSortOrder();
	testEpochRatchetInvariantsProperty();
	testAdversarialMultiMonthStreamInvariants();
	testAdversarialDemotionEpochAndTensionChaos();
	testMoveDownSizeByCause();
	testSoftFailStreakMovesOneStep();
	testMoveDownStopsAtTheLowestTempo();
	testMoveDownPullsTheOtherHand();
	testMoveDownThenClimb();
	testMoveDownIgnoresOtherTemposAndShortPlays();
	testMoveDownVerdictTempos();
	testVerdictFieldsByKind();
	testVerdictsRepeatExactly();
	testHardMissClosesTheDay();
	testSoftMissClosesTheDay();
	testPassDoesNotCloseTheDay();
	testPullDoesNotChangeTheClosedDay();
	testClosedDayFollowsTheDayStartHour();
	testOneSittingCountsOneMiss();
	testUnusableDateNeitherClosesNorIsClosed();
	testNoFingerMeasuresSkipsTheFingerChecks();
	testSevenColumnHandIsNotReadAsFingers();
	testLatestSpreadGapIgnoresHandsWithoutMeasures();
	testLayoutEntriesAgreeWithTheCatalog();
	testLayoutEntryIds();
	testLayoutRouting();
	testAddedTapPillarsRoute();
	testLayoutTemposAreSeparate();
	testLayoutDemotionPullsItsPairOnly();
	testLayoutDayRuleIsPerEntryAndHand();
	testLayoutStartingEntries();
	testSevenKeyAttemptsLeaveFourKeyResultsUnchanged();
	testLayoutRatingStartsAtTheFloor();
	testLayoutRatingReadsTheEntriesInUse();
	testLayoutRatingAlwaysCountsTheBothHandsEntry();
	testLayoutRatingInvalidHandReadsAsTheDefault();
	testLayoutRatingAndFourKeyRatingStayApart();
	testSlowPlaysChangeNothing();
	testSlowPlaysAloneStartAtTheLadderFloor();
	testMoveDownStopsAtTheLadderFloorWithSlowCharts();
	testPassThresholdSets();
	testPassThresholdsFollowTheScoringFamily();
	testPassThresholdsDoNotDependOnThePillar();
	testUnratedEntryIds();
	testUnratedEntriesAgreeWithTheCatalog();
	testUnratedStartingEntries();
	testUnratedRouting();
	testUnratedEntriesFollowTheRules();
	testUnratedEntriesAreSeparate();
	testEveryEntryTakesOnlyItsOwnAttempts();
	testUnratedAttemptsLeaveRatedResultsUnchanged();
	testLongNoteRatingSummary();

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
