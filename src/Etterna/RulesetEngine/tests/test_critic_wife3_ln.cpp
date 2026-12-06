// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
// includes: src/Etterna/RulesetEngine
//
// Adversarial checks of the Wife3Ln family: every timed hold ends with exactly
// one release judgment, every judgment stays inside the curve's bounds, a
// chart without timed holds (taps, mines, rolls) scores exactly as under
// Wife3, the second-chance edge has no cliff, a rescued release scores what
// the same release scores unrescued, capped at zero, the way the live clock is
// stepped changes nothing, a hold starts fresh whatever the hold before it went
// through, and hostile input breaks none of it. Seeds and iteration counts are
// fixed, so every run searches the same cases.
#include "RulesetEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace RulesetEngine;

constexpr double kMaxSuiteSeconds = 8.0;
constexpr int kMaxFailuresPrinted = 40;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Conventions of RulesetEngine.cpp that the checks copy, so that a model
// disagrees with the engine only on a rule and never on rounding: a comparison
// in ms has 1e-9 ms of slack and one in seconds 1e-12 s, a due time fires at
// the first double above due + 1e-12 s, the Wife3 hit window is
// max(180 * ts, 180) ms on each side with tap tiers at 22.5, 45, 90 and 135 ms
// times ts, a hit mine costs 7 points, and a hold Wife3 drops costs 4.5, which
// a roll under Wife3Ln pays too.
constexpr double kEpsMs = 1e-9;
constexpr double kEpsSec = 1e-12;
constexpr double kHitWindowMs = 180.0;
constexpr double kMineWeight = -7.0;
constexpr double kWife3HoldDropWeight = -4.5;
// Points rebuilt from an accuracy percentage carry rounding of this order.
constexpr double kPointsTol = 1e-9;
// Ticks this far on each side of an expected judgment time show whether the
// judgment came out at that time.
constexpr double kProbeSec = 1e-7;
constexpr std::array<double, 4> kRates = { 0.7, 1.0, 1.5, 2.0 };

int g_failures = 0;
std::chrono::steady_clock::time_point g_suite_start;

struct SplitMix64
{
	uint64_t state;
	explicit SplitMix64(uint64_t seed)
	  : state(seed)
	{
	}

	auto NextU64() -> uint64_t
	{
		uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
		z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31U);
	}

	auto NextInt(int lo, int hi) -> int
	{
		if (hi <= lo)
			return lo;
		const uint64_t span =
		  static_cast<uint64_t>(static_cast<int64_t>(hi) - lo + 1);
		return lo + static_cast<int>(NextU64() % span);
	}

	auto NextDouble(double lo, double hi) -> double
	{
		const double unit =
		  static_cast<double>(NextU64() >> 11U) * (1.0 / 9007199254740992.0);
		return lo + unit * (hi - lo);
	}

	auto NextBool(double prob = 0.5) -> bool
	{
		return NextDouble(0.0, 1.0) < prob;
	}
};

auto
ElapsedSeconds() -> double
{
	const auto now = std::chrono::steady_clock::now();
	return std::chrono::duration<double>(now - g_suite_start).count();
}

auto
DoubleBits(double v) -> uint64_t
{
	uint64_t bits = 0;
	std::memcpy(&bits, &v, sizeof(double));
	return bits;
}

auto
SameBits(double a, double b) -> bool
{
	if (a == 0.0 && b == 0.0)
		return true;
	return DoubleBits(a) == DoubleBits(b);
}

void
RecordFailure(const char* msg, int line)
{
	if (g_failures < kMaxFailuresPrinted) {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, msg);
		std::fflush(stderr);
	}
	++g_failures;
}

// Stops a section once the whole suite has used its time budget, so a slow
// machine fails loudly instead of running on.
auto
OverBudget(const char* section) -> bool
{
	if (ElapsedSeconds() <= kMaxSuiteSeconds)
		return false;
	char buf[160];
	std::snprintf(buf, sizeof(buf), "suite time budget spent in %s", section);
	RecordFailure(buf, __LINE__);
	return true;
}

// ---- The rules of the family, restated for the checks ----------------------

auto
MaxHitMs(double ts) -> double
{
	return std::max(kHitWindowMs * ts, kHitWindowMs);
}

// The release window W on each side of a hold's end.
auto
WindowMs(double ts) -> double
{
	return kWife3LnReleaseFactor * MaxHitMs(ts);
}

// The largest offset at which the Wife curve still scores above zero, found by
// bisection on the curve itself so that the second-chance edge is checked
// against the curve and not against a second copy of its constants.
auto
CurveZeroMs(double ts) -> double
{
	double lo = 0.0;
	double hi = MaxHitMs(ts);
	for (int i = 0; i < 200; ++i) {
		const double mid = lo + (hi - lo) * 0.5;
		if (!(mid > lo && mid < hi))
			break;
		if (Wife3Curve(mid, ts) > 0.0)
			lo = mid;
		else
			hi = mid;
	}
	return lo;
}

// The second-chance edge Z, as a positive number of ms before a hold's end.
auto
EdgeMs(double ts) -> double
{
	return kWife3LnReleaseFactor * CurveZeroMs(ts);
}

auto
TapTier(double ms, double ts) -> int
{
	const double a = std::abs(ms);
	const std::array<double, 5> windows = {
		22.5 * ts, 45.0 * ts, 90.0 * ts, 135.0 * ts, MaxHitMs(ts)
	};
	for (size_t t = 0; t < windows.size(); ++t) {
		if (a <= windows[t] + kEpsMs)
			return static_cast<int>(t);
	}
	return 5;
}

auto
TapValue(int tier, double ms, double ts) -> double
{
	return tier >= 5 ? kWifeMissWeight : Wife3Curve(ms, ts);
}

struct ReleaseValue
{
	int tier = 5;
	double points = kWifeMissWeight;
};

// A timed release: the tap tier and the curve at the offset divided by the
// release factor, capped when the hold was let go and pressed again.
auto
TimedRelease(double rel_ms, double ts, bool broken) -> ReleaseValue
{
	const double scaled = rel_ms / kWife3LnReleaseFactor;
	ReleaseValue v{ TapTier(scaled, ts), Wife3Curve(scaled, ts) };
	if (broken) {
		v.tier = std::max(v.tier, kWife3LnBrokenReleaseTier);
		v.points = std::min(v.points, kWife3LnBrokenReleaseCap);
	}
	return v;
}

// Song time off_ms of real time after base. The product is rounded through a
// volatile so a fused multiply-add cannot move a time across a threshold.
auto
SongAt(double base, double off_ms, double rate) -> double
{
	volatile double span = off_ms / 1000.0 * rate;
	return base + span;
}

// A span of real ms in song time, rounded once like the engine's own spans.
auto
SongSpan(double ms, double rate) -> double
{
	volatile double span = (ms / 1000.0) * rate;
	return span;
}

auto
GraceSec(double rate) -> double
{
	volatile double grace = kWifeHoldGraceSec * rate;
	return grace;
}

auto
RelMs(double t, double tail, double rate) -> double
{
	return (t - tail) * 1000.0 / rate;
}

auto
ValidTime(double t) -> bool
{
	return std::isfinite(t) && std::abs(t) <= kMaxChartTimeSec;
}

// ---- Cases, runs and comparisons -------------------------------------------

struct Case
{
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;
	double rate = 1.0;
	RulesetSpec spec{ Family::Wife3Ln, 4, 8.0, true };
};

struct Run
{
	std::vector<JudgementEvent> events;
	// Song time of the call each event came out of; infinity for Finish().
	std::vector<double> stamps;
	EvaluationResult result;
};

// The inputs a replay evaluation keeps, in the order it plays them.
auto
SortedInputs(const std::vector<InputSample>& raw) -> std::vector<InputSample>
{
	std::vector<InputSample> out;
	for (const auto& in : raw) {
		if (in.col >= 0 && in.col < kMaxColumns && ValidTime(in.time_sec))
			out.push_back(in);
	}
	std::stable_sort(
	  out.begin(), out.end(), [](const InputSample& a, const InputSample& b) {
		  return a.time_sec < b.time_sec;
	  });
	return out;
}

// Plays sorted inputs against a live session that is advanced to every tick
// not later than the next input, and stamps each event with the song time of
// the call it came out of. The ticks must be sorted.
auto
RunLive(const std::vector<ChartNote>& notes,
		const std::vector<InputSample>& sorted,
		const std::vector<double>& ticks,
		double rate,
		const RulesetSpec& spec) -> Run
{
	LiveSession live(notes, rate, 8.0, spec);
	Run run;
	std::vector<JudgementEvent> evs;
	const auto flush = [&](double t) {
		for (const auto& e : evs) {
			run.events.push_back(e);
			run.stamps.push_back(t);
		}
		evs.clear();
	};
	size_t ti = 0;
	for (const auto& in : sorted) {
		while (ti < ticks.size() && ticks[ti] <= in.time_sec) {
			live.AdvanceTo(ticks[ti], evs);
			flush(ticks[ti]);
			++ti;
		}
		live.OnInput(in.col, in.time_sec, in.is_press, evs);
		flush(in.time_sec);
	}
	for (; ti < ticks.size(); ++ti) {
		live.AdvanceTo(ticks[ti], evs);
		flush(ticks[ti]);
	}
	live.Finish(evs);
	flush(kInf);
	run.result = live.Snapshot("input_data", true);
	return run;
}

auto
SameEvent(const JudgementEvent& a, const JudgementEvent& b) -> bool
{
	return a.col == b.col && a.tier == b.tier && a.label == b.label &&
		   SameBits(a.offset_ms, b.offset_ms) && a.is_release == b.is_release &&
		   a.is_miss == b.is_miss && a.is_overhold == b.is_overhold &&
		   a.is_hold_drop == b.is_hold_drop && a.is_mine_hit == b.is_mine_hit &&
		   a.is_hold_break == b.is_hold_break &&
		   a.is_head_visual_only == b.is_head_visual_only &&
		   SameBits(a.accuracy, b.accuracy) && a.grade == b.grade &&
		   a.counts == b.counts && a.hold_drops == b.hold_drops &&
		   a.combo == b.combo && a.max_combo == b.max_combo &&
		   a.combo_breaks == b.combo_breaks && SameBits(a.mean_ms, b.mean_ms) &&
		   SameBits(a.sd_ms, b.sd_ms);
}

auto
SameEvents(const std::vector<JudgementEvent>& a,
		   const std::vector<JudgementEvent>& b,
		   size_t& first_diff) -> bool
{
	const size_t n = std::min(a.size(), b.size());
	for (size_t i = 0; i < n; ++i) {
		if (!SameEvent(a[i], b[i])) {
			first_diff = i;
			return false;
		}
	}
	first_diff = n;
	return a.size() == b.size();
}

// Everything a score carries except the family's own name and labels.
auto
SameScore(const EvaluationResult& a, const EvaluationResult& b) -> bool
{
	return a.valid == b.valid && SameBits(a.accuracy, b.accuracy) &&
		   a.grade == b.grade && a.counts == b.counts &&
		   a.release_counts == b.release_counts &&
		   a.hold_drops == b.hold_drops && a.overholds == b.overholds &&
		   a.mines_hit == b.mines_hit && a.combo == b.combo &&
		   a.max_combo == b.max_combo && a.combo_breaks == b.combo_breaks &&
		   SameBits(a.mean_ms, b.mean_ms) && SameBits(a.sd_ms, b.sd_ms);
}

auto
DescribeEvent(const JudgementEvent& ev) -> std::string
{
	char buf[320];
	std::snprintf(buf,
				  sizeof(buf),
				  "col=%d tier=%d release=%d miss=%d drop=%d overhold=%d "
				  "mine=%d offset=%.9f acc=%.12f combo=%d max=%d breaks=%d "
				  "drops=%d",
				  ev.col,
				  ev.tier,
				  ev.is_release ? 1 : 0,
				  ev.is_miss ? 1 : 0,
				  ev.is_hold_drop ? 1 : 0,
				  ev.is_overhold ? 1 : 0,
				  ev.is_mine_hit ? 1 : 0,
				  ev.offset_ms,
				  ev.accuracy,
				  ev.combo,
				  ev.max_combo,
				  ev.combo_breaks,
				  ev.hold_drops);
	return std::string(buf);
}

auto
DescribeRun(const char* name, const Run& run) -> std::string
{
	std::string s;
	for (size_t i = 0; i < run.events.size(); ++i) {
		char head[96];
		std::snprintf(
		  head, sizeof(head), "  %s[%zu] at %.9f: ", name, i, run.stamps[i]);
		s += head;
		s += DescribeEvent(run.events[i]);
		s += "\n";
	}
	return s;
}

auto
DescribeScore(const char* name, const EvaluationResult& r) -> std::string
{
	char buf[320];
	std::snprintf(buf,
				  sizeof(buf),
				  "  %s: valid=%d acc=%.12f counts=[%d,%d,%d,%d,%d,%d] "
				  "releases=[%d,%d,%d,%d,%d,%d] drops=%d overholds=%d mines=%d "
				  "combo=%d max=%d breaks=%d\n",
				  name,
				  r.valid ? 1 : 0,
				  r.accuracy,
				  r.counts[0],
				  r.counts[1],
				  r.counts[2],
				  r.counts[3],
				  r.counts[4],
				  r.counts[5],
				  r.release_counts[0],
				  r.release_counts[1],
				  r.release_counts[2],
				  r.release_counts[3],
				  r.release_counts[4],
				  r.release_counts[5],
				  r.hold_drops,
				  r.overholds,
				  r.mines_hit,
				  r.combo,
				  r.max_combo,
				  r.combo_breaks);
	return std::string(buf);
}

// ---- Points ledger and totals ----------------------------------------------

auto
CountSum(const std::array<int32_t, 6>& c) -> int64_t
{
	int64_t s = 0;
	for (int32_t v : c)
		s += v;
	return s;
}

struct Ledger
{
	// Points each event added.
	std::vector<double> value;
	// The first rule an event broke; empty when every event kept the rules.
	std::string error;
};

// Rebuilds the points each event added from the accuracy it reports, taking
// the maximum as 2 per counted judgment, and checks every event against the
// rules for its kind. A maximum that grows by anything but 2 per judgment
// shows up as a later tap or head whose rebuilt value is not its curve value.
// With rolls set, a roll may also be dropped or have its head missed the way
// Wife3 drops a hold; without it, those events break the rules.
auto
Account(const std::vector<JudgementEvent>& evs, double ts, bool rolls) -> Ledger
{
	Ledger led;
	std::array<int32_t, 6> prev{};
	double prev_points = 0.0;
	int32_t prev_drops = 0;
	int32_t prev_combo = 0;
	int32_t prev_max = 0;
	int32_t prev_breaks = 0;
	const double window = WindowMs(ts);
	for (size_t i = 0; i < evs.size(); ++i) {
		const JudgementEvent& ev = evs[i];
		const auto fail = [&](const char* rule, double got, double want) {
			char buf[400];
			std::snprintf(
			  buf,
			  sizeof(buf),
			  "event %zu (col %d, tier %d, release %d, offset %.9f): "
			  "%s (got %.12f, want %.12f)",
			  i,
			  ev.col,
			  ev.tier,
			  ev.is_release ? 1 : 0,
			  ev.offset_ms,
			  rule,
			  got,
			  want);
			led.error = buf;
		};
		if (ev.tier < 0 || ev.tier > 5 || ev.label.empty() ||
			ev.grade.empty() || !std::isfinite(ev.offset_ms) ||
			!std::isfinite(ev.accuracy) || !std::isfinite(ev.mean_ms) ||
			!std::isfinite(ev.sd_ms) || ev.sd_ms < 0.0) {
			fail("malformed event", ev.accuracy, 0.0);
			return led;
		}
		if (ev.accuracy > 100.0 + 1e-9) {
			fail("points above the maximum", ev.accuracy, 100.0);
			return led;
		}
		if (ev.hold_drops != prev_drops + (ev.is_hold_drop ? 1 : 0)) {
			fail("hold drops not counted once per drop",
				 ev.hold_drops,
				 prev_drops + (ev.is_hold_drop ? 1 : 0));
			return led;
		}
		const int64_t total = CountSum(ev.counts);
		const int64_t prev_total = CountSum(prev);
		const double max_points = kWifeMaxPoints * static_cast<double>(total);
		if (ev.is_mine_hit) {
			if (ev.is_release || total != prev_total ||
				ev.combo != prev_combo || ev.combo_breaks != prev_breaks ||
				ev.max_combo != prev_max) {
				fail("a mine changed a count or the combo",
					 static_cast<double>(total),
					 static_cast<double>(prev_total));
				return led;
			}
			const double before = prev_points;
			prev_points += kMineWeight;
			if (total > 0) {
				const double points = ev.accuracy / 100.0 * max_points;
				if (std::abs(points - prev_points) > kPointsTol) {
					fail("mine value", points - before, kMineWeight);
					return led;
				}
				prev_points = points;
			}
			led.value.push_back(kMineWeight);
			continue;
		}
		if (total == prev_total) {
			if (!rolls || !ev.is_release || !ev.is_hold_drop || ev.is_miss ||
				ev.is_overhold || ev.tier != 5 || ev.combo != prev_combo ||
				ev.combo_breaks != prev_breaks || ev.max_combo != prev_max) {
				fail("an event without a count that is not a roll's drop",
					 static_cast<double>(total),
					 static_cast<double>(prev_total + 1));
				return led;
			}
			const double before = prev_points;
			prev_points += kWife3HoldDropWeight;
			if (total > 0) {
				const double points = ev.accuracy / 100.0 * max_points;
				if (std::abs(points - prev_points) > kPointsTol) {
					fail(
					  "roll drop value", points - before, kWife3HoldDropWeight);
					return led;
				}
				prev_points = points;
			}
			led.value.push_back(kWife3HoldDropWeight);
			prev_drops = ev.hold_drops;
			continue;
		}
		const size_t tier = static_cast<size_t>(ev.tier);
		if (total != prev_total + 1 || ev.counts[tier] != prev[tier] + 1) {
			fail("not exactly one count, at the event's tier",
				 static_cast<double>(total),
				 static_cast<double>(prev_total + 1));
			return led;
		}
		if (ev.is_miss != (ev.tier == 5)) {
			fail(
			  "miss flag disagrees with the tier", ev.is_miss ? 1.0 : 0.0, 0.0);
			return led;
		}
		const double points = ev.accuracy / 100.0 * max_points;
		const double value = points - prev_points;
		if (!ev.is_release && ev.is_hold_drop) {
			// A roll's missed head pays the miss and the drop at once.
			const double want = kWifeMissWeight + kWife3HoldDropWeight;
			if (!rolls || ev.tier != 5 || ev.is_overhold ||
				std::abs(value - want) > kPointsTol) {
				fail("a head marked as a drop that is not a roll's missed head",
					 value,
					 want);
				return led;
			}
		} else if (!ev.is_release) {
			if (ev.is_overhold) {
				fail("a head or tap marked as an overhold", value, 0.0);
				return led;
			}
			if (ev.tier < 5 && ev.tier != TapTier(ev.offset_ms, ts)) {
				fail("tap tier disagrees with its offset",
					 ev.tier,
					 TapTier(ev.offset_ms, ts));
				return led;
			}
			const double want = TapValue(ev.tier, ev.offset_ms, ts);
			if (std::abs(value - want) > kPointsTol) {
				fail("tap or head value is not its curve value", value, want);
				return led;
			}
		} else {
			if (value < kWifeMissWeight - kPointsTol ||
				value > kWifeMaxPoints + kPointsTol) {
				fail("release value outside [-5.5, 2]", value, 0.0);
				return led;
			}
			if (ev.tier == 5) {
				if (std::abs(value - kWifeMissWeight) > kPointsTol) {
					fail("missed release is not exactly the miss weight",
						 value,
						 kWifeMissWeight);
					return led;
				}
				if (ev.is_hold_drop == ev.is_overhold) {
					fail("missed release is not exactly one of a drop and an "
						 "overhold",
						 ev.is_hold_drop ? 1.0 : 0.0,
						 ev.is_overhold ? 1.0 : 0.0);
					return led;
				}
			} else {
				if (ev.is_hold_drop || ev.is_overhold) {
					fail("timed release marked as a drop or an overhold",
						 value,
						 0.0);
					return led;
				}
				if (ev.offset_ms < -window - kEpsMs ||
					ev.offset_ms > window + kEpsMs) {
					fail(
					  "timed release outside the window", ev.offset_ms, window);
					return led;
				}
				const ReleaseValue clean =
				  TimedRelease(ev.offset_ms, ts, false);
				const ReleaseValue capped =
				  TimedRelease(ev.offset_ms, ts, true);
				const bool as_clean =
				  ev.tier == clean.tier &&
				  std::abs(value - clean.points) <= kPointsTol;
				const bool as_capped =
				  ev.tier == capped.tier &&
				  std::abs(value - capped.points) <= kPointsTol;
				if (!as_clean && !as_capped) {
					fail("timed release is neither its curve value nor the "
						 "capped value",
						 value,
						 clean.points);
					return led;
				}
			}
		}
		if (ev.tier <= 2) {
			if (ev.combo != prev_combo + 1 || ev.combo_breaks != prev_breaks) {
				fail("a judgment that keeps the combo did not extend it",
					 ev.combo,
					 prev_combo + 1);
				return led;
			}
		} else if (ev.combo != 0 || ev.combo_breaks != prev_breaks + 1) {
			fail("a judgment that breaks the combo did not break it once",
				 ev.combo_breaks,
				 prev_breaks + 1);
			return led;
		}
		if (ev.max_combo != std::max(prev_max, ev.combo)) {
			fail("max combo", ev.max_combo, std::max(prev_max, ev.combo));
			return led;
		}
		led.value.push_back(value);
		prev = ev.counts;
		prev_points = points;
		prev_drops = ev.hold_drops;
		prev_combo = ev.combo;
		prev_max = ev.max_combo;
		prev_breaks = ev.combo_breaks;
	}
	return led;
}

struct ChartCount
{
	int32_t taps = 0;
	int32_t holds = 0;
	// Holds flagged as rolls, which Wife3Ln scores as Wife3 scores a hold: a
	// head judgment and no release judgment.
	int32_t rolls = 0;
	std::array<int32_t, kMaxColumns> timed_in_col{};
};

// Reads the notes the way the session's constructor does, so the expected
// totals follow the same reading of a malformed note.
auto
CountChart(const std::vector<ChartNote>& notes) -> ChartCount
{
	ChartCount c;
	for (const auto& n : notes) {
		if (n.col < 0 || n.col >= kMaxColumns || !ValidTime(n.head_sec) ||
			n.is_mine)
			continue;
		if (n.is_hold && ValidTime(n.tail_sec) && n.tail_sec > n.head_sec) {
			++c.holds;
			if (n.is_roll)
				++c.rolls;
			else
				++c.timed_in_col[static_cast<size_t>(n.col)];
		} else {
			++c.taps;
		}
	}
	return c;
}

// A roll's drop: flagged as a release, but neither counted nor a miss.
auto
IsRollDrop(const JudgementEvent& ev) -> bool
{
	return ev.is_release && ev.tier == 5 && !ev.is_miss;
}

// Every timed hold ends with exactly one release judgment, every hold has at
// most one of a drop and an overhold, and the totals add up to one judgment
// per tap and roll and two per timed hold. Returns false and explains when a
// total is off.
auto
CheckTotals(const std::vector<JudgementEvent>& evs,
			const EvaluationResult& r,
			const ChartCount& chart,
			std::string& why) -> bool
{
	std::array<int32_t, kMaxColumns> releases_in_col{};
	int32_t drops = 0;
	int32_t overholds = 0;
	int32_t mines = 0;
	int32_t missed_releases = 0;
	for (const auto& ev : evs) {
		if (ev.is_release && !IsRollDrop(ev)) {
			if (ev.col >= 0 && ev.col < kMaxColumns)
				++releases_in_col[static_cast<size_t>(ev.col)];
			if (ev.tier == 5)
				++missed_releases;
		}
		if (ev.is_hold_drop)
			++drops;
		if (ev.is_overhold)
			++overholds;
		if (ev.is_mine_hit)
			++mines;
	}
	char buf[320];
	for (size_t col = 0; col < releases_in_col.size(); ++col) {
		if (releases_in_col[col] != chart.timed_in_col[col]) {
			std::snprintf(buf,
						  sizeof(buf),
						  "column %zu: %d release judgments for %d timed holds",
						  col,
						  releases_in_col[col],
						  chart.timed_in_col[col]);
			why = buf;
			return false;
		}
	}
	const int64_t timed = static_cast<int64_t>(chart.holds) - chart.rolls;
	const int64_t counted = CountSum(r.counts);
	const int64_t released = CountSum(r.release_counts);
	const int64_t want_counted =
	  static_cast<int64_t>(chart.taps) + chart.rolls + 2 * timed;
	std::snprintf(buf,
				  sizeof(buf),
				  "counts %lld for %lld judgments, release counts %lld for "
				  "%lld timed holds, drops %d (events %d), overholds %d "
				  "(events %d), mines %d (events %d), release misses %d "
				  "(events %d)",
				  static_cast<long long>(counted),
				  static_cast<long long>(want_counted),
				  static_cast<long long>(released),
				  static_cast<long long>(timed),
				  r.hold_drops,
				  drops,
				  r.overholds,
				  overholds,
				  r.mines_hit,
				  mines,
				  r.release_counts[5],
				  missed_releases);
	why = buf;
	if (counted != want_counted || released != timed ||
		r.hold_drops + r.overholds > chart.holds ||
		r.release_counts[5] != missed_releases || r.hold_drops != drops ||
		r.overholds != overholds || r.mines_hit != mines)
		return false;
	if (!evs.empty() && r.counts != evs.back().counts) {
		why = "final counts differ from the last event's counts";
		return false;
	}
	if (!std::isfinite(r.accuracy) || r.accuracy > 100.0 + 1e-9 ||
		!std::isfinite(r.mean_ms) || !std::isfinite(r.sd_ms) ||
		r.valid != (counted > 0)) {
		why = "final accuracy, statistics or validity out of range";
		return false;
	}
	why.clear();
	return true;
}

// ---- Shrinking -------------------------------------------------------------

// Returns true when the case breaks a rule, and explains which one when the
// string is given.
using CaseCheck = std::function<bool(const Case&, std::string*)>;

template<typename T>
void
ShrinkList(Case& c,
		   std::vector<T> Case::* field,
		   const CaseCheck& fails,
		   bool& changed)
{
	for (size_t i = 0; i < (c.*field).size();) {
		Case cand = c;
		(cand.*field)
		  .erase((cand.*field).begin() + static_cast<std::ptrdiff_t>(i));
		if (fails(cand, nullptr)) {
			c = std::move(cand);
			changed = true;
		} else {
			++i;
		}
	}
}

auto
Shrink(Case c, const CaseCheck& fails) -> Case
{
	for (int pass = 0; pass < 6; ++pass) {
		bool changed = false;
		ShrinkList(c, &Case::ticks, fails, changed);
		ShrinkList(c, &Case::inputs, fails, changed);
		ShrinkList(c, &Case::notes, fails, changed);
		if (!changed)
			break;
	}
	return c;
}

// Shrinks a failing case to the fewest notes, inputs and ticks that still
// fail, prints it with the reason, and records the failure.
void
ReportCase(const char* tag, const Case& found, const CaseCheck& fails, int line)
{
	const Case c = Shrink(found, fails);
	std::string why;
	fails(c, &why);
	if (g_failures < kMaxFailuresPrinted) {
		const auto id = FamilyToString(c.spec.family);
		std::fprintf(stderr,
					 "[SHRUNK COUNTEREXAMPLE: %s] family=%.*s judge=%d "
					 "rate=%.17g notes=%zu inputs=%zu ticks=%zu\n",
					 tag,
					 static_cast<int>(id.size()),
					 id.data(),
					 c.spec.judge,
					 c.rate,
					 c.notes.size(),
					 c.inputs.size(),
					 c.ticks.size());
		for (const auto& n : c.notes) {
			std::fprintf(stderr,
						 "  note{col=%d, head=%.17g, tail=%.17g, hold=%d, "
						 "mine=%d, roll=%d}\n",
						 n.col,
						 n.head_sec,
						 n.tail_sec,
						 n.is_hold ? 1 : 0,
						 n.is_mine ? 1 : 0,
						 n.is_roll ? 1 : 0);
		}
		for (const auto& in : c.inputs) {
			std::fprintf(stderr,
						 "  input{col=%d, t=%.17g, press=%d}\n",
						 in.col,
						 in.time_sec,
						 in.is_press ? 1 : 0);
		}
		for (double t : c.ticks) {
			std::fprintf(stderr, "  tick{t=%.17g}\n", t);
		}
		std::fprintf(stderr, "%s\n", why.c_str());
		std::fflush(stderr);
	}
	RecordFailure(tag, line);
}

// ---- A model of one key ----------------------------------------------------

struct Expected
{
	bool is_release = false;
	int tier = 5;
	double points = 0.0;
	bool drop = false;
	bool overhold = false;
	double time = 0.0;
};

// How the model's release judgments came about, to show which rules a search
// reached.
struct Coverage
{
	int64_t at_once = 0;
	int64_t wait_ran_out = 0;
	int64_t cut_by_head = 0;
	int64_t rescued = 0;
	int64_t overheld = 0;
	int64_t before_window = 0;
	int64_t head_missed = 0;
};

void
AddCoverage(Coverage& into, const Coverage& from)
{
	into.at_once += from.at_once;
	into.wait_ran_out += from.wait_ran_out;
	into.cut_by_head += from.cut_by_head;
	into.rescued += from.rescued;
	into.overheld += from.overheld;
	into.before_window += from.before_window;
	into.head_missed += from.head_missed;
}

// One key played by the rules of the family as the specification states them:
// a press hits the nearest unjudged head inside its window, a release before
// the second-chance edge waits for a press until its deadline, a press that
// finds a head judges a waiting release first, and every hold ends with one
// release judgment. It copies the engine's slack and due-time rounding, so it
// disagrees with the engine only on a rule.
class KeyModel
{
  public:
	KeyModel(const std::vector<ChartNote>& notes, double rate, int judge)
	  : rate_(rate)
	  , ts_(Wife3TimingScale(judge))
	  , edge_ms_(EdgeMs(ts_))
	  , window_ms_(WindowMs(ts_))
	  , hit_sec_(SongSpan(MaxHitMs(ts_), rate))
	  , window_sec_(SongSpan(WindowMs(ts_), rate))
	  , grace_sec_(GraceSec(rate))
	{
		for (const auto& n : notes) {
			notes_.push_back(Note{ n.head_sec,
								   n.is_hold ? n.tail_sec : n.head_sec,
								   n.is_hold,
								   false });
		}
		std::stable_sort(
		  notes_.begin(), notes_.end(), [](const Note& a, const Note& b) {
			  return a.head < b.head;
		  });
	}

	void Input(double t, bool press)
	{
		Fire(t, false);
		if (press) {
			const int64_t idx = Nearest(t);
			if (idx >= 0) {
				if (state_ == State::Waiting) {
					++cov_.cut_by_head;
					Judge(wait_ms_, false, t);
				} else if (state_ == State::Holding) {
					Judge(window_ms_, true, t);
				}
				Note& n = notes_[static_cast<size_t>(idx)];
				n.judged = true;
				const double off = (t - n.head) * 1000.0 / rate_;
				const int tier = TapTier(off, ts_);
				Push(false, tier, TapValue(tier, off, ts_), false, false, t);
				if (n.hold) {
					state_ = State::Holding;
					active_ = static_cast<size_t>(idx);
					broken_ = false;
				}
			} else if (state_ == State::Waiting && t <= deadline_ + kEpsSec) {
				state_ = State::Holding;
				broken_ = true;
			}
			return;
		}
		if (state_ != State::Holding)
			return;
		const double tail = notes_[active_].tail;
		const double rel = RelMs(t, tail, rate_);
		if (rel >= -edge_ms_ - kEpsMs) {
			++cov_.at_once;
			Judge(rel, rel > window_ms_ + kEpsMs, t);
		} else {
			state_ = State::Waiting;
			wait_ms_ = rel;
			deadline_ = std::min(t + grace_sec_, tail);
		}
	}

	void Finish() { Fire(kInf, true); }

	auto Out() const -> const std::vector<Expected>& { return out_; }

	auto Cov() const -> const Coverage& { return cov_; }

  private:
	enum class State
	{
		None,
		Holding,
		Waiting
	};

	struct Note
	{
		double head = 0.0;
		double tail = 0.0;
		bool hold = false;
		bool judged = false;
	};

	auto Nearest(double t) const -> int64_t
	{
		const double min_head = t - hit_sec_ - kEpsSec;
		const double max_head = t + hit_sec_ + kEpsSec;
		int64_t best = -1;
		double best_abs = kInf;
		for (size_t i = 0; i < notes_.size(); ++i) {
			const Note& n = notes_[i];
			if (n.head > max_head)
				break;
			if (n.judged || n.head < min_head)
				continue;
			const double d = std::abs(t - n.head);
			if (d < best_abs) {
				best_abs = d;
				best = static_cast<int64_t>(i);
			}
		}
		return best;
	}

	// Judges, in time order, everything that falls due by limit: a waiting
	// release at its deadline, a held key at the end of the release window,
	// and the first unjudged head at the end of its hit window. A hold's due
	// time goes before a head's at the same instant.
	void Fire(double limit, bool finish)
	{
		for (;;) {
			int kind = 0;
			double best = kInf;
			double due = 0.0;
			if (state_ != State::None) {
				const double d = (state_ == State::Waiting)
								   ? deadline_
								   : notes_[active_].tail + window_sec_;
				const double th = std::nextafter(d + kEpsSec, kInf);
				if (finish || th <= limit) {
					kind = 1;
					best = th;
					due = d;
				}
			}
			size_t first = 0;
			while (first < notes_.size() && notes_[first].judged)
				++first;
			if (first < notes_.size()) {
				const double d = notes_[first].head + hit_sec_;
				const double th = std::nextafter(d + kEpsSec, kInf);
				if ((finish || th <= limit) && th < best) {
					kind = 2;
					best = th;
					due = d;
				}
			}
			if (kind == 0)
				return;
			if (kind == 1) {
				if (state_ == State::Waiting) {
					++cov_.wait_ran_out;
					Judge(wait_ms_, false, due);
				} else {
					Judge(window_ms_, true, due);
				}
			} else {
				Note& n = notes_[first];
				n.judged = true;
				Push(false, 5, kWifeMissWeight, false, false, due);
				if (n.hold) {
					++cov_.head_missed;
					Push(true, 5, kWifeMissWeight, true, false, due);
				}
			}
		}
	}

	void Judge(double rel_ms, bool overheld, double time)
	{
		if (broken_ && !overheld)
			++cov_.rescued;
		if (overheld) {
			++cov_.overheld;
			Push(true, 5, kWifeMissWeight, false, true, time);
		} else if (rel_ms < -window_ms_ - kEpsMs) {
			++cov_.before_window;
			Push(true, 5, kWifeMissWeight, true, false, time);
		} else {
			const ReleaseValue v = TimedRelease(rel_ms, ts_, broken_);
			Push(true, v.tier, v.points, false, false, time);
		}
		state_ = State::None;
		broken_ = false;
	}

	void Push(bool is_release,
			  int tier,
			  double points,
			  bool drop,
			  bool overhold,
			  double time)
	{
		out_.push_back(
		  Expected{ is_release, tier, points, drop, overhold, time });
	}

	double rate_;
	double ts_;
	double edge_ms_;
	double window_ms_;
	double hit_sec_;
	double window_sec_;
	double grace_sec_;
	std::vector<Note> notes_;
	State state_ = State::None;
	size_t active_ = 0;
	bool broken_ = false;
	double wait_ms_ = 0.0;
	double deadline_ = 0.0;
	std::vector<Expected> out_;
	Coverage cov_;
};

// One hold, sometimes followed 10 to 300 ms after its end by a tap on the same
// key, played with an early or late head, up to three slips with presses at
// various points of the wait (never exactly on its deadline, which the
// specification leaves open), a release anywhere around the end or none, and a
// session that may stop part way.
void
GenerateKeyCase(SplitMix64& rng, Case& c)
{
	c.notes.clear();
	c.inputs.clear();
	c.ticks.clear();
	const double rate = c.rate;
	const double g = GraceSec(rate);
	const double head = 1.0;
	const double len_ms = rng.NextBool(0.3) ? rng.NextDouble(20.0, 150.0)
											: rng.NextDouble(150.0, 2000.0);
	const double tail = SongAt(head, len_ms, rate);
	c.notes.push_back(ChartNote{ 0, head, tail, true, false, false });
	const bool has_tap = rng.NextBool(0.5);
	const double tap = SongAt(tail, rng.NextDouble(10.0, 300.0), rate);
	if (has_tap)
		c.notes.push_back(ChartNote{ 0, tap, tap, false, false, false });
	double last = head;
	const auto add = [&](double t, bool press) {
		c.inputs.push_back(InputSample{ 0, t, press });
		last = t;
	};
	if (!rng.NextBool(0.92)) {
		if (rng.NextBool(0.5)) {
			const double t = SongAt(head, rng.NextDouble(185.0, 600.0), rate);
			add(t, true);
			add(SongAt(t, 40.0, rate), false);
		}
	} else {
		add(SongAt(head, rng.NextDouble(-170.0, 170.0), rate), true);
		const int slips = rng.NextInt(0, 3);
		for (int s = 0; s < slips; ++s) {
			const double let_go =
			  SongAt(last, rng.NextDouble(2.0, 700.0), rate);
			if (let_go > SongAt(tail, 300.0, rate))
				break;
			add(let_go, false);
			const int pick = rng.NextInt(0, 5);
			double again = let_go;
			if (pick == 1)
				again = SongAt(let_go, 1.0, rate);
			else if (pick == 2)
				again = SongAt(let_go + g, -0.2, rate);
			else if (pick == 3)
				again = SongAt(let_go + g, 0.2, rate);
			else if (pick >= 4)
				again = SongAt(let_go, rng.NextDouble(0.0, 450.0), rate);
			add(again, true);
		}
		if (rng.NextBool(0.88)) {
			add(std::max(SongAt(last, 0.5, rate),
						 SongAt(tail, rng.NextDouble(-350.0, 350.0), rate)),
				false);
			if (has_tap) {
				const double t =
				  std::max(SongAt(last, 0.5, rate),
						   SongAt(tap, rng.NextDouble(-170.0, 170.0), rate));
				add(t, true);
				add(SongAt(t, 30.0, rate), false);
			}
		}
	}
	if (!c.inputs.empty() && rng.NextBool(0.15)) {
		const double cutoff = rng.NextDouble(head, SongAt(tail, 500.0, rate));
		c.inputs.erase(std::remove_if(c.inputs.begin(),
									  c.inputs.end(),
									  [cutoff](const InputSample& s) {
										  return s.time_sec > cutoff;
									  }),
					   c.inputs.end());
	}
}

// Two to four notes on one key, mostly holds of 20 ms to 1.5 s with 10 to
// 300 ms from a hold's end to the next head, played like GenerateKeyCase. The
// key is always let go before it is pressed again, so a press while the key is
// down, which the specification does not cover, never occurs.
void
GenerateKeyChain(SplitMix64& rng, Case& c)
{
	c.notes.clear();
	c.inputs.clear();
	c.ticks.clear();
	const double rate = c.rate;
	const double g = GraceSec(rate);
	double head = 1.0;
	double last = 0.0;
	bool down = false;
	const auto add = [&](double t, bool press) {
		c.inputs.push_back(InputSample{ 0, t, press });
		last = t;
		down = press;
	};
	const int count = rng.NextInt(2, 4);
	for (int i = 0; i < count; ++i) {
		const bool is_hold = rng.NextBool(0.75);
		const double len_ms = rng.NextBool(0.3) ? rng.NextDouble(20.0, 150.0)
												: rng.NextDouble(150.0, 1500.0);
		const double tail = is_hold ? SongAt(head, len_ms, rate) : head;
		c.notes.push_back(ChartNote{ 0, head, tail, is_hold, false, false });
		if (rng.NextBool(0.9)) {
			const double t =
			  std::max(SongAt(head, rng.NextDouble(-170.0, 170.0), rate),
					   SongAt(last, 1.0, rate));
			if (down)
				add(SongAt(t, -0.5, rate), false);
			add(t, true);
			if (!is_hold) {
				add(SongAt(t, rng.NextDouble(10.0, 80.0), rate), false);
			} else {
				const int slips = rng.NextInt(0, 3);
				for (int s = 0; s < slips; ++s) {
					const double let_go =
					  SongAt(last, rng.NextDouble(2.0, 700.0), rate);
					if (let_go > SongAt(tail, 300.0, rate))
						break;
					add(let_go, false);
					const int pick = rng.NextInt(0, 5);
					double again = let_go;
					if (pick == 1)
						again = SongAt(let_go, 1.0, rate);
					else if (pick == 2)
						again = SongAt(let_go + g, -0.2, rate);
					else if (pick == 3)
						again = SongAt(let_go + g, 0.2, rate);
					else if (pick >= 4)
						again =
						  SongAt(let_go, rng.NextDouble(0.0, 450.0), rate);
					add(again, true);
				}
				if (rng.NextBool(0.88)) {
					add(std::max(
						  SongAt(last, 0.5, rate),
						  SongAt(tail, rng.NextDouble(-350.0, 350.0), rate)),
						false);
				}
			}
		}
		head = SongAt(tail, rng.NextDouble(10.0, 300.0), rate);
	}
	if (!c.inputs.empty() && rng.NextBool(0.15)) {
		const double cutoff =
		  rng.NextDouble(c.inputs.front().time_sec, c.inputs.back().time_sec);
		c.inputs.erase(std::remove_if(c.inputs.begin(),
									  c.inputs.end(),
									  [cutoff](const InputSample& s) {
										  return s.time_sec > cutoff;
									  }),
					   c.inputs.end());
	}
}

auto
DescribeKey(const std::vector<Expected>& want,
			const Run& run,
			const Ledger& led) -> std::string
{
	std::string s;
	char buf[256];
	for (size_t i = 0; i < want.size(); ++i) {
		const Expected& w = want[i];
		std::snprintf(buf,
					  sizeof(buf),
					  "  want[%zu] %s tier=%d points=%.9f drop=%d overhold=%d "
					  "at=%.9f\n",
					  i,
					  w.is_release ? "release" : "head",
					  w.tier,
					  w.points,
					  w.drop ? 1 : 0,
					  w.overhold ? 1 : 0,
					  w.time);
		s += buf;
	}
	for (size_t i = 0; i < run.events.size(); ++i) {
		const double v = i < led.value.size() ? led.value[i] : kNaN;
		std::snprintf(buf,
					  sizeof(buf),
					  "  got [%zu] points=%.9f at=%.9f ",
					  i,
					  v,
					  run.stamps[i]);
		s += buf;
		s += DescribeEvent(run.events[i]);
		s += "\n";
	}
	return s;
}

// The engine's judgments for one key match the model's one for one: kind,
// tier, points, drop and overhold flags, combo, and the time they come out.
auto
CheckKeyCase(const Case& c, std::string* why) -> bool
{
	const double ts = Wife3TimingScale(c.spec.judge);
	const auto sorted = SortedInputs(c.inputs);
	KeyModel model(c.notes, c.rate, c.spec.judge);
	for (const auto& in : sorted)
		model.Input(in.time_sec, in.is_press);
	model.Finish();
	const std::vector<Expected>& want = model.Out();
	std::vector<double> ticks;
	for (const auto& w : want) {
		ticks.push_back(w.time - kProbeSec);
		ticks.push_back(w.time + kProbeSec);
	}
	std::sort(ticks.begin(), ticks.end());
	const Run run = RunLive(c.notes, sorted, ticks, c.rate, c.spec);
	const Ledger led = Account(run.events, ts, false);
	std::string err;
	if (!led.error.empty()) {
		err = "ledger: " + led.error;
	} else if (run.events.size() != want.size()) {
		err = "the engine made " + std::to_string(run.events.size()) +
			  " judgments where the model makes " + std::to_string(want.size());
	} else {
		int32_t combo = 0;
		int32_t max_combo = 0;
		int32_t breaks = 0;
		double points = 0.0;
		for (size_t i = 0; i < want.size() && err.empty(); ++i) {
			const Expected& w = want[i];
			const JudgementEvent& ev = run.events[i];
			if (w.tier <= 2) {
				++combo;
				max_combo = std::max(max_combo, combo);
			} else {
				combo = 0;
				++breaks;
			}
			points += w.points;
			const std::string at = "judgment " + std::to_string(i) + ": ";
			if (ev.is_release != w.is_release || ev.tier != w.tier ||
				ev.is_hold_drop != w.drop || ev.is_overhold != w.overhold) {
				err = at + "kind, tier or flags differ from the model";
			} else if (std::abs(led.value[i] - w.points) > kPointsTol) {
				err = at + "points differ from the model";
			} else if (ev.combo != combo || ev.max_combo != max_combo ||
					   ev.combo_breaks != breaks) {
				err = at + "combo differs from the model";
			} else if (!(run.stamps[i] >= w.time &&
						 run.stamps[i] <= w.time + kProbeSec + kEpsSec)) {
				err = at + "judged at another time than the model";
			}
		}
		if (err.empty() && !want.empty()) {
			const double max_points =
			  kWifeMaxPoints * static_cast<double>(want.size());
			const double acc = points / max_points * 100.0;
			if (std::abs(run.result.accuracy - acc) > 1e-9)
				err = "final accuracy differs from the model";
		}
	}
	if (err.empty())
		return false;
	if (why != nullptr)
		*why = err + "\n" + DescribeKey(want, run, led);
	return true;
}

void
TestAgainstKeyModel()
{
	constexpr int kRuns = 6000;
	SplitMix64 rng(0x4B45594D4F44454CULL);
	int searched = 0;
	Coverage seen;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("key model"))
			return;
		Case c;
		c.rate = rng.NextBool(0.7)
				   ? kRates[static_cast<size_t>(rng.NextInt(0, 3))]
				   : rng.NextDouble(0.5, 2.2);
		c.spec = RulesetSpec{ Family::Wife3Ln, rng.NextInt(4, 9), 8.0, true };
		if (run % 2 == 0)
			GenerateKeyCase(rng, c);
		else
			GenerateKeyChain(rng, c);
		++searched;
		if (CheckKeyCase(c, nullptr)) {
			ReportCase("one key against the model", c, CheckKeyCase, __LINE__);
			return;
		}
		KeyModel cover(c.notes, c.rate, c.spec.judge);
		for (const auto& in : SortedInputs(c.inputs))
			cover.Input(in.time_sec, in.is_press);
		cover.Finish();
		AddCoverage(seen, cover.Cov());
	}
	std::printf("[wife3_ln] one key against the rule model: %d cases; "
				"releases final at once %lld, after a wait ran out %lld, cut "
				"short by the next head %lld, after a rescue %lld, overheld "
				"%lld, before -W %lld, with the head missed %lld\n",
				searched,
				static_cast<long long>(seen.at_once),
				static_cast<long long>(seen.wait_ran_out),
				static_cast<long long>(seen.cut_by_head),
				static_cast<long long>(seen.rescued),
				static_cast<long long>(seen.overheld),
				static_cast<long long>(seen.before_window),
				static_cast<long long>(seen.head_missed));
}

// ---- The second-chance edge ------------------------------------------------

struct OneRelease
{
	bool ok = false;
	int tier = 5;
	double points = 0.0;
	bool drop = false;
	bool overhold = false;
	double stamp = 0.0;
	std::string error;
};

// Plays one hold, whose head the inputs hit, and returns its release judgment.
// Ticks just before and after each probe time show when a judgment that comes
// from the clock rather than from an input comes out.
auto
PlayHold(const std::vector<ChartNote>& notes,
		 const std::vector<InputSample>& sorted,
		 double rate,
		 int judge,
		 const std::vector<double>& probes) -> OneRelease
{
	OneRelease r;
	const RulesetSpec spec{ Family::Wife3Ln, judge, 8.0, true };
	std::vector<double> ticks;
	for (double p : probes) {
		ticks.push_back(p - kProbeSec);
		ticks.push_back(p + kProbeSec);
	}
	std::sort(ticks.begin(), ticks.end());
	const Run run = RunLive(notes, sorted, ticks, rate, spec);
	const Ledger led = Account(run.events, Wife3TimingScale(judge), false);
	if (!led.error.empty()) {
		r.error = led.error;
		return r;
	}
	int releases = 0;
	for (size_t i = 0; i < run.events.size(); ++i) {
		if (!run.events[i].is_release)
			continue;
		++releases;
		r.tier = run.events[i].tier;
		r.points = led.value[i];
		r.drop = run.events[i].is_hold_drop;
		r.overhold = run.events[i].is_overhold;
		r.stamp = run.stamps[i];
	}
	if (releases != 1 || run.events.size() != 2) {
		r.error = "expected one head and one release judgment, got " +
				  std::to_string(run.events.size()) + " judgments";
		return r;
	}
	r.ok = true;
	return r;
}

void
ReportRelease(const char* where,
			  const char* what,
			  double off_ms,
			  const OneRelease& got,
			  const ReleaseValue& want,
			  bool want_drop,
			  double want_at,
			  int line)
{
	char buf[640];
	std::snprintf(buf,
				  sizeof(buf),
				  "%s: %s, release offset %.6f ms: got tier %d points %.12f "
				  "drop %d overhold %d at %.9f; want tier %d points %.12f "
				  "drop %d at %.9f %s",
				  where,
				  what,
				  off_ms,
				  got.tier,
				  got.points,
				  got.drop ? 1 : 0,
				  got.overhold ? 1 : 0,
				  got.stamp,
				  want.tier,
				  want.points,
				  want_drop ? 1 : 0,
				  want_at,
				  got.error.c_str());
	RecordFailure(buf, line);
}

// For one hold at J4 to J9 and four rates: sweeps the first release across
// both edges, then rescues releases from several points of the wait and ends
// them at every final offset. The unrescued score is the curve until -W and
// the miss weight below it, with no jump larger than the curve's own slope
// allows; a rescued release scores exactly the unrescued score of its final
// offset capped at zero, and never more than zero.
void
TestEdgeSweeps()
{
	static constexpr std::array<int, 6> kJudges = { 4, 5, 6, 7, 8, 9 };
	int searched = 0;
	for (int judge : kJudges) {
		for (double rate : kRates) {
			if (OverBudget("second-chance edge"))
				return;
			const double ts = Wife3TimingScale(judge);
			const double z = EdgeMs(ts);
			const double w = WindowMs(ts);
			const double g = GraceSec(rate);
			const double head = 1.0;
			const double tail = SongAt(head, 1000.0, rate);
			const std::vector<ChartNote> notes = { ChartNote{
			  0, head, tail, true, false, false } };
			const InputSample hit{ 0, head, true };
			char where[64];
			std::snprintf(where, sizeof(where), "J%d rate %.2f", judge, rate);

			// The steepest climb of the scaled curve bounds any honest step
			// between two neighbouring offsets of the sweep.
			double slope = 0.0;
			for (int k = 0; k < 12000; ++k) {
				volatile double inc = 0.05 * static_cast<double>(k);
				const double x = -(w + 30.0) + inc;
				const double a = Wife3Curve(x / kWife3LnReleaseFactor, ts);
				const double b =
				  Wife3Curve((x + 0.05) / kWife3LnReleaseFactor, ts);
				slope = std::max(slope, std::abs(b - a) / 0.05);
			}
			constexpr double kStepMs = 0.25;
			const double max_step = 1.5 * slope * kStepMs + kPointsTol;

			const auto unrescued = [&](double off_ms) {
				const double t = SongAt(tail, off_ms, rate);
				return PlayHold(notes,
								{ hit, InputSample{ 0, t, false } },
								rate,
								judge,
								{ std::min(t + g, tail) });
			};

			// The first release, unrescued, swept across -W and -Z.
			bool have_prev = false;
			double prev = 0.0;
			const int steps =
			  static_cast<int>(std::ceil((w - z + 60.0) / kStepMs));
			for (int k = 0; k <= steps; ++k) {
				volatile double inc = kStepMs * static_cast<double>(k);
				const double off = -(w + 30.0) + inc;
				const double t = SongAt(tail, off, rate);
				const double rel = RelMs(t, tail, rate);
				const OneRelease r = unrescued(off);
				++searched;
				ReleaseValue want;
				bool drop = false;
				double at = t;
				if (rel < -z - kEpsMs) {
					at = std::min(t + g, tail);
					if (rel < -w - kEpsMs)
						drop = true;
					else
						want = TimedRelease(rel, ts, false);
				} else {
					want = TimedRelease(rel, ts, false);
				}
				const bool ok =
				  r.ok && r.tier == want.tier &&
				  std::abs(r.points - want.points) <= kPointsTol &&
				  r.drop == drop && !r.overhold && r.stamp >= at &&
				  r.stamp <= at + kProbeSec + kEpsSec;
				if (!ok) {
					ReportRelease(where,
								  "unrescued sweep",
								  off,
								  r,
								  want,
								  drop,
								  at,
								  __LINE__);
					break;
				}
				if (have_prev && std::abs(r.points - prev) > max_step) {
					char buf[256];
					std::snprintf(buf,
								  sizeof(buf),
								  "%s: unrescued score jumps by %.9f between "
								  "%.4f and %.4f ms (largest honest step %.9f)",
								  where,
								  r.points - prev,
								  off - kStepMs,
								  off,
								  max_step);
					RecordFailure(buf, __LINE__);
					break;
				}
				prev = r.points;
				have_prev = true;
			}

			// Right at -Z the score tends to zero from both sides: final at
			// once at or after the edge, judged at the hold's end before it.
			for (int k = -20; k <= 20; ++k) {
				volatile double nudge = 1e-4 * static_cast<double>(k);
				const double off = -z + nudge;
				const double t = SongAt(tail, off, rate);
				const OneRelease r = unrescued(off);
				++searched;
				const bool at_once = k >= 0;
				const double at = at_once ? t : std::min(t + g, tail);
				const bool ok =
				  r.ok && std::abs(r.points) <= 0.01 &&
				  (at_once ? r.points >= -1e-9 : r.points <= 1e-9) &&
				  r.tier < 5 && !r.drop && !r.overhold && r.stamp >= at &&
				  r.stamp <= at + kProbeSec + kEpsSec;
				if (!ok) {
					ReleaseValue want{ r.tier, 0.0 };
					ReportRelease(where,
								  "at the second-chance edge",
								  off,
								  r,
								  want,
								  false,
								  at,
								  __LINE__);
					break;
				}
			}

			// Right at -W the score steps from the curve's value near the
			// miss weight to exactly the miss weight and one hold drop.
			for (int side = -1; side <= 1; side += 2) {
				const double off = -w + 1e-4 * static_cast<double>(side);
				const double t = SongAt(tail, off, rate);
				const OneRelease r = unrescued(off);
				++searched;
				const ReleaseValue curve =
				  TimedRelease(RelMs(t, tail, rate), ts, false);
				const bool ok =
				  side < 0
					? (r.ok && r.tier == 5 && r.drop &&
					   std::abs(r.points - kWifeMissWeight) <= kPointsTol)
					: (r.ok && r.tier == curve.tier && !r.drop &&
					   std::abs(r.points - curve.points) <= kPointsTol &&
					   std::abs(r.points - kWifeMissWeight) <=
						 1.5 * slope * 1e-4 + kPointsTol);
				if (!ok) {
					ReportRelease(where,
								  "at the window edge",
								  off,
								  r,
								  side < 0 ? ReleaseValue{} : curve,
								  side < 0,
								  std::min(t + g, tail),
								  __LINE__);
				}
			}

			// The unrescued outcome of every final offset the rescues end on.
			std::vector<double> finals;
			for (int k = 0; k <= static_cast<int>((2.0 * w + 60.0) / 7.5);
				 ++k) {
				volatile double inc = 7.5 * static_cast<double>(k);
				finals.push_back(-(w + 30.0) + inc);
			}
			for (double f : { -z - 1e-4,
							  -z,
							  -z + 1e-4,
							  -w - 1e-4,
							  -w + 1e-4,
							  w - 1e-4,
							  w + 1e-4,
							  0.0 }) {
				finals.push_back(f);
			}
			std::sort(finals.begin(), finals.end());
			std::vector<OneRelease> plain;
			plain.reserve(finals.size());
			for (double f : finals) {
				plain.push_back(unrescued(f));
				++searched;
			}

			// Ends a rescued hold at every final offset after the last press
			// and compares it with the unrescued outcome of that offset.
			bool reported = false;
			const auto end_rescued = [&](std::vector<InputSample> base,
										 const char* what) {
				const double last = base.back().time_sec;
				for (size_t i = 0; i < finals.size() && !reported; ++i) {
					const double tf = SongAt(tail, finals[i], rate);
					if (!(tf > last))
						continue;
					std::vector<InputSample> in = base;
					in.push_back(InputSample{ 0, tf, false });
					const OneRelease s = PlayHold(notes, in, rate, judge, {});
					++searched;
					const OneRelease& u = plain[i];
					const double cap =
					  std::min(u.points, kWife3LnBrokenReleaseCap);
					const int tier =
					  u.tier == 5 ? 5
								  : std::max(u.tier, kWife3LnBrokenReleaseTier);
					const bool ok =
					  s.ok && u.ok &&
					  s.points <= kWife3LnBrokenReleaseCap + kPointsTol &&
					  s.points >= cap - kPointsTol &&
					  std::abs(s.points - cap) <= kPointsTol &&
					  s.tier == tier && s.drop == u.drop &&
					  s.overhold == u.overhold;
					if (!ok) {
						ReportRelease(where,
									  what,
									  finals[i],
									  s,
									  ReleaseValue{ tier, cap },
									  u.drop,
									  0.0,
									  __LINE__);
						reported = true;
					}
				}
				if (reported)
					return;
				// Held past the window after the rescue: an overhold.
				const OneRelease s = PlayHold(notes, base, rate, judge, {});
				++searched;
				if (!(s.ok && s.tier == 5 && s.overhold && !s.drop &&
					  std::abs(s.points - kWifeMissWeight) <= kPointsTol)) {
					ReportRelease(where,
								  what,
								  kInf,
								  s,
								  ReleaseValue{},
								  false,
								  0.0,
								  __LINE__);
					reported = true;
				}
			};

			const std::array<double, 8> waits = { -(z + 0.01),	  -(z + 5.0),
												  -(z + w) * 0.5, -(w - 0.5),
												  -(w + 0.5),	  -(w + 40.0),
												  -600.0,		  -950.0 };
			for (double p : waits) {
				if (reported)
					break;
				const double tp = SongAt(tail, p, rate);
				const double deadline = std::min(tp + g, tail);
				volatile double half = (deadline - tp) * 0.5;
				const std::array<double, 4> presses = {
					tp,
					SongAt(tp, 1.0, rate),
					tp + half,
					SongAt(deadline, -0.5, rate)
				};
				for (double tr : presses) {
					if (reported || !(tr >= tp && tr < deadline))
						continue;
					end_rescued({ hit,
								  InputSample{ 0, tp, false },
								  InputSample{ 0, tr, true } },
								"rescued once");
				}
				// A second slip on the rescued hold follows the same rules.
				const double tr = SongAt(tp, 1.0, rate);
				const double tq = SongAt(tr, 10.0, rate);
				if (!reported && RelMs(tq, tail, rate) < -z - 1.0) {
					end_rescued(
					  { hit,
						InputSample{ 0, tp, false },
						InputSample{ 0, tr, true },
						InputSample{ 0, tq, false },
						InputSample{ 0, SongAt(tq, 5.0, rate), true } },
					  "rescued twice");
				}
				// A press one ms after the deadline rescues nothing: the wait
				// is judged at its own offset, and the later keys are strays.
				if (!reported) {
					const double late = SongAt(deadline, 1.0, rate);
					const OneRelease s = PlayHold(
					  notes,
					  { hit,
						InputSample{ 0, tp, false },
						InputSample{ 0, late, true },
						InputSample{
						  0, std::max(SongAt(late, 1.0, rate), tail), false } },
					  rate,
					  judge,
					  {});
					const OneRelease u = unrescued(p);
					searched += 2;
					if (!(s.ok && u.ok && s.tier == u.tier &&
						  s.drop == u.drop &&
						  std::abs(s.points - u.points) <= kPointsTol)) {
						ReportRelease(where,
									  "pressed after the deadline",
									  p,
									  s,
									  ReleaseValue{ u.tier, u.points },
									  u.drop,
									  0.0,
									  __LINE__);
						reported = true;
					}
				}
			}
		}
	}
	std::printf("[wife3_ln] invariant 4 (edges, rescues): %d sessions\n",
				searched);
}

// ---- Generators ------------------------------------------------------------

auto
RandomTicks(SplitMix64& rng, double end, int lo, int hi) -> std::vector<double>
{
	std::vector<double> ticks;
	const int n = rng.NextInt(lo, hi);
	for (int i = 0; i < n; ++i)
		ticks.push_back(rng.NextDouble(0.0, end));
	std::sort(ticks.begin(), ticks.end());
	return ticks;
}

// A song time past every due time of the case.
auto
CaseEnd(const Case& c) -> double
{
	double end = 0.0;
	for (const auto& n : c.notes) {
		if (ValidTime(n.head_sec))
			end = std::max(end, n.head_sec);
		if (ValidTime(n.tail_sec))
			end = std::max(end, n.tail_sec);
	}
	for (const auto& in : c.inputs) {
		if (ValidTime(in.time_sec))
			end = std::max(end, in.time_sec);
	}
	return end + SongSpan(400.0, c.rate);
}

// A chart with no hold the family times: taps, mines and rolls when asked for,
// notes at one instant, and notes flagged as holds or rolls whose tail is
// missing or not after the head. Played with early, late and missing presses,
// rolls let go and pressed again on both sides of the grace, stray presses and
// releases, both edges at one instant, and events before the first note and
// after the last.
void
GenerateTapOnly(SplitMix64& rng, bool with_mines, bool with_rolls, Case& c)
{
	c.notes.clear();
	c.inputs.clear();
	c.ticks.clear();
	const double rate = c.rate;
	const double g = GraceSec(rate);
	const int cols = rng.NextInt(1, 6);
	double first = kInf;
	double last = -kInf;
	for (int col = 0; col < cols; ++col) {
		double t = 0.2 + rng.NextDouble(0.0, 0.5);
		const int count = rng.NextInt(1, 8);
		for (int i = 0; i < count; ++i) {
			ChartNote n{ col, t, t, false, false, false };
			const double kind = rng.NextDouble(0.0, 1.0);
			if (with_mines && kind < 0.2) {
				n.is_mine = true;
			} else if (with_rolls && kind < 0.5) {
				n.is_hold = true;
				n.is_roll = true;
				n.tail_sec = SongAt(t, rng.NextDouble(50.0, 1200.0), rate);
			} else if (kind < 0.55) {
				n.is_hold = true;
			} else if (kind < 0.6) {
				n.is_hold = true;
				n.tail_sec = t - 0.1;
			} else if (kind < 0.65) {
				n.is_hold = true;
				n.tail_sec = kNaN;
			}
			if (!n.is_roll)
				n.is_roll = rng.NextBool(0.1);
			c.notes.push_back(n);
			first = std::min(first, t);
			last =
			  std::max(last, (n.is_hold && n.tail_sec > t) ? n.tail_sec : t);
			if ((!n.is_mine || rng.NextBool(0.3)) && rng.NextBool(0.85)) {
				double tp = SongAt(t, rng.NextDouble(-250.0, 250.0), rate);
				c.inputs.push_back(InputSample{ col, tp, true });
				if (n.is_hold && n.tail_sec > t) {
					const int slips = rng.NextInt(0, 3);
					for (int s = 0; s < slips; ++s) {
						const double let_go =
						  SongAt(tp, rng.NextDouble(5.0, 400.0), rate);
						if (let_go >= n.tail_sec)
							break;
						c.inputs.push_back(InputSample{ col, let_go, false });
						tp =
						  rng.NextBool(0.2)
							? let_go + g
							: SongAt(let_go, rng.NextDouble(0.0, 400.0), rate);
						c.inputs.push_back(InputSample{ col, tp, true });
					}
					if (rng.NextBool(0.85)) {
						c.inputs.push_back(InputSample{
						  col,
						  std::max(SongAt(tp, 1.0, rate),
								   SongAt(n.tail_sec,
										  rng.NextDouble(-300.0, 300.0),
										  rate)),
						  false });
					}
				} else if (rng.NextBool(0.9)) {
					c.inputs.push_back(
					  InputSample{ col,
								   SongAt(tp, rng.NextDouble(0.0, 120.0), rate),
								   false });
				}
			}
			if (n.is_hold && n.tail_sec > t)
				t = n.tail_sec;
			if (!rng.NextBool(0.08))
				t = SongAt(t, rng.NextDouble(30.0, 600.0), rate);
		}
	}
	const int strays = rng.NextInt(0, 8);
	for (int i = 0; i < strays; ++i) {
		c.inputs.push_back(InputSample{ rng.NextInt(-1, cols + 1),
										rng.NextDouble(first - 1.0, last + 1.5),
										rng.NextBool() });
	}
	const size_t n_inputs = c.inputs.size();
	for (size_t i = 0; i < n_inputs; ++i) {
		if (rng.NextBool(0.06)) {
			const InputSample s = c.inputs[i];
			c.inputs.push_back(InputSample{ s.col, s.time_sec, !s.is_press });
		}
	}
}

// Holds of 20 ms to max_hold_ms with 10 to 300 ms from a hold's end to the
// key's next head, taps and a few mines; heads hit early, late or not at all,
// slips with presses on both sides of the grace and exactly at its end, late
// and missing releases, and a session that may stop part way. Spans are drawn
// in real ms and scaled by the rate.
void
GenerateDense(SplitMix64& rng, double max_hold_ms, int max_notes, Case& c)
{
	c.notes.clear();
	c.inputs.clear();
	c.ticks.clear();
	const double rate = c.rate;
	const double g = GraceSec(rate);
	const int cols = rng.NextInt(1, 4);
	for (int col = 0; col < cols; ++col) {
		double head = SongAt(0.3, rng.NextDouble(0.0, 300.0), rate);
		double last = -kInf;
		bool down = false;
		const auto add = [&](double t, bool press) {
			c.inputs.push_back(InputSample{ col, t, press });
			last = t;
			down = press;
		};
		const int count = rng.NextInt(2, max_notes);
		for (int i = 0; i < count; ++i) {
			const double kind = rng.NextDouble(0.0, 1.0);
			const bool is_mine = kind < 0.08;
			const bool is_hold = !is_mine && kind < 0.78;
			const double len_ms = rng.NextBool(0.3)
									? rng.NextDouble(20.0, 150.0)
									: rng.NextDouble(150.0, max_hold_ms);
			const double tail = is_hold ? SongAt(head, len_ms, rate) : head;
			c.notes.push_back(
			  ChartNote{ col, head, tail, is_hold, is_mine, false });
			if (is_mine) {
				if (!down && rng.NextBool(0.3)) {
					const double t =
					  std::max(SongAt(last, 1.0, rate),
							   SongAt(head, rng.NextDouble(-60.0, 60.0), rate));
					add(t, true);
					add(SongAt(t, 20.0, rate), false);
				}
			} else if (rng.NextBool(0.9)) {
				const double t =
				  std::max(SongAt(head, rng.NextDouble(-200.0, 200.0), rate),
						   SongAt(last, 1.0, rate));
				// A key still down from the previous hold is usually let go
				// just before; otherwise this is a second press.
				if (down && rng.NextBool(0.8))
					add(SongAt(t, -0.5, rate), false);
				add(t, true);
				if (!is_hold) {
					add(SongAt(t, rng.NextDouble(10.0, 80.0), rate), false);
				} else {
					const int slips = rng.NextInt(0, 3);
					for (int s = 0; s < slips; ++s) {
						const double let_go =
						  SongAt(last, rng.NextDouble(2.0, 700.0), rate);
						if (let_go > SongAt(tail, 300.0, rate))
							break;
						add(let_go, false);
						const int pick = rng.NextInt(0, 5);
						double again = let_go;
						if (pick == 1)
							again = SongAt(let_go, 1.0, rate);
						else if (pick == 2)
							again = let_go + g;
						else if (pick == 3)
							again = SongAt(let_go + g, 0.2, rate);
						else if (pick >= 4)
							again =
							  SongAt(let_go, rng.NextDouble(0.0, 450.0), rate);
						add(again, true);
					}
					if (rng.NextBool(0.88)) {
						add(
						  std::max(
							SongAt(last, 0.5, rate),
							SongAt(tail, rng.NextDouble(-350.0, 350.0), rate)),
						  false);
					}
				}
			}
			head = SongAt(tail, rng.NextDouble(10.0, 300.0), rate);
		}
	}
	std::stable_sort(c.inputs.begin(),
					 c.inputs.end(),
					 [](const InputSample& a, const InputSample& b) {
						 return a.time_sec < b.time_sec;
					 });
	if (!c.inputs.empty() && rng.NextBool(0.2)) {
		const double cutoff =
		  rng.NextDouble(c.inputs.front().time_sec, c.inputs.back().time_sec);
		c.inputs.erase(std::remove_if(c.inputs.begin(),
									  c.inputs.end(),
									  [cutoff](const InputSample& s) {
										  return s.time_sec > cutoff;
									  }),
					   c.inputs.end());
	}
}

// ---- Invariant 3: a chart without timed holds scores as under Wife3 --------

auto
CheckTapOnlyCase(const Case& c, std::string* why) -> bool
{
	const RulesetSpec wife{ Family::Wife3, c.spec.judge, 8.0, true };
	const RulesetSpec ln{ Family::Wife3Ln, c.spec.judge, 8.0, true };
	const auto sorted = SortedInputs(c.inputs);
	const Run a = RunLive(c.notes, sorted, c.ticks, c.rate, wife);
	const Run b = RunLive(c.notes, sorted, c.ticks, c.rate, ln);
	const auto ra = EvaluateReplay(c.notes, c.inputs, c.rate, 8.0, wife);
	const auto rb = EvaluateReplay(c.notes, c.inputs, c.rate, 8.0, ln);
	std::string err;
	size_t at = 0;
	const ChartCount chart = CountChart(c.notes);
	if (chart.holds != chart.rolls)
		return false;
	if (!SameEvents(a.events, b.events, at))
		err = "event " + std::to_string(at) + " differs from Wife3";
	else if (!SameScore(a.result, b.result))
		err = "live totals differ from Wife3";
	else if (!SameScore(ra, rb))
		err = "replay totals differ from Wife3";
	if (err.empty())
		return false;
	if (why != nullptr) {
		*why = err + "\n" + DescribeRun("wife3", a) +
			   DescribeRun("wife3_ln", b) + DescribeScore("wife3 replay", ra) +
			   DescribeScore("wife3_ln replay", rb);
	}
	return true;
}

void
TestTapOnlyMatchesWife3()
{
	constexpr int kRuns = 3000;
	static constexpr std::array<double, 6> kTapRates = { 0.7,  0.85, 1.0,
														 1.25, 1.5,	 2.0 };
	SplitMix64 rng(0x5441504F4E4C5933ULL);
	int searched = 0;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("tap-only charts"))
			return;
		Case c;
		c.rate = kTapRates[static_cast<size_t>(run / 6) % kTapRates.size()];
		c.spec = RulesetSpec{ Family::Wife3Ln, 4 + run % 6, 8.0, true };
		GenerateTapOnly(rng, rng.NextBool(), rng.NextBool(), c);
		c.ticks = RandomTicks(rng, CaseEnd(c), 0, 30);
		++searched;
		if (CheckTapOnlyCase(c, nullptr)) {
			ReportCase("tap-only chart", c, CheckTapOnlyCase, __LINE__);
			return;
		}
	}
	std::printf("[wife3_ln] invariant 3 (charts without timed holds, with "
				"mines and rolls, equal Wife3 at J4-J9): %d cases\n",
				searched);
}

// ---- Invariants 1, 2 and 6 on dense same-key holds -------------------------

// One release judgment per timed hold, every judgment inside its bounds, and
// the same judgments and totals from a ticked live session, an unticked one
// and the replay evaluation.
auto
CheckDenseCase(const Case& c, std::string* why) -> bool
{
	const double ts = Wife3TimingScale(c.spec.judge);
	const auto sorted = SortedInputs(c.inputs);
	const Run live = RunLive(c.notes, sorted, c.ticks, c.rate, c.spec);
	const Run plain = RunLive(c.notes, sorted, {}, c.rate, c.spec);
	const auto replay = EvaluateReplay(c.notes, c.inputs, c.rate, 8.0, c.spec);
	const ChartCount chart = CountChart(c.notes);
	const Ledger led = Account(live.events, ts, chart.rolls > 0);
	std::string totals;
	std::string err;
	size_t at = 0;
	if (!led.error.empty())
		err = "ledger: " + led.error;
	else if (!CheckTotals(live.events, live.result, chart, totals))
		err = "totals: " + totals;
	else if (!SameEvents(live.events, plain.events, at))
		err = "event " + std::to_string(at) +
			  " differs between the ticked and the unticked session";
	else if (!SameScore(live.result, replay))
		err = "the live totals differ from the replay evaluation";
	else if (!SameScore(plain.result, replay))
		err = "the unticked totals differ from the replay evaluation";
	if (err.empty())
		return false;
	if (why != nullptr) {
		*why = err + "\n" + DescribeRun("ticked", live) +
			   DescribeRun("unticked", plain) +
			   DescribeScore("ticked", live.result) +
			   DescribeScore("replay", replay);
	}
	return true;
}

void
TestDenseLiveAgainstReplay()
{
	constexpr int kRuns = 3000;
	static constexpr std::array<int, 3> kJudges = { 4, 7, 9 };
	SplitMix64 rng(0x44454E5345484C44ULL);
	int searched = 0;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("dense holds"))
			return;
		Case c;
		c.rate = kRates[static_cast<size_t>(run) % kRates.size()];
		c.spec = RulesetSpec{ Family::Wife3Ln,
							  kJudges[static_cast<size_t>(run / 4) % 3],
							  8.0,
							  true };
		GenerateDense(rng, 2000.0, 6, c);
		c.ticks = RandomTicks(rng, CaseEnd(c), 10, 60);
		++searched;
		if (CheckDenseCase(c, nullptr)) {
			ReportCase("dense holds", c, CheckDenseCase, __LINE__);
			return;
		}
	}
	std::printf("[wife3_ln] invariants 1, 2, 6 (dense holds, live against "
				"replay): %d cases\n",
				searched);
}

// ---- Invariant 5: the step size of the live clock changes nothing ----------

// Every time at which a judgment can fall due: each head's miss time, each
// hold's end and the end of its release window, each input, and each release
// plus the grace; each also just past the engine's firing threshold and one
// rounding step before the time itself.
auto
CriticalTicks(const Case& c) -> std::vector<double>
{
	const double ts = Wife3TimingScale(c.spec.judge);
	const double hit = SongSpan(MaxHitMs(ts), c.rate);
	const double window = SongSpan(WindowMs(ts), c.rate);
	const double g = GraceSec(c.rate);
	std::vector<double> base;
	for (const auto& n : c.notes) {
		base.push_back(n.head_sec + hit);
		base.push_back(n.tail_sec);
		base.push_back(n.tail_sec + window);
	}
	for (const auto& in : c.inputs) {
		base.push_back(in.time_sec);
		if (!in.is_press)
			base.push_back(in.time_sec + g);
	}
	std::vector<double> ticks;
	for (double t : base) {
		if (!ValidTime(t))
			continue;
		ticks.push_back(t);
		ticks.push_back(t + kEpsSec);
		ticks.push_back(std::nextafter(t + kEpsSec, kInf));
		ticks.push_back(std::nextafter(t, -kInf));
	}
	std::sort(ticks.begin(), ticks.end());
	return ticks;
}

auto
CheckSteppingCase(const Case& c, std::string* why) -> bool
{
	const auto sorted = SortedInputs(c.inputs);
	const Run base = RunLive(c.notes, sorted, {}, c.rate, c.spec);
	const double end = CaseEnd(c);
	std::vector<double> ms;
	for (int64_t k = 0; static_cast<double>(k) * 0.001 <= end; ++k)
		ms.push_back(static_cast<double>(k) * 0.001);
	struct Schedule
	{
		const char* name;
		std::vector<double> ticks;
	};
	const std::vector<Schedule> schedules = {
		Schedule{ "one step past every due time", std::vector<double>{ end } },
		Schedule{ "1 ms steps", ms },
		Schedule{ "random slices", c.ticks },
		Schedule{ "due times and their rounding neighbours", CriticalTicks(c) },
	};
	for (const auto& s : schedules) {
		const Run run = RunLive(c.notes, sorted, s.ticks, c.rate, c.spec);
		size_t at = 0;
		if (SameEvents(base.events, run.events, at) &&
			SameScore(base.result, run.result))
			continue;
		if (why != nullptr) {
			*why = std::string(s.name) + ": event " + std::to_string(at) +
				   " differs from the session advanced only by its inputs\n" +
				   DescribeRun("inputs only", base) + DescribeRun(s.name, run);
		}
		return true;
	}
	return false;
}

void
TestSteppingGranularity()
{
	constexpr int kRuns = 600;
	SplitMix64 rng(0x5354455050494E47ULL);
	int searched = 0;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("clock stepping"))
			return;
		Case c;
		c.rate = kRates[static_cast<size_t>(run) % kRates.size()];
		c.spec = RulesetSpec{ Family::Wife3Ln, 4 + (run / 4) % 6, 8.0, true };
		GenerateDense(rng, 800.0, 4, c);
		c.ticks = RandomTicks(rng, CaseEnd(c), 5, 80);
		++searched;
		if (CheckSteppingCase(c, nullptr)) {
			ReportCase("clock stepping", c, CheckSteppingCase, __LINE__);
			return;
		}
	}
	std::printf("[wife3_ln] invariant 5 (clock stepping): %d cases x 4 "
				"schedules\n",
				searched);
}

// ---- Invariant 8: a hold starts fresh after any history --------------------

// Appends key events that play the hold [head, tail] on key 0 one way:
// 0 clean, 1 slip and rescue then a final release, 2 let go before -W and
// never pressed again, 3 let go between -W and -Z and never pressed again,
// 4 held past the window, 5 head never pressed, 6 slip and rescue then held
// past the window, 7 slip and rescue then let go early again, 8 several slips
// and rescues then any release.
void
PlayHistory(SplitMix64& rng,
			int kind,
			double head,
			double tail,
			double rate,
			double z,
			double w,
			std::vector<InputSample>& in)
{
	if (kind == 5)
		return;
	const double g = GraceSec(rate);
	const double len_ms = RelMs(tail, head, rate);
	double last = head;
	const auto add = [&](double t, bool press) {
		in.push_back(InputSample{ 0, t, press });
		last = t;
	};
	add(head, true);
	const auto slip = [&]() {
		const double lo =
		  std::max(-len_ms + 1.0, RelMs(last, tail, rate) + 1.0);
		const double hi = -(z + 1.0);
		if (!(lo < hi))
			return;
		const double let_go = SongAt(tail, rng.NextDouble(lo, hi), rate);
		const double deadline = std::min(let_go + g, tail);
		volatile double span = (deadline - let_go) * rng.NextDouble(0.0, 0.9);
		const double again = let_go + span;
		add(let_go, false);
		add(again, true);
	};
	const auto release_between = [&](double lo_ms, double hi_ms) {
		const double lo = std::max(lo_ms, RelMs(last, tail, rate) + 0.5);
		if (lo < hi_ms)
			add(SongAt(tail, rng.NextDouble(lo, hi_ms), rate), false);
		else
			add(SongAt(last, 0.5, rate), false);
	};
	switch (kind) {
		case 0:
			release_between(-z + 1.0, w - 1.0);
			break;
		case 1:
			slip();
			release_between(-z + 1.0, w - 1.0);
			break;
		case 2:
			release_between(-len_ms + 1.0, -(w + 1.0));
			break;
		case 3:
			release_between(-(w - 1.0), -(z + 1.0));
			break;
		case 4:
			add(SongAt(tail, w + 50.0, rate), false);
			break;
		case 6:
			slip();
			add(SongAt(tail, w + 50.0, rate), false);
			break;
		case 7:
			slip();
			release_between(-(w + 100.0), -(z + 1.0));
			break;
		default: {
			const int n = rng.NextInt(2, 4);
			for (int i = 0; i < n; ++i)
				slip();
			release_between(-(w + 100.0), w + 100.0);
			break;
		}
	}
}

// Two holds on one key: the second one's judgments, and the points they add,
// equal those of the same hold played alone, and a clean release on it scores
// its full curve value.
auto
CheckLeakCase(const Case& c, std::string* why) -> bool
{
	if (c.notes.size() != 2)
		return false;
	const double ts = Wife3TimingScale(c.spec.judge);
	const ChartNote second = c.notes[1];
	const double split = second.head_sec - SongSpan(100.0, c.rate);
	std::vector<InputSample> alone_in;
	for (const auto& in : c.inputs) {
		if (in.time_sec >= split)
			alone_in.push_back(in);
	}
	const Run both =
	  RunLive(c.notes, SortedInputs(c.inputs), {}, c.rate, c.spec);
	const Run alone =
	  RunLive({ second }, SortedInputs(alone_in), {}, c.rate, c.spec);
	const Ledger lb = Account(both.events, ts, false);
	const Ledger la = Account(alone.events, ts, false);
	std::string err;
	if (!lb.error.empty()) {
		err = "ledger with the first hold: " + lb.error;
	} else if (!la.error.empty()) {
		err = "ledger of the second hold alone: " + la.error;
	} else if (both.events.size() != 4 || alone.events.size() != 2) {
		err = "expected two judgments per hold";
	} else {
		for (size_t k = 0; k < 2 && err.empty(); ++k) {
			const JudgementEvent& x = both.events[2 + k];
			const JudgementEvent& y = alone.events[k];
			if (x.is_release != y.is_release || x.tier != y.tier ||
				!SameBits(x.offset_ms, y.offset_ms) ||
				x.is_hold_drop != y.is_hold_drop ||
				x.is_overhold != y.is_overhold ||
				std::abs(lb.value[2 + k] - la.value[k]) > kPointsTol) {
				err = "judgment " + std::to_string(k) +
					  " of the second hold differs from the hold played alone";
			}
		}
		const JudgementEvent& rel = alone.events[1];
		if (err.empty() && alone_in.size() == 2 && rel.tier < 5) {
			const ReleaseValue full = TimedRelease(rel.offset_ms, ts, false);
			if (rel.tier != full.tier ||
				std::abs(la.value[1] - full.points) > kPointsTol)
				err = "a clean release does not score its full curve value";
		}
	}
	if (err.empty())
		return false;
	if (why != nullptr)
		*why =
		  err + "\n" + DescribeRun("both", both) + DescribeRun("alone", alone);
	return true;
}

void
TestNoStateLeak()
{
	constexpr int kRuns = 3000;
	SplitMix64 rng(0x4E4F4C45414B3842ULL);
	static constexpr std::array<int, 3> kSecond = { 0, 1, 3 };
	int searched = 0;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("fresh hold"))
			return;
		Case c;
		c.rate = kRates[static_cast<size_t>(run) % kRates.size()];
		c.spec = RulesetSpec{ Family::Wife3Ln, 4 + (run / 4) % 6, 8.0, true };
		const double ts = Wife3TimingScale(c.spec.judge);
		const double z = EdgeMs(ts);
		const double w = WindowMs(ts);
		const double head_a = 1.0;
		const double tail_a =
		  SongAt(head_a, rng.NextDouble(200.0, 1500.0), c.rate);
		// Far enough apart that the first hold's release window closes before
		// the second head's hit window opens.
		const double head_b =
		  SongAt(tail_a, rng.NextDouble(500.0, 800.0), c.rate);
		const double tail_b =
		  SongAt(head_b, rng.NextDouble(300.0, 1500.0), c.rate);
		c.notes = { ChartNote{ 0, head_a, tail_a, true, false, false },
					ChartNote{ 0, head_b, tail_b, true, false, false } };
		PlayHistory(rng, run % 9, head_a, tail_a, c.rate, z, w, c.inputs);
		PlayHistory(rng,
					kSecond[static_cast<size_t>(rng.NextInt(0, 2))],
					head_b,
					tail_b,
					c.rate,
					z,
					w,
					c.inputs);
		++searched;
		if (CheckLeakCase(c, nullptr)) {
			ReportCase(
			  "fresh hold after any history", c, CheckLeakCase, __LINE__);
			return;
		}
	}
	std::printf("[wife3_ln] invariant 8 (fresh hold after any history): %d "
				"cases\n",
				searched);
}

// ---- Invariant 7: hostile input --------------------------------------------

// Rolls, a note twice, a hold starting inside another, and notes no session
// accepts.
void
MutateChart(SplitMix64& rng, Case& c)
{
	const size_t n = c.notes.size();
	for (size_t i = 0; i < n; ++i) {
		if (c.notes[i].is_hold && rng.NextBool(0.15))
			c.notes[i].is_roll = true;
	}
	if (n > 0 && rng.NextBool(0.1)) {
		const ChartNote dup =
		  c.notes[static_cast<size_t>(rng.NextInt(0, static_cast<int>(n) - 1))];
		c.notes.push_back(dup);
	}
	if (n > 0 && rng.NextBool(0.1)) {
		const ChartNote h =
		  c.notes[static_cast<size_t>(rng.NextInt(0, static_cast<int>(n) - 1))];
		if (h.is_hold && !h.is_mine) {
			c.notes.push_back(ChartNote{ h.col,
										 (h.head_sec + h.tail_sec) * 0.5,
										 h.tail_sec + 0.3,
										 true,
										 false,
										 false });
		}
	}
	if (rng.NextBool(0.05))
		c.notes.push_back(ChartNote{ 0, kNaN, 1.0, true, false, false });
	if (rng.NextBool(0.05))
		c.notes.push_back(ChartNote{ 40, 1.0, 2.0, true, false, false });
}

// Lost presses and releases, the same event twice, both edges at one instant,
// presses exactly at a deadline, releases exactly at -Z, -W, +W and a hold's
// end, strays before the first note, after the last and on missing keys, and
// times no session accepts.
void
AddHostileEvents(SplitMix64& rng, Case& c)
{
	const double rate = c.rate;
	const double ts = Wife3TimingScale(c.spec.judge);
	const double z = EdgeMs(ts);
	const double w = WindowMs(ts);
	const double g = GraceSec(rate);
	int cols = 1;
	double first = kInf;
	double last = -kInf;
	for (const auto& n : c.notes) {
		if (n.col >= 0 && n.col < kMaxColumns)
			cols = std::max(cols, n.col + 1);
		if (ValidTime(n.head_sec)) {
			first = std::min(first, n.head_sec);
			last = std::max(last, n.head_sec);
		}
		if (ValidTime(n.tail_sec))
			last = std::max(last, n.tail_sec);
	}
	if (!std::isfinite(first)) {
		first = 0.0;
		last = 1.0;
	}
	std::vector<InputSample> out;
	for (const auto& s : c.inputs) {
		const double r = rng.NextDouble(0.0, 1.0);
		if (r < 0.12)
			continue;
		out.push_back(s);
		if (r > 0.94)
			out.push_back(s);
		else if (r > 0.90)
			out.push_back(InputSample{ s.col, s.time_sec, !s.is_press });
		if (!s.is_press && rng.NextBool(0.15))
			out.push_back(InputSample{ s.col, s.time_sec + g, true });
	}
	for (const auto& n : c.notes) {
		if (!n.is_hold || n.is_mine || !ValidTime(n.tail_sec) ||
			!rng.NextBool(0.35))
			continue;
		const std::array<double, 5> edges = { -z, -w, w, 0.0, -(z + w) * 0.5 };
		const double t = SongAt(
		  n.tail_sec, edges[static_cast<size_t>(rng.NextInt(0, 4))], rate);
		out.push_back(InputSample{ n.col, t, false });
		if (rng.NextBool(0.5))
			out.push_back(InputSample{ n.col, t + g, true });
	}
	const int strays = rng.NextInt(0, 6);
	for (int i = 0; i < strays; ++i) {
		out.push_back(InputSample{ rng.NextInt(-1, cols + 1),
								   rng.NextDouble(first - 2.0, last + 3.0),
								   rng.NextBool() });
	}
	if (rng.NextBool(0.2)) {
		static constexpr std::array<double, 5> kBad = {
			kNaN, kInf, -kInf, 2e9, -2e9
		};
		out.push_back(InputSample{
		  0, kBad[static_cast<size_t>(rng.NextInt(0, 4))], rng.NextBool() });
	}
	c.inputs = std::move(out);
}

// Moves a case far along the song clock, where a double resolves time far more
// coarsely than the 1e-9 ms slack of the engine's comparisons.
void
ShiftCase(Case& c, double by)
{
	for (auto& n : c.notes) {
		n.head_sec += by;
		n.tail_sec += by;
	}
	for (auto& in : c.inputs)
		in.time_sec += by;
}

// Inputs in the order given, not sorted, with the clock advanced now and then
// to times that may lie behind it: one release judgment per hold and every
// judgment inside its bounds still.
auto
CheckUnsortedCase(const Case& c, std::string* why) -> bool
{
	const double ts = Wife3TimingScale(c.spec.judge);
	LiveSession live(c.notes, c.rate, 8.0, c.spec);
	std::vector<JudgementEvent> evs;
	size_t ti = 0;
	for (size_t i = 0; i < c.inputs.size(); ++i) {
		if (ti < c.ticks.size() && i % 2 == 0)
			live.AdvanceTo(c.ticks[ti++], evs);
		const InputSample& in = c.inputs[i];
		live.OnInput(in.col, in.time_sec, in.is_press, evs);
	}
	for (; ti < c.ticks.size(); ++ti)
		live.AdvanceTo(c.ticks[ti], evs);
	live.Finish(evs);
	const EvaluationResult r = live.Snapshot("input_data", true);
	const ChartCount chart = CountChart(c.notes);
	const Ledger led = Account(evs, ts, chart.rolls > 0);
	std::string totals;
	std::string err;
	if (!led.error.empty())
		err = "ledger: " + led.error;
	else if (!CheckTotals(evs, r, chart, totals))
		err = "totals: " + totals;
	if (err.empty())
		return false;
	if (why != nullptr) {
		Run run;
		run.events = evs;
		run.stamps.assign(evs.size(), kNaN);
		*why = err + "\n" + DescribeRun("unsorted", run) +
			   DescribeScore("unsorted", r);
	}
	return true;
}

void
TestHostileInput()
{
	constexpr int kRuns = 3000;
	SplitMix64 rng(0x484F5354494C4537ULL);
	int searched = 0;
	int unsorted = 0;
	int shifted = 0;
	for (int run = 0; run < kRuns; ++run) {
		if (OverBudget("hostile input"))
			return;
		Case c;
		c.rate = rng.NextBool(0.7)
				   ? kRates[static_cast<size_t>(rng.NextInt(0, 3))]
				   : rng.NextDouble(0.5, 2.5);
		c.spec = RulesetSpec{ Family::Wife3Ln, rng.NextInt(4, 9), 8.0, true };
		GenerateDense(rng, 2000.0, 6, c);
		MutateChart(rng, c);
		AddHostileEvents(rng, c);
		const bool moved = rng.NextBool(0.1);
		if (moved)
			ShiftCase(c, rng.NextDouble(1e5, 1e8));
		shifted += moved ? 1 : 0;
		c.ticks = RandomTicks(rng, CaseEnd(c), 5, 40);
		++searched;
		if (CheckDenseCase(c, nullptr)) {
			ReportCase("hostile input", c, CheckDenseCase, __LINE__);
			return;
		}
		if (run % 4 != 0)
			continue;
		Case u = c;
		for (size_t k = 0; k + 1 < u.inputs.size(); ++k) {
			if (rng.NextBool(0.1))
				std::swap(u.inputs[k], u.inputs[k + 1]);
		}
		u.ticks.clear();
		const int n_ticks = rng.NextInt(3, 20);
		const double end = CaseEnd(c);
		for (int k = 0; k < n_ticks; ++k) {
			const double r = rng.NextDouble(0.0, 1.0);
			u.ticks.push_back(
			  r < 0.01 ? kInf : (r < 0.03 ? kNaN : rng.NextDouble(-1.0, end)));
		}
		++unsorted;
		if (CheckUnsortedCase(u, nullptr)) {
			ReportCase(
			  "hostile input out of order", u, CheckUnsortedCase, __LINE__);
			return;
		}
	}
	std::printf("[wife3_ln] invariant 7 (hostile input): %d cases, %d of them "
				"also out of order, %d far along the clock\n",
				searched,
				unsorted,
				shifted);
}

} // namespace

int
main()
{
	g_suite_start = std::chrono::steady_clock::now();

	TestAgainstKeyModel();
	TestEdgeSweeps();
	TestTapOnlyMatchesWife3();
	TestDenseLiveAgainstReplay();
	TestSteppingGranularity();
	TestNoStateLeak();
	TestHostileInput();

	if (g_failures > 0) {
		std::fprintf(stderr,
					 "CRITIC FAILED: %d invariant violations (%.3fs)\n",
					 g_failures,
					 ElapsedSeconds());
		return EXIT_FAILURE;
	}
	std::printf("CRITIC PASS: all Wife3Ln invariants verified (%.3fs)\n",
				ElapsedSeconds());
	return EXIT_SUCCESS;
}
