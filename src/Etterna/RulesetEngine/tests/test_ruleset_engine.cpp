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
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace RulesetEngine;

int g_failures = 0;

void
Check(bool cond, const char* expr, int line)
{
	if (!cond) {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
		++g_failures;
	}
}

void
CheckNear(double actual,
		  double expected,
		  double eps,
		  const char* expr,
		  int line)
{
	if (!std::isfinite(actual) || std::abs(actual - expected) > eps) {
		std::fprintf(stderr,
					 "FAIL line %d: %s (actual=%.6f expected=%.6f eps=%.6f)\n",
					 line,
					 expr,
					 actual,
					 expected,
					 eps);
		++g_failures;
	}
}

#define EXPECT(cond) Check((cond), #cond, __LINE__)
#define EXPECT_NEAR(a, e, eps)                                                 \
	CheckNear((a), (e), (eps), #a " ~= " #e, __LINE__)

void
TestMetadataAndParsing()
{
	EXPECT(ParseFamily("wife3") == Family::Wife3);
	EXPECT(ParseFamily("OSU_V1") == Family::OsuManiaV1);
	EXPECT(ParseFamily("osu_lazer") == Family::OsuManiaLazer);
	EXPECT(ParseFamily("sc") == Family::EtternaSC);
	EXPECT(ParseFamily("quaver") == Family::Quaver);
	EXPECT(!ParseFamily("unknown").has_value());

	const auto w4 = DescribeRuleset(RulesetSpec{ Family::Wife3, 4, 8.0, true });
	EXPECT(w4.short_label == "J4");
	EXPECT(w4.full_label == "Wife3 J4");
	EXPECT(w4.tier_labels[0] == "W1");
	EXPECT(w4.tier_labels[5] == "Miss");

	const auto v1_auto =
	  DescribeRuleset(RulesetSpec{ Family::OsuManiaV1, 4, 8.0, true }, 7.5);
	EXPECT_NEAR(v1_auto.effective_od, 7.5, 1e-9);
	EXPECT(v1_auto.short_label == "V1 OD7.5");

	const auto v1_manual =
	  DescribeRuleset(RulesetSpec{ Family::OsuManiaV1, 4, 9.0, false }, 7.5);
	EXPECT_NEAR(v1_manual.effective_od, 9.0, 1e-9);
	EXPECT(v1_manual.short_label == "V1 OD9");
}

void
TestWife3CurveHoldsAndMines()
{
	EXPECT_NEAR(Wife3Curve(0.0, 1.0), 2.0, 1e-6);
	EXPECT_NEAR(Wife3Curve(5.0, 1.0), 2.0, 1e-6);
	EXPECT_NEAR(Wife3Curve(65.0, 1.0), 0.0, 1e-5);
	EXPECT_NEAR(Wife3Curve(180.0, 1.0), -5.5, 1e-6);
	EXPECT_NEAR(Wife3Curve(250.0, 1.0), -5.5, 1e-6);

	// 1 tap + 1 hold (held with 150ms regrab within 250ms grace) + 1 dropped
	// hold + 1 mine
	std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 2.0, 3.0, true, false },
		{ 2, 4.0, 5.0, true, false },
		{ 3, 6.0, 6.0, false, true },
	};
	std::vector<InputSample> inputs = {
		{ 0, 1.000, true },	 { 0, 1.050, false },
		{ 1, 2.000, true },	 { 1, 2.200, false },
		{ 1, 2.350, true }, // regrabbed after 150ms (< 250ms grace)
		{ 1, 3.010, false }, { 2, 4.000, true },
		{ 2, 4.100, false }, // dropped 900ms early -> HNS_LetGo (-4.5)
		{ 3, 6.000, true },	 // hit mine (-7.0)
		{ 3, 6.050, false },
	};
	const auto res =
	  EvaluateReplay(notes, inputs, 1.0, 8.0, RulesetSpec{ Family::Wife3, 4 });
	EXPECT(res.valid);
	EXPECT(res.counts[0] == 3);
	EXPECT(res.hold_drops == 1);
	EXPECT(res.mines_hit == 1);
	// 3 * 2.0 - 4.5 - 7.0 = -5.5 over max 6.0
	EXPECT_NEAR(res.accuracy, (-5.5 / 6.0) * 100.0, 1e-4);
}

void
TestOsuManiaV1AndRateInvariance()
{
	// OD 8: MAX=16.5, 300=40.5, 200=73.5, 100=103.5 (late cap 102.5), 50=127.5,
	// Miss=164.5 LN 320=19.5, LN 300=44.5, Overhold200=19.5
	const RulesetSpec spec{ Family::OsuManiaV1, 4, 8.0, false };
	std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false }, // tap MAX (+10ms)
		{ 1,
		  2.0,
		  3.0,
		  true,
		  false }, // clean LN MAX (head +10ms, rel +10ms -> mean 10 < 19.5)
		{ 2, 4.0, 5.0, true, false }, // overheld LN (head +5ms < 19.5 -> 200)
		{ 3, 6.0, 7.0, true, false }, // dropped + regrabbed LN -> capped 50
		{ 0, 8.0, 9.0, true, false }, // dropped + abandoned LN -> Miss
	};
	std::vector<InputSample> inputs = {
		{ 0, 1.010, true },
		{ 0, 1.060, false },
		{ 1, 2.010, true },
		{ 1, 3.010, false },
		{ 2, 4.005, true },
		{ 2, 5.300, false }, // overheld past late_cap 102.5ms
		{ 3, 6.000, true },
		{ 3, 6.300, false }, // early drop
		{ 3, 6.600, true },	 // regrab
		{ 3, 7.000, false }, // release at tail -> 50
		{ 0, 8.000, true },
		{ 0, 8.200, false }, // dropped and never regrabbed -> Miss
	};
	const auto r1 = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
	EXPECT(r1.valid);
	EXPECT(r1.has_timed_ln);
	EXPECT(r1.counts[0] == 2); // tap + clean LN
	EXPECT(r1.counts[2] == 1); // overheld LN -> 200
	EXPECT(r1.counts[4] == 1); // dropped+regrabbed LN -> 50
	EXPECT(r1.counts[5] == 1); // abandoned LN -> Miss
	EXPECT(r1.overholds == 1);
	EXPECT(r1.hold_drops == 2);
	// (300*2 + 200 + 50 + 0) / (300*5) = 850 / 1500 = 56.6667%
	EXPECT_NEAR(r1.accuracy, (850.0 / 1500.0) * 100.0, 1e-4);

	// Rate invariance at 1.5x: multiply all chart timestamps by 1.5x
	std::vector<ChartNote> notes15 = notes;
	for (auto& n : notes15) {
		n.head_sec *= 1.5;
		n.tail_sec *= 1.5;
	}
	std::vector<InputSample> inputs15 = inputs;
	for (auto& in : inputs15) {
		in.time_sec *= 1.5;
	}
	const auto r15 = EvaluateReplay(notes15, inputs15, 1.5, 8.0, spec);
	EXPECT(r15.counts == r1.counts);
	EXPECT_NEAR(r15.accuracy, r1.accuracy, 1e-6);
	EXPECT_NEAR(r15.mean_ms, r1.mean_ms, 1e-6);

	// Dropped + regrabbed + overheld LN with tight head stays capped at 50
	// (never upgraded to 200)
	{
		std::vector<ChartNote> ln = { { 0, 1.0, 2.0, true, false } };
		std::vector<InputSample> in = {
			{ 0, 1.002, true },
			{ 0, 1.300, false }, // drop
			{ 0, 1.600, true },	 // regrab
			{ 0, 2.500, false }, // overhold
		};
		const auto r_drop_oh = EvaluateReplay(ln, in, 1.0, 8.0, spec);
		EXPECT(r_drop_oh.counts[4] == 1);
		EXPECT(r_drop_oh.counts[2] == 0);
		EXPECT(r_drop_oh.overholds == 1);
	}

	// Early-miss head press (-140ms on OD8: tier 5) marks missed head -> capped
	// at 50 on clean tail
	{
		std::vector<ChartNote> ln = { { 0, 1.0, 2.0, true, false } };
		std::vector<InputSample> in = {
			{ 0, 0.860, true },
			{ 0, 2.000, false },
		};
		const auto r_early = EvaluateReplay(ln, in, 1.0, 8.0, spec);
		EXPECT(r_early.counts[4] == 1);
		EXPECT(r_early.counts[0] == 0);
	}
}

void
TestOsuManiaLazer()
{
	// OD 8: MAX = floor(19.4 - 3.3)+0.5 = 16.5, 300 = 40.5
	const RulesetSpec spec{ Family::OsuManiaLazer, 4, 8.0, false };

	// Test 1: 1 tap (300 at +25ms) + 1 LN (head 300 at +25ms, tail MAX at +24ms
	// -> 24/1.5=16 <= 16.5)
	std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 2.0, 3.0, true, false },
	};
	std::vector<InputSample> inputs = {
		{ 0, 1.025, true },
		{ 0, 1.080, false },
		{ 1, 2.025, true },
		{ 1, 3.024, false },
	};
	const auto res = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
	EXPECT(res.counts[0] == 1); // tail MAX
	EXPECT(res.counts[1] == 2); // tap 300 + head 300
	EXPECT(res.release_counts[0] == 1);
	// (305 + 300 + 300) / (305 * 3) = 905 / 915
	EXPECT_NEAR(res.accuracy, (905.0 / 915.0) * 100.0, 1e-4);
	// Lazer grants SS when only MAX and 300!
	EXPECT(res.grade == "SS");

	// Test 2: missed head + regrabbed tail caps tail at 50
	std::vector<ChartNote> ln_only = { { 0, 1.0, 2.0, true, false } };
	std::vector<InputSample> regrab = {
		{ 0, 1.500, true },
		{ 0, 2.000, false },
	};
	const auto r2 = EvaluateReplay(ln_only, regrab, 1.0, 8.0, spec);
	EXPECT(r2.counts[5] == 1); // missed head
	EXPECT(r2.counts[4] == 1); // tail capped at 50
	EXPECT_NEAR(r2.accuracy, (50.0 / 610.0) * 100.0, 1e-4);
}

void
TestEtternaSCAndQuaver()
{
	// SC J4: pw=45ms -> [22.5, 45, 90, 135, 180], weights [1.0, 0.9, 0.5, -0.5,
	// -2.0, -2.0]
	{
		const RulesetSpec spec{ Family::EtternaSC, 4, 8.0, true };
		std::vector<ChartNote> notes = {
			{ 0, 1.0, 1.0, false, false }, // Marv (+10ms) -> 1.0
			{ 1, 2.0, 3.0, true, false }, // LN Marv head, clean release (+100ms
										  // <= 180) -> Marv 1.0
			{ 2,
			  4.0,
			  5.0,
			  true,
			  false }, // LN Marv head, overhold -> Good(3) -0.5
		};
		std::vector<InputSample> inputs = {
			{ 0, 1.010, true },	 { 0, 1.050, false }, { 1, 2.005, true },
			{ 1, 3.100, false }, { 2, 4.005, true },  { 2, 5.300, false },
		};
		const auto res = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
		EXPECT(res.counts[0] == 2);
		EXPECT(res.counts[3] == 1);
		EXPECT(res.overholds == 1);
		// (1.0 + 1.0 - 0.5) / 3.0 = 0.5 -> 50%
		EXPECT_NEAR(res.accuracy, 50.0, 1e-4);
	}

	// Quaver Standard (idx=3): [18, 43, 76, 106, 127, 164], 1.5x release,
	// overhold->Okay(4), drop->Miss(5)
	{
		const RulesetSpec spec{ Family::Quaver, 3, 8.0, true };
		std::vector<ChartNote> notes = {
			{ 0,
			  1.0,
			  2.0,
			  true,
			  false }, // head Marv (+5ms), tail Marv (+25ms <= 27)
			{ 1,
			  3.0,
			  4.0,
			  true,
			  false }, // head Marv (+5ms), overheld -> Okay(4)
		};
		std::vector<InputSample> inputs = {
			{ 0, 1.005, true },
			{ 0, 2.025, false },
			{ 1, 3.005, true },
			{ 1, 4.300, false },
		};
		const auto res = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
		EXPECT(res.counts[0] == 3); // 2 heads + 1 tail
		EXPECT(res.counts[4] == 1); // 1 overhold -> Okay
		EXPECT(res.overholds == 1);
		// (1.0*3 - 1.0) / 4.0 = 50%
		EXPECT_NEAR(res.accuracy, 50.0, 1e-4);
	}
}

void
TestLiveEquivalenceAndFallback()
{
	const RulesetSpec spec{ Family::OsuManiaLazer, 4, 8.0, false };
	std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 1.5, 2.0, true, false },
		{ 2, 2.5, 2.5, false, false }, // will be missed
	};
	std::vector<InputSample> inputs = {
		{ 0, 1.010, true },
		{ 0, 1.050, false },
		{ 1, 1.510, true },
		{ 1, 2.015, false },
	};
	LiveSession live(notes, 1.0, 8.0, spec);
	size_t event_count = 0;
	for (const auto& ev : inputs) {
		event_count += live.OnInput(ev.col, ev.time_sec, ev.is_press).size();
	}
	event_count += live.AdvanceTo(3.5).size();
	const auto live_snap = live.Snapshot();
	const auto replay_res = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
	EXPECT(event_count == 4); // tap + head + tail + miss
	EXPECT(live_snap.counts == replay_res.counts);
	EXPECT_NEAR(live_snap.accuracy, replay_res.accuracy, 1e-9);
	EXPECT(live_snap.grade == replay_res.grade);

	// Fallback with tap offsets only (real-time seconds)
	std::vector<double> offsets = { 0.004, -0.020, 0.050, 1000.0 };
	const auto fb_v1 = EvaluateTapOffsetsFallback(
	  offsets,
	  1,
	  2,
	  0,
	  1.2,
	  8.0,
	  RulesetSpec{ Family::OsuManiaV1, 4, 8.0, false });
	EXPECT(fb_v1.valid);
	EXPECT(fb_v1.source == "tap_offsets");
	EXPECT(!fb_v1.has_timed_ln);
	// OD8: 4ms->MAX(0), -20ms->300(1), 50ms->200(2), 1000->Miss(5)
	EXPECT(fb_v1.counts[0] == 1);
	EXPECT(fb_v1.counts[1] == 1);
	EXPECT(fb_v1.counts[2] == 1);
	EXPECT(fb_v1.counts[5] == 1);
	EXPECT_NEAR(fb_v1.accuracy, (800.0 / 1200.0) * 100.0, 1e-4);
}

void
TestMidLnBriefLetGoAndReholdParity()
{
	// Mid-LN brief let-go + 1ms rehold across V1, Lazer, and Quaver
	const std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false }, // tap
		{ 1,
		  2.0,
		  3.0,
		  true,
		  false }, // LN: hit head, let go 1ms, rehold, clean tail
		{ 2, 4.0, 5.0, true, false }, // LN: hit head, drop and abandon
		{ 3, 6.0, 7.0, true, false }, // LN: miss head completely (no input)
	};
	const std::vector<InputSample> inputs = {
		{ 0, 1.005, true },	 { 0, 1.050, false }, { 1, 2.005, true },
		{ 1, 2.500, false }, // mid-LN brief let-go (-500ms)
		{ 1, 2.501, true },	 // 1ms rehold
		{ 1, 3.000, false }, // clean tail release
		{ 2, 4.005, true },	 { 2, 4.300, false }, // early drop, abandoned
	};

	auto run_live_and_verify = [&](const RulesetSpec& spec,
								   std::vector<JudgementEvent>& all_events) {
		LiveSession live(notes, 1.0, 8.0, spec);
		double t = 0.0;
		for (const auto& ev : inputs) {
			while (t + 0.05 < ev.time_sec) {
				t += 0.05;
				live.AdvanceTo(t, all_events);
			}
			live.OnInput(ev.col, ev.time_sec, ev.is_press, all_events);
			t = ev.time_sec;
		}
		live.AdvanceTo(8.0, all_events);
		live.Finish(all_events);
		const auto snap = live.Snapshot();
		const auto rep = EvaluateReplay(notes, inputs, 1.0, 8.0, spec);
		EXPECT(snap.counts == rep.counts);
		EXPECT(snap.release_counts == rep.release_counts);
		EXPECT(snap.hold_drops == rep.hold_drops);
		EXPECT(snap.overholds == rep.overholds);
		EXPECT(snap.combo == rep.combo);
		EXPECT(snap.max_combo == rep.max_combo);
		EXPECT(snap.combo_breaks == rep.combo_breaks);
		EXPECT_NEAR(snap.accuracy, rep.accuracy, 1e-9);
		EXPECT(snap.grade == rep.grade);
		EXPECT_NEAR(snap.mean_ms, rep.mean_ms, 1e-9);
		EXPECT_NEAR(snap.sd_ms, rep.sd_ms, 1e-9);
		return snap;
	};

	// 1. OsuManiaV1: head visual-only combo ticks + tail resolution + immediate
	// CB
	{
		std::vector<JudgementEvent> evs;
		const auto res = run_live_and_verify(
		  RulesetSpec{ Family::OsuManiaV1, 4, 8.0, false }, evs);
		// Tap(0) + LN1_head(visual) + LN1_break + LN1_tail(50) +
		// LN2_head(visual) + LN2_break + LN2_tail(miss) +
		// LN3_head_miss(visual) + LN3_tail(miss) = 9 events
		EXPECT(evs.size() == 9);
		// Tap: combo 1
		EXPECT(!evs[0].is_head_visual_only && evs[0].combo == 1);
		// LN1 head: visual-only, combo 2, counts still 1 tap only
		EXPECT(evs[1].is_head_visual_only && !evs[1].is_miss &&
			   evs[1].tier == 0 && evs[1].combo == 2 && evs[1].counts[0] == 1);
		// LN1 mid-LN drop at 2.500: immediate CB, counts[5] NOT incremented
		EXPECT(evs[2].is_hold_break && evs[2].is_hold_drop &&
			   evs[2].is_release && evs[2].tier == 5 && evs[2].combo == 0 &&
			   evs[2].combo_breaks == 1 && evs[2].counts[5] == 0);
		// LN1 tail after 1ms rehold: capped at 50 (tier 4), combo 1
		EXPECT(!evs[3].is_hold_break && evs[3].is_release && evs[3].tier == 4 &&
			   evs[3].combo == 1 && evs[3].combo_breaks == 1);
		// LN2 head: visual-only, combo 2
		EXPECT(evs[4].is_head_visual_only && evs[4].combo == 2);
		// LN2 early drop: CB #2
		EXPECT(evs[5].is_hold_break && evs[5].combo == 0 &&
			   evs[5].combo_breaks == 2);
		// LN2 abandoned expiry: Miss counted once, combo_breaks stays 2
		EXPECT(evs[6].is_miss && evs[6].tier == 5 && evs[6].combo == 0 &&
			   evs[6].combo_breaks == 2);
		// LN3 missed head expiry: visual-only miss, CB #3
		EXPECT(evs[7].is_head_visual_only && evs[7].is_miss &&
			   evs[7].tier == 5 && evs[7].combo == 0 &&
			   evs[7].combo_breaks == 3);
		// LN3 abandoned tail expiry: combo_breaks stays 3 (no double CB)
		EXPECT(!evs[8].is_head_visual_only && evs[8].is_miss &&
			   evs[8].tier == 5 && evs[8].combo == 0 &&
			   evs[8].combo_breaks == 3);
		EXPECT(res.counts[0] == 1); // tap MAX
		EXPECT(res.counts[4] == 1); // LN1 capped 50
		EXPECT(res.counts[5] == 2); // LN2 + LN3 Miss (1 per LN)
		EXPECT(res.max_combo == 2);
		EXPECT(res.combo == 0);
		EXPECT(res.combo_breaks == 3);
	}

	// 2. OsuManiaLazer: immediate mid-LN CB + 1ms rehold -> tail capped at 50
	{
		std::vector<JudgementEvent> evs;
		const auto res = run_live_and_verify(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 8.0, false }, evs);
		EXPECT(evs.size() == 9);
		EXPECT(!evs[1].is_head_visual_only && evs[1].combo == 2);
		EXPECT(evs[2].is_hold_break && evs[2].is_hold_drop &&
			   evs[2].is_release && evs[2].tier == 5 && evs[2].combo == 0 &&
			   evs[2].combo_breaks == 1 && evs[2].counts[5] == 0);
		EXPECT(evs[3].is_release && evs[3].tier == 4 && evs[3].combo == 1 &&
			   evs[3].combo_breaks == 1);
		EXPECT(evs[6].is_miss && evs[6].combo_breaks == 2);
		EXPECT(evs[8].is_miss && evs[8].combo_breaks == 3);
		EXPECT(res.counts[4] == 1);
		EXPECT(res.max_combo == 2);
		EXPECT(res.combo_breaks == 3);
	}

	// 3. Quaver: immediate mid-LN CB + 1ms rehold -> tail downgraded to Miss
	{
		std::vector<JudgementEvent> evs;
		const auto res =
		  run_live_and_verify(RulesetSpec{ Family::Quaver, 3, 8.0, true }, evs);
		EXPECT(evs.size() == 9);
		EXPECT(evs[2].is_hold_break && evs[2].is_hold_drop &&
			   evs[2].is_release && evs[2].tier == 5 && evs[2].combo == 0 &&
			   evs[2].combo_breaks == 1 && evs[2].counts[5] == 0);
		EXPECT(evs[3].is_release && evs[3].tier == 5 && evs[3].combo == 0 &&
			   evs[3].combo_breaks == 1);
		EXPECT(res.max_combo == 2);
		EXPECT(res.combo_breaks == 3);
	}
}

void
TestCleanV1ComboAndWife3Thresholds()
{
	// Clean OsuManiaV1 head+tail combo ticks (1 tap + 2 clean LNs -> combo 5,
	// counts 3)
	{
		const std::vector<ChartNote> clean_notes = {
			{ 0, 1.0, 1.0, false, false },
			{ 1, 2.0, 3.0, true, false },
			{ 2, 4.0, 5.0, true, false },
		};
		const std::vector<InputSample> clean_inputs = {
			{ 0, 1.000, true },	 { 0, 1.040, false }, { 1, 2.000, true },
			{ 1, 3.000, false }, { 2, 4.000, true },  { 2, 5.000, false },
		};
		const auto res =
		  EvaluateReplay(clean_notes,
						 clean_inputs,
						 1.0,
						 8.0,
						 RulesetSpec{ Family::OsuManiaV1, 4, 8.0, false });
		EXPECT(res.counts[0] == 3);
		EXPECT(res.combo == 5);
		EXPECT(res.max_combo == 5);
		EXPECT(res.combo_breaks == 0);
	}

	// Wife3 / EtternaSC combo threshold (tier <= 2 keeps, tier >= 3 breaks)
	{
		const std::vector<ChartNote> taps = {
			{ 0, 1.0, 1.0, false, false }, // W3 (+60ms) -> combo 1
			{ 1, 2.0, 2.0, false, false }, // W4 (+100ms) -> CB, combo 0
			{ 2, 3.0, 3.0, false, false }, // W1 (0ms) -> combo 1
		};
		const std::vector<InputSample> in = {
			{ 0, 1.060, true },
			{ 1, 2.100, true },
			{ 2, 3.000, true },
		};
		const auto w3 =
		  EvaluateReplay(taps, in, 1.0, 8.0, RulesetSpec{ Family::Wife3, 4 });
		EXPECT(w3.combo == 1);
		EXPECT(w3.max_combo == 1);
		EXPECT(w3.combo_breaks == 1);

		const auto sc = EvaluateReplay(
		  taps, in, 1.0, 8.0, RulesetSpec{ Family::EtternaSC, 4 });
		EXPECT(sc.combo == 1);
		EXPECT(sc.max_combo == 1);
		EXPECT(sc.combo_breaks == 1);
	}
}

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
EventsMatch(const JudgementEvent& a, const JudgementEvent& b) -> bool
{
	return a.col == b.col && a.tier == b.tier &&
		   a.is_hold_break == b.is_hold_break &&
		   a.is_head_visual_only == b.is_head_visual_only &&
		   a.is_release == b.is_release && a.is_miss == b.is_miss &&
		   a.is_overhold == b.is_overhold && a.is_hold_drop == b.is_hold_drop &&
		   a.is_mine_hit == b.is_mine_hit && a.combo == b.combo &&
		   a.max_combo == b.max_combo && a.combo_breaks == b.combo_breaks &&
		   a.hold_drops == b.hold_drops && a.counts == b.counts &&
		   std::isfinite(a.accuracy) && std::isfinite(b.accuracy) &&
		   std::abs(a.accuracy - b.accuracy) <= 1e-9;
}

auto
SortValidInputs(const std::vector<InputSample>& raw_inputs)
  -> std::vector<InputSample>
{
	std::vector<InputSample> sorted;
	sorted.reserve(raw_inputs.size());
	for (const auto& ev : raw_inputs) {
		if (ev.col >= 0 && ev.col < kMaxColumns && std::isfinite(ev.time_sec) &&
			std::abs(ev.time_sec) <= kMaxChartTimeSec) {
			sorted.push_back(ev);
		}
	}
	std::stable_sort(sorted.begin(),
					 sorted.end(),
					 [](const InputSample& a, const InputSample& b) {
						 return a.time_sec < b.time_sec;
					 });
	return sorted;
}

auto
RunLiveVsReplayCase(const std::vector<ChartNote>& notes,
					const std::vector<InputSample>& raw_inputs,
					const std::vector<double>& sorted_ticks,
					double rate,
					double chart_od,
					const RulesetSpec& spec,
					EvaluationResult* out_live_res = nullptr,
					EvaluationResult* out_rep_res = nullptr,
					std::vector<JudgementEvent>* out_live_evs = nullptr,
					std::vector<JudgementEvent>* out_rep_evs = nullptr) -> bool
{
	const auto sorted_inputs = SortValidInputs(raw_inputs);
	LiveSession live(notes, rate, chart_od, spec);
	std::vector<JudgementEvent> live_evs;
	size_t ti = 0;
	for (const auto& in : sorted_inputs) {
		while (ti < sorted_ticks.size() && sorted_ticks[ti] <= in.time_sec) {
			live.AdvanceTo(sorted_ticks[ti], live_evs);
			++ti;
		}
		live.OnInput(in.col, in.time_sec, in.is_press, live_evs);
	}
	while (ti < sorted_ticks.size()) {
		live.AdvanceTo(sorted_ticks[ti], live_evs);
		++ti;
	}
	live.Finish(live_evs);
	const auto live_res = live.Snapshot("input_data", true);

	LiveSession rep_session(notes, rate, chart_od, spec);
	std::vector<JudgementEvent> rep_evs;
	for (const auto& in : sorted_inputs) {
		rep_session.OnInput(in.col, in.time_sec, in.is_press, rep_evs);
	}
	rep_session.Finish(rep_evs);
	const auto rep_res =
	  EvaluateReplay(notes, raw_inputs, rate, chart_od, spec);

	if (out_live_res != nullptr)
		*out_live_res = live_res;
	if (out_rep_res != nullptr)
		*out_rep_res = rep_res;
	if (out_live_evs != nullptr)
		*out_live_evs = live_evs;
	if (out_rep_evs != nullptr)
		*out_rep_evs = rep_evs;

	const bool summary_ok =
	  live_res.valid == rep_res.valid && live_res.counts == rep_res.counts &&
	  live_res.release_counts == rep_res.release_counts &&
	  live_res.combo == rep_res.combo &&
	  live_res.max_combo == rep_res.max_combo &&
	  live_res.combo_breaks == rep_res.combo_breaks &&
	  live_res.hold_drops == rep_res.hold_drops &&
	  live_res.overholds == rep_res.overholds &&
	  live_res.mines_hit == rep_res.mines_hit &&
	  live_res.grade == rep_res.grade && std::isfinite(live_res.accuracy) &&
	  std::isfinite(rep_res.accuracy) &&
	  std::abs(live_res.accuracy - rep_res.accuracy) <= 1e-9;
	if (!summary_ok || live_evs.size() != rep_evs.size()) {
		return false;
	}
	for (size_t i = 0; i < live_evs.size(); ++i) {
		if (!EventsMatch(live_evs[i], rep_evs[i])) {
			return false;
		}
	}
	return true;
}

void
ShrinkAndPrintCounterexample(std::vector<ChartNote> notes,
							 std::vector<InputSample> inputs,
							 std::vector<double> ticks,
							 double rate,
							 double od,
							 const RulesetSpec& spec)
{
	for (size_t i = 0; i < ticks.size();) {
		auto cand = ticks;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (!RunLiveVsReplayCase(notes, inputs, cand, rate, od, spec))
			ticks = std::move(cand);
		else
			++i;
	}
	for (size_t i = 0; i < notes.size();) {
		auto cand = notes;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (!RunLiveVsReplayCase(cand, inputs, ticks, rate, od, spec))
			notes = std::move(cand);
		else
			++i;
	}
	for (size_t i = 0; i < inputs.size();) {
		auto cand = inputs;
		cand.erase(cand.begin() + static_cast<ptrdiff_t>(i));
		if (!RunLiveVsReplayCase(notes, cand, ticks, rate, od, spec))
			inputs = std::move(cand);
		else
			++i;
	}
	EvaluationResult lr{};
	EvaluationResult rr{};
	std::vector<JudgementEvent> levs;
	std::vector<JudgementEvent> revs;
	RunLiveVsReplayCase(
	  notes, inputs, ticks, rate, od, spec, &lr, &rr, &levs, &revs);
	std::fprintf(stderr,
				 "[SHRUNK COUNTEREXAMPLE] family=%.*s judge=%d od=%.2f "
				 "rate=%.3f notes=%zu inputs=%zu ticks=%zu\n",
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
	std::fprintf(stderr,
				 "  live: acc=%.9f combo=%d max=%d cb=%d drops=%d evs=%zu\n"
				 "  rep : acc=%.9f combo=%d max=%d cb=%d drops=%d evs=%zu\n",
				 lr.accuracy,
				 lr.combo,
				 lr.max_combo,
				 lr.combo_breaks,
				 lr.hold_drops,
				 levs.size(),
				 rr.accuracy,
				 rr.combo,
				 rr.max_combo,
				 rr.combo_breaks,
				 rr.hold_drops,
				 revs.size());
	++g_failures;
}

void
GenerateAdversarialScenario(SplitMix64& rng,
							double rate,
							std::vector<ChartNote>& notes,
							std::vector<InputSample>& inputs,
							std::vector<double>& ticks)
{
	notes.clear();
	inputs.clear();
	ticks.clear();
	const int cols = rng.NextInt(2, 8);
	for (int c = 0; c < cols; ++c) {
		double cursor = 0.4 + 0.10 * static_cast<double>(rng.NextInt(0, 5));
		const int n_col = rng.NextInt(2, 6);
		double key_free_at = 0.0;
		for (int i = 0; i < n_col; ++i) {
			const bool is_mine = rng.NextBool(0.12);
			const bool is_hold = !is_mine && rng.NextBool(0.55);
			const double dur =
			  is_hold ? (0.15 * static_cast<double>(rng.NextInt(2, 8)) * rate)
					  : 0.0;
			notes.push_back(
			  ChartNote{ c, cursor, cursor + dur, is_hold, is_mine });

			const int pattern = rng.NextInt(0, 6);
			if (is_mine) {
				if (rng.NextBool(0.4) && cursor - 0.12 * rate > key_free_at) {
					inputs.push_back(
					  InputSample{ c, cursor - 0.10 * rate, true });
					inputs.push_back(
					  InputSample{ c, cursor + 0.10 * rate, false });
					key_free_at = cursor + 0.12 * rate;
				}
			} else if (pattern == 0) {
				// Complete miss, or missed head + mid-body press/release
				if (is_hold && rng.NextBool(0.65) && dur >= 0.30 * rate) {
					const double mid_p = cursor + dur * 0.45;
					const double mid_r =
					  rng.NextBool(0.5)
						? (cursor + dur * 0.70)
						: (cursor + dur + rng.NextDouble(-0.02, 0.25) * rate);
					inputs.push_back(InputSample{ c, mid_p, true });
					inputs.push_back(InputSample{ c, mid_r, false });
					key_free_at = mid_r + 0.01;
				}
			} else if (is_hold && pattern <= 2 && dur >= 0.30 * rate) {
				// 1ms micro-drop or rapid multi-drops + regrabs on same LN
				const double hp =
				  std::max(key_free_at + 0.005,
						   cursor + rng.NextDouble(-0.08, 0.05) * rate);
				inputs.push_back(InputSample{ c, hp, true });
				const int drops = (pattern == 1) ? 1 : rng.NextInt(2, 4);
				double t_cur = hp + dur * 0.20;
				for (int d = 0; d < drops && t_cur + 0.015 < cursor + dur;
					 ++d) {
					inputs.push_back(InputSample{ c, t_cur, false });
					const double rehold_dt =
					  (d == 0) ? (0.001 * rate) : rng.NextDouble(0.001, 0.020);
					inputs.push_back(InputSample{ c, t_cur + rehold_dt, true });
					t_cur += rehold_dt + dur * 0.15;
				}
				const double tail_r =
				  cursor + dur + rng.NextDouble(-0.18, 0.24) * rate;
				if (tail_r > t_cur) {
					inputs.push_back(InputSample{ c, tail_r, false });
					key_free_at = tail_r + 0.005;
				}
			} else {
				const double hp =
				  std::max(key_free_at + 0.005,
						   cursor + rng.NextDouble(-0.18, 0.16) * rate);
				const double tr =
				  is_hold ? (cursor + dur + rng.NextDouble(-0.22, 0.26) * rate)
						  : (hp + rng.NextDouble(0.01, 0.06));
				inputs.push_back(InputSample{ c, hp, true });
				if (tr > hp) {
					inputs.push_back(InputSample{ c, tr, false });
					key_free_at = tr + 0.005;
				}
			}
			cursor += dur + rng.NextDouble(0.08, 0.40) * rate;
		}
	}
	// Inject adversarial ghost taps, out-of-bounds columns, and unsorted order
	const int extra = rng.NextInt(0, 6);
	for (int e = 0; e < extra; ++e) {
		const int col = rng.NextInt(-1, cols + 1);
		const double t = rng.NextDouble(0.05, 6.0);
		inputs.push_back(InputSample{ col, t, rng.NextBool() });
	}
	const int n_ticks = rng.NextInt(15, 60);
	for (int k = 0; k < n_ticks; ++k) {
		ticks.push_back(rng.NextDouble(0.0, 9.0));
	}
	std::sort(ticks.begin(), ticks.end());
}

void
TestBoundedRandomLiveReplayParity()
{
	constexpr int kNumRuns = 1000;
	constexpr double kTimeoutSec = 8.0;
	constexpr std::array<Family, 6> kFamilies = {
		Family::OsuManiaV1, Family::OsuManiaLazer, Family::Quaver,
		Family::Wife3,		Family::EtternaSC,	   Family::Wife3Ln,
	};
	SplitMix64 rng(0xC0FFEE5EED011ULL);
	// Wife3Ln draws its judge and options from its own generator, so the other
	// families' draws do not depend on it.
	SplitMix64 ln_rng(0x1B0DE5CA1EULL);
	const auto start = std::chrono::steady_clock::now();
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;

	for (int run = 0; run < kNumRuns; ++run) {
		const double elapsed = std::chrono::duration<double>(
								 std::chrono::steady_clock::now() - start)
								 .count();
		EXPECT(elapsed < kTimeoutSec);
		if (elapsed >= kTimeoutSec) {
			break;
		}
		const double rate = rng.NextDouble(0.5, 2.2);
		const double od = rng.NextDouble(0.0, 10.0);
		GenerateAdversarialScenario(rng, rate, notes, inputs, ticks);
		for (Family fam : kFamilies) {
			SplitMix64& pick = (fam == Family::Wife3Ln) ? ln_rng : rng;
			const int judge =
			  (fam == Family::Quaver) ? pick.NextInt(0, 7) : pick.NextInt(4, 8);
			const RulesetSpec spec{ fam, judge, od, pick.NextBool() };
			if (!RunLiveVsReplayCase(notes, inputs, ticks, rate, od, spec)) {
				ShrinkAndPrintCounterexample(
				  notes, inputs, ticks, rate, od, spec);
				return;
			}
		}
	}
}

void
TestOneMsMidLnDropAndReholdSingleCb()
{
	constexpr std::array<double, 3> kRates = { 0.75, 1.0, 1.5 };
	constexpr std::array<RulesetSpec, 3> kSpecs = { {
	  { Family::OsuManiaV1, 4, 8.0, false },
	  { Family::OsuManiaLazer, 4, 8.0, false },
	  { Family::Quaver, 3, 8.0, true },
	} };

	for (double rate : kRates) {
		const std::vector<ChartNote> notes = {
			{ 0, 2.0 * rate, 3.0 * rate, true, false },
		};
		const std::vector<InputSample> inputs = {
			{ 0, 2.000 * rate, true },
			{ 0, 2.500 * rate, false },
			{ 0, 2.501 * rate, true },
			{ 0, 3.000 * rate, false },
		};
		const std::vector<double> ticks = {
			1.0 * rate, 2.25 * rate, 2.5005 * rate, 2.75 * rate, 3.5 * rate,
		};

		for (const auto& spec : kSpecs) {
			EvaluationResult live_res{};
			EvaluationResult rep_res{};
			std::vector<JudgementEvent> evs;
			EXPECT(RunLiveVsReplayCase(notes,
									   inputs,
									   ticks,
									   rate,
									   8.0,
									   spec,
									   &live_res,
									   &rep_res,
									   &evs));
			EXPECT(evs.size() == 3);
			if (evs.size() == 3) {
				// Head tick
				EXPECT(evs[0].combo == 1 && evs[0].combo_breaks == 0);
				if (spec.family == Family::OsuManiaV1) {
					EXPECT(evs[0].is_head_visual_only);
				}
				// Immediate 1ms mid-LN break: CB=1, counts[5] NOT incremented
				EXPECT(evs[1].is_hold_break && evs[1].is_hold_drop &&
					   evs[1].is_release && evs[1].tier == 5 &&
					   evs[1].combo == 0 && evs[1].combo_breaks == 1 &&
					   evs[1].counts[5] == 0);
				// Tail release: capped/downgraded tier, CB NOT double-counted
				const int expected_tail_tier =
				  (spec.family == Family::Quaver) ? 5 : 4;
				EXPECT(!evs[2].is_hold_break && evs[2].is_release &&
					   evs[2].tier == expected_tail_tier);
				EXPECT(evs[2].combo_breaks == 1);
				EXPECT(live_res.combo_breaks == 1);
			}
		}
	}
}

void
TestRapidMultiDropsAndMissedHeadMidBody()
{
	// 1. Multiple rapid mid-LN drops + regrabs on the same LN + interleaved tap
	{
		const std::vector<ChartNote> notes = {
			{ 0, 1.0, 3.0, true, false },
			{ 1, 1.5, 1.5, false, false },
		};
		const std::vector<InputSample> inputs = {
			{ 0, 1.000, true },	 { 0, 1.200, false }, { 0, 1.205, true },
			{ 1, 1.500, true },	 { 1, 1.530, false }, { 0, 1.700, false },
			{ 0, 1.705, true },	 { 0, 2.200, false }, { 0, 2.205, true },
			{ 0, 3.000, false },
		};
		const std::vector<double> ticks = { 1.1, 1.3, 1.6, 1.9, 2.5, 3.5 };
		for (Family fam :
			 { Family::OsuManiaV1, Family::OsuManiaLazer, Family::Quaver }) {
			const int judge = (fam == Family::Quaver) ? 3 : 4;
			EvaluationResult lr{};
			std::vector<JudgementEvent> evs;
			EXPECT(RunLiveVsReplayCase(notes,
									   inputs,
									   ticks,
									   1.0,
									   8.0,
									   RulesetSpec{ fam, judge, 8.0, false },
									   &lr,
									   nullptr,
									   &evs));
			if (fam != Family::Quaver) {
				EXPECT(lr.hold_drops == 3);
				EXPECT(lr.counts[4] == 1 && lr.counts[5] == 0);
				EXPECT(lr.combo == 1);
			} else {
				EXPECT(lr.hold_drops == 1);
				EXPECT(lr.counts[5] == 1);
				EXPECT(lr.combo == 0);
			}
		}
	}

	// 2. Missed head followed by mid-body press/release (abandoned, held to
	// tail, and overheld/early-missed tail)
	{
		const std::vector<ChartNote> ln = { { 0, 1.0, 3.0, true, false } };
		const std::vector<InputSample> mid_abandon = {
			{ 0, 1.800, true },
			{ 0, 2.100, false },
		};
		const std::vector<InputSample> mid_to_tail = {
			{ 0, 1.800, true },
			{ 0, 3.000, false },
		};
		const std::vector<InputSample> mid_early_miss_tail = {
			{ 0, 1.800, true },
			{ 0, 2.860, false },
		};
		const std::vector<InputSample> mid_overhold_tail = {
			{ 0, 1.800, true },
			{ 0, 3.400, false },
		};
		const std::vector<double> ticks = { 1.2, 1.9, 2.4, 3.5 };
		for (Family fam :
			 { Family::OsuManiaV1, Family::OsuManiaLazer, Family::Quaver }) {
			const int judge = (fam == Family::Quaver) ? 3 : 4;
			const RulesetSpec spec{ fam, judge, 8.0, false };
			EvaluationResult r_ab{};
			EvaluationResult r_tl{};
			EXPECT(RunLiveVsReplayCase(
			  ln, mid_abandon, ticks, 1.0, 8.0, spec, &r_ab));
			EXPECT(RunLiveVsReplayCase(
			  ln, mid_to_tail, ticks, 1.0, 8.0, spec, &r_tl));
			EXPECT(r_ab.combo_breaks == 1 && r_ab.hold_drops == 0);
			EXPECT(r_tl.combo_breaks == 1 && r_tl.hold_drops == 0);
			if (fam == Family::OsuManiaV1) {
				EvaluationResult r_em{};
				EXPECT(RunLiveVsReplayCase(
				  ln, mid_early_miss_tail, ticks, 1.0, 8.0, spec, &r_em));
				EXPECT(r_em.counts[5] == 1 && r_em.max_combo == 0 &&
					   r_em.combo_breaks == 1);
				EXPECT(r_ab.counts[5] == 1 && r_tl.counts[4] == 1 &&
					   r_tl.counts[5] == 0);
			} else if (fam == Family::OsuManiaLazer) {
				EvaluationResult r_oh{};
				EXPECT(RunLiveVsReplayCase(
				  ln, mid_overhold_tail, ticks, 1.0, 8.0, spec, &r_oh));
				EXPECT(r_oh.counts[5] == 2 && r_oh.max_combo == 0 &&
					   r_oh.combo_breaks == 1);
				EXPECT(r_ab.counts[5] == 2 && r_tl.counts[5] == 1 &&
					   r_tl.counts[4] == 1);
			} else {
				EXPECT(r_ab.counts[5] == 2 && r_tl.counts[5] == 2);
			}
		}
	}
}

void
TestChordLnPartialDropAndWifeScBoundaries()
{
	// 1. Simultaneous 4-col chord LNs where col 1 drops 1ms while cols 0,2,3
	// hold
	{
		const std::vector<ChartNote> chord = {
			{ 0, 2.0, 4.0, true, false },
			{ 1, 2.0, 4.0, true, false },
			{ 2, 2.0, 4.0, true, false },
			{ 3, 2.0, 4.0, true, false },
		};
		const std::vector<InputSample> inputs = {
			{ 0, 2.000, true },	 { 1, 2.000, true },  { 2, 2.000, true },
			{ 3, 2.000, true },	 { 1, 3.000, false }, { 1, 3.001, true },
			{ 0, 4.000, false }, { 1, 4.000, false }, { 2, 4.000, false },
			{ 3, 4.000, false },
		};
		const std::vector<double> ticks = { 1.5, 2.5, 3.0005, 3.5, 4.5 };
		for (Family fam :
			 { Family::OsuManiaV1, Family::OsuManiaLazer, Family::Quaver }) {
			const int judge = (fam == Family::Quaver) ? 3 : 4;
			EvaluationResult lr{};
			std::vector<JudgementEvent> evs;
			EXPECT(RunLiveVsReplayCase(chord,
									   inputs,
									   ticks,
									   1.0,
									   8.0,
									   RulesetSpec{ fam, judge, 8.0, false },
									   &lr,
									   nullptr,
									   &evs));
			// 4 heads -> combo 4, then col 1 mid-drop resets combo to 0
			EXPECT(evs.size() == 9);
			if (evs.size() == 9) {
				EXPECT(evs[3].combo == 4 && evs[3].combo_breaks == 0);
				EXPECT(evs[4].col == 1 && evs[4].is_hold_break &&
					   evs[4].combo == 0 && evs[4].combo_breaks == 1 &&
					   evs[4].counts[5] == 0);
			}
			EXPECT(lr.hold_drops == 1);
			EXPECT(lr.combo_breaks == 1);
			if (fam != Family::Quaver) {
				EXPECT(lr.combo == 4 && lr.max_combo == 4);
			} else {
				// Dead Quaver LN ignores regrab and expires after cols 0,2,3
				EXPECT(lr.combo == 0 && lr.max_combo == 4);
			}
		}
	}

	// 2. Exact Wife3 (J4..J9) and EtternaSC (J4..J8) tier 2 vs tier 3 boundary
	for (int j = 4; j <= 9; ++j) {
		const double w2_ms = 90.0 * Wife3TimingScale(j);
		const std::vector<ChartNote> taps = {
			{ 0, 1.0, 1.0, false, false },
			{ 1, 2.0, 2.0, false, false },
			{ 2, 3.0, 3.0, false, false },
		};
		const std::vector<InputSample> in = {
			{ 0, 1.0 + (w2_ms - 0.05) / 1000.0, true },
			{ 1, 2.0 + (w2_ms + 0.05) / 1000.0, true },
			{ 2, 3.0 - (w2_ms - 0.05) / 1000.0, true },
		};
		EvaluationResult w_res{};
		std::vector<JudgementEvent> w_evs;
		EXPECT(RunLiveVsReplayCase(taps,
								   in,
								   { 1.5, 2.5, 3.5 },
								   1.0,
								   8.0,
								   RulesetSpec{ Family::Wife3, j, 8.0, true },
								   &w_res,
								   nullptr,
								   &w_evs));
		EXPECT(w_evs.size() == 3);
		if (w_evs.size() == 3) {
			EXPECT(w_evs[0].tier == 2 && w_evs[0].combo == 1);
			EXPECT(w_evs[1].tier == 3 && w_evs[1].combo == 0 &&
				   w_evs[1].combo_breaks == 1);
			EXPECT(w_evs[2].tier == 2 && w_evs[2].combo == 1 &&
				   w_evs[2].combo_breaks == 1);
		}
		if (j <= 8) {
			const double sc_w2_ms = 2.0 * (45.0 * (10.0 - j) / 6.0);
			const std::vector<InputSample> sc_in = {
				{ 0, 1.0 + (sc_w2_ms - 0.05) / 1000.0, true },
				{ 1, 2.0 + (sc_w2_ms + 0.05) / 1000.0, true },
				{ 2, 3.0 - (sc_w2_ms - 0.05) / 1000.0, true },
			};
			EvaluationResult sc_res{};
			EXPECT(RunLiveVsReplayCase(
			  taps,
			  sc_in,
			  { 1.5, 2.5, 3.5 },
			  1.0,
			  8.0,
			  RulesetSpec{ Family::EtternaSC, j, 8.0, true },
			  &sc_res));
			EXPECT(sc_res.counts[2] == 2 && sc_res.counts[3] == 1);
			EXPECT(sc_res.combo == 1 && sc_res.max_combo == 1 &&
				   sc_res.combo_breaks == 1);
		}
	}

	// 3. EtternaSC LN tier 2 (clean release -> combo) vs tier 3 (drop/overhold
	// -> CB)
	{
		const std::vector<ChartNote> sc_lns = {
			{ 0, 1.0, 2.0, true, false },
			{ 1, 3.0, 4.0, true, false },
		};
		const std::vector<InputSample> sc_in = {
			{ 0, 1.060, true },	 { 0, 2.000, false }, { 1, 3.005, true },
			{ 1, 3.400, false }, { 1, 3.410, true },  { 1, 4.000, false },
		};
		EvaluationResult sc_ln_res{};
		EXPECT(RunLiveVsReplayCase(sc_lns,
								   sc_in,
								   { 1.5, 2.5, 3.405, 4.5 },
								   1.0,
								   8.0,
								   RulesetSpec{ Family::EtternaSC, 4 },
								   &sc_ln_res));
		EXPECT(sc_ln_res.counts[2] == 1 && sc_ln_res.counts[3] == 1);
		EXPECT(sc_ln_res.combo == 0 && sc_ln_res.max_combo == 1 &&
			   sc_ln_res.combo_breaks == 1);
	}

	// 4. Wife3 simultaneous Mine hit + Head miss expiry boundary parity
	{
		const std::vector<ChartNote> notes = {
			{ 0, 1.820, 1.820, false, false },
			{ 1, 2.075, 2.075, false, true },
		};
		const std::vector<InputSample> inputs = {
			{ 1, 0.500, true },
			{ 1, 2.200, false },
		};
		if (!RunLiveVsReplayCase(notes,
								 inputs,
								 { 2.000 },
								 1.0,
								 8.0,
								 RulesetSpec{ Family::Wife3, 4 })) {
			ShrinkAndPrintCounterexample(notes,
										 inputs,
										 { 2.000 },
										 1.0,
										 8.0,
										 RulesetSpec{ Family::Wife3, 4 });
		}
	}
}

// Presses for re-tapping a roll: the first press, then one press after
// `gap_after_first`, then one every `period` while the press time stays below
// `stop_before`. Each press is released 0.03 s later.
auto
RollRetaps(double first_press,
		   double gap_after_first,
		   double period,
		   double stop_before,
		   int32_t col = 0) -> std::vector<InputSample>
{
	std::vector<InputSample> in;
	double t = first_press;
	in.push_back(InputSample{ col, t, true });
	in.push_back(InputSample{ col, t + 0.03, false });
	t += gap_after_first;
	while (t < stop_before) {
		in.push_back(InputSample{ col, t, true });
		in.push_back(InputSample{ col, t + 0.03, false });
		t += period;
	}
	return in;
}

auto
CountHoldBreaks(const std::vector<JudgementEvent>& evs) -> int
{
	int n = 0;
	for (const auto& e : evs) {
		if (e.is_hold_break) {
			++n;
		}
	}
	return n;
}

// Runs a chart live and as a replay, requires both to agree, and returns the
// live result and events.
auto
RunRollCase(const std::vector<ChartNote>& notes,
			const std::vector<InputSample>& inputs,
			double rate,
			double od,
			const RulesetSpec& spec,
			std::vector<JudgementEvent>& evs) -> EvaluationResult
{
	EvaluationResult res{};
	EXPECT(RunLiveVsReplayCase(
	  notes, inputs, {}, rate, od, spec, &res, nullptr, &evs));
	return res;
}

void
TestRollsUnderOsuStyleRulesets()
{
	const RulesetSpec lazer{ Family::OsuManiaLazer, 4, 7.0, false };

	// 1. osu!lazer OD7: a 1.5 s roll re-tapped every 0.2 s stays alive. Its
	// head is 30 ms late (tier 1), so a tail that took the best tier instead of
	// the head's tier is caught.
	{
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const auto inputs = RollRetaps(2.03, 0.2, 0.2, 3.45);
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(roll, inputs, 1.0, 7.0, lazer, evs);
		EXPECT(CountHoldBreaks(evs) == 0);
		EXPECT(res.hold_drops == 0);
		EXPECT(res.combo_breaks == 0);
		EXPECT(res.overholds == 0);
		EXPECT(res.counts[1] == 2);
		EXPECT(res.release_counts[1] == 1);
		EXPECT(res.max_combo == 2 && res.combo == 2);
		EXPECT(evs.size() == 2);
		if (evs.size() == 2) {
			EXPECT(!evs[0].is_release && evs[0].tier == 1);
			EXPECT(evs[1].is_release && !evs[1].is_miss &&
				   evs[1].tier == evs[0].tier);
		}
		// Only the head contributes an offset statistic.
		EXPECT_NEAR(res.mean_ms, 30.0, 1e-6);

		// The same chart written as two plain taps, both 30 ms late.
		const std::vector<ChartNote> two_taps = {
			{ 1, 2.0, 2.0, false, false },
			{ 1, 3.5, 3.5, false, false },
		};
		const std::vector<InputSample> two_in = {
			{ 1, 2.03, true },
			{ 1, 3.53, true },
		};
		std::vector<JudgementEvent> ref_evs;
		const auto ref =
		  RunRollCase(two_taps, two_in, 1.0, 7.0, lazer, ref_evs);
		EXPECT_NEAR(res.accuracy, ref.accuracy, 1e-9);
		EXPECT_NEAR(res.accuracy, (600.0 / 610.0) * 100.0, 1e-9);
	}

	// 2. The key is still down when the tail passes: no overhold, same tier.
	{
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		auto inputs = RollRetaps(2.03, 0.2, 0.2, 3.35);
		inputs.push_back(InputSample{ 0, 3.45, true });
		inputs.push_back(InputSample{ 0, 3.90, false });
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(roll, inputs, 1.0, 7.0, lazer, evs);
		EXPECT(CountHoldBreaks(evs) == 0);
		EXPECT(res.overholds == 0);
		EXPECT(res.counts[1] == 2 && res.hold_drops == 0);
		EXPECT_NEAR(res.mean_ms, 30.0, 1e-6);
	}

	// 3. One 0.6 s gap: the roll drops once, the tail is a Miss.
	{
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const auto inputs = RollRetaps(2.03, 0.6, 0.2, 3.45);
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(roll, inputs, 1.0, 7.0, lazer, evs);
		EXPECT(CountHoldBreaks(evs) == 1);
		EXPECT(res.hold_drops == 1);
		EXPECT(res.combo_breaks == 1 && res.combo == 0);
		EXPECT(res.counts[1] == 1 && res.counts[5] == 1);
		EXPECT(res.overholds == 0);
		EXPECT(evs.size() == 3);
		if (evs.size() == 3) {
			EXPECT(evs[1].is_hold_break && evs[1].is_hold_drop &&
				   evs[1].tier == 5 && !evs[1].is_miss);
			EXPECT(evs[2].is_release && evs[2].is_miss && evs[2].tier == 5 &&
				   !evs[2].is_hold_break);
		}
		// Re-tapping after the drop does not bring the roll back.
		EXPECT(res.combo_breaks == 1);
	}

	// 4. A missed head gives a Miss tail and no hold break.
	{
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const auto inputs = RollRetaps(2.6, 0.2, 0.2, 3.45);
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(roll, inputs, 1.0, 7.0, lazer, evs);
		EXPECT(CountHoldBreaks(evs) == 0);
		EXPECT(res.hold_drops == 0);
		EXPECT(res.counts[5] == 2);
		EXPECT(res.accuracy == 0.0);
	}

	// 5. V1, Quaver and EtternaSC: a re-tapped roll gives no hold break, and
	// the single tail judgement carries the head's tier.
	for (Family fam :
		 { Family::OsuManiaV1, Family::Quaver, Family::EtternaSC }) {
		const RulesetSpec spec{ fam, 4, 7.0, false };
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const auto inputs = RollRetaps(2.03, 0.2, 0.2, 3.45);
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(roll, inputs, 1.0, 7.0, spec, evs);
		EXPECT(CountHoldBreaks(evs) == 0);
		EXPECT(res.hold_drops == 0);
		EXPECT(res.combo_breaks == 0);
		EXPECT(res.overholds == 0);
		EXPECT(res.release_counts[1] == 1);
		EXPECT(!evs.empty() && evs.back().is_release && !evs.back().is_miss &&
			   evs.back().tier == 1);
		EXPECT_NEAR(res.mean_ms, 30.0, 1e-6);

		// One long gap drops it, whatever the family.
		const auto gapped = RollRetaps(2.03, 0.6, 0.2, 3.45);
		std::vector<JudgementEvent> gap_evs;
		const auto gap_res = RunRollCase(roll, gapped, 1.0, 7.0, spec, gap_evs);
		EXPECT(gap_res.hold_drops == 1);
		EXPECT(gap_res.release_counts[5] == 1);
		EXPECT(!gap_evs.empty() && gap_evs.back().is_release &&
			   gap_evs.back().is_miss);
		// Families that report a hold drop mid-note emit exactly one break.
		EXPECT(CountHoldBreaks(gap_evs) == (fam == Family::EtternaSC ? 0 : 1));
	}

	// 6. The keep-alive window is 0.5 s of real time, so it is 0.5 * rate in
	// song time.
	for (double rate : { 0.8, 1.0, 1.5 }) {
		const double window = 0.5 * rate;
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 4.0, true, false, true },
		};
		// First press 30 ms (real time) after the head.
		const double first = 2.0 + 0.03 * rate;
		for (Family fam : { Family::OsuManiaV1,
							Family::OsuManiaLazer,
							Family::Quaver,
							Family::EtternaSC }) {
			const RulesetSpec spec{ fam, 4, 7.0, false };
			std::vector<JudgementEvent> alive_evs;
			const auto alive =
			  RunRollCase(roll,
						  RollRetaps(first, window * 0.9, 0.2 * rate, 3.95),
						  rate,
						  7.0,
						  spec,
						  alive_evs);
			EXPECT(alive.hold_drops == 0);
			EXPECT(CountHoldBreaks(alive_evs) == 0);
			EXPECT(!alive_evs.empty() && !alive_evs.back().is_miss);

			std::vector<JudgementEvent> dead_evs;
			const auto dead =
			  RunRollCase(roll,
						  RollRetaps(first, window * 1.1, 0.2 * rate, 3.95),
						  rate,
						  7.0,
						  spec,
						  dead_evs);
			EXPECT(dead.hold_drops == 1);
			EXPECT(!dead_evs.empty() && dead_evs.back().is_miss);
		}
	}

	// 7. A plain hold released early still drops as before, in every family,
	// and an is_roll flag changes nothing under Wife3.
	for (Family fam : { Family::Wife3,
						Family::OsuManiaV1,
						Family::OsuManiaLazer,
						Family::Quaver,
						Family::EtternaSC }) {
		const RulesetSpec spec{ fam, 4, 7.0, false };
		const std::vector<ChartNote> hold = {
			{ 0, 2.0, 3.5, true, false, false },
		};
		const std::vector<ChartNote> flagged = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const std::vector<InputSample> inputs = {
			{ 0, 2.03, true },
			{ 0, 2.60, false },
		};
		std::vector<JudgementEvent> hold_evs;
		const auto hold_res =
		  RunRollCase(hold, inputs, 1.0, 7.0, spec, hold_evs);
		EXPECT(hold_res.hold_drops == 1);
		const bool reports_break =
		  (fam != Family::Wife3 && fam != Family::EtternaSC);
		EXPECT(CountHoldBreaks(hold_evs) == (reports_break ? 1 : 0));
		if (fam == Family::Wife3) {
			std::vector<JudgementEvent> flag_evs;
			const auto flag_res =
			  RunRollCase(flagged, inputs, 1.0, 7.0, spec, flag_evs);
			EXPECT(flag_res.counts == hold_res.counts);
			EXPECT(flag_res.hold_drops == hold_res.hold_drops);
			EXPECT(flag_res.combo_breaks == hold_res.combo_breaks);
			EXPECT_NEAR(flag_res.accuracy, hold_res.accuracy, 1e-12);
			EXPECT(flag_evs.size() == hold_evs.size());
			for (size_t i = 0; i < std::min(flag_evs.size(), hold_evs.size());
				 ++i) {
				EXPECT(EventsMatch(flag_evs[i], hold_evs[i]));
			}
		}
	}

	// 8. A mixed chart with rolls, a hold and taps: live and replay agree in
	// every non-Wife3 family.
	for (Family fam : { Family::OsuManiaV1,
						Family::OsuManiaLazer,
						Family::Quaver,
						Family::EtternaSC }) {
		const RulesetSpec spec{ fam, 4, 7.0, false };
		const std::vector<ChartNote> notes = {
			{ 0, 1.0, 1.0, false, false, false },
			{ 0, 2.0, 3.5, true, false, true },
			{ 1, 2.0, 3.0, true, false, false },
			{ 2, 2.5, 4.5, true, false, true },
			{ 3, 4.0, 4.0, false, false, false },
			{ 0, 5.0, 5.8, true, false, true },
		};
		std::vector<InputSample> inputs = { { 0, 1.01, true },
											{ 0, 1.05, false },
											{ 1, 2.01, true },
											{ 1, 3.01, false },
											{ 3, 4.02, true } };
		for (const auto& s : RollRetaps(2.02, 0.2, 0.2, 3.45, 0)) {
			inputs.push_back(s);
		}
		for (const auto& s : RollRetaps(2.52, 0.7, 0.2, 4.45, 2)) {
			inputs.push_back(s);
		}
		for (const auto& s : RollRetaps(5.01, 0.2, 0.2, 5.75, 0)) {
			inputs.push_back(s);
		}
		for (double rate : { 0.8, 1.0, 1.5 }) {
			EXPECT(RunLiveVsReplayCase(
			  notes, inputs, { 1.5, 2.9, 3.6, 4.7, 6.0 }, rate, 7.0, spec));
		}
	}

	// 9. A press before the tail that hits the next note in the column ends a
	// live roll there, at its head's tier.
	for (Family fam : { Family::OsuManiaV1,
						Family::OsuManiaLazer,
						Family::Quaver,
						Family::EtternaSC }) {
		const RulesetSpec spec{ fam, 4, 7.0, false };
		const std::vector<ChartNote> notes = {
			{ 0, 2.0, 3.5, true, false, true },
			{ 0, 3.52, 3.52, false, false, false },
		};
		auto inputs = RollRetaps(2.03, 0.2, 0.2, 3.3);
		inputs.push_back(InputSample{ 0, 3.49, true });
		inputs.push_back(InputSample{ 0, 3.55, false });
		std::vector<JudgementEvent> evs;
		const auto res = RunRollCase(notes, inputs, 1.0, 7.0, spec, evs);
		EXPECT(CountHoldBreaks(evs) == 0 && res.hold_drops == 0);
		EXPECT(res.counts[5] == 0 && res.release_counts[1] == 1);
		EXPECT(evs.size() >= 2 && evs[evs.size() - 2].is_release &&
			   evs[evs.size() - 2].tier == 1 && !evs.back().is_release &&
			   evs.back().tier == 1);
	}

	// 10. Only a press restores a roll: a key held down, or a release, does
	// not, so both runs drop it 0.5 s after the head.
	{
		const std::vector<ChartNote> roll = {
			{ 0, 2.0, 3.5, true, false, true },
		};
		const std::vector<InputSample> held = { { 0, 2.03, true },
												{ 0, 3.60, false } };
		std::vector<InputSample> released = { { 0, 2.03, true },
											  { 0, 2.40, false } };
		for (const auto& s : RollRetaps(2.85, 0.2, 0.2, 3.4)) {
			released.push_back(s);
		}
		for (const auto& inputs : { held, released }) {
			std::vector<JudgementEvent> evs;
			const auto res = RunRollCase(roll, inputs, 1.0, 7.0, lazer, evs);
			EXPECT(CountHoldBreaks(evs) == 1 && res.hold_drops == 1);
			EXPECT(res.counts[1] == 1 && res.counts[5] == 1);
		}
	}
}

// ---- Wife3Ln ---------------------------------------------------------------

constexpr double kLnTickSec = 0.001;
constexpr double kLnTimeTolSec = 2.5 * kLnTickSec;

struct Stamped
{
	double t;
	JudgementEvent ev;
};

// Plays the inputs, which must be sorted, against a live session that is
// advanced every millisecond of song time up to end_sec, and stamps each event
// with the clock at which it came out.
auto
RunStamped(const std::vector<ChartNote>& notes,
		   const std::vector<InputSample>& inputs,
		   double rate,
		   const RulesetSpec& spec,
		   double end_sec,
		   std::vector<Stamped>& out) -> EvaluationResult
{
	LiveSession live(notes, rate, 8.0, spec);
	std::vector<JudgementEvent> evs;
	size_t next_input = 0;
	const auto flush = [&](double t) {
		for (const auto& e : evs) {
			out.push_back(Stamped{ t, e });
		}
		evs.clear();
	};
	for (int64_t k = 0; static_cast<double>(k) * kLnTickSec <= end_sec; ++k) {
		const double tick = static_cast<double>(k) * kLnTickSec;
		while (next_input < inputs.size() &&
			   inputs[next_input].time_sec <= tick) {
			const auto& in = inputs[next_input++];
			live.OnInput(in.col, in.time_sec, in.is_press, evs);
			flush(in.time_sec);
		}
		live.AdvanceTo(tick, evs);
		flush(tick);
	}
	live.Finish(evs);
	flush(end_sec);
	return live.Snapshot();
}

auto
LnRelMs(double t, double tail, double rate) -> double
{
	return (t - tail) * 1000.0 / rate;
}

auto
LnTapTier(double ms, double ts) -> int
{
	const double a = std::abs(ms);
	if (a <= 22.5 * ts + 1e-9)
		return 0;
	if (a <= 45.0 * ts + 1e-9)
		return 1;
	if (a <= 90.0 * ts + 1e-9)
		return 2;
	if (a <= 135.0 * ts + 1e-9)
		return 3;
	if (a <= std::max(180.0 * ts, 180.0) + 1e-9)
		return 4;
	return 5;
}

auto
LnTimedTier(double rel_ms, double ts, bool broken) -> int
{
	const int tier = LnTapTier(rel_ms / kWife3LnReleaseFactor, ts);
	return broken ? std::max(tier, kWife3LnBrokenReleaseTier) : tier;
}

auto
LnTimedPoints(double rel_ms, double ts, bool broken) -> double
{
	const double p = Wife3Curve(rel_ms / kWife3LnReleaseFactor, ts);
	return broken ? std::min(p, kWife3LnBrokenReleaseCap) : p;
}

struct LnExpect
{
	int tier = 0;
	double points = 0.0;
	bool drop = false;
	bool overhold = false;
	double judged_sec = 0.0;
};

// Accuracy in percent when `judgments` judgments, each worth at most
// kWifeMaxPoints, scored `points` together.
auto
LnPercent(double points, int judgments) -> double
{
	return (points / (kWifeMaxPoints * static_cast<double>(judgments))) * 100.0;
}

// One hold from 1 s to 2 s in song time, with its head hit on time (full
// points) and one release judgment of the expected kind.
void
ExpectLnRelease(const char* label,
				const std::vector<Stamped>& evs,
				const EvaluationResult& res,
				const LnExpect& e)
{
	const int before = g_failures;
	const Stamped* rel = nullptr;
	int releases = 0;
	for (const auto& s : evs) {
		if (s.ev.is_release) {
			if (rel == nullptr) {
				rel = &s;
			}
			++releases;
		}
	}
	EXPECT(rel != nullptr && releases == 1);
	if (rel != nullptr) {
		EXPECT(rel->ev.tier == e.tier);
		EXPECT(rel->ev.is_miss == (e.tier == 5));
		EXPECT(rel->ev.is_hold_drop == e.drop);
		EXPECT(rel->ev.is_overhold == e.overhold);
		EXPECT(std::abs(rel->t - e.judged_sec) <= kLnTimeTolSec);
	}
	int release_total = 0;
	for (int32_t n : res.release_counts) {
		release_total += n;
	}
	EXPECT(release_total == 1);
	EXPECT(res.release_counts[static_cast<size_t>(e.tier)] == 1);
	EXPECT(res.counts[0] == 1 + (e.tier == 0 ? 1 : 0));
	EXPECT(res.hold_drops == (e.drop ? 1 : 0));
	EXPECT(res.overholds == (e.overhold ? 1 : 0));
	EXPECT_NEAR(res.accuracy, LnPercent(kWifeMaxPoints + e.points, 2), 1e-9);
	if (g_failures != before) {
		std::fprintf(stderr, "  in case: %s\n", label);
	}
}

// The standard hold and the inputs that play it up to the first release.
struct LnHold
{
	double rate = 1.0;
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;

	explicit LnHold(double rate_in)
	  : rate(rate_in)
	  , notes({ ChartNote{ 0, 1.0 * rate_in, 2.0 * rate_in, true, false } })
	  , inputs({ InputSample{ 0, 1.0 * rate_in, true } })
	{
	}

	auto Head() const -> double { return notes[0].head_sec; }
	auto Tail() const -> double { return notes[0].tail_sec; }
	// Song time at a given offset in ms from the tail, measured in chart time.
	auto AtOffset(double off_ms) const -> double
	{
		return Tail() + off_ms / 1000.0 * rate;
	}
	auto Chart(double sec) const -> double { return sec * rate; }
	void Release(double t) { inputs.push_back(InputSample{ 0, t, false }); }
	void Press(double t) { inputs.push_back(InputSample{ 0, t, true }); }
};

auto
LnSpec(int judge) -> RulesetSpec
{
	return RulesetSpec{ Family::Wife3Ln, judge, 8.0, true };
}

void
TestWife3LnParsingAndLabels()
{
	EXPECT(ParseFamily("wife3_ln") == Family::Wife3Ln);
	EXPECT(ParseFamily("WIFE3_LN") == Family::Wife3Ln);
	EXPECT(FamilyToString(Family::Wife3Ln) == "wife3_ln");
	for (Family fam : { Family::Wife3,
						Family::OsuManiaV1,
						Family::OsuManiaLazer,
						Family::EtternaSC,
						Family::Quaver,
						Family::Wife3Ln }) {
		const auto parsed = ParseFamily(FamilyToString(fam));
		EXPECT(parsed.has_value() && *parsed == fam);
	}

	const auto j4 = DescribeRuleset(LnSpec(4));
	EXPECT(j4.family == Family::Wife3Ln);
	EXPECT(j4.family_id == "wife3_ln");
	EXPECT(j4.judge == 4);
	EXPECT(j4.short_label == "LN J4");
	EXPECT(j4.full_label == "Wife3 LN J4");
	EXPECT(j4.tier_labels[0] == "W1" && j4.tier_labels[5] == "Miss");
	const auto j7 = DescribeRuleset(LnSpec(7));
	EXPECT(j7.short_label == "LN J7");
	EXPECT(j7.full_label == "Wife3 LN J7");
	EXPECT(DescribeRuleset(LnSpec(1)).judge == 4);
	EXPECT(DescribeRuleset(LnSpec(99)).judge == 9);

	// No two families share a short or a full label. Judges that give a family
	// the same label are one ruleset.
	std::vector<std::string> shorts;
	std::vector<std::string> fulls;
	std::vector<std::pair<Family, std::string>> seen;
	for (Family fam : { Family::Wife3,
						Family::OsuManiaV1,
						Family::OsuManiaLazer,
						Family::EtternaSC,
						Family::Quaver,
						Family::Wife3Ln }) {
		for (int judge = 0; judge <= 9; ++judge) {
			const auto meta =
			  DescribeRuleset(RulesetSpec{ fam, judge, 8.0, true });
			const std::pair<Family, std::string> key{ fam, meta.short_label };
			if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
				continue;
			}
			seen.push_back(key);
			EXPECT(std::find(shorts.begin(), shorts.end(), meta.short_label) ==
				   shorts.end());
			EXPECT(std::find(fulls.begin(), fulls.end(), meta.full_label) ==
				   fulls.end());
			shorts.push_back(meta.short_label);
			fulls.push_back(meta.full_label);
		}
	}
	EXPECT(std::count(shorts.begin(), shorts.end(), "QV LN") == 1);
	EXPECT(std::count(shorts.begin(), shorts.end(), "LN J4") == 1);
}

void
TestWife3LnTapOnlyMatchesWife3()
{
	const std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false }, { 1, 1.5, 1.5, false, false },
		{ 2, 2.0, 2.0, false, false }, { 1, 2.5, 2.5, false, true },
		{ 3, 3.0, 3.0, false, true },  { 0, 3.5, 3.5, false, false },
		{ 2, 4.0, 4.0, false, false }, { 3, 4.5, 4.5, false, false },
	};
	const std::vector<InputSample> inputs = {
		{ 0, 1.012, true },	 { 0, 1.050, false }, { 1, 1.450, true },
		{ 1, 1.600, false }, { 2, 2.100, true },  { 2, 2.150, false },
		{ 1, 2.500, true },	 { 1, 2.550, false }, { 0, 3.500, true },
		{ 0, 3.560, false }, { 3, 4.480, true },
	};
	for (int judge : { 4, 7 }) {
		for (double rate : { 1.0, 1.5 }) {
			std::vector<ChartNote> scaled = notes;
			for (auto& n : scaled) {
				n.head_sec *= rate;
				n.tail_sec *= rate;
			}
			std::vector<InputSample> scaled_in = inputs;
			for (auto& in : scaled_in) {
				in.time_sec *= rate;
			}
			std::vector<JudgementEvent> wife_evs;
			std::vector<JudgementEvent> ln_evs;
			EvaluationResult wife{};
			EvaluationResult ln{};
			EXPECT(RunLiveVsReplayCase(scaled,
									   scaled_in,
									   {},
									   rate,
									   8.0,
									   RulesetSpec{ Family::Wife3, judge },
									   &wife,
									   nullptr,
									   &wife_evs));
			EXPECT(RunLiveVsReplayCase(scaled,
									   scaled_in,
									   {},
									   rate,
									   8.0,
									   LnSpec(judge),
									   &ln,
									   nullptr,
									   &ln_evs));
			EXPECT(ln.valid && wife.valid);
			EXPECT(ln.counts == wife.counts);
			EXPECT(ln.release_counts == wife.release_counts);
			EXPECT(ln.mines_hit == wife.mines_hit && ln.mines_hit == 1);
			EXPECT(ln.hold_drops == 0 && ln.overholds == 0);
			EXPECT(ln.combo == wife.combo);
			EXPECT(ln.max_combo == wife.max_combo);
			EXPECT(ln.combo_breaks == wife.combo_breaks);
			EXPECT(ln.grade == wife.grade);
			// Equal accuracy over the same maximum means equal points.
			EXPECT(ln.accuracy == wife.accuracy);
			EXPECT(ln.mean_ms == wife.mean_ms && ln.sd_ms == wife.sd_ms);
			EXPECT(ln_evs.size() == wife_evs.size());
			for (size_t i = 0; i < std::min(ln_evs.size(), wife_evs.size());
				 ++i) {
				EXPECT(EventsMatch(ln_evs[i], wife_evs[i]));
			}
		}
	}
}

void
CheckFinalRelease(int judge, double rate, double off_ms)
{
	const double ts = Wife3TimingScale(judge);
	LnHold h(rate);
	const double t_rel = h.AtOffset(off_ms);
	h.Release(t_rel);
	std::vector<Stamped> evs;
	const auto res =
	  RunStamped(h.notes, h.inputs, rate, LnSpec(judge), h.Tail() + 1.0, evs);
	const double rel = LnRelMs(t_rel, h.Tail(), rate);
	char label[96];
	std::snprintf(label,
				  sizeof(label),
				  "final release J%d rate %.1f offset %.2f ms",
				  judge,
				  rate,
				  off_ms);
	LnExpect e;
	e.tier = LnTimedTier(rel, ts, false);
	e.points = LnTimedPoints(rel, ts, false);
	e.judged_sec = t_rel;
	ExpectLnRelease(label, evs, res, e);
	EXPECT(e.tier < 5);
}

void
TestWife3LnFinalReleases()
{
	for (double off :
		 { 0.0, 7.5, -7.5, 50.0, -50.0, -97.0, 97.5, 150.0, 269.0 }) {
		CheckFinalRelease(4, 1.0, off);
	}
	for (double off :
		 { 0.0, 3.75, -3.75, 50.0, -50.0, -57.0, 58.0, 135.0, 269.0 }) {
		CheckFinalRelease(7, 1.0, off);
	}
	for (double off : { -50.0, 150.0 }) {
		CheckFinalRelease(4, 1.5, off);
	}
}

// Releases 99 ms early at J4 (59 ms at J7) wait for a press; a release 96 ms
// (57 ms) early is final at once.
void
CheckSecondChance(int judge, double rate, double pending_ms, double final_ms)
{
	const double ts = Wife3TimingScale(judge);
	char label[96];
	{
		LnHold h(rate);
		const double t_rel = h.AtOffset(-pending_ms);
		h.Release(t_rel);
		h.Press(t_rel + 0.05 * rate);
		h.Release(h.Tail());
		std::vector<Stamped> evs;
		const auto res = RunStamped(
		  h.notes, h.inputs, rate, LnSpec(judge), h.Tail() + 1.0, evs);
		std::snprintf(label,
					  sizeof(label),
					  "pending then pressed J%d rate %.1f",
					  judge,
					  rate);
		LnExpect e;
		e.tier = kWife3LnBrokenReleaseTier;
		e.points = kWife3LnBrokenReleaseCap;
		e.judged_sec = h.Tail();
		ExpectLnRelease(label, evs, res, e);
		EXPECT(evs.size() == 2);
	}
	{
		LnHold h(rate);
		const double t_rel = h.AtOffset(-final_ms);
		h.Release(t_rel);
		h.Press(t_rel + 0.05 * rate);
		std::vector<Stamped> evs;
		const auto res = RunStamped(
		  h.notes, h.inputs, rate, LnSpec(judge), h.Tail() + 1.0, evs);
		const double rel = LnRelMs(t_rel, h.Tail(), rate);
		std::snprintf(
		  label, sizeof(label), "final at once J%d rate %.1f", judge, rate);
		LnExpect e;
		e.tier = LnTimedTier(rel, ts, false);
		e.points = LnTimedPoints(rel, ts, false);
		e.judged_sec = t_rel;
		ExpectLnRelease(label, evs, res, e);
		EXPECT(evs.size() == 2);
	}
}

void
TestWife3LnSecondChanceEdge()
{
	CheckSecondChance(4, 1.0, 99.0, 96.0);
	CheckSecondChance(7, 1.0, 59.0, 57.0);
	CheckSecondChance(4, 1.5, 99.0, 96.0);
}

void
TestWife3LnUnrescuedEarlyReleases()
{
	const double ts = Wife3TimingScale(4);
	// At the hold's end an early release that nobody followed is judged at the
	// offset it was made.
	{
		LnHold h(1.0);
		const double t_rel = h.AtOffset(-150.0);
		h.Release(t_rel);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		const double rel = LnRelMs(t_rel, h.Tail(), 1.0);
		LnExpect e;
		e.tier = LnTimedTier(rel, ts, false);
		e.points = LnTimedPoints(rel, ts, false);
		e.judged_sec = h.Tail();
		ExpectLnRelease("-150 ms, no press", evs, res, e);
		EXPECT(e.points < 0.0 && e.tier < 5);
	}
	// Earlier, the wait ends one grace after the release.
	{
		LnHold h(1.0);
		const double t_rel = h.AtOffset(-260.0);
		h.Release(t_rel);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		const double rel = LnRelMs(t_rel, h.Tail(), 1.0);
		LnExpect e;
		e.tier = LnTimedTier(rel, ts, false);
		e.points = LnTimedPoints(rel, ts, false);
		e.judged_sec = t_rel + kWifeHoldGraceSec;
		ExpectLnRelease("-260 ms, no press", evs, res, e);
		EXPECT(e.tier < 5);
	}
}

void
TestWife3LnWindowEdge()
{
	const double ts = Wife3TimingScale(4);
	{
		LnHold h(1.0);
		const double t_rel = h.AtOffset(-269.0);
		h.Release(t_rel);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		const double rel = LnRelMs(t_rel, h.Tail(), 1.0);
		LnExpect e;
		e.tier = LnTimedTier(rel, ts, false);
		e.points = LnTimedPoints(rel, ts, false);
		e.judged_sec = t_rel + kWifeHoldGraceSec;
		ExpectLnRelease("-269 ms, no press", evs, res, e);
		EXPECT(e.tier < 5);
	}
	{
		LnHold h(1.0);
		const double t_rel = h.AtOffset(-271.0);
		h.Release(t_rel);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		LnExpect e;
		e.tier = 5;
		e.points = kWifeMissWeight;
		e.drop = true;
		e.judged_sec = t_rel + kWifeHoldGraceSec;
		ExpectLnRelease("-271 ms, no press", evs, res, e);
	}
}

void
TestWife3LnSlipAndCatch()
{
	const double ts = Wife3TimingScale(4);
	// Let go at 1.5, pressed again at 1.6, released on time: capped at zero.
	{
		LiveSession live(LnHold(1.0).notes, 1.0, 8.0, LnSpec(4));
		const auto head = live.OnInput(0, 1.0, true);
		EXPECT(head.size() == 1 && head[0].tier == 0 && head[0].combo == 1);
		EXPECT(live.OnInput(0, 1.5, false).empty());
		auto snap = live.Snapshot();
		EXPECT(snap.combo == 1 && snap.combo_breaks == 0);
		EXPECT(snap.counts[0] == 1 && snap.hold_drops == 0);
		EXPECT((snap.release_counts == std::array<int32_t, 6>{}));
		EXPECT(live.OnInput(0, 1.6, true).empty());
		snap = live.Snapshot();
		EXPECT(snap.combo == 1 && snap.counts[0] == 1 && snap.hold_drops == 0);
		const auto rel = live.OnInput(0, 2.0, false);
		EXPECT(rel.size() == 1);
		if (rel.size() == 1) {
			EXPECT(rel[0].is_release && !rel[0].is_miss &&
				   !rel[0].is_hold_drop);
			EXPECT(rel[0].tier == kWife3LnBrokenReleaseTier);
			EXPECT(rel[0].combo == 2 && rel[0].combo_breaks == 0);
		}
		snap = live.Snapshot();
		EXPECT(snap.release_counts[kWife3LnBrokenReleaseTier] == 1);
		EXPECT(snap.combo == 2 && snap.max_combo == 2);
		EXPECT_NEAR(snap.accuracy,
					LnPercent(kWifeMaxPoints + kWife3LnBrokenReleaseCap, 2),
					1e-9);
	}
	// The last release at 1.85 is early again and nobody follows it: judged at
	// the hold's end on the curve, which is already below the cap.
	{
		LnHold h(1.0);
		LiveSession live(h.notes, 1.0, 8.0, LnSpec(4));
		live.OnInput(0, 1.0, true);
		EXPECT(live.OnInput(0, 1.5, false).empty());
		EXPECT(live.OnInput(0, 1.6, true).empty());
		auto snap = live.Snapshot();
		EXPECT(snap.combo == 1 && snap.combo_breaks == 0 &&
			   snap.counts[0] == 1);
		EXPECT(live.OnInput(0, 1.85, false).empty());
		EXPECT(live.AdvanceTo(1.999).empty());
		snap = live.Snapshot();
		EXPECT(snap.combo == 1 && snap.combo_breaks == 0 &&
			   snap.counts[0] == 1);
		EXPECT(snap.hold_drops == 0 && snap.overholds == 0);
		EXPECT((snap.release_counts == std::array<int32_t, 6>{}));
		const auto due = live.AdvanceTo(2.001);
		const int due_tier = LnTimedTier(LnRelMs(1.85, 2.0, 1.0), ts, true);
		EXPECT(due.size() == 1);
		if (due.size() == 1) {
			EXPECT(due[0].is_release && !due[0].is_hold_drop &&
				   due[0].tier == due_tier);
			EXPECT(due[0].combo == 0 && due[0].combo_breaks == 1);
		}
		snap = live.Snapshot();
		EXPECT(snap.release_counts[static_cast<size_t>(due_tier)] == 1);
		EXPECT(snap.hold_drops == 0 && snap.combo == 0 &&
			   snap.combo_breaks == 1);
	}
	{
		LnHold h(1.0);
		h.Release(1.5);
		h.Press(1.6);
		h.Release(1.85);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), 3.0, evs);
		const double rel = LnRelMs(1.85, h.Tail(), 1.0);
		EXPECT(LnTimedPoints(rel, ts, true) == LnTimedPoints(rel, ts, false));
		LnExpect e;
		e.tier = LnTimedTier(rel, ts, true);
		e.points = LnTimedPoints(rel, ts, true);
		e.judged_sec = h.Tail();
		ExpectLnRelease("slip, press, early release", evs, res, e);
		EXPECT(e.tier == 3);
		EXPECT(res.combo == 0 && res.combo_breaks == 1);
	}
	// A broken hold let go early a second time, caught again and released on
	// time stays at the cap, with one release judgment and no drop.
	{
		LnHold h(1.0);
		h.Release(1.5);
		h.Press(1.6);
		h.Release(1.7);
		h.Press(1.8);
		h.Release(2.0);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), 3.0, evs);
		LnExpect e;
		e.tier = kWife3LnBrokenReleaseTier;
		e.points = kWife3LnBrokenReleaseCap;
		e.judged_sec = h.Tail();
		ExpectLnRelease("two slips, released on time", evs, res, e);
		EXPECT(evs.size() == 2);
		EXPECT(res.combo == 2 && res.combo_breaks == 0);
	}
}

void
TestWife3LnMissedReleases()
{
	// Let go at 1.5 and never pressed again.
	for (double rate : { 1.0, 1.5 }) {
		LnHold h(rate);
		h.Release(h.Chart(1.5));
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, rate, LnSpec(4), h.Tail() + 1.0, evs);
		LnExpect e;
		e.tier = 5;
		e.points = kWifeMissWeight;
		e.drop = true;
		e.judged_sec = h.Chart(1.5) + kWifeHoldGraceSec * rate;
		ExpectLnRelease("let go, never pressed", evs, res, e);
		EXPECT(res.combo == 0 && res.combo_breaks == 1 && res.max_combo == 1);
	}
	// A press after the wait is a stray and changes nothing.
	{
		LnHold h(1.0);
		h.Release(1.5);
		h.Press(1.76);
		h.Release(1.9);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		LnExpect e;
		e.tier = 5;
		e.points = kWifeMissWeight;
		e.drop = true;
		e.judged_sec = 1.5 + kWifeHoldGraceSec;
		ExpectLnRelease("pressed after the wait", evs, res, e);
		EXPECT(evs.size() == 2);
	}
	// Never released: judged at the end of the release window.
	{
		LnHold h(1.0);
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, h.inputs, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		LnExpect e;
		e.tier = 5;
		e.points = kWifeMissWeight;
		e.overhold = true;
		e.judged_sec = h.Tail() + kWife3LnReleaseFactor * 180.0 / 1000.0;
		ExpectLnRelease("never released", evs, res, e);
		EXPECT(res.combo_breaks == 1);
	}
	// The head is never hit: both judgments are misses at the head's late edge.
	{
		const LnHold h(1.0);
		std::vector<InputSample> stray = { { 0, 1.5, true },
										   { 0, 2.0, false } };
		std::vector<Stamped> evs;
		const auto res =
		  RunStamped(h.notes, stray, 1.0, LnSpec(4), h.Tail() + 1.0, evs);
		EXPECT(evs.size() == 2);
		if (evs.size() == 2) {
			EXPECT(!evs[0].ev.is_release && evs[0].ev.is_miss &&
				   evs[0].ev.tier == 5 && !evs[0].ev.is_hold_drop);
			EXPECT(evs[1].ev.is_release && evs[1].ev.is_miss &&
				   evs[1].ev.tier == 5 && evs[1].ev.is_hold_drop &&
				   !evs[1].ev.is_overhold);
			EXPECT(std::abs(evs[0].t - 1.18) <= kLnTimeTolSec);
			EXPECT(std::abs(evs[1].t - 1.18) <= kLnTimeTolSec);
		}
		EXPECT(res.counts[5] == 2 && res.release_counts[5] == 1);
		EXPECT(res.hold_drops == 1 && res.overholds == 0);
		EXPECT_NEAR(res.accuracy, LnPercent(2.0 * kWifeMissWeight, 2), 1e-9);
		EXPECT(res.combo == 0 && res.max_combo == 0);
	}
	// The session ends while a release is pending, and while the key is held.
	{
		LnHold h(1.0);
		LiveSession pending(h.notes, 1.0, 8.0, LnSpec(4));
		pending.OnInput(0, 1.0, true);
		EXPECT(pending.OnInput(0, 1.5, false).empty());
		const auto fin = pending.Finish();
		EXPECT(fin.size() == 1 && fin[0].tier == 5 && fin[0].is_hold_drop &&
			   !fin[0].is_overhold);
		const auto snap = pending.Snapshot();
		EXPECT(snap.hold_drops == 1 && snap.overholds == 0);
		EXPECT_NEAR(
		  snap.accuracy, LnPercent(kWifeMaxPoints + kWifeMissWeight, 2), 1e-9);

		LiveSession held(h.notes, 1.0, 8.0, LnSpec(4));
		held.OnInput(0, 1.0, true);
		const auto fin_held = held.Finish();
		EXPECT(fin_held.size() == 1 && fin_held[0].tier == 5 &&
			   fin_held[0].is_overhold && !fin_held[0].is_hold_drop);
		const auto snap_held = held.Snapshot();
		EXPECT(snap_held.hold_drops == 0 && snap_held.overholds == 1);
		EXPECT_NEAR(snap_held.accuracy,
					LnPercent(kWifeMaxPoints + kWifeMissWeight, 2),
					1e-9);

		// A pending release in the band between the edges is judged on the
		// curve at the end of the session, not as a drop.
		LiveSession band(h.notes, 1.0, 8.0, LnSpec(4));
		band.OnInput(0, 1.0, true);
		EXPECT(band.OnInput(0, 1.85, false).empty());
		const auto fin_band = band.Finish();
		const double rel = LnRelMs(1.85, 2.0, 1.0);
		EXPECT(fin_band.size() == 1 && !fin_band[0].is_hold_drop &&
			   fin_band[0].tier == LnTimedTier(rel, 1.0, false));
		EXPECT(band.Snapshot().hold_drops == 0);
	}
}

void
TestWife3LnNextHeadOnTheKey()
{
	const std::vector<ChartNote> notes = {
		{ 0, 1.0, 2.0, true, false },
		{ 0, 2.1, 2.1, false, false },
	};
	const double ts = Wife3TimingScale(4);
	// The press hits the next head 170 ms early; the release that was waiting
	// is a miss, judged first.
	{
		LiveSession live(notes, 1.0, 8.0, LnSpec(4));
		live.OnInput(0, 1.0, true);
		EXPECT(live.OnInput(0, 1.7, false).empty());
		const auto evs = live.OnInput(0, 1.93, true);
		EXPECT(evs.size() == 2);
		if (evs.size() == 2) {
			EXPECT(evs[0].is_release && evs[0].is_miss && evs[0].tier == 5 &&
				   evs[0].is_hold_drop);
			EXPECT(!evs[1].is_release);
			const double head_off = LnRelMs(1.93, 2.1, 1.0);
			EXPECT_NEAR(evs[1].offset_ms, head_off, 1e-9);
			EXPECT(evs[1].tier == LnTapTier(head_off, ts));
		}
		const auto snap = live.Snapshot();
		EXPECT(snap.hold_drops == 1);
		EXPECT_NEAR(snap.accuracy,
					LnPercent(kWifeMaxPoints + kWifeMissWeight +
								Wife3Curve(LnRelMs(1.93, 2.1, 1.0), ts),
							  3),
					1e-9);
	}
	// A release 100 ms early is judged at its own offset when the next head is
	// hit, which is not a drop and not capped.
	{
		LiveSession live(notes, 1.0, 8.0, LnSpec(4));
		live.OnInput(0, 1.0, true);
		EXPECT(live.OnInput(0, 1.9, false).empty());
		const auto evs = live.OnInput(0, 1.95, true);
		EXPECT(evs.size() == 2);
		const double rel = LnRelMs(1.9, 2.0, 1.0);
		if (evs.size() == 2) {
			EXPECT(evs[0].is_release && !evs[0].is_hold_drop);
			EXPECT(evs[0].tier == LnTimedTier(rel, ts, false));
			EXPECT_NEAR(evs[0].offset_ms, rel, 1e-9);
			EXPECT(!evs[1].is_release);
		}
		const auto snap = live.Snapshot();
		EXPECT(snap.hold_drops == 0);
		const double release_points = LnTimedPoints(rel, ts, false);
		EXPECT(release_points < 0.0);
		EXPECT_NEAR(snap.accuracy,
					LnPercent(kWifeMaxPoints + release_points +
								Wife3Curve(LnRelMs(1.95, 2.1, 1.0), ts),
							  3),
					1e-9);
	}
}

void
TestWife3LnNoReplayFallback()
{
	const std::vector<double> offsets = { 0.004, -0.020, 0.050 };
	const auto ln =
	  EvaluateTapOffsetsFallback(offsets, 1, 2, 1, 1.0, 8.0, LnSpec(4));
	EXPECT(!ln.valid);
	EXPECT(ln.source == "tap_offsets");
	EXPECT(!ln.has_timed_ln);
	EXPECT(ln.metadata.family == Family::Wife3Ln);
	EXPECT(ln.metadata.full_label == "Wife3 LN J4");
	const auto wife = EvaluateTapOffsetsFallback(
	  offsets, 1, 2, 1, 1.0, 8.0, RulesetSpec{ Family::Wife3, 4 });
	EXPECT(wife.valid);
}

// A roll is judged under Wife3Ln exactly as under Wife3: no release judgment,
// a re-press inside the grace is free, a drop costs the flat drop weight.
void
TestWife3LnRollsMatchWife3()
{
	const std::vector<ChartNote> notes = {
		{ 0, 1.0, 1.0, false, false },
		{ 1, 2.0, 3.0, true, false, true },
		{ 2, 4.0, 5.0, true, false, true },
		{ 3, 6.0, 7.0, true, false, true },
		{ 0, 8.0, 9.0, true, false, true },
		{ 1, 10.0, 11.0, true, false, true },
		{ 2, 12.0, 13.0, true, false, true },
	};
	const std::vector<InputSample> inputs = {
		{ 0, 1.010, true },
		{ 0, 1.050, false },
		// let go early, pressed again inside the grace, released on time
		{ 1, 2.000, true },
		{ 1, 2.400, false },
		{ 1, 2.500, true },
		{ 1, 3.000, false },
		// pressed again after the grace
		{ 2, 4.000, true },
		{ 2, 4.300, false },
		{ 2, 4.700, true },
		{ 2, 5.000, false },
		// let go and never pressed again
		{ 3, 6.000, true },
		{ 3, 6.300, false },
		// held through the tail and released late
		{ 0, 8.000, true },
		{ 0, 9.100, false },
		// the roll at 10.0 gets no press at all; the roll at 12.0 is held 20 ms
		// past its end
		{ 2, 12.020, true },
		{ 2, 13.020, false },
	};
	for (int judge : { 4, 7 }) {
		for (double rate : { 1.0, 1.5 }) {
			std::vector<ChartNote> scaled = notes;
			for (auto& n : scaled) {
				n.head_sec *= rate;
				n.tail_sec *= rate;
			}
			std::vector<InputSample> scaled_in = inputs;
			for (auto& in : scaled_in) {
				in.time_sec *= rate;
			}
			std::vector<JudgementEvent> wife_evs;
			std::vector<JudgementEvent> ln_evs;
			EvaluationResult wife{};
			EvaluationResult ln{};
			EXPECT(RunLiveVsReplayCase(scaled,
									   scaled_in,
									   {},
									   rate,
									   8.0,
									   RulesetSpec{ Family::Wife3, judge },
									   &wife,
									   nullptr,
									   &wife_evs));
			EXPECT(RunLiveVsReplayCase(scaled,
									   scaled_in,
									   {},
									   rate,
									   8.0,
									   LnSpec(judge),
									   &ln,
									   nullptr,
									   &ln_evs));
			EXPECT(wife.hold_drops >= 3);
			EXPECT(ln.counts == wife.counts);
			EXPECT(ln.release_counts == wife.release_counts);
			EXPECT(ln.hold_drops == wife.hold_drops);
			EXPECT(ln.overholds == wife.overholds);
			EXPECT(ln.combo == wife.combo && ln.max_combo == wife.max_combo);
			EXPECT(ln.combo_breaks == wife.combo_breaks);
			EXPECT(ln.accuracy == wife.accuracy);
			EXPECT(ln.mean_ms == wife.mean_ms && ln.sd_ms == wife.sd_ms);
			EXPECT(ln_evs.size() == wife_evs.size());
			for (size_t i = 0; i < std::min(ln_evs.size(), wife_evs.size());
				 ++i) {
				EXPECT(EventsMatch(ln_evs[i], wife_evs[i]));
			}
		}
	}
}

// Only a true hold has a release of its own: the hold adds a release judgment
// and its maximum, the roll beside it adds neither.
void
TestWife3LnHoldBesideRoll()
{
	const double ts = Wife3TimingScale(4);
	const std::vector<ChartNote> notes = {
		{ 0, 1.0, 2.0, true, false, false },
		{ 1, 1.0, 2.0, true, false, true },
	};
	const std::vector<InputSample> inputs = {
		{ 0, 1.0, true },
		{ 1, 1.0, true },
		{ 0, 1.95, false },
		{ 1, 1.95, false },
	};
	std::vector<JudgementEvent> evs;
	EvaluationResult res{};
	EXPECT(RunLiveVsReplayCase(
	  notes, inputs, {}, 1.0, 8.0, LnSpec(4), &res, nullptr, &evs));
	int release_events = 0;
	for (const auto& e : evs) {
		if (e.is_release) {
			++release_events;
			EXPECT(e.col == 0);
		}
	}
	EXPECT(release_events == 1);
	int32_t release_total = 0;
	int32_t count_total = 0;
	for (size_t t = 0; t < 6; ++t) {
		release_total += res.release_counts[t];
		count_total += res.counts[t];
	}
	EXPECT(release_total == 1 && count_total == 3);
	EXPECT(res.hold_drops == 0 && res.overholds == 0);
	const double rel = LnRelMs(1.95, 2.0, 1.0);
	// The roll's release at 1.95 is 50 ms early, which Wife3 lets go for free.
	EXPECT_NEAR(
	  res.accuracy,
	  LnPercent(2.0 * kWifeMaxPoints + LnTimedPoints(rel, ts, false), 3),
	  1e-9);
}

// A chart of holds and taps whose inputs let go early, press again on both
// sides of the wait, run into the next head, and stop part way.
void
GenerateLnScenario(SplitMix64& rng,
				   double rate,
				   std::vector<ChartNote>& notes,
				   std::vector<InputSample>& inputs,
				   std::vector<double>& ticks)
{
	notes.clear();
	inputs.clear();
	ticks.clear();
	constexpr std::array<double, 6> kGaps = { 0.01,	 0.2,	 0.249,
											  0.250, 0.2505, 0.4 };
	const int cols = rng.NextInt(1, 4);
	for (int c = 0; c < cols; ++c) {
		double head = 0.4 + 0.1 * static_cast<double>(rng.NextInt(0, 4));
		double free_at = 0.0;
		const int count = rng.NextInt(2, 5);
		for (int i = 0; i < count; ++i) {
			const bool is_hold = rng.NextBool(0.75);
			const bool is_roll = is_hold && rng.NextBool(0.3);
			const double dur = is_hold ? rng.NextDouble(0.3, 1.2) * rate : 0.0;
			const double tail = head + dur;
			notes.push_back(
			  ChartNote{ c, head, tail, is_hold, false, is_roll });
			if (!rng.NextBool(0.10)) {
				double t = std::max(free_at + 0.005,
									head + rng.NextDouble(-0.12, 0.12) * rate);
				inputs.push_back(InputSample{ c, t, true });
				if (!is_hold) {
					t += rng.NextDouble(0.01, 0.06);
					inputs.push_back(InputSample{ c, t, false });
					free_at = t;
				} else {
					const int slips = rng.NextInt(0, 3);
					for (int s = 0; s < slips; ++s) {
						const double let_go =
						  t + rng.NextDouble(0.02, 0.5) * rate;
						if (let_go >= tail) {
							break;
						}
						inputs.push_back(InputSample{ c, let_go, false });
						const double gap =
						  rng.NextBool(0.5)
							? rng.NextDouble(0.01, 0.45) * rate
							: kGaps[static_cast<size_t>(rng.NextInt(0, 5))] *
								rate;
						t = let_go + gap;
						inputs.push_back(InputSample{ c, t, true });
					}
					if (rng.NextBool(0.12)) {
						free_at = t;
					} else {
						const double r = std::max(
						  t + 0.005, tail + rng.NextDouble(-0.32, 0.32) * rate);
						inputs.push_back(InputSample{ c, r, false });
						free_at = r;
					}
				}
			}
			head = tail + rng.NextDouble(0.02, 0.5) * rate;
		}
	}
	std::stable_sort(inputs.begin(),
					 inputs.end(),
					 [](const InputSample& a, const InputSample& b) {
						 return a.time_sec < b.time_sec;
					 });
	if (rng.NextBool(0.25)) {
		const double cutoff = rng.NextDouble(0.8, 3.0) * rate;
		inputs.erase(std::remove_if(inputs.begin(),
									inputs.end(),
									[cutoff](const InputSample& s) {
										return s.time_sec > cutoff;
									}),
					 inputs.end());
	}
	const int n_ticks = rng.NextInt(10, 50);
	for (int k = 0; k < n_ticks; ++k) {
		ticks.push_back(rng.NextDouble(0.0, 8.0) * rate);
	}
	std::sort(ticks.begin(), ticks.end());
}

// Every hold gets exactly one release judgment, whatever the inputs do, and
// at most one of a drop and an overhold.
void
TestWife3LnRandomReleases()
{
	constexpr int kNumRuns = 600;
	constexpr double kTimeoutSec = 8.0;
	SplitMix64 rng(0x5EEDF00DBA5EULL);
	const auto start = std::chrono::steady_clock::now();
	std::vector<ChartNote> notes;
	std::vector<InputSample> inputs;
	std::vector<double> ticks;
	for (int run = 0; run < kNumRuns; ++run) {
		const double elapsed = std::chrono::duration<double>(
								 std::chrono::steady_clock::now() - start)
								 .count();
		EXPECT(elapsed < kTimeoutSec);
		if (elapsed >= kTimeoutSec) {
			return;
		}
		const double rate = rng.NextDouble(0.5, 2.2);
		GenerateLnScenario(rng, rate, notes, inputs, ticks);
		const RulesetSpec spec{
			Family::Wife3Ln, rng.NextInt(4, 9), 8.0, rng.NextBool()
		};
		EvaluationResult live_res{};
		if (!RunLiveVsReplayCase(
			  notes, inputs, ticks, rate, 8.0, spec, &live_res)) {
			ShrinkAndPrintCounterexample(notes, inputs, ticks, rate, 8.0, spec);
			return;
		}
		// Every head is judged; only a true hold has a release of its own.
		int32_t holds = 0;
		int32_t rolls = 0;
		int32_t taps = 0;
		for (const auto& n : notes) {
			if (n.is_hold && n.is_roll) {
				++rolls;
			} else if (n.is_hold) {
				++holds;
			} else if (!n.is_mine) {
				++taps;
			}
		}
		int32_t release_total = 0;
		int32_t count_total = 0;
		for (size_t t = 0; t < 6; ++t) {
			release_total += live_res.release_counts[t];
			count_total += live_res.counts[t];
		}
		const bool invariant_ok =
		  release_total == holds &&
		  count_total == taps + holds + rolls + holds &&
		  live_res.hold_drops + live_res.overholds <= holds + rolls &&
		  live_res.overholds <= holds &&
		  live_res.release_counts[5] <=
			live_res.hold_drops + live_res.overholds;
		EXPECT(invariant_ok);
		if (!invariant_ok) {
			ShrinkAndPrintCounterexample(notes, inputs, ticks, rate, 8.0, spec);
			return;
		}
	}
}

void
TestOsuManiaLazerWindowScale()
{
	constexpr double kHrScale = 1.0 / 1.4;

	// Labels and window_scale sanitization.
	{
		const auto m1 = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 1.0 });
		EXPECT(m1.short_label == "LZ OD9");
		EXPECT(m1.full_label == "osu! Lazer OD9");
		EXPECT_NEAR(m1.window_scale, 1.0, 1e-9);

		const auto mHr = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, kHrScale });
		EXPECT(mHr.short_label == "LZ OD9 HR");
		EXPECT(mHr.full_label == "osu! Lazer OD9 HR");
		EXPECT_NEAR(mHr.window_scale, kHrScale, 1e-9);

		const auto m05 = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 0.5 });
		EXPECT(m05.short_label == "LZ OD9 0.5x");
		EXPECT(m05.full_label == "osu! Lazer OD9 (0.5x)");
		EXPECT_NEAR(m05.window_scale, 0.5, 1e-9);

		const auto m15 = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 1.5 });
		EXPECT(m15.short_label == "LZ OD9 1.5x");
		EXPECT(m15.full_label == "osu! Lazer OD9 (1.5x)");
		EXPECT_NEAR(m15.window_scale, 1.5, 1e-9);

		const auto mBad = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 0.0 });
		EXPECT_NEAR(mBad.window_scale, 1.0, 1e-9);
		EXPECT(mBad.short_label == "LZ OD9");

		const auto mNan = DescribeRuleset(RulesetSpec{
		  Family::OsuManiaLazer, 4, 9.0, false,
		  std::numeric_limits<double>::quiet_NaN() });
		EXPECT_NEAR(mNan.window_scale, 1.0, 1e-9);

		const auto mClampLo = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 0.02 });
		EXPECT_NEAR(mClampLo.window_scale, 0.1, 1e-9);
		const auto mClampHi = DescribeRuleset(
		  RulesetSpec{ Family::OsuManiaLazer, 4, 9.0, false, 5.0 });
		EXPECT_NEAR(mClampHi.window_scale, 2.0, 1e-9);

		const auto mNonLazer =
		  DescribeRuleset(RulesetSpec{ Family::OsuManiaV1, 4, 9.0, false, 0.5 });
		EXPECT_NEAR(mNonLazer.window_scale, 1.0, 1e-9);
	}

	// Pin exact tap window boundaries across OD 9 and OD 5 x {1.0, HR, 0.5}.
	struct Case
	{
		double od;
		double ws;
		std::array<double, 6> expected;
	};
	const std::array<Case, 6> cases = { {
	  { 9.0, 1.0, { 14.5, 37.5, 70.5, 100.5, 124.5, 161.5 } },
	  { 9.0, kHrScale, { 10.5, 26.5, 50.5, 71.5, 88.5, 161.5 } },
	  { 9.0, 0.5, { 7.5, 18.5, 35.5, 50.5, 62.5, 161.5 } },
	  { 5.0, 1.0, { 19.5, 49.5, 82.5, 112.5, 136.5, 173.5 } },
	  { 5.0, kHrScale, { 13.5, 35.5, 58.5, 80.5, 97.5, 173.5 } },
	  { 5.0, 0.5, { 9.5, 24.5, 41.5, 56.5, 68.5, 173.5 } },
	} };

	for (const auto& c : cases) {
		const RulesetSpec spec{ Family::OsuManiaLazer, 4, c.od, false, c.ws };
		for (int tier = 0; tier < 5; ++tier) {
			const double edge_ms = c.expected[static_cast<size_t>(tier)];
			const std::vector<ChartNote> note = {
				{ 0, 2.0, 2.0, false, false }
			};
			// Inside window -> tier
			const auto res_in = EvaluateReplay(
			  note,
			  { { 0, 2.0 + (edge_ms - 0.1) / 1000.0, true } },
			  1.0,
			  c.od,
			  spec);
			EXPECT(res_in.counts[static_cast<size_t>(tier)] == 1);

			// Just outside window -> tier + 1
			const auto res_out = EvaluateReplay(
			  note,
			  { { 0, 2.0 + (edge_ms + 0.1) / 1000.0, true } },
			  1.0,
			  c.od,
			  spec);
			EXPECT(res_out.counts[static_cast<size_t>(tier + 1)] == 1);
		}

		// Pin 1.5x hold release thresholds for MAX (tier 0) and 50/overhold (tier 4).
		const std::vector<ChartNote> hold = { { 0, 2.0, 3.0, true, false } };
		const double rel0_ms = c.expected[0] * 1.5;
		const double rel4_ms = c.expected[4] * 1.5;
		const auto rel0_in = EvaluateReplay(
		  hold,
		  { { 0, 2.0, true }, { 0, 3.0 + (rel0_ms - 0.1) / 1000.0, false } },
		  1.0,
		  c.od,
		  spec);
		EXPECT(rel0_in.release_counts[0] == 1 && rel0_in.overholds == 0);
		const auto rel0_out = EvaluateReplay(
		  hold,
		  { { 0, 2.0, true }, { 0, 3.0 + (rel0_ms + 0.1) / 1000.0, false } },
		  1.0,
		  c.od,
		  spec);
		EXPECT(rel0_out.release_counts[1] == 1 && rel0_out.overholds == 0);
		const auto rel4_in = EvaluateReplay(
		  hold,
		  { { 0, 2.0, true }, { 0, 3.0 + (rel4_ms - 0.1) / 1000.0, false } },
		  1.0,
		  c.od,
		  spec);
		EXPECT(rel4_in.release_counts[4] == 1 && rel4_in.overholds == 0);
		const auto rel4_over = EvaluateReplay(
		  hold,
		  { { 0, 2.0, true }, { 0, 3.0 + (rel4_ms + 0.5) / 1000.0, false } },
		  1.0,
		  c.od,
		  spec);
		EXPECT(rel4_over.release_counts[5] == 1 && rel4_over.overholds == 1);
	}

	// Unshrunk early-miss ceiling under ws < 1.0 (OD 9, ws=0.5: r5 = 161.5 ms).
	{
		const RulesetSpec spec{ Family::OsuManiaLazer, 4, 9.0, false, 0.5 };
		const std::vector<ChartNote> note = { { 0, 2.0, 2.0, false, false } };
		EvaluationResult claimed{};
		EXPECT(RunLiveVsReplayCase(
		  note,
		  { { 0, 1.850, true }, { 0, 1.860, false }, { 0, 2.000, true } },
		  { 1.9, 2.2 },
		  1.0,
		  9.0,
		  spec,
		  &claimed));
		EXPECT(claimed.counts[5] == 1 && claimed.counts[0] == 0);

		EvaluationResult unclaimed{};
		EXPECT(RunLiveVsReplayCase(
		  note,
		  { { 0, 1.835, true }, { 0, 1.845, false }, { 0, 2.000, true } },
		  { 1.9, 2.2 },
		  1.0,
		  9.0,
		  spec,
		  &unclaimed));
		EXPECT(unclaimed.counts[0] == 1 && unclaimed.counts[5] == 0);
	}

	// Widened early-miss ceiling under ws > 1.0 (OD 9, ws=1.5: r5 = 241.5 ms).
	{
		const RulesetSpec spec{ Family::OsuManiaLazer, 4, 9.0, false, 1.5 };
		const std::vector<ChartNote> note = { { 0, 2.0, 2.0, false, false } };
		EvaluationResult claimed{};
		EXPECT(RunLiveVsReplayCase(
		  note,
		  { { 0, 1.765, true }, { 0, 1.775, false }, { 0, 2.000, true } },
		  { 1.9, 2.3 },
		  1.0,
		  9.0,
		  spec,
		  &claimed));
		EXPECT(claimed.counts[5] == 1 && claimed.counts[0] == 0);
	}
}

} // namespace

int
main()
{
	TestMetadataAndParsing();
	TestWife3CurveHoldsAndMines();
	TestOsuManiaV1AndRateInvariance();
	TestOsuManiaLazer();
	TestEtternaSCAndQuaver();
	TestLiveEquivalenceAndFallback();
	TestMidLnBriefLetGoAndReholdParity();
	TestCleanV1ComboAndWife3Thresholds();
	TestBoundedRandomLiveReplayParity();
	TestOneMsMidLnDropAndReholdSingleCb();
	TestRapidMultiDropsAndMissedHeadMidBody();
	TestChordLnPartialDropAndWifeScBoundaries();
	TestRollsUnderOsuStyleRulesets();
	TestWife3LnParsingAndLabels();
	TestWife3LnTapOnlyMatchesWife3();
	TestWife3LnFinalReleases();
	TestWife3LnSecondChanceEdge();
	TestWife3LnUnrescuedEarlyReleases();
	TestWife3LnWindowEdge();
	TestWife3LnSlipAndCatch();
	TestWife3LnMissedReleases();
	TestWife3LnNextHeadOnTheKey();
	TestWife3LnNoReplayFallback();
	TestWife3LnRollsMatchWife3();
	TestWife3LnHoldBesideRoll();
	TestWife3LnRandomReleases();
	TestOsuManiaLazerWindowScale();
	if (g_failures > 0) {
		std::fprintf(stderr, "FAILED: %d assertions failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("PASS: all RulesetEngine unit tests passed\n");
	return EXIT_SUCCESS;
}
