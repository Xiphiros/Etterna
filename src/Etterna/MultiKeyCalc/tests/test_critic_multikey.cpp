#include "../MultiKeyCalc.h"
#include "golden_vectors.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <random>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using MultiKeyCalc::DanBadge;
using MultiKeyCalc::DanEstimate;
using MultiKeyCalc::EstimateDan;
using MultiKeyCalc::kAxisCount;
using MultiKeyCalc::kRateCount;
using MultiKeyCalc::NormalizeOd;
using MultiKeyCalc::NoteEvent;
using MultiKeyCalc::SanitizeNotes;
using MultiKeyCalc::Sweep14Result;
using MultiKeyCalc::SweepMultiKey14Rates;

struct MkcNoteEventFfi
{
	int32_t col;
	double head_ms;
	double tail_ms;
	uint8_t is_hold;
};

struct MkcRateRowFfi
{
	float overall;
	float axes[8];
};

struct MkcSweep14ResultFfi
{
	uint8_t valid;
	double ln_ratio;
	MkcRateRowFfi rates[14];
};

struct MkcDanHalfFfi
{
	uint8_t has_value;
	double raw_level;
	double clear_floor;
	char symbol_key[32];
	char display_symbol[32];
	char modifier[8];
	char full_title[96];
};

struct MkcDanResultFfi
{
	uint8_t valid;
	uint8_t show_ln;
	char category[8];
	double ln_ratio;
	double sunny_sr;
	double ln_sr;
	MkcDanHalfFfi regular_dan;
	MkcDanHalfFfi ln_dan;
};

struct MkcPolarisOsuResultFfi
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
mkc_sweep_14_rates(int32_t key_count,
				   const MkcNoteEventFfi* notes_ptr,
				   size_t notes_len,
				   double od,
				   MkcSweep14ResultFfi* out);
int32_t
mkc_estimate_dan(int32_t key_count,
				 const MkcNoteEventFfi* notes_ptr,
				 size_t notes_len,
				 double rate,
				 double od,
				 MkcDanResultFfi* out);
int32_t
mkc_eval_polaris_osu(const char* osu_ptr,
					 size_t osu_len,
					 double rate,
					 double od,
					 MkcPolarisOsuResultFfi* out);
}

std::atomic<int> g_failures{ 0 };

void
RecordFailure(const std::string& msg)
{
	std::fprintf(stderr, "[FAIL] %s\n", msg.c_str());
	std::fflush(stderr);
	g_failures.fetch_add(1, std::memory_order_relaxed);
}

bool
ContainsCaseInsensitive(const std::string& haystack, const char* needle)
{
	std::string lower;
	lower.reserve(haystack.size());
	for (unsigned char c : haystack) {
		lower.push_back(static_cast<char>(std::tolower(c)));
	}
	return lower.find(needle) != std::string::npos;
}

bool
ValidateSweepFiniteAndBounded(const Sweep14Result& sw, std::string* reason)
{
	if (!std::isfinite(sw.ln_ratio) || sw.ln_ratio < 0.0 ||
		sw.ln_ratio > 1.0 + 1e-9) {
		if (reason)
			*reason = "non-finite or out-of-range Sweep14Result::ln_ratio";
		return false;
	}
	for (int r = 0; r < kRateCount; ++r) {
		const float ov = sw.rates[static_cast<size_t>(r)].overall;
		if (!std::isfinite(ov) || ov < 0.0f) {
			if (reason)
				*reason =
				  "non-finite or negative Sweep14Result::overall at rate idx " +
				  std::to_string(r);
			return false;
		}
		for (int a = 0; a < kAxisCount; ++a) {
			const float ax =
			  sw.rates[static_cast<size_t>(r)].axes[static_cast<size_t>(a)];
			if (!std::isfinite(ax) || ax < 0.0f) {
				if (reason)
					*reason = "non-finite or negative Sweep14Result::axis";
				return false;
			}
		}
	}
	return true;
}

bool
HasForbiddenDanWording(const std::string& s)
{
	const std::string banned = std::string("greek") + " " + "letter";
	return ContainsCaseInsensitive(s, banned.c_str()) ||
		   ContainsCaseInsensitive(s, "greek");
}

bool
ValidateDanBadge(const DanBadge& b, std::string* reason)
{
	if (!std::isfinite(b.raw_level) || !std::isfinite(b.clear_floor) ||
		b.clear_floor < 0.0) {
		if (reason)
			*reason = "non-finite DanBadge numeric field";
		return false;
	}
	for (const std::string* s :
		 { &b.symbol_key, &b.display_symbol, &b.modifier, &b.full_title }) {
		if (HasForbiddenDanWording(*s)) {
			if (reason)
				*reason = "forbidden Dan wording in DanBadge: " + *s;
			return false;
		}
	}
	if (b.has_value && (b.symbol_key.empty() || b.full_title.empty())) {
		if (reason)
			*reason =
			  "empty symbol_key or full_title when DanBadge::has_value is true";
		return false;
	}
	return true;
}

bool
ValidateDanEstimate(const DanEstimate& d, std::string* reason)
{
	if (!std::isfinite(d.ln_ratio) || d.ln_ratio < 0.0 ||
		d.ln_ratio > 1.0 + 1e-9 || !std::isfinite(d.sunny_sr) ||
		d.sunny_sr < 0.0 || !std::isfinite(d.ln_sr) || d.ln_sr < 0.0) {
		if (reason)
			*reason = "non-finite or out-of-range DanEstimate SR/ratio";
		return false;
	}
	if (ContainsCaseInsensitive(d.category, "greek")) {
		if (reason)
			*reason = "forbidden wording in DanEstimate::category";
		return false;
	}
	if (!ValidateDanBadge(d.regular_dan, reason)) {
		return false;
	}
	if (d.ln_dan.has_value() && !ValidateDanBadge(*d.ln_dan, reason)) {
		return false;
	}
	return true;
}

void
PrintMinimalCounterexample(const char* tag,
						   int32_t key_count,
						   double rate,
						   double od,
						   const std::vector<NoteEvent>& notes,
						   const std::string& reason)
{
	std::fprintf(stderr,
				 "[COUNTEREXAMPLE] %s | reason=%s | key_count=%d rate=%.6g "
				 "od=%.6g notes=%zu\n",
				 tag,
				 reason.c_str(),
				 key_count,
				 rate,
				 od,
				 notes.size());
	for (size_t i = 0; i < std::min<size_t>(notes.size(), 16); ++i) {
		std::fprintf(
		  stderr,
		  "  note[%zu] = {col=%d, head_ms=%.6f, tail_ms=%.6f, is_hold=%d}\n",
		  i,
		  notes[i].col,
		  notes[i].head_ms,
		  notes[i].tail_ms,
		  notes[i].is_hold ? 1 : 0);
	}
	std::fflush(stderr);
}

std::vector<NoteEvent>
ShrinkNotes(const std::vector<NoteEvent>& initial,
			const std::function<bool(const std::vector<NoteEvent>&)>& fails)
{
	constexpr int kMaxShrinkProbes = 24;
	int probes = 0;
	std::vector<NoteEvent> cur = initial;
	size_t gran = 2;
	while (cur.size() >= 2 && gran <= cur.size() && probes < kMaxShrinkProbes) {
		const size_t chunk = std::max<size_t>(1, cur.size() / gran);
		bool reduced = false;
		for (size_t pos = 0; pos < cur.size() && probes < kMaxShrinkProbes;
			 pos += chunk) {
			std::vector<NoteEvent> cand;
			cand.reserve(cur.size());
			cand.insert(cand.end(),
						cur.begin(),
						cur.begin() + static_cast<ptrdiff_t>(pos));
			const size_t end = std::min(cur.size(), pos + chunk);
			cand.insert(
			  cand.end(), cur.begin() + static_cast<ptrdiff_t>(end), cur.end());
			++probes;
			if (fails(cand)) {
				cur = std::move(cand);
				reduced = true;
				break;
			}
		}
		if (!reduced) {
			if (chunk == 1)
				break;
			gran *= 2;
		}
	}
	return cur;
}

bool
RunInBulkheadMs(int timeout_ms,
				const std::function<bool()>& fn,
				std::string* reason)
{
	const pid_t pid = ::fork();
	if (pid < 0) {
		if (reason)
			*reason = "fork failed";
		return false;
	}
	if (pid == 0) {
		rlimit rl{};
		rl.rlim_cur = 1536ULL * 1024ULL * 1024ULL;
		rl.rlim_max = 1536ULL * 1024ULL * 1024ULL;
		(void)::setrlimit(RLIMIT_AS, &rl);
		const bool ok = fn();
		std::_Exit(ok ? 0 : 2);
	}
	const auto deadline =
	  std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
	int status = 0;
	while (true) {
		const pid_t w = ::waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
				return true;
			}
			if (WIFSIGNALED(status)) {
				if (reason)
					*reason = "child killed by signal " +
							  std::to_string(WTERMSIG(status));
			} else {
				if (reason)
					*reason = "child exited with status " +
							  std::to_string(WEXITSTATUS(status));
			}
			return false;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			(void)::kill(pid, SIGKILL);
			(void)::waitpid(pid, &status, 0);
			if (reason)
				*reason = "exceeded bulkhead timeout (" +
						  std::to_string(timeout_ms) + " ms)";
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}

bool
CheckChartAllApis(int32_t kc,
				  const std::vector<NoteEvent>& notes,
				  double rate,
				  double od,
				  std::string* reason)
{
	const auto clean = SanitizeNotes(kc, notes);
	for (size_t i = 0; i < clean.size(); ++i) {
		if (clean[i].col < 0 || clean[i].col >= kc ||
			!std::isfinite(clean[i].head_ms) ||
			!std::isfinite(clean[i].tail_ms) || clean[i].head_ms < 0.0 ||
			(clean[i].is_hold && clean[i].tail_ms <= clean[i].head_ms) ||
			(!clean[i].is_hold && clean[i].tail_ms != clean[i].head_ms)) {
			if (reason)
				*reason = "SanitizeNotes postcondition violated";
			return false;
		}
	}
	const auto sw = SweepMultiKey14Rates(kc, notes, od);
	if (!ValidateSweepFiniteAndBounded(sw, reason)) {
		return false;
	}
	if ((kc < 4 || kc > 10 || kc == 4 || kc == 5 || kc == 9 || kc == 10 ||
		 clean.empty()) &&
		sw.valid) {
		if (reason)
			*reason = "SweepMultiKey14Rates unexpectedly valid for "
					  "unsupported/empty chart";
		return false;
	}
	const auto dan = EstimateDan(kc, notes, rate, od);
	if (!ValidateDanEstimate(dan, reason)) {
		return false;
	}
	if ((kc < 4 || kc > 10 || kc == 5 || kc == 9 || clean.size() < 2) &&
		dan.valid) {
		if (reason)
			*reason =
			  "EstimateDan unexpectedly valid for unsupported/tiny chart";
		return false;
	}
	return true;
}

void
TestDeterministicChaosAndFuzz()
{
	const double nan_v = std::numeric_limits<double>::quiet_NaN();
	const double inf_v = std::numeric_limits<double>::infinity();
	const std::array<int32_t, 12> kcs = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 16
	};
	const std::array<double, 7> ods = { -10.0, 0.0,	  8.0,	20.0,
										25.0,  nan_v, inf_v };
	const std::array<double, 7> rates = { 0.05, 0.5,   1.0,	  2.0,
										  5.0,	nan_v, -inf_v };

	// Empty and 1-note charts across unsupported and supported keycounts.
	const std::vector<std::vector<NoteEvent>> tiny_cases = {
		{},
		{ { 0, 1000.0, 1000.0, false } },
		{ { 0, 1000.0, 2200.0, true } },
		{ { 0, -5000.0, -5200.0, true } },
		{ { 0, 1e8, 1e8 + 500.0, true } },
		{ { -3, 500.0, 500.0, false }, { 99, 600.0, 900.0, true } },
		{ { 0, nan_v, 100.0, false },
		  { 1, 100.0, inf_v, true },
		  { 2, -inf_v, 0.0, false } },
	};
	for (int32_t kc : kcs) {
		for (const auto& notes : tiny_cases) {
			std::string reason;
			if (!CheckChartAllApis(kc, notes, 1.0, 8.0, &reason)) {
				PrintMinimalCounterexample(
				  "tiny_edge", kc, 1.0, 8.0, notes, reason);
				RecordFailure("tiny_edge: " + reason);
			}
		}
	}

	// Dense <2ms stacked jacks, inverted tails, negative offsets, and extreme
	// rate/OD sweeps.
	std::vector<NoteEvent> dense_jack;
	for (int i = 0; i < 80; ++i) {
		const double h = -2000.0 + i * 0.75;
		dense_jack.push_back(
		  { i % 12 - 2, h, (i % 2 == 0) ? (h - 50.0) : (h + 400.0), true });
	}
	for (int32_t kc : { 1, 3, 4, 5, 6, 7, 8, 9, 16 }) {
		for (double r : rates) {
			for (double od : ods) {
				std::string reason;
				if (!CheckChartAllApis(kc, dense_jack, r, od, &reason)) {
					PrintMinimalCounterexample(
					  "dense_jack_rate_od", kc, r, od, dense_jack, reason);
					RecordFailure("dense_jack_rate_od: " + reason);
					return;
				}
			}
		}
	}

	// Huge timestamps (0..1e8 ms) combined with extreme rates (0.05..5.0)
	// inside bulkhead, including >= 100 pure-rice 4K notes hitting
	// XDC1/Roxy/vibro cycle scanners at 1e8 ms.
	std::vector<NoteEvent> huge_span = { { 0, 0.0, 0.0, false } };
	std::vector<NoteEvent> huge_offset;
	std::vector<NoteEvent> huge_rice_fast = { { 0, 0.0, 0.0, false } };
	std::vector<NoteEvent> huge_rice_offset_only;
	std::vector<NoteEvent> huge_4k_quad_cycle = { { 0, 0.0, 0.0, false } };
	for (int k = 0; k < 12; ++k) {
		const double qt = 1e8 - 100.0 + k * 4.0;
		for (int c = 0; c < 4; ++c) {
			huge_4k_quad_cycle.push_back({ c, qt, qt, false });
		}
	}
	for (int i = 0; i < 64; ++i) {
		const double t = 1e8 - 4000.0 + i * 55.0;
		huge_span.push_back(
		  { i % 4, t, (i % 3 == 0) ? (t + 220.0) : t, i % 3 == 0 });
		huge_offset.push_back(
		  { i % 7, t, (i % 3 == 0) ? (t + 220.0) : t, i % 3 == 0 });
	}
	for (int i = 0; i < 110; ++i) {
		const double t = 1e8 - 8000.0 + i * 3.5;
		huge_rice_fast.push_back({ i % 4, t, t, false });
		huge_rice_fast.push_back({ (i + 2) % 4, t, t, false });
		huge_rice_offset_only.push_back({ i % 4, t, t, false });
		huge_rice_offset_only.push_back({ (i + 2) % 4, t, t, false });
	}
	for (int32_t kc : { 4, 6, 7, 8 }) {
		for (double r : { 0.05, 1.0, 5.0 }) {
			for (const auto* chart : { &huge_span,
									   &huge_offset,
									   &huge_rice_fast,
									   &huge_rice_offset_only,
									   &huge_4k_quad_cycle }) {
				std::string reason;
				const bool ok = RunInBulkheadMs(
				  2500,
				  [&]() {
					  std::string inner;
					  return CheckChartAllApis(kc, *chart, r, 8.0, &inner);
				  },
				  &reason);
				if (!ok) {
					const auto min_c = ShrinkNotes(
					  *chart, [&](const std::vector<NoteEvent>& cand) {
						  std::string r2;
						  return !RunInBulkheadMs(
							400,
							[&]() {
								std::string inner;
								return CheckChartAllApis(
								  kc, cand, r, 8.0, &inner);
							},
							&r2);
					  });
					PrintMinimalCounterexample(
					  "huge_timestamp_1e8", kc, r, 8.0, min_c, reason);
					RecordFailure("huge_timestamp_1e8: " + reason);
					return;
				}
			}
		}
	}
}

void
TestBoundedPrngChaos()
{
	constexpr int kMaxCases = 200;
	constexpr double kSuiteTimeoutMs = 9500.0;
	std::mt19937_64 rng(0xC0FFEE4251CE02ULL);
	const std::array<int32_t, 11> kc_pool = {
		1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 16
	};
	const double nan_v = std::numeric_limits<double>::quiet_NaN();
	const double inf_v = std::numeric_limits<double>::infinity();
	const auto suite_start = std::chrono::steady_clock::now();

	for (int iter = 0; iter < kMaxCases; ++iter) {
		const double elapsed_ms =
		  std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - suite_start)
			.count();
		if (elapsed_ms > kSuiteTimeoutMs) {
			RecordFailure("PRNG fuzz suite exceeded timeout budget (" +
						  std::to_string(elapsed_ms) + " ms)");
			return;
		}

		const int32_t kc = kc_pool[rng() % kc_pool.size()];
		const size_t n_notes = static_cast<size_t>(rng() % 72);
		const int time_mode = static_cast<int>(rng() % 4);
		double rate = 1.0;
		switch (rng() % 6) {
			case 0:
				rate =
				  0.05 + std::uniform_real_distribution<double>(0.0, 0.45)(rng);
				break;
			case 1:
				rate = std::uniform_real_distribution<double>(0.5, 2.5)(rng);
				break;
			case 2:
				rate = std::uniform_real_distribution<double>(2.5, 5.0)(rng);
				break;
			case 3:
				rate = 0.0;
				break;
			case 4:
				rate = nan_v;
				break;
			default:
				rate = -1.5;
				break;
		}
		double od = 8.0;
		switch (rng() % 5) {
			case 0:
				od = std::uniform_real_distribution<double>(-10.0, 20.0)(rng);
				break;
			case 1:
				od = 20.0;
				break;
			case 2:
				od = 0.0;
				break;
			case 3:
				od = nan_v;
				break;
			default:
				od = inf_v;
				break;
		}

		std::vector<NoteEvent> notes;
		notes.reserve(n_notes);
		double cursor =
		  (time_mode == 0) ? -5000.0 : ((time_mode == 3) ? 1e8 - 6000.0 : 0.0);
		for (size_t i = 0; i < n_notes; ++i) {
			const int32_t col = static_cast<int32_t>(rng() % 20) - 3;
			if (time_mode == 2) {
				cursor =
				  std::uniform_real_distribution<double>(-1000.0, 1e8)(rng);
			} else {
				cursor +=
				  std::uniform_real_distribution<double>(-1.5, 140.0)(rng);
			}
			const bool hold = (rng() % 3) != 0;
			const double delta =
			  std::uniform_real_distribution<double>(-200.0, 600.0)(rng);
			notes.push_back({ col, cursor, cursor + delta, hold });
		}

		std::string reason;
		const bool ok = RunInBulkheadMs(
		  2000,
		  [&]() {
			  std::string inner;
			  return CheckChartAllApis(kc, notes, rate, od, &inner);
		  },
		  &reason);
		if (!ok) {
			const auto min_c =
			  ShrinkNotes(notes, [&](const std::vector<NoteEvent>& cand) {
				  std::string r2;
				  return !RunInBulkheadMs(
					1200,
					[&]() {
						std::string inner;
						return CheckChartAllApis(kc, cand, rate, od, &inner);
					},
					&r2);
			  });
			PrintMinimalCounterexample(
			  "prng_chaos", kc, rate, od, min_c, reason);
			RecordFailure("prng_chaos iter " + std::to_string(iter) + ": " +
						  reason);
			return;
		}
	}
}

std::vector<NoteEvent>
Make8kChart(bool with_ln)
{
	std::vector<NoteEvent> notes;
	notes.reserve(720);
	for (int i = 0; i < 480; ++i) {
		const double t = 1000.0 + i * 108.0;
		const int c0 = (i * 3) % 8;
		notes.push_back({ c0, t, with_ln ? (t + 300.0) : t, with_ln });
		if (i % 2 == 0) {
			const int c1 = (c0 + 4) % 8;
			notes.push_back({ c1, t, t, false });
		}
	}
	return notes;
}

void
TestRateMonotonicityAndSanity()
{
	// 7K Proj7k: strict monotonicity across all 14 rates on Rice (kind 3) and
	// Full-LN (kind 5), plus RC/LN axis isolation.
	for (int kind : { 3, 5 }) {
		const auto notes = MultiKeyCalcTest::GenerateSyntheticChart(kind);
		const auto sw = SweepMultiKey14Rates(7, notes, 8.0);
		if (!sw.valid) {
			RecordFailure("7K Proj7k invalid on kind " + std::to_string(kind));
			continue;
		}
		for (int r = 1; r < kRateCount; ++r) {
			if (!(sw.rates[static_cast<size_t>(r)].overall >
				  sw.rates[static_cast<size_t>(r - 1)].overall)) {
				RecordFailure("7K Proj7k overall non-monotonic at rate step " +
							  std::to_string(r) + " kind " +
							  std::to_string(kind));
			}
		}
		for (int a = 0; a < 4; ++a) {
			if (kind == 3 &&
				sw.rates[3].axes[static_cast<size_t>(4 + a)] != 0.0f) {
				RecordFailure("7K Proj7k non-zero LN axis on pure Rice chart");
			}
			if (kind == 5 && sw.rates[3].axes[static_cast<size_t>(a)] != 0.0f) {
				RecordFailure(
				  "7K Proj7k non-zero RC axis on pure Full-LN chart");
			}
		}
	}

	// 6K and 8K Prism: non-decreasing across 14 rates, strict increase 0.7x
	// -> 1.0x -> 2.0x.
	const std::vector<std::pair<int32_t, std::vector<NoteEvent>>>
	  prism_cases = {
		  { 6, MultiKeyCalcTest::GenerateSyntheticChart(7) },
		  { 6, MultiKeyCalcTest::GenerateSyntheticChart(8) },
		  { 8, Make8kChart(false) },
		  { 8, Make8kChart(true) },
	  };
	for (size_t idx = 0; idx < prism_cases.size(); ++idx) {
		const auto& [kc, notes] = prism_cases[idx];
		const auto sw = SweepMultiKey14Rates(kc, notes, 8.0);
		if (!sw.valid || !(sw.rates[13].overall > sw.rates[3].overall &&
						   sw.rates[3].overall > sw.rates[0].overall)) {
			RecordFailure("Prism 6K/8K monotonicity failed on case " +
						  std::to_string(idx));
			continue;
		}
		for (int r = 1; r < kRateCount; ++r) {
			if (sw.rates[static_cast<size_t>(r)].overall + 1e-4f <
				sw.rates[static_cast<size_t>(r - 1)].overall) {
				RecordFailure("Prism 6K/8K rate regression at step " +
							  std::to_string(r) + " case " +
							  std::to_string(idx));
			}
		}
	}

	// 4K EstimateDan & 7K Polaris EstimateDan rate monotonicity across RC and
	// Hybrid charts. 4K Mixed v3.0 switches piecewise between Azusa and XDC1
	// above Alpha (>= 11.0), so kind=1 allows a bounded <= 1.0 selector handoff
	// step while enforcing strict sunny_sr monotonicity and exact Node
	// mixedEstimator.js parity across all 6 rates.
	const std::array<double, 6> dan_rates = { 0.75, 0.9, 1.0, 1.15, 1.3, 1.5 };
	const std::array<double, 6> cj4_ref = { 12.50, 15.23, 14.44,
											16.93, 17.96, 18.81 };
	for (auto [kc, kind] : { std::pair{ 4, 0 },
							 std::pair{ 4, 1 },
							 std::pair{ 7, 3 },
							 std::pair{ 7, 4 } }) {
		const auto notes = MultiKeyCalcTest::GenerateSyntheticChart(kind);
		double prev_sr = -1.0;
		double prev_lv = -1e9;
		for (size_t ri = 0; ri < dan_rates.size(); ++ri) {
			const double r = dan_rates[ri];
			const auto d = EstimateDan(kc, notes, r, 8.0);
			if (!d.valid || !d.regular_dan.has_value) {
				RecordFailure("EstimateDan invalid in monotonicity sweep kc=" +
							  std::to_string(kc));
				break;
			}
			const double step_tol = (kc == 4 && kind == 1) ? 1.0 : 1e-6;
			if (d.sunny_sr <= prev_sr ||
				d.regular_dan.raw_level + step_tol < prev_lv) {
				RecordFailure(
				  "EstimateDan rate regression kc=" + std::to_string(kc) +
				  " kind=" + std::to_string(kind) +
				  " rate=" + std::to_string(r));
			}
			if (kc == 4 && kind == 1 &&
				std::fabs(d.regular_dan.raw_level - cj4_ref[ri]) > 0.02) {
				RecordFailure(
				  "4K Mixed v3.0 parity mismatch at rate=" + std::to_string(r) +
				  " got=" + std::to_string(d.regular_dan.raw_level));
			}
			prev_sr = d.sunny_sr;
			prev_lv = d.regular_dan.raw_level;
		}
	}

	// 4K Mixed v3.0 sanity: on chart_4k_chordjack (kind 1) at 1.0x OD 8.0,
	// |xdc1 (14.44) - roxy (16.05)| >= 0.50, so Mixed v3.0 selects XDC1
	// (Delta++, ~14.44) rather than bypassing XDC1 via explicit odFlag (~16.05
	// Zeta).
	const auto cj4_notes = MultiKeyCalcTest::GenerateSyntheticChart(1);
	const auto d4_cj = EstimateDan(4, cj4_notes, 1.0, 8.0);
	if (!d4_cj.valid || std::fabs(d4_cj.regular_dan.raw_level - 14.44) > 0.05 ||
		d4_cj.regular_dan.symbol_key != "delta") {
		const auto min_cj =
		  ShrinkNotes(cj4_notes, [](const std::vector<NoteEvent>& cand) {
			  if (cand.size() < 80)
				  return false;
			  const auto d = EstimateDan(4, cand, 1.0, 8.0);
			  const auto d_def = EstimateDan(4, cand, 1.0, -1.0);
			  return d.valid && d_def.valid && d.regular_dan.raw_level > 15.5;
		  });
		PrintMinimalCounterexample(
		  "4k_mixed_v3_xdc1_bypassed",
		  4,
		  1.0,
		  8.0,
		  min_cj,
		  "got raw_level=" + std::to_string(d4_cj.regular_dan.raw_level) +
			" symbol=" + d4_cj.regular_dan.symbol_key +
			" expected ~14.44 delta");
		RecordFailure("4K EstimateDan bypassed Mixed v3.0 XDC1 override (got " +
					  d4_cj.regular_dan.full_title + " raw=" +
					  std::to_string(d4_cj.regular_dan.raw_level) + ")");
	}
}

bool
SameSweep(const Sweep14Result& a, const Sweep14Result& b)
{
	if (a.valid != b.valid ||
		std::memcmp(&a.ln_ratio, &b.ln_ratio, sizeof(double)) != 0) {
		return false;
	}
	return std::memcmp(a.rates.data(), b.rates.data(), sizeof(a.rates)) == 0;
}

bool
SameBadge(const DanBadge& a, const DanBadge& b)
{
	return a.has_value == b.has_value &&
		   std::memcmp(&a.raw_level, &b.raw_level, sizeof(double)) == 0 &&
		   std::memcmp(&a.clear_floor, &b.clear_floor, sizeof(double)) == 0 &&
		   a.symbol_key == b.symbol_key &&
		   a.display_symbol == b.display_symbol && a.modifier == b.modifier &&
		   a.full_title == b.full_title;
}

bool
SameDan(const DanEstimate& a, const DanEstimate& b)
{
	if (a.valid != b.valid || a.category != b.category ||
		a.show_ln != b.show_ln ||
		std::memcmp(&a.ln_ratio, &b.ln_ratio, sizeof(double)) != 0 ||
		std::memcmp(&a.sunny_sr, &b.sunny_sr, sizeof(double)) != 0 ||
		std::memcmp(&a.ln_sr, &b.ln_sr, sizeof(double)) != 0 ||
		!SameBadge(a.regular_dan, b.regular_dan) ||
		a.ln_dan.has_value() != b.ln_dan.has_value()) {
		return false;
	}
	return !a.ln_dan.has_value() || SameBadge(*a.ln_dan, *b.ln_dan);
}

void
TestMultiThreadedRaceSafety()
{
	const auto c4_cj = MultiKeyCalcTest::GenerateSyntheticChart(1);
	const auto c4_ln = MultiKeyCalcTest::GenerateSyntheticChart(2);
	const auto c6_ln = MultiKeyCalcTest::GenerateSyntheticChart(8);
	const auto c7_hy = MultiKeyCalcTest::GenerateSyntheticChart(4);
	const auto c8_ln = Make8kChart(true);

	const auto ref_sw6 = SweepMultiKey14Rates(6, c6_ln, 8.0);
	const auto ref_sw7 = SweepMultiKey14Rates(7, c7_hy, 8.0);
	const auto ref_sw8 = SweepMultiKey14Rates(8, c8_ln, 8.0);
	const auto ref_d4c = EstimateDan(4, c4_cj, 1.1, 8.0);
	const auto ref_d4l = EstimateDan(4, c4_ln, 1.0, 8.0);
	const auto ref_d6 = EstimateDan(6, c6_ln, 1.05, 8.0);
	const auto ref_d7 = EstimateDan(7, c7_hy, 1.2, 8.0);
	const auto ref_d8 = EstimateDan(8, c8_ln, 1.0, 8.0);

	std::atomic<int> ready{ 0 };
	std::atomic<bool> go{ false };
	std::atomic<bool> race_detected{ false };
	std::vector<std::thread> pool;
	pool.reserve(8);
	for (int tid = 0; tid < 8; ++tid) {
		pool.emplace_back([&, tid]() {
			ready.fetch_add(1, std::memory_order_acq_rel);
			while (!go.load(std::memory_order_acquire)) {
			}
			for (int iter = 0; iter < 4; ++iter) {
				const int mode = (tid + iter) % 4;
				if (mode == 0) {
					if (!SameDan(EstimateDan(4, c4_cj, 1.1, 8.0), ref_d4c) ||
						!SameDan(EstimateDan(4, c4_ln, 1.0, 8.0), ref_d4l)) {
						race_detected.store(true, std::memory_order_relaxed);
					}
				} else if (mode == 1) {
					if (!SameSweep(SweepMultiKey14Rates(6, c6_ln, 8.0),
								   ref_sw6) ||
						!SameDan(EstimateDan(6, c6_ln, 1.05, 8.0), ref_d6)) {
						race_detected.store(true, std::memory_order_relaxed);
					}
				} else if (mode == 2) {
					if (!SameSweep(SweepMultiKey14Rates(7, c7_hy, 8.0),
								   ref_sw7) ||
						!SameDan(EstimateDan(7, c7_hy, 1.2, 8.0), ref_d7)) {
						race_detected.store(true, std::memory_order_relaxed);
					}
				} else {
					if (!SameSweep(SweepMultiKey14Rates(8, c8_ln, 8.0),
								   ref_sw8) ||
						!SameDan(EstimateDan(8, c8_ln, 1.0, 8.0), ref_d8)) {
						race_detected.store(true, std::memory_order_relaxed);
					}
				}
			}
		});
	}
	while (ready.load(std::memory_order_acquire) < 8) {
	}
	go.store(true, std::memory_order_release);
	for (auto& th : pool) {
		th.join();
	}
	if (race_detected.load()) {
		RecordFailure("8-thread concurrent SweepMultiKey14Rates/EstimateDan "
					  "race or non-determinism");
	}
}

template<typename T>
struct GuardedBuf
{
	uint8_t pre[64];
	T inner;
	uint8_t post[64];
};

bool
HasNullByte(const char* buf, size_t cap)
{
	return std::memchr(buf, '\0', cap) != nullptr;
}

bool
CanariesIntact(const uint8_t* pre, const uint8_t* post)
{
	for (size_t i = 0; i < 64; ++i) {
		if (pre[i] != 0xA5u || post[i] != 0xA5u)
			return false;
	}
	return true;
}

void
TestZeroGreekLetterAndFfiBufferSafety()
{
	// Null-pointer FFI guards must return 0 cleanly without dereferencing.
	MkcDanResultFfi dummy_dan{};
	MkcSweep14ResultFfi dummy_sw{};
	MkcNoteEventFfi dummy_note{ 0, 100.0, 100.0, 0 };
	if (mkc_estimate_dan(4, nullptr, 5, 1.0, 8.0, &dummy_dan) != 0 ||
		mkc_estimate_dan(4, &dummy_note, 1, 1.0, 8.0, nullptr) != 0 ||
		mkc_sweep_14_rates(7, nullptr, 5, 8.0, &dummy_sw) != 0 ||
		mkc_sweep_14_rates(7, &dummy_note, 1, 8.0, nullptr) != 0 ||
		mkc_eval_polaris_osu(nullptr, 10, 1.0, 8.0, nullptr) != 0) {
		RecordFailure("FFI null-pointer guard failed");
	}

	// Sweep wide rates across 4K, 6K, 7K, 8K, 10K with 0xFF-poisoned structs
	// and 0xA5 canaries.
	const std::array<double, 7> level_rates = { 0.4, 0.7, 1.0, 1.3,
												1.7, 2.2, 3.0 };
	for (int32_t kc : { 4, 6, 7, 8, 10 }) {
		for (bool hold_mode : { false, true }) {
			std::vector<MkcNoteEventFfi> ffi;
			ffi.reserve(420);
			for (int i = 0; i < 420; ++i) {
				const double h = 500.0 + i * 78.0;
				const int32_t c = (i * 3) % kc;
				ffi.push_back({ c,
								h,
								hold_mode ? (h + 260.0) : h,
								static_cast<uint8_t>(hold_mode ? 1 : 0) });
			}
			GuardedBuf<MkcSweep14ResultFfi> g_sw{};
			std::memset(&g_sw.pre, 0xA5, 64);
			std::memset(&g_sw.inner, 0xFF, sizeof(g_sw.inner));
			std::memset(&g_sw.post, 0xA5, 64);
			(void)mkc_sweep_14_rates(
			  kc, ffi.data(), ffi.size(), 8.0, &g_sw.inner);
			if (!CanariesIntact(g_sw.pre, g_sw.post)) {
				RecordFailure("mkc_sweep_14_rates clobbered canary bytes");
			}

			for (double r : level_rates) {
				GuardedBuf<MkcDanResultFfi> g_dan{};
				std::memset(&g_dan.pre, 0xA5, 64);
				std::memset(&g_dan.inner, 0xFF, sizeof(g_dan.inner));
				std::memset(&g_dan.post, 0xA5, 64);
				(void)mkc_estimate_dan(
				  kc, ffi.data(), ffi.size(), r, 8.0, &g_dan.inner);
				if (!CanariesIntact(g_dan.pre, g_dan.post)) {
					RecordFailure("mkc_estimate_dan clobbered canary bytes");
				}
				const auto& out = g_dan.inner;
				const bool nul_ok =
				  HasNullByte(out.category, sizeof(out.category)) &&
				  HasNullByte(out.regular_dan.symbol_key,
							  sizeof(out.regular_dan.symbol_key)) &&
				  HasNullByte(out.regular_dan.display_symbol,
							  sizeof(out.regular_dan.display_symbol)) &&
				  HasNullByte(out.regular_dan.modifier,
							  sizeof(out.regular_dan.modifier)) &&
				  HasNullByte(out.regular_dan.full_title,
							  sizeof(out.regular_dan.full_title)) &&
				  HasNullByte(out.ln_dan.symbol_key,
							  sizeof(out.ln_dan.symbol_key)) &&
				  HasNullByte(out.ln_dan.display_symbol,
							  sizeof(out.ln_dan.display_symbol)) &&
				  HasNullByte(out.ln_dan.modifier,
							  sizeof(out.ln_dan.modifier)) &&
				  HasNullByte(out.ln_dan.full_title,
							  sizeof(out.ln_dan.full_title));
				if (!nul_ok) {
					RecordFailure("FFI char buffer missing null terminator");
				}
				for (const char* s : { out.category,
									   out.regular_dan.symbol_key,
									   out.regular_dan.display_symbol,
									   out.regular_dan.full_title,
									   out.ln_dan.symbol_key,
									   out.ln_dan.full_title }) {
					if (HasForbiddenDanWording(s)) {
						RecordFailure(
						  std::string("Forbidden Dan wording in FFI buffer: ") +
						  s);
					}
				}
			}
		}
	}

	// Direct C FFI extreme-OD finiteness check (-10..25, NaN, Inf).
	const std::array<MkcNoteEventFfi, 4> ffi_min = {
		{ { 0, 100.0, 100.0, 0 },
		  { 1, 200.0, 200.0, 0 },
		  { 2, 300.0, 300.0, 0 },
		  { 3, 400.0, 400.0, 0 } }
	};
	for (double extreme_od : { -10.0,
							   0.0,
							   20.0,
							   25.0,
							   std::numeric_limits<double>::quiet_NaN(),
							   std::numeric_limits<double>::infinity() }) {
		MkcDanResultFfi out_d{};
		(void)mkc_estimate_dan(
		  4, ffi_min.data(), ffi_min.size(), 1.0, extreme_od, &out_d);
		if (!std::isfinite(out_d.sunny_sr) || !std::isfinite(out_d.ln_sr) ||
			!std::isfinite(out_d.ln_ratio)) {
			RecordFailure(
			  "mkc_estimate_dan leaked NaN/Inf across C FFI for extreme OD=" +
			  std::to_string(extreme_od));
		}
	}
}

} // namespace

int
main()
{
	::alarm(55);
	std::printf("[INFO] Suite 1: Deterministic edge cases + huge timestamps + "
				"200-case PRNG chaos...\n");
	std::fflush(stdout);
	TestDeterministicChaosAndFuzz();
	TestBoundedPrngChaos();

	std::printf(
	  "[INFO] Suite 2: Rate monotonicity and axis sanity (4K/6K/7K/8K)...\n");
	std::fflush(stdout);
	TestRateMonotonicityAndSanity();

	std::printf("[INFO] Suite 3: 8-thread concurrent race safety across "
				"4K/6K/7K/8K...\n");
	std::fflush(stdout);
	TestMultiThreadedRaceSafety();

	std::printf("[INFO] Suite 4: Dan terminology hygiene and C FFI "
				"buffer/canary safety...\n");
	std::fflush(stdout);
	TestZeroGreekLetterAndFfiBufferSafety();

	const int fails = g_failures.load();
	if (fails > 0) {
		std::fprintf(
		  stderr, "[ERROR] %d adversarial invariant check(s) failed.\n", fails);
		return 1;
	}
	std::printf(
	  "[SUCCESS] All 4 adversarial critic invariant suites passed.\n");
	return 0;
}
