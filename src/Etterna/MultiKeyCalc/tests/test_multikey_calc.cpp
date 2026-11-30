#include "../MultiKeyCalc.h"
#include "golden_vectors.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {

struct MkcNoteEventFfi
{
	int32_t col;
	double head_ms;
	double tail_ms;
	uint8_t is_hold;
};

struct MkcProj7kSingle
{
	uint8_t valid;
	uint8_t thumb_right;
	double total_d;
	double total_stars;
	double level;
	double skill_stars[8];
};

struct MkcPolarisOsuResult
{
	uint8_t valid;
	uint8_t show_ln;
	double sunny_sr;
	double ln_sr;
	double ln_ratio;
	double rc_level;
	double ln_level;
	uint8_t rc_in_range;
	uint8_t ln_in_range;
	char est_diff[96];
};

extern "C" {
int32_t
mkc_eval_proj7k_single(const MkcNoteEventFfi* notes_ptr,
					   size_t notes_len,
					   double rate,
					   MkcProj7kSingle* out);
int32_t
mkc_eval_polaris_osu(const char* osu_ptr,
					 size_t osu_len,
					 double rate,
					 double od,
					 MkcPolarisOsuResult* out);
int
minacalc_0723_compute(int keycount,
					  float rate,
					  float goal,
					  const uint32_t* masks,
					  const float* times,
					  int rows,
					  float* out);
int
minacalc_0740_compute(int keycount,
					  float rate,
					  float goal,
					  const uint32_t* masks,
					  const float* times,
					  int rows,
					  float* out);
int
minacalc_0750_compute(int keycount,
					  float rate,
					  float goal,
					  const uint32_t* masks,
					  const float* times,
					  int rows,
					  float* out);
}

int g_failures = 0;

void
CheckTrue(bool cond, const char* msg)
{
	if (!cond) {
		std::fprintf(stderr, "[FAIL] %s\n", msg);
		++g_failures;
	}
}

void
CheckNear(double got, double want, double tol, const char* label)
{
	if (!std::isfinite(got) || std::fabs(got - want) > tol) {
		std::fprintf(stderr,
					 "[FAIL] %s: got=%.9f want=%.9f diff=%.9g tol=%.3g\n",
					 label,
					 got,
					 want,
					 std::fabs(got - want),
					 tol);
		++g_failures;
	}
}

void
TestSanitizeAndOd()
{
	using namespace MultiKeyCalc;
	CheckNear(NormalizeOd(-1.0), 8.0, 1e-12, "od_neg");
	CheckNear(NormalizeOd(std::numeric_limits<double>::quiet_NaN()),
			  8.0,
			  1e-12,
			  "od_nan");
	CheckNear(NormalizeOd(25.0), 20.0, 1e-12, "od_clamp_hi");
	CheckNear(NormalizeOd(6.5), 6.5, 1e-12, "od_keep");

	std::vector<NoteEvent> dirty = {
		{ 0, -50.0, -50.0, false },
		{ 0, -49.0, 200.0, true }, // < 2ms after -50 -> merged into hold
								   // [-50..200] shifted to [0..250]
		{ 0,
		  100.0,
		  100.0,
		  false }, // shifted to 150 -> clamps previous hold tail to 149.0
		{ 0, 102.0, 102.0, false }, // exactly 2.0ms after 100 -> NOT merged
		{ 1,
		  10.0,
		  10.5,
		  true }, // shifted to 60..60.5; next at 62 -> clamped to 60.5
		{ 1, 12.0, 12.0, false },
		{ 1,
		  12.5,
		  50.0,
		  true }, // < 2ms after 12.0 -> merged with hold tail 100
		{ 7, 50.0, 50.0, false }, // out-of-range col for 7K -> dropped
	};
	const auto clean = SanitizeNotes(7, dirty);
	CheckTrue(clean.size() == 5, "sanitize_count");
	if (clean.size() == 5) {
		CheckNear(clean[0].head_ms, 0.0, 1e-9, "shift_zero");
		CheckTrue(clean[0].col == 0 && clean[0].is_hold,
				  "merge_preserves_hold");
		CheckNear(clean[0].tail_ms, 149.0, 1e-9, "clamp_tail_to_next_minus_1");
		CheckNear(clean[1].head_ms, 60.0, 1e-9, "col1_first");
		CheckTrue(clean[2].col == 1 && clean[2].is_hold, "col1_merge_hold");
		CheckNear(clean[2].tail_ms, 100.0, 1e-9, "col1_merge_tail");
		CheckNear(clean[3].head_ms, 150.0, 1e-9, "col0_second");
		CheckNear(clean[4].head_ms, 152.0, 1e-9, "col0_2ms_kept");
	}

	// Stacked <2ms notes on a real chart must not spike or produce NaN/Inf.
	auto chart = MultiKeyCalcTest::GenerateSyntheticChart(3);
	chart.push_back(NoteEvent{ 0, 1000.5, 1000.5, false });
	chart.push_back(NoteEvent{ 0, 1001.0, 1001.0, false });
	const auto dan_clean =
	  EstimateDan(7, MultiKeyCalcTest::GenerateSyntheticChart(3), 1.0, 8.0);
	const auto dan_stacked = EstimateDan(7, chart, 1.0, 8.0);
	CheckTrue(dan_stacked.valid, "stacked_7k_valid");
	CheckNear(
	  dan_stacked.sunny_sr, dan_clean.sunny_sr, 1e-9, "stacked_7k_no_spike");
}

void
TestNativeMinaCalcDeterminism()
{
	auto run_ver = [](auto fn, int keycount, const char* name) {
		std::vector<uint32_t> masks(1200);
		std::vector<float> times(1200);
		const uint32_t full = (1u << keycount) - 1u;
		for (uint32_t i = 0; i < 1200; ++i) {
			uint32_t m = 1u << (i % keycount);
			if (i % 7 == 0)
				m = 0b1u | 0b100u;
			else if (i % 7 == 3)
				m = full & 0b1010u;
			else if (i % 7 == 5)
				m = 0b1u;
			masks[i] = m;
			times[i] = static_cast<float>(i) * 0.09f;
		}
		float first[8]{};
		CheckTrue(
		  fn(keycount, 1.0f, 0.93f, masks.data(), times.data(), 1200, first) !=
			0,
		  name);
		CheckTrue(std::isfinite(first[0]) && first[0] > 5.0f, name);
		std::vector<std::thread> threads;
		bool all_match = true;
		for (int t = 0; t < 4; ++t) {
			threads.emplace_back([&]() {
				float out[8]{};
				fn(
				  keycount, 1.0f, 0.93f, masks.data(), times.data(), 1200, out);
				if (std::memcmp(out, first, sizeof(first)) != 0) {
					all_match = false;
				}
			});
		}
		for (auto& th : threads)
			th.join();
		CheckTrue(all_match, name);
	};
	run_ver(minacalc_0723_compute, 4, "minacalc_0723_4k");
	run_ver(minacalc_0740_compute, 4, "minacalc_0740_4k");
	run_ver(minacalc_0750_compute, 7, "minacalc_0750_7k");
}

std::string
MakeOsuText(int32_t key_count,
			const std::vector<MultiKeyCalc::NoteEvent>& notes)
{
	std::string s = "osu file format v14\n\n[General]\nMode: "
					"3\n\n[Metadata]\nTitle:Chart\nVersion:Diff\n\n";
	s += "[Difficulty]\nCircleSize:" + std::to_string(key_count) +
		 "\nOverallDifficulty:8.0000\n\n";
	s += "[TimingPoints]\n0,500,4,1,0,100,1,0\n\n[HitObjects]\n";
	for (const auto& n : notes) {
		const int x =
		  static_cast<int>(std::floor(((n.col + 0.5) * 512.0) / key_count));
		if (n.is_hold && n.tail_ms > n.head_ms) {
			s += std::to_string(x) + ",192," +
				 std::to_string(static_cast<long long>(n.head_ms)) + ",128,0," +
				 std::to_string(static_cast<long long>(n.tail_ms)) +
				 ":0:0:0:0:\n";
		} else {
			s += std::to_string(x) + ",192," +
				 std::to_string(static_cast<long long>(n.head_ms)) +
				 ",1,0,0:0:0:0:\n";
		}
	}
	return s;
}

void
TestProj7kGoldenParity()
{
	using namespace MultiKeyCalc;
	using namespace MultiKeyCalcTest;
	constexpr int rate_indices[4] = { 0, 3, 8, 13 };
	for (int idx = 0; idx < 4; ++idx) {
		const int kind = 3 + idx;
		const auto notes = GenerateSyntheticChart(kind);
		std::vector<MkcNoteEventFfi> ffi;
		ffi.reserve(notes.size());
		for (const auto& n : notes) {
			ffi.push_back({ n.col,
							n.head_ms,
							n.tail_ms,
							static_cast<uint8_t>(n.is_hold ? 1 : 0) });
		}
		const auto sweep = SweepMultiKey14Rates(7, notes, 8.0);
		CheckTrue(sweep.valid, kGoldenCharts[kind].name);
		for (int r = 0; r < 4; ++r) {
			const auto& g = kGoldenProj7k[idx][r];
			MkcProj7kSingle single{};
			CheckTrue(mkc_eval_proj7k_single(
						ffi.data(), ffi.size(), g.rate, &single) != 0,
					  "proj7k_single");
			CheckTrue((single.thumb_right != 0) == g.thumb_right,
					  "proj7k_thumb_hand");
			CheckNear(single.total_d, g.total_d, 1e-4, "proj7k_total_d");
			CheckNear(
			  single.total_stars, g.total_stars, 1e-4, "proj7k_total_stars");
			CheckNear(single.level, g.level, 1e-4, "proj7k_level");
			const auto& row = sweep.rates[rate_indices[r]];
			CheckNear(row.overall, g.total_stars, 1e-4, "sweep7k_overall");
			for (int a = 0; a < 8; ++a) {
				CheckNear(
				  single.skill_stars[a], g.skills[a], 1e-4, "proj7k_skill_f64");
				CheckNear(row.axes[a], g.skills[a], 1e-4, "sweep7k_skill_f32");
			}
		}
	}
}

void
TestPolarisAndSunnyGoldenParity()
{
	using namespace MultiKeyCalc;
	using namespace MultiKeyCalcTest;
	for (const auto& g : kGoldenCharts) {
		const auto notes = GenerateSyntheticChart(g.kind);
		const auto d10 = EstimateDan(g.key_count, notes, 1.0, 8.0);
		const auto d13 = EstimateDan(g.key_count, notes, 1.3, 8.0);
		CheckTrue(d10.valid, g.name);
		CheckTrue(d13.valid, g.name);
		CheckNear(d10.sunny_sr, g.sunny_10, 1e-4, g.name);
		CheckNear(d13.sunny_sr, g.sunny_13, 1e-4, g.name);
		CheckNear(d10.ln_ratio, g.ln_ratio, 1e-6, g.name);
		CheckNear(d10.ln_sr, g.sw_ln_star_10, 1e-4, g.name);
		const std::string forbidden_phrase = std::string("Greek") + " Letter";
		CheckTrue(d10.regular_dan.full_title.find(forbidden_phrase) ==
					std::string::npos,
				  "no_greek_letter_text");
		if (d10.regular_dan.has_value) {
			CheckNear(
			  d10.regular_dan.clear_floor, 96.0, 1e-9, "clear_floor_96");
		}
	}
	for (int idx = 0; idx < 4; ++idx) {
		const int kind = 3 + idx;
		const auto notes = GenerateSyntheticChart(kind);
		const auto osu = MakeOsuText(7, notes);
		for (int r = 0; r < 4; ++r) {
			const auto& g = kGoldenPolaris[idx][r];
			MkcPolarisOsuResult pol{};
			CheckTrue(mkc_eval_polaris_osu(
						osu.data(), osu.size(), g.rate, 8.0, &pol) != 0,
					  "polaris_osu");
			CheckNear(pol.sunny_sr, g.sunny_sr, 1e-4, "polaris_sunny_sr");
			CheckNear(pol.rc_level, g.rc_level, 1e-4, "polaris_rc_level");
			CheckNear(pol.ln_level, g.ln_level, 1e-4, "polaris_ln_level");
			CheckTrue(std::strcmp(pol.est_diff, g.est_diff) == 0,
					  "polaris_est_diff_exact");
		}
	}
}

void
Test4kAnd6kPrismAndDan()
{
	using namespace MultiKeyCalc;
	using namespace MultiKeyCalcTest;

	// 4K Regular Rice, Chordjack, and Full-LN
	const auto d4_rc = EstimateDan(4, GenerateSyntheticChart(0), 1.0, 8.0);
	const auto d4_cj = EstimateDan(4, GenerateSyntheticChart(1), 1.0, 8.0);
	const auto d4_ln = EstimateDan(4, GenerateSyntheticChart(2), 1.0, 8.0);
	CheckTrue(d4_rc.valid && d4_rc.regular_dan.has_value &&
				d4_rc.category == "RC",
			  "4k_rc_valid");
	CheckTrue(d4_cj.valid && d4_cj.regular_dan.has_value &&
				d4_cj.regular_dan.raw_level > d4_rc.regular_dan.raw_level,
			  "4k_cj_harder_than_rc");
	CheckTrue(d4_ln.valid && d4_ln.show_ln && d4_ln.ln_dan.has_value() &&
				d4_ln.category == "LN",
			  "4k_ln_valid");
	CheckTrue(d4_cj.regular_dan.full_title.rfind("4K Regular", 0) == 0,
			  "4k_title_prefix");
	std::printf("[INFO] 4K RC: %s (raw=%.2f) | 4K CJ: %s (raw=%.2f) | 4K LN: "
				"%s (raw=%.2f)\n",
				d4_rc.regular_dan.full_title.c_str(),
				d4_rc.regular_dan.raw_level,
				d4_cj.regular_dan.full_title.c_str(),
				d4_cj.regular_dan.raw_level,
				d4_ln.ln_dan->full_title.c_str(),
				d4_ln.ln_dan->raw_level);

	// 6K Prism 14-rate sweep & Dan
	const auto s6_rc = SweepMultiKey14Rates(6, GenerateSyntheticChart(7), 8.0);
	const auto s6_ln = SweepMultiKey14Rates(6, GenerateSyntheticChart(8), 8.0);
	CheckTrue(s6_rc.valid && s6_rc.rates[3].overall > 0.0f &&
				s6_rc.rates[13].overall > s6_rc.rates[0].overall,
			  "6k_prism_rc_monotonic");
	CheckTrue(s6_ln.valid && s6_ln.rates[3].overall > 0.0f &&
				s6_ln.rates[3].axes[static_cast<int>(AxisPrism::Ln)] > 0.0f,
			  "6k_prism_ln_axis");
	const auto d6_rc = EstimateDan(6, GenerateSyntheticChart(7), 1.0, 8.0);
	const auto d6_ln = EstimateDan(6, GenerateSyntheticChart(8), 1.0, 8.0);
	CheckTrue(d6_rc.valid && d6_rc.regular_dan.has_value, "6k_dan_rc");
	CheckTrue(d6_ln.valid && d6_ln.show_ln && d6_ln.ln_dan.has_value(),
			  "6k_dan_ln");
	std::printf(
	  "[INFO] 6K RC: %s (Prism 1.0x=%.2f) | 6K LN: %s (Prism LN 1.0x=%.2f)\n",
	  d6_rc.regular_dan.full_title.c_str(),
	  s6_rc.rates[3].overall,
	  d6_ln.ln_dan->full_title.c_str(),
	  s6_ln.rates[3].axes[static_cast<int>(AxisPrism::Ln)]);
}

void
TestBoundsOverflowAnd10k()
{
	using namespace MultiKeyCalc;

	// Unbounded key_count and extreme negative/positive shift overflow.
	CheckTrue(SanitizeNotes(std::numeric_limits<int32_t>::max(),
							{ { 0, 100.0, 100.0, false } })
				.empty(),
			  "sanitize_int32_max_keys");
	const auto shifted = SanitizeNotes(
	  4, { { 0, -1.0e308, -1.0e308, false }, { 1, 1.0e308, 1.0e308, false } });
	CheckTrue(shifted.size() == 1 && std::isfinite(shifted[0].head_ms) &&
				std::isfinite(shifted[0].tail_ms),
			  "sanitize_shift_overflow_finite");

	// Huge timestamp outlier (2e13 ms) and tiny rate (1e-10) must not
	// OOM/abort.
	const std::vector<NoteEvent> huge = { { 0, 0.0, 0.0, false },
										  { 1, 2.0e13, 2.0e13, false } };
	CheckTrue(!SweepMultiKey14Rates(6, huge, 8.0).valid,
			  "sweep_huge_time_reject");
	CheckTrue(!EstimateDan(4, huge, 1.0, 8.0).valid, "dan_huge_time_reject");
	const auto tiny_rate =
	  EstimateDan(4, MultiKeyCalcTest::GenerateSyntheticChart(0), 1.0e-10, 8.0);
	CheckTrue(std::isfinite(tiny_rate.sunny_sr) &&
				std::isfinite(tiny_rate.regular_dan.raw_level),
			  "dan_tiny_rate_clamped_safe");

	// mkc_eval_proj7k_single: finite level on 1-note input, zeroed *out on bad
	// rate.
	const MkcNoteEventFfi one_note[1] = { { 0, 1000.0, 1000.0, 0 } };
	MkcProj7kSingle p1{};
	std::memset(&p1, 0xFF, sizeof(p1));
	CheckTrue(mkc_eval_proj7k_single(one_note, 1, 1.0, &p1) != 0,
			  "proj7k_one_note_ok");
	CheckTrue(std::isfinite(p1.level) && std::isfinite(p1.total_stars),
			  "proj7k_one_note_finite_level");
	std::memset(&p1, 0xFF, sizeof(p1));
	CheckTrue(mkc_eval_proj7k_single(one_note, 1, 0.0, &p1) == 0 &&
				p1.valid == 0,
			  "proj7k_bad_rate_zeroed");

	// 10K fallback Dan returns continuous monotonic raw_level across rates.
	std::vector<NoteEvent> notes_10k;
	for (int i = 0; i < 400; ++i) {
		const double t = 1000.0 + i * 95.0;
		notes_10k.push_back({ i % 10, t, t, false });
		if (i % 3 == 0) {
			notes_10k.push_back({ (i + 5) % 10, t, t, false });
		}
	}
	const auto d10_08 = EstimateDan(10, notes_10k, 0.8, 8.0);
	const auto d10_10 = EstimateDan(10, notes_10k, 1.0, 8.0);
	const auto d10_13 = EstimateDan(10, notes_10k, 1.3, 8.0);
	CheckTrue(d10_08.valid && d10_10.valid && d10_13.valid, "10k_dan_valid");
	CheckTrue(d10_08.regular_dan.raw_level < d10_10.regular_dan.raw_level &&
				d10_10.regular_dan.raw_level < d10_13.regular_dan.raw_level,
			  "10k_dan_monotonic_raw_level");
}

void
RunBenchmarks()
{
	using namespace MultiKeyCalc;
	using Clock = std::chrono::steady_clock;

	// 2000-note 7K mixed chart for 14-rate Proj7k sweep benchmark.
	std::vector<NoteEvent> bench_7k;
	bench_7k.reserve(2000);
	for (int i = 0; i < 2000; ++i) {
		const double t = 1000.0 + i * 75.0;
		const int c = (i * 2) % 7;
		const bool hold = (i % 3 == 0);
		bench_7k.push_back({ c, t, hold ? t + 210.0 : t, hold });
	}
	auto t0 = Clock::now();
	const auto sw7 = SweepMultiKey14Rates(7, bench_7k, 8.0);
	auto t1 = Clock::now();
	const double ms_proj7k_14 =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();
	CheckTrue(sw7.valid, "bench_7k_valid");

	t0 = Clock::now();
	const auto sw6 =
	  SweepMultiKey14Rates(6, MultiKeyCalcTest::GenerateSyntheticChart(8), 8.0);
	t1 = Clock::now();
	const double ms_prism_14 =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();
	CheckTrue(sw6.valid, "bench_6k_valid");

	t0 = Clock::now();
	const auto dan7 =
	  EstimateDan(7, MultiKeyCalcTest::GenerateSyntheticChart(4), 1.0, 8.0);
	t1 = Clock::now();
	const double ms_polaris =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();
	CheckTrue(dan7.valid, "bench_polaris_valid");

	t0 = Clock::now();
	const auto dan4 =
	  EstimateDan(4, MultiKeyCalcTest::GenerateSyntheticChart(1), 1.0, 8.0);
	t1 = Clock::now();
	const double ms_dan4 =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();
	CheckTrue(dan4.valid, "bench_dan4_valid");

	std::printf(
	  "[BENCH] Proj7k 14-rate (2000n 7K): %.2f ms | Prism 14-rate (720n 6K): "
	  "%.2f ms | Polaris 7K Dan: %.2f ms | 4K Dan (Mixed v3.0): %.2f ms\n",
	  ms_proj7k_14,
	  ms_prism_14,
	  ms_polaris,
	  ms_dan4);
}

} // namespace

int
main()
{
	TestSanitizeAndOd();
	TestNativeMinaCalcDeterminism();
	TestProj7kGoldenParity();
	TestPolarisAndSunnyGoldenParity();
	Test4kAnd6kPrismAndDan();
	TestBoundsOverflowAnd10k();
	RunBenchmarks();
	if (g_failures > 0) {
		std::fprintf(stderr, "[ERROR] %d assertion(s) failed.\n", g_failures);
		return 1;
	}
	std::printf("[SUCCESS] All MultiKeyCalc differential parity and unit tests "
				"passed.\n");
	return 0;
}
