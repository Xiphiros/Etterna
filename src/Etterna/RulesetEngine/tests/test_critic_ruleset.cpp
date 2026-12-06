// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
// includes: src/Etterna/RulesetEngine
#include "RulesetEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace RulesetEngine;

constexpr double kMaxSuiteSeconds = 8.0;
constexpr int kMaxFailuresPrinted = 40;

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
BitsEqual(double a, double b) -> bool
{
	if (!std::isfinite(a) || !std::isfinite(b))
		return false;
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

#define EXPECT_TRUE(cond)                                                      \
	do {                                                                       \
		if (!(cond))                                                           \
			RecordFailure(#cond, __LINE__);                                    \
	} while (false)

#define EXPECT_NEAR_VAL(actual, expected, eps)                                 \
	do {                                                                       \
		const double a_ = (actual);                                            \
		const double e_ = (expected);                                          \
		if (!std::isfinite(a_) || std::abs(a_ - e_) > (eps)) {                 \
			char buf_[256];                                                    \
			std::snprintf(buf_,                                                \
						  sizeof(buf_),                                        \
						  "%s ~= %s (actual=%.9f expected=%.9f)",              \
						  #actual,                                             \
						  #expected,                                           \
						  a_,                                                  \
						  e_);                                                 \
			RecordFailure(buf_, __LINE__);                                     \
		}                                                                      \
	} while (false)

constexpr std::array<Family, 6> kAllFamilies = {
	Family::Wife3,	   Family::OsuManiaV1, Family::OsuManiaLazer,
	Family::EtternaSC, Family::Quaver,	   Family::Wife3Ln,
};
constexpr size_t kFamilyCount = kAllFamilies.size();

auto
IsEventWellFormed(const JudgementEvent& ev) -> bool
{
	return ev.tier >= 0 && ev.tier <= 5 && !ev.label.empty() &&
		   !ev.grade.empty() && std::isfinite(ev.offset_ms) &&
		   std::isfinite(ev.accuracy) && std::isfinite(ev.mean_ms) &&
		   std::isfinite(ev.sd_ms) && ev.sd_ms >= 0.0 && ev.hold_drops >= 0;
}

auto
IsResultWellFormed(const EvaluationResult& r) -> bool
{
	for (int i = 0; i < 6; ++i) {
		if (r.counts[static_cast<size_t>(i)] < 0 ||
			r.release_counts[static_cast<size_t>(i)] < 0)
			return false;
	}
	return !r.grade.empty() && !r.metadata.short_label.empty() &&
		   std::isfinite(r.metadata.od) &&
		   std::isfinite(r.metadata.effective_od) &&
		   std::isfinite(r.accuracy) && std::isfinite(r.mean_ms) &&
		   std::isfinite(r.sd_ms) && r.sd_ms >= 0.0 && r.hold_drops >= 0 &&
		   r.overholds >= 0 && r.mines_hit >= 0;
}

auto
RunLiveWithTicks(const std::vector<ChartNote>& notes,
				 const std::vector<InputSample>& sorted_inputs,
				 const std::vector<double>& sorted_ticks,
				 double rate,
				 double chart_od,
				 const RulesetSpec& spec,
				 bool& events_ok) -> EvaluationResult
{
	LiveSession live(notes, rate, chart_od, spec);
	size_t ti = 0;
	events_ok = true;
	for (const auto& in : sorted_inputs) {
		while (ti < sorted_ticks.size() && sorted_ticks[ti] <= in.time_sec) {
			for (const auto& ev : live.AdvanceTo(sorted_ticks[ti])) {
				if (!IsEventWellFormed(ev))
					events_ok = false;
			}
			++ti;
		}
		for (const auto& ev : live.OnInput(in.col, in.time_sec, in.is_press)) {
			if (!IsEventWellFormed(ev))
				events_ok = false;
		}
	}
	while (ti < sorted_ticks.size()) {
		for (const auto& ev : live.AdvanceTo(sorted_ticks[ti])) {
			if (!IsEventWellFormed(ev))
				events_ok = false;
		}
		++ti;
	}
	for (const auto& ev : live.Finish()) {
		if (!IsEventWellFormed(ev))
			events_ok = false;
	}
	return live.Snapshot("input_data", true);
}

auto
ResultsBitIdentical(const EvaluationResult& a, const EvaluationResult& b)
  -> bool
{
	return IsResultWellFormed(a) && IsResultWellFormed(b) &&
		   a.valid == b.valid && a.counts == b.counts &&
		   a.release_counts == b.release_counts &&
		   a.hold_drops == b.hold_drops && a.overholds == b.overholds &&
		   a.mines_hit == b.mines_hit && a.grade == b.grade &&
		   BitsEqual(a.accuracy, b.accuracy) &&
		   BitsEqual(a.mean_ms, b.mean_ms) && BitsEqual(a.sd_ms, b.sd_ms);
}

void
PrintCounterexample(const char* tag,
					const RulesetSpec& spec,
					double rate,
					double od,
					const std::vector<ChartNote>& notes,
					const std::vector<InputSample>& inputs,
					const std::vector<double>& ticks,
					const EvaluationResult& live_r,
					const EvaluationResult& batch_r)
{
	std::fprintf(stderr,
				 "[SHRUNK COUNTEREXAMPLE: %s] family=%.*s judge=%d od=%.2f "
				 "rate=%.3f notes=%zu inputs=%zu ticks=%zu\n",
				 tag,
				 static_cast<int>(FamilyToString(spec.family).size()),
				 FamilyToString(spec.family).data(),
				 spec.judge,
				 od,
				 rate,
				 notes.size(),
				 inputs.size(),
				 ticks.size());
	for (const auto& n : notes) {
		std::fprintf(stderr,
					 "  note{col=%d, head=%.6f, tail=%.6f, hold=%d, mine=%d}\n",
					 n.col,
					 n.head_sec,
					 n.tail_sec,
					 n.is_hold ? 1 : 0,
					 n.is_mine ? 1 : 0);
	}
	for (const auto& in : inputs) {
		std::fprintf(stderr,
					 "  input{col=%d, t=%.6f, press=%d}\n",
					 in.col,
					 in.time_sec,
					 in.is_press ? 1 : 0);
	}
	for (double tk : ticks) {
		std::fprintf(stderr, "  tick{t=%.6f}\n", tk);
	}
	std::fprintf(
	  stderr,
	  "  live : acc=%.12f (0x%016llx) grade=%s drops=%d over=%d mines=%d "
	  "counts=[%d,%d,%d,%d,%d,%d] mean=%.9f sd=%.9f\n"
	  "  batch: acc=%.12f (0x%016llx) grade=%s drops=%d over=%d mines=%d "
	  "counts=[%d,%d,%d,%d,%d,%d] mean=%.9f sd=%.9f\n",
	  live_r.accuracy,
	  static_cast<unsigned long long>(DoubleBits(live_r.accuracy)),
	  live_r.grade.c_str(),
	  live_r.hold_drops,
	  live_r.overholds,
	  live_r.mines_hit,
	  live_r.counts[0],
	  live_r.counts[1],
	  live_r.counts[2],
	  live_r.counts[3],
	  live_r.counts[4],
	  live_r.counts[5],
	  live_r.mean_ms,
	  live_r.sd_ms,
	  batch_r.accuracy,
	  static_cast<unsigned long long>(DoubleBits(batch_r.accuracy)),
	  batch_r.grade.c_str(),
	  batch_r.hold_drops,
	  batch_r.overholds,
	  batch_r.mines_hit,
	  batch_r.counts[0],
	  batch_r.counts[1],
	  batch_r.counts[2],
	  batch_r.counts[3],
	  batch_r.counts[4],
	  batch_r.counts[5],
	  batch_r.mean_ms,
	  batch_r.sd_ms);
	std::fflush(stderr);
}

auto
BatchCaseFails(const std::vector<ChartNote>& notes,
			   const std::vector<InputSample>& inputs,
			   const std::vector<double>& ticks,
			   double rate,
			   double od,
			   const RulesetSpec& spec) -> bool
{
	bool events_ok = true;
	const auto live_r =
	  RunLiveWithTicks(notes, inputs, ticks, rate, od, spec, events_ok);
	const auto batch_r = EvaluateReplay(notes, inputs, rate, od, spec);
	return !events_ok || !ResultsBitIdentical(live_r, batch_r);
}

void
ShrinkAndReportBatch(const char* tag,
					 std::vector<ChartNote> notes,
					 std::vector<InputSample> inputs,
					 std::vector<double> ticks,
					 double rate,
					 double od,
					 const RulesetSpec& spec)
{
	for (size_t i = 0; i < ticks.size();) {
		auto cand = ticks;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (BatchCaseFails(notes, inputs, cand, rate, od, spec))
			ticks = std::move(cand);
		else
			++i;
	}
	for (size_t i = 0; i < notes.size();) {
		auto cand = notes;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (BatchCaseFails(cand, inputs, ticks, rate, od, spec))
			notes = std::move(cand);
		else
			++i;
	}
	for (size_t i = 0; i < inputs.size();) {
		auto cand = inputs;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (BatchCaseFails(notes, cand, ticks, rate, od, spec))
			inputs = std::move(cand);
		else
			++i;
	}
	if (g_failures < kMaxFailuresPrinted) {
		bool ok = true;
		const auto lr =
		  RunLiveWithTicks(notes, inputs, ticks, rate, od, spec, ok);
		const auto br = EvaluateReplay(notes, inputs, rate, od, spec);
		PrintCounterexample(tag, spec, rate, od, notes, inputs, ticks, lr, br);
	}
	++g_failures;
}

void
GenerateRandomScenario(SplitMix64& rng,
					   bool quantize_offsets,
					   std::vector<ChartNote>& notes,
					   std::vector<InputSample>& inputs,
					   std::vector<double>& ticks)
{
	notes.clear();
	inputs.clear();
	ticks.clear();
	const int cols = rng.NextInt(1, 8);
	for (int c = 0; c < cols; ++c) {
		double cursor = 0.5 + 0.125 * static_cast<double>(rng.NextInt(0, 6));
		const int n_col = rng.NextInt(1, 5);
		double key_free_at = 0.0;
		for (int i = 0; i < n_col; ++i) {
			const bool is_mine = rng.NextBool(0.18);
			const bool is_hold = !is_mine && rng.NextBool(0.45);
			const double dur =
			  is_hold ? 0.125 * static_cast<double>(rng.NextInt(2, 8)) : 0.0;
			notes.push_back(
			  ChartNote{ c, cursor, cursor + dur, is_hold, is_mine });

			if (is_mine) {
				if (rng.NextBool(0.35) && cursor - 0.25 > key_free_at) {
					inputs.push_back(InputSample{ c, cursor - 0.20, true });
					inputs.push_back(InputSample{ c, cursor + 0.20, false });
					key_free_at = cursor + 0.22;
				}
			} else if (!rng.NextBool(0.22)) {
				const double off_ms =
				  quantize_offsets
					? (static_cast<double>(rng.NextInt(-190, 190)) + 0.25)
					: rng.NextDouble(-200.0, 200.0);
				const double tp = std::max(key_free_at + 0.005,
										   cursor + off_ms / 1000.0);
				if (is_hold && rng.NextBool(0.30) && dur >= 0.5) {
					const double drop_t = tp + dur * 0.35;
					inputs.push_back(InputSample{ c, tp, true });
					inputs.push_back(InputSample{ c, drop_t, false });
					if (rng.NextBool(0.65)) {
						const double rg_t = drop_t + 0.12;
						const double rel_t = cursor + dur + 0.01;
						inputs.push_back(InputSample{ c, rg_t, true });
						inputs.push_back(InputSample{ c, rel_t, false });
						key_free_at = rel_t + 0.01;
					} else {
						key_free_at = drop_t + 0.01;
					}
				} else {
					const double rel_off =
					  is_hold
						? (quantize_offsets
							 ? (static_cast<double>(rng.NextInt(-220, 260)) +
								0.25) /
								 1000.0
							 : rng.NextDouble(-0.25, 0.30))
						: 0.04;
					const double tr =
					  std::max(tp + 0.01, cursor + dur + rel_off);
					inputs.push_back(InputSample{ c, tp, true });
					inputs.push_back(InputSample{ c, tr, false });
					key_free_at = tr + 0.01;
				}
			}
			cursor += dur + 0.25 * static_cast<double>(rng.NextInt(2, 5));
		}
	}
	std::stable_sort(inputs.begin(),
					 inputs.end(),
					 [](const InputSample& a, const InputSample& b) {
						 return a.time_sec < b.time_sec;
					 });
	if (rng.NextBool(0.30)) {
		const double cutoff = rng.NextDouble(1.0, 1.8);
		inputs.erase(std::remove_if(inputs.begin(),
									inputs.end(),
									[cutoff](const InputSample& s) {
										return s.time_sec > cutoff;
									}),
					 inputs.end());
	}
	const int n_ticks = rng.NextInt(6, 32);
	double t = 0.1;
	for (int i = 0; i < n_ticks; ++i) {
		t += rng.NextDouble(0.02, 0.28);
		ticks.push_back(t);
	}
}

void
TestBatchVsIncrementalEquivalence(SplitMix64& rng)
{
	// Multi-column chronological expiration order probe (col 1 expires at
	// 1.18s before col 0 expires at 2.18s)
	{
		const RulesetSpec sc4{ Family::EtternaSC, 4, 8.0, true };
		const std::vector<ChartNote> mc_notes = {
			{ 0, 0.500, 0.500, false, false },
			{ 0, 2.000, 2.000, false, false },
			{ 1, 0.600, 1.000, true, false },
		};
		const std::vector<InputSample> mc_in = {
			{ 0, 0.530, true },
			{ 0, 0.560, false },
			{ 1, 0.600, true },
		};
		const std::vector<double> mc_ticks = { 1.500 };
		if (BatchCaseFails(mc_notes, mc_in, mc_ticks, 1.0, 8.0, sc4)) {
			ShrinkAndReportBatch(
			  "MultiColOrder", mc_notes, mc_in, mc_ticks, 1.0, 8.0, sc4);
		}
	}

	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;
	for (int i = 0; i < 25 * static_cast<int>(kFamilyCount); ++i) {
		if (ElapsedSeconds() > kMaxSuiteSeconds) {
			RecordFailure("Suite timeout in BatchVsIncremental", __LINE__);
			return;
		}
		const Family fam = kAllFamilies[static_cast<size_t>(i) % kFamilyCount];
		const int judge =
		  (fam == Family::Quaver) ? rng.NextInt(0, 7) : rng.NextInt(4, 8);
		const double od = static_cast<double>(rng.NextInt(0, 20)) * 0.5;
		const double rate = 0.5 + 0.25 * static_cast<double>(rng.NextInt(0, 8));
		const RulesetSpec spec{ fam, judge, od, rng.NextBool() };

		GenerateRandomScenario(rng, false, notes, inputs, ticks);
		if (BatchCaseFails(notes, inputs, ticks, rate, od, spec)) {
			ShrinkAndReportBatch(
			  "BatchVsIncremental", notes, inputs, ticks, rate, od, spec);
		}
	}
}

auto
CollectLiveEvents(const std::vector<ChartNote>& notes,
				  const std::vector<InputSample>& inputs,
				  double rate,
				  double od,
				  const RulesetSpec& spec) -> std::vector<JudgementEvent>
{
	LiveSession s(notes, rate, od, spec);
	std::vector<JudgementEvent> all;
	for (const auto& in : inputs) {
		auto evs = s.OnInput(in.col, in.time_sec, in.is_press);
		all.insert(all.end(), evs.begin(), evs.end());
	}
	auto fin = s.Finish();
	all.insert(all.end(), fin.begin(), fin.end());
	return all;
}

auto
RateCaseFails(const std::vector<ChartNote>& notes,
			  const std::vector<InputSample>& inputs,
			  double rate,
			  bool dyadic,
			  double od,
			  const RulesetSpec& spec) -> bool
{
	std::vector<ChartNote> ns = notes;
	for (auto& n : ns) {
		n.head_sec *= rate;
		n.tail_sec *= rate;
	}
	std::vector<InputSample> ins = inputs;
	for (auto& in : ins) {
		in.time_sec *= rate;
	}
	const auto r1 = EvaluateReplay(notes, inputs, 1.0, od, spec);
	const auto rr = EvaluateReplay(ns, ins, rate, od, spec);
	if (!IsResultWellFormed(r1) || !IsResultWellFormed(rr))
		return true;
	if (r1.counts != rr.counts || r1.release_counts != rr.release_counts ||
		r1.hold_drops != rr.hold_drops || r1.overholds != rr.overholds ||
		r1.mines_hit != rr.mines_hit || r1.grade != rr.grade)
		return true;
	if (dyadic) {
		if (!BitsEqual(r1.accuracy, rr.accuracy) ||
			!BitsEqual(r1.mean_ms, rr.mean_ms) ||
			!BitsEqual(r1.sd_ms, rr.sd_ms))
			return true;
	} else if (std::abs(r1.accuracy - rr.accuracy) > 1e-7 ||
			   std::abs(r1.mean_ms - rr.mean_ms) > 1e-7 ||
			   std::abs(r1.sd_ms - rr.sd_ms) > 1e-7) {
		return true;
	}
	const auto e1 = CollectLiveEvents(notes, inputs, 1.0, od, spec);
	const auto er = CollectLiveEvents(ns, ins, rate, od, spec);
	if (e1.size() != er.size())
		return true;
	for (size_t k = 0; k < e1.size(); ++k) {
		if (e1[k].tier != er[k].tier || e1[k].is_release != er[k].is_release)
			return true;
		if (dyadic ? !BitsEqual(e1[k].offset_ms, er[k].offset_ms)
				   : (std::abs(e1[k].offset_ms - er[k].offset_ms) > 1e-7))
			return true;
	}
	return false;
}

void
TestRateInvariance(SplitMix64& rng)
{
	static constexpr std::array<double, 7> kRates = {
		0.5, 0.75, 1.1, 1.35, 1.5, 2.0, 2.5
	};
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;
	for (int i = 0; i < 15 * static_cast<int>(kFamilyCount); ++i) {
		if (ElapsedSeconds() > kMaxSuiteSeconds) {
			RecordFailure("Suite timeout in RateInvariance", __LINE__);
			return;
		}
		const Family fam = kAllFamilies[static_cast<size_t>(i) % kFamilyCount];
		const int judge =
		  (fam == Family::Quaver) ? rng.NextInt(0, 7) : rng.NextInt(4, 8);
		const double od = static_cast<double>(rng.NextInt(0, 20)) * 0.5;
		const double rate = kRates[static_cast<size_t>(i % kRates.size())];
		const bool dyadic = (rate == 0.5 || rate == 2.0);
		const RulesetSpec spec{ fam, judge, od, false };

		GenerateRandomScenario(rng, true, notes, inputs, ticks);
		if (RateCaseFails(notes, inputs, rate, dyadic, od, spec)) {
			for (size_t j = 0; j < notes.size();) {
				auto cand = notes;
				cand.erase(cand.begin() + static_cast<ptrdiff_t>(j));
				if (RateCaseFails(cand, inputs, rate, dyadic, od, spec))
					notes = std::move(cand);
				else
					++j;
			}
			for (size_t j = 0; j < inputs.size();) {
				auto cand = inputs;
				cand.erase(cand.begin() + static_cast<ptrdiff_t>(j));
				if (RateCaseFails(notes, cand, rate, dyadic, od, spec))
					inputs = std::move(cand);
				else
					++j;
			}
			if (g_failures < kMaxFailuresPrinted) {
				std::vector<ChartNote> ns = notes;
				for (auto& n : ns) {
					n.head_sec *= rate;
					n.tail_sec *= rate;
				}
				std::vector<InputSample> ins = inputs;
				for (auto& in : ins) {
					in.time_sec *= rate;
				}
				const auto r1 = EvaluateReplay(notes, inputs, 1.0, od, spec);
				const auto rr = EvaluateReplay(ns, ins, rate, od, spec);
				PrintCounterexample(
				  "RateInvariance", spec, rate, od, notes, inputs, {}, r1, rr);
			}
			++g_failures;
		}
	}
}

void
TestLongNoteSemantics()
{
	const std::vector<ChartNote> one_ln = { { 0, 1.0, 2.0, true, false } };
	for (int od_i = 0; od_i <= 10; od_i += 2) {
		const double od = static_cast<double>(od_i);
		const RulesetSpec v1{ Family::OsuManiaV1, 4, od, false };
		// 1x combined LN: 300 tier still gives 100% SS (weight 300 / 300)
		const auto v1_300 = EvaluateReplay(
		  one_ln, { { 0, 1.022, true }, { 0, 2.022, false } }, 1.0, od, v1);
		EXPECT_TRUE(v1_300.counts[1] == 1);
		EXPECT_TRUE(v1_300.counts[0] + v1_300.counts[1] + v1_300.counts[2] +
					  v1_300.counts[3] + v1_300.counts[4] + v1_300.counts[5] ==
					1);
		EXPECT_NEAR_VAL(v1_300.accuracy, 100.0, 1e-6);
		EXPECT_TRUE(v1_300.grade == "SS");

		// Dropped + regrabbed -> capped at 50 (tier 4), hold_drops == 1
		const auto v1_drop = EvaluateReplay(one_ln,
											{ { 0, 1.0, true },
											  { 0, 1.3, false },
											  { 0, 1.6, true },
											  { 0, 2.0, false } },
											1.0,
											od,
											v1);
		EXPECT_TRUE(v1_drop.counts[4] == 1 && v1_drop.hold_drops == 1);
		EXPECT_NEAR_VAL(v1_drop.accuracy, (50.0 / 300.0) * 100.0, 1e-6);

		// Overheld tiers: head 0ms -> 200; head (45-3*od)ms -> 100; head
		// (105-3*od)ms -> 50
		const auto v1_oh200 = EvaluateReplay(
		  one_ln, { { 0, 1.0, true }, { 0, 2.5, false } }, 1.0, od, v1);
		EXPECT_TRUE(v1_oh200.counts[2] == 1 && v1_oh200.overholds == 1);

		const double h100_s = 1.0 - (46.0 - 3.0 * od) / 1000.0;
		const auto v1_oh100 = EvaluateReplay(
		  one_ln, { { 0, h100_s, true }, { 0, 2.5, false } }, 1.0, od, v1);
		EXPECT_TRUE(v1_oh100.counts[3] == 1 && v1_oh100.overholds == 1);

		const double h50_s = 1.0 - (106.0 - 3.0 * od) / 1000.0;
		const auto v1_oh50 = EvaluateReplay(
		  one_ln, { { 0, h50_s, true }, { 0, 2.5, false } }, 1.0, od, v1);
		EXPECT_TRUE(v1_oh50.counts[4] == 1 && v1_oh50.overholds == 1);

		// OsuManiaLazer: 2x Head+Tail, 305 max, 1.5x release lenience
		const RulesetSpec lz{ Family::OsuManiaLazer, 4, od, false };
		const double max_w =
		  std::floor((od <= 5.0) ? (22.4 - 0.6 * od)
								 : (19.4 - 1.1 * (od - 5.0))) +
		  0.5;
		const double rel_max_s = 2.0 + (max_w * 1.5 - 0.5) / 1000.0;
		const auto lz_clean = EvaluateReplay(
		  one_ln, { { 0, 1.025, true }, { 0, rel_max_s, false } }, 1.0, od, lz);
		EXPECT_TRUE(lz_clean.counts[1] == 1 && lz_clean.counts[0] == 1);
		EXPECT_NEAR_VAL(lz_clean.accuracy, (605.0 / 610.0) * 100.0, 1e-6);
		EXPECT_TRUE(lz_clean.grade == "SS");

		// Lazer !head_hit (unpressed + early-miss press) and dropped -> tail 50
		const auto lz_unpressed = EvaluateReplay(
		  one_ln, { { 0, 1.5, true }, { 0, 2.0, false } }, 1.0, od, lz);
		EXPECT_TRUE(lz_unpressed.counts[5] == 1 && lz_unpressed.counts[4] == 1);

		const double early_miss_s =
		  1.0 - (std::floor(160.0 - 3.0 * od)) / 1000.0;
		const auto lz_early_miss = EvaluateReplay(
		  one_ln, { { 0, early_miss_s, true }, { 0, 2.0, false } }, 1.0, od, lz);
		EXPECT_TRUE(lz_early_miss.counts[5] == 1 &&
					lz_early_miss.counts[4] == 1);

		const auto lz_drop = EvaluateReplay(one_ln,
											{ { 0, 1.0, true },
											  { 0, 1.3, false },
											  { 0, 1.6, true },
											  { 0, 2.0, false } },
											1.0,
											od,
											lz);
		EXPECT_TRUE(lz_drop.counts[0] == 1 && lz_drop.counts[4] == 1 &&
					lz_drop.hold_drops == 1);
	}

	// Wife3 250 ms real-time hold-drop grace (including scaled rate 1.5x ->
	// 375 ms music-time grace)
	const RulesetSpec w4{ Family::Wife3, 4, 8.0, true };
	const std::vector<ChartNote> ln15 = { { 0, 1.5, 3.0, true, false } };
	const auto w_regrab_ok = EvaluateReplay(ln15,
											{ { 0, 1.5, true },
											  { 0, 1.8, false },
											  { 0, 2.16, true },
											  { 0, 3.01, false } },
											1.5,
											8.0,
											w4);
	EXPECT_TRUE(w_regrab_ok.hold_drops == 0);
	EXPECT_NEAR_VAL(w_regrab_ok.accuracy, 100.0, 1e-6);

	const auto w_regrab_late = EvaluateReplay(ln15,
											  { { 0, 1.5, true },
												{ 0, 1.8, false },
												{ 0, 2.20, true },
												{ 0, 3.01, false } },
											  1.5,
											  8.0,
											  w4);
	EXPECT_TRUE(w_regrab_late.hold_drops == 1);
	EXPECT_NEAR_VAL(w_regrab_late.accuracy, (-2.5 / 2.0) * 100.0, 1e-6);

	const auto w_near_tail = EvaluateReplay(
	  ln15, { { 0, 1.5, true }, { 0, 2.65, false } }, 1.5, 8.0, w4);
	EXPECT_TRUE(w_near_tail.hold_drops == 0);

	// Exact outer window boundary symmetry (-180ms vs +180ms in Wife3 J4;
	// -191.25ms vs +191.25ms tail release in OsuManiaLazer OD8)
	const std::vector<ChartNote> one_tap = { { 0, 1.0, 1.0, false, false } };
	const auto w_early_edge =
	  EvaluateReplay(one_tap, { { 0, 0.820, true } }, 1.0, 8.0, w4);
	const auto w_late_edge =
	  EvaluateReplay(one_tap, { { 0, 1.180, true } }, 1.0, 8.0, w4);
	EXPECT_TRUE(w_early_edge.counts[4] == 1 && w_late_edge.counts[4] == 1);

	const RulesetSpec lz8{ Family::OsuManiaLazer, 4, 8.0, false };
	const auto lz_late_edge = EvaluateReplay(
	  one_ln, { { 0, 1.0, true }, { 0, 2.19125, false } }, 1.0, 8.0, lz8);
	EXPECT_TRUE(lz_late_edge.counts[0] == 1 && lz_late_edge.counts[4] == 1 &&
				lz_late_edge.overholds == 0);
}

auto
RunGuardedEvaluation(const char* label,
					 const std::vector<ChartNote>& notes,
					 const std::vector<InputSample>& inputs,
					 double rate,
					 double chart_od,
					 const RulesetSpec& spec) -> bool
{
	try {
		LiveSession s(notes, rate, chart_od, spec);
		for (const auto& in : inputs) {
			for (const auto& ev : s.OnInput(in.col, in.time_sec, in.is_press)) {
				if (!IsEventWellFormed(ev)) {
					char buf[256];
					std::snprintf(buf,
								  sizeof(buf),
								  "%s: non-finite/invalid JudgementEvent "
								  "(offset=%.6g acc=%.6g)",
								  label,
								  ev.offset_ms,
								  ev.accuracy);
					RecordFailure(buf, __LINE__);
					return false;
				}
			}
		}
		for (const auto& ev : s.Finish()) {
			if (!IsEventWellFormed(ev)) {
				RecordFailure(label, __LINE__);
				return false;
			}
		}
		const auto snap = s.Snapshot();
		const auto batch = EvaluateReplay(notes, inputs, rate, chart_od, spec);
		if (!IsResultWellFormed(snap) || !IsResultWellFormed(batch)) {
			RecordFailure(label, __LINE__);
			return false;
		}
		return true;
	} catch (const std::bad_alloc&) {
		char buf[160];
		std::snprintf(buf, sizeof(buf), "%s: threw std::bad_alloc", label);
		RecordFailure(buf, __LINE__);
		return false;
	}
}

void
TestMalformedAndExtremeInputs(SplitMix64& rng)
{
	const double nan_v = std::numeric_limits<double>::quiet_NaN();
	const double inf_v = std::numeric_limits<double>::infinity();
	const int32_t i32_max = std::numeric_limits<int32_t>::max();
	const int32_t i32_min = std::numeric_limits<int32_t>::min();

	static constexpr std::array<double, 8> kRates = {
		0.0, -1.0, 1e-9, 100.0, 1e300, -1e300, 1.0, 2.5
	};
	static constexpr std::array<double, 6> kOds = {
		-50.0, 0.0, 8.0, 100.0, -1e300, 1e300
	};

	for (Family fam : kAllFamilies) {
		const RulesetSpec base_spec{ fam, 4, 8.0, true };
		// Empty chart & zero inputs
		RunGuardedEvaluation("empty_chart_zero_inputs",
							 {},
							 {},
							 1.0,
							 8.0,
							 base_spec);
		RunGuardedEvaluation("empty_chart_with_inputs",
							 {},
							 { { 0, 1.0, true }, { 5, 2.0, false } },
							 1.0,
							 8.0,
							 base_spec);
		// Out-of-range columns (negative, huge, INT32_MIN, INT32_MAX)
		RunGuardedEvaluation("out_of_range_columns",
							 { { -1, 1.0, 1.0, false, false },
							   { i32_min, 1.0, 2.0, true, false },
							   { 64, 1.0, 1.0, false, false },
							   { i32_max, 1.0, 1.0, false, false } },
							 { { -1, 1.0, true },
							   { i32_min, 1.0, true },
							   { i32_max, 1.0, true },
							   { 0, 1.0, true } },
							 1.0,
							 8.0,
							 base_spec);
		// Inverted hold tails, unsorted/duplicate/negative/huge timestamps
		RunGuardedEvaluation("inverted_neg_huge_timestamps",
							 { { 0, 5.0, 1.0, true, false },
							   { 0, 2.0, -10.0, true, false },
							   { 0, 2.0, 2.0, false, false },
							   { 0, -1e308, -1e308, true, false },
							   { 0, 1e308, -1e308, true, false } },
							 { { 0, 5.0, true },
							   { 0, -1e308, true },
							   { 0, -2e30, false },
							   { 0, 2.0, true },
							   { 0, 2.0, false },
							   { 0, 1e308, true } },
							 1.0,
							 8.0,
							 base_spec);
	}

	// Extreme rates and ODs (including NaN and +/-Inf)
	const std::vector<ChartNote> small_chart = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 2.0, 3.0, true, false },
		{ 2, 4.0, 4.0, false, true },
	};
	const std::vector<InputSample> small_in = {
		{ 0, 1.01, true }, { 0, 1.05, false }, { 1, 2.01, true },
		{ 1, 3.01, false }, { 2, 4.00, true }, { 2, 4.03, false },
	};
	for (Family fam : kAllFamilies) {
		for (double r : { kRates[0],
						  kRates[1],
						  kRates[2],
						  kRates[3],
						  nan_v,
						  inf_v,
						  -inf_v }) {
			for (double od :
				 { kOds[0], kOds[3], nan_v, inf_v, -inf_v }) {
				RunGuardedEvaluation(
				  "extreme_rate_od",
				  small_chart,
				  small_in,
				  r,
				  od,
				  RulesetSpec{ fam, -99, od, false });
				RunGuardedEvaluation(
				  "extreme_rate_auto_od",
				  small_chart,
				  small_in,
				  r,
				  od,
				  RulesetSpec{ fam, 999, od, true });
			}
		}
	}

	// EvaluateTapOffsetsFallback with NaN/Inf/huge counts
	for (Family fam : kAllFamilies) {
		try {
			const auto fb = EvaluateTapOffsetsFallback(
			  { 0.0, nan_v, inf_v, -inf_v, -1e308, 1e308 },
			  -10,
			  -5,
			  100000000,
			  nan_v,
			  nan_v,
			  RulesetSpec{ fam, 4, nan_v, false });
			EXPECT_TRUE(IsResultWellFormed(fb));
		} catch (const std::bad_alloc&) {
			RecordFailure("EvaluateTapOffsetsFallback: std::bad_alloc on huge "
						  "mines_hit",
						  __LINE__);
		}
	}

	// NaN / Inf timestamps across >= 24 notes & inputs (strict-weak-ordering
	// stress for std::sort / std::stable_sort)
	std::vector<ChartNote> nan_notes;
	std::vector<InputSample> nan_inputs;
	for (int i = 0; i < 24; ++i) {
		const double t = (i % 5 == 0)	? nan_v
						 : (i % 7 == 0) ? inf_v
						 : (i % 9 == 0) ? -inf_v
										: static_cast<double>(24 - i) * 0.25;
		nan_notes.push_back(ChartNote{ 0, t, t + 0.5, (i % 2 == 0), false });
		nan_inputs.push_back(InputSample{ 0, t, (i % 2 == 0) });
	}
	for (Family fam : kAllFamilies) {
		RunGuardedEvaluation("nan_inf_timestamps_sort",
							 nan_notes,
							 nan_inputs,
							 1.0,
							 8.0,
							 RulesetSpec{ fam, 4, 8.0, true });
	}

	// 10 deterministic PRNG chaos cases per family
	for (int i = 0; i < 10 * static_cast<int>(kFamilyCount); ++i) {
		if (ElapsedSeconds() > kMaxSuiteSeconds) {
			RecordFailure("Suite timeout in ChaosFuzz", __LINE__);
			return;
		}
		const Family fam = kAllFamilies[static_cast<size_t>(i) % kFamilyCount];
		const int n_cnt = rng.NextInt(0, 20);
		std::vector<ChartNote> cn;
		cn.reserve(static_cast<size_t>(n_cnt));
		for (int j = 0; j < n_cnt; ++j) {
			const int32_t col =
			  rng.NextBool(0.15) ? rng.NextInt(-8, 128) : rng.NextInt(0, 7);
			const double h = rng.NextBool(0.10) ? nan_v
												: rng.NextDouble(-50.0, 50.0);
			const double tl = rng.NextDouble(-60.0, 60.0);
			cn.push_back(ChartNote{ col, h, tl, rng.NextBool(), rng.NextBool(0.2) });
		}
		const int in_cnt = rng.NextInt(0, 24);
		std::vector<InputSample> ins;
		ins.reserve(static_cast<size_t>(in_cnt));
		for (int j = 0; j < in_cnt; ++j) {
			const double t = rng.NextBool(0.10) ? nan_v
												: rng.NextDouble(-55.0, 55.0);
			ins.push_back(
			  InputSample{ rng.NextInt(-4, 16), t, rng.NextBool() });
		}
		const double rate = kRates[static_cast<size_t>(rng.NextInt(0, 7))];
		const double od = kOds[static_cast<size_t>(rng.NextInt(0, 5))];
		RunGuardedEvaluation("chaos_fuzz",
							 cn,
							 ins,
							 rate,
							 od,
							 RulesetSpec{ fam, rng.NextInt(-5, 15), od, rng.NextBool() });
	}
}

void
TestConcurrentSafety()
{
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;
	SplitMix64 setup_rng(0xC0FFEE123456789ULL);
	GenerateRandomScenario(setup_rng, true, notes, inputs, ticks);

	std::array<EvaluationResult, kFamilyCount> expected{};
	for (size_t f = 0; f < kFamilyCount; ++f) {
		expected[f] = EvaluateReplay(
		  notes, inputs, 1.25, 8.0, RulesetSpec{ kAllFamilies[f], 4, 8.0, false });
	}

	std::array<int, 8> thread_errors{};
	std::vector<std::thread> pool;
	pool.reserve(8);
	for (size_t tid = 0; tid < 8; ++tid) {
		pool.emplace_back([&, tid]() {
			for (int iter = 0; iter < 25; ++iter) {
				const size_t f =
				  (tid + static_cast<size_t>(iter)) % kFamilyCount;
				const RulesetSpec spec{ kAllFamilies[f], 4, 8.0, false };
				const auto r = EvaluateReplay(notes, inputs, 1.25, 8.0, spec);
				if (!ResultsBitIdentical(r, expected[f])) {
					++thread_errors[tid];
				}
				LiveSession s(notes, 1.25, 8.0, spec);
				for (const auto& in : inputs) {
					(void)s.OnInput(in.col, in.time_sec, in.is_press);
				}
				(void)s.Finish();
				if (!ResultsBitIdentical(s.Snapshot(), expected[f])) {
					++thread_errors[tid];
				}
			}
		});
	}
	for (auto& th : pool) {
		th.join();
	}
	for (int err : thread_errors) {
		EXPECT_TRUE(err == 0);
	}
}

void
TestBufferReuseAndRegressions()
{
	const RulesetSpec w4{ Family::Wife3, 4, 8.0, true };
	const std::vector<ChartNote> tap_and_mine = {
		{ 0, 0.5, 0.5, false, false },
		{ 0, 1.5, 1.5, false, true },
	};
	const std::vector<InputSample> held_across = {
		{ 0, 0.5, true },
		{ 0, 2.0, false },
	};
	bool ok = true;
	const auto live_m =
	  RunLiveWithTicks(tap_and_mine, held_across, { 1.5 }, 1.0, 8.0, w4, ok);
	const auto batch_m =
	  EvaluateReplay(tap_and_mine, held_across, 1.0, 8.0, w4);
	EXPECT_TRUE(ok && ResultsBitIdentical(live_m, batch_m));
	EXPECT_TRUE(batch_m.mines_hit == 1 && batch_m.grade == "D");
	EXPECT_NEAR_VAL(batch_m.accuracy, -250.0, 1e-6);

	const auto fb =
	  EvaluateTapOffsetsFallback({ 0.0, 0.0 }, 1, 0, 1, 1.0, 8.0, w4);
	EXPECT_TRUE(fb.valid && fb.hold_drops == 1 && fb.mines_hit == 1);
	EXPECT_NEAR_VAL(fb.accuracy, ((4.0 - 4.5 - 7.0) / 4.0) * 100.0, 1e-6);

	const RulesetSpec lz8{ Family::OsuManiaLazer, 4, 8.0, false };
	const std::vector<ChartNote> mix = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 1.5, 2.5, true, false },
		{ 2, 3.0, 3.0, false, false },
	};
	const std::vector<InputSample> mix_in = {
		{ 0, 1.010, true },
		{ 0, 1.050, false },
		{ 1, 1.512, true },
		{ 1, 2.518, false },
	};
	LiveSession s_val(mix, 1.0, 8.0, lz8);
	LiveSession s_buf(mix, 1.0, 8.0, lz8);
	std::vector<JudgementEvent> ev_val;
	std::vector<JudgementEvent> ev_buf;
	std::vector<JudgementEvent> scratch;
	for (const auto& in : mix_in) {
		auto v = s_val.OnInput(in.col, in.time_sec, in.is_press);
		ev_val.insert(ev_val.end(), v.begin(), v.end());
		scratch.clear();
		s_buf.OnInput(in.col, in.time_sec, in.is_press, scratch);
		ev_buf.insert(ev_buf.end(), scratch.begin(), scratch.end());
	}
	auto fv = s_val.Finish();
	ev_val.insert(ev_val.end(), fv.begin(), fv.end());
	scratch.clear();
	s_buf.Finish(scratch);
	ev_buf.insert(ev_buf.end(), scratch.begin(), scratch.end());
	EXPECT_TRUE(ev_val.size() == ev_buf.size() && ev_val.size() == 4);
	for (size_t i = 0; i < ev_val.size(); ++i) {
		EXPECT_TRUE(ev_val[i].tier == ev_buf[i].tier &&
					BitsEqual(ev_val[i].offset_ms, ev_buf[i].offset_ms) &&
					BitsEqual(ev_val[i].accuracy, ev_buf[i].accuracy));
	}
	EXPECT_TRUE(ResultsBitIdentical(s_val.Snapshot(), s_buf.Snapshot()));
}

} // namespace

int
main()
{
	g_suite_start = std::chrono::steady_clock::now();
	SplitMix64 rng(0x52554C4553455431ULL);

	TestConcurrentSafety();
	TestBufferReuseAndRegressions();
	TestBatchVsIncrementalEquivalence(rng);
	TestRateInvariance(rng);
	TestLongNoteSemantics();
	TestMalformedAndExtremeInputs(rng);

	if (g_failures > 0) {
		std::fprintf(stderr,
					 "CRITIC FAILED: %d invariant violations (%.3fs)\n",
					 g_failures,
					 ElapsedSeconds());
		return EXIT_FAILURE;
	}
	std::printf("CRITIC PASS: all adversarial invariants verified (%.3fs)\n",
				ElapsedSeconds());
	return EXIT_SUCCESS;
}
