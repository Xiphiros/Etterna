#include "RulesetEngine.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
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
	if (g_failures > 0) {
		std::fprintf(stderr, "FAILED: %d assertions failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("PASS: all RulesetEngine unit tests passed\n");
	return EXIT_SUCCESS;
}
