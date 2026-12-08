#include "MultiKeyCalc.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

struct MkcNoteEvent
{
	int32_t col;
	double head_ms;
	double tail_ms;
	uint8_t is_hold;
};

struct MkcRateRow
{
	float overall;
	float axes[8];
};

struct MkcSweep14Result
{
	uint8_t valid;
	double ln_ratio;
	MkcRateRow rates[14];
};

struct MkcDanHalf
{
	uint8_t has_value;
	double raw_level;
	double clear_floor;
	char symbol_key[32];
	char display_symbol[32];
	char modifier[8];
	char full_title[96];
};

struct MkcDanResult
{
	uint8_t valid;
	uint8_t show_ln;
	char category[8];
	double ln_ratio;
	double sunny_sr;
	double ln_sr;
	MkcDanHalf regular_dan;
	MkcDanHalf ln_dan;
};

extern "C" {
int32_t
mkc_calc_version();

int32_t
mkc_sweep_14_rates(int32_t key_count,
				   const MkcNoteEvent* notes_ptr,
				   size_t notes_len,
				   double od,
				   MkcSweep14Result* out);

int32_t
mkc_eval_ssr(int32_t key_count,
			 const MkcNoteEvent* notes_ptr,
			 size_t notes_len,
			 double rate,
			 double od,
			 double goal,
			 MkcRateRow* out);

int32_t
mkc_estimate_dan(int32_t key_count,
				 const MkcNoteEvent* notes_ptr,
				 size_t notes_len,
				 double rate,
				 double od,
				 MkcDanResult* out);
}

std::string
ReadFixedString(const char* buf, size_t max_len)
{
	const size_t n = strnlen(buf, max_len);
	return std::string(buf, n);
}

MultiKeyCalc::DanBadge
UnpackDanHalf(const MkcDanHalf& raw)
{
	MultiKeyCalc::DanBadge badge;
	badge.has_value = raw.has_value != 0;
	if (!badge.has_value) {
		return badge;
	}
	badge.raw_level = raw.raw_level;
	badge.clear_floor = raw.clear_floor;
	badge.symbol_key = ReadFixedString(raw.symbol_key, sizeof(raw.symbol_key));
	badge.display_symbol =
	  ReadFixedString(raw.display_symbol, sizeof(raw.display_symbol));
	badge.modifier = ReadFixedString(raw.modifier, sizeof(raw.modifier));
	badge.full_title = ReadFixedString(raw.full_title, sizeof(raw.full_title));
	return badge;
}

} // namespace

namespace MultiKeyCalc {

int32_t
GetCalcVersion()
{
	return mkc_calc_version();
}

double
NormalizeOd(double od)
{
	if (!std::isfinite(od) || od < 0.0) {
		return 8.0;
	}
	return std::clamp(od, 0.0, 20.0);
}

inline constexpr int32_t kMaxSanitizeKeys = 32;
inline constexpr double kMaxChartTimestampMs = 2.0e8;

std::vector<NoteEvent>
SanitizeNotes(int32_t key_count, const std::vector<NoteEvent>& notes)
{
	if (key_count <= 0 || key_count > kMaxSanitizeKeys || notes.empty()) {
		return {};
	}
	std::vector<NoteEvent> filtered;
	filtered.reserve(notes.size());
	double min_head = 0.0;
	for (const auto& src : notes) {
		if (src.col < 0 || src.col >= key_count ||
			!std::isfinite(src.head_ms)) {
			continue;
		}
		NoteEvent n = src;
		if (!n.is_hold || !std::isfinite(n.tail_ms) || n.tail_ms <= n.head_ms) {
			n.is_hold = false;
			n.tail_ms = n.head_ms;
		}
		if (n.head_ms < min_head) {
			min_head = n.head_ms;
		}
		filtered.push_back(n);
	}
	if (filtered.empty()) {
		return {};
	}
	const double shift = min_head < 0.0 ? -min_head : 0.0;
	std::vector<std::vector<NoteEvent>> by_col(static_cast<size_t>(key_count));
	for (auto& n : filtered) {
		n.head_ms += shift;
		if (!std::isfinite(n.head_ms)) {
			continue;
		}
		if (n.is_hold) {
			n.tail_ms += shift;
			if (!std::isfinite(n.tail_ms) || n.tail_ms <= n.head_ms) {
				n.is_hold = false;
				n.tail_ms = n.head_ms;
			}
		} else {
			n.tail_ms = n.head_ms;
		}
		by_col[static_cast<size_t>(n.col)].push_back(n);
	}
	std::vector<NoteEvent> out;
	out.reserve(filtered.size());
	for (auto& col_notes : by_col) {
		if (col_notes.empty()) {
			continue;
		}
		std::sort(col_notes.begin(),
				  col_notes.end(),
				  [](const NoteEvent& a, const NoteEvent& b) {
					  if (a.head_ms != b.head_ms) {
						  return a.head_ms < b.head_ms;
					  }
					  if (a.is_hold != b.is_hold) {
						  return a.is_hold > b.is_hold;
					  }
					  return a.tail_ms > b.tail_ms;
				  });
		std::vector<NoteEvent> merged;
		merged.reserve(col_notes.size());
		for (const auto& cur : col_notes) {
			if (!merged.empty() &&
				(cur.head_ms - merged.back().head_ms) < 2.0) {
				auto& prev = merged.back();
				if (prev.is_hold || cur.is_hold) {
					prev.tail_ms =
					  std::max(prev.is_hold ? prev.tail_ms : prev.head_ms,
							   cur.is_hold ? cur.tail_ms : cur.head_ms);
					prev.is_hold = prev.tail_ms > prev.head_ms;
					if (!prev.is_hold) {
						prev.tail_ms = prev.head_ms;
					}
				}
			} else {
				merged.push_back(cur);
			}
		}
		for (size_t i = 0; i + 1 < merged.size(); ++i) {
			if (merged[i].is_hold) {
				const double clamped =
				  std::min(merged[i].tail_ms, merged[i + 1].head_ms - 1.0);
				if (clamped <= merged[i].head_ms) {
					merged[i].is_hold = false;
					merged[i].tail_ms = merged[i].head_ms;
				} else {
					merged[i].tail_ms = clamped;
				}
			}
		}
		out.insert(out.end(), merged.begin(), merged.end());
	}
	std::sort(
	  out.begin(), out.end(), [](const NoteEvent& a, const NoteEvent& b) {
		  if (a.head_ms != b.head_ms) {
			  return a.head_ms < b.head_ms;
		  }
		  return a.col < b.col;
	  });
	return out;
}

static std::vector<MkcNoteEvent>
ToFfiNotes(const std::vector<NoteEvent>& sanitized)
{
	std::vector<MkcNoteEvent> ffi;
	ffi.reserve(sanitized.size());
	for (const auto& n : sanitized) {
		ffi.push_back(MkcNoteEvent{
		  n.col,
		  n.head_ms,
		  n.is_hold ? n.tail_ms : n.head_ms,
		  static_cast<uint8_t>(n.is_hold ? 1 : 0),
		});
	}
	return ffi;
}

static bool
ExceedsMaxChartTime(const std::vector<NoteEvent>& sanitized)
{
	for (const auto& n : sanitized) {
		if (n.head_ms > kMaxChartTimestampMs ||
			n.tail_ms > kMaxChartTimestampMs) {
			return true;
		}
	}
	return false;
}

Sweep14Result
SweepMultiKey14Rates(int32_t key_count,
					 const std::vector<NoteEvent>& notes,
					 double od)
{
	Sweep14Result result;
	if (key_count < 4 || key_count > 10) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	const auto sanitized = SanitizeNotes(key_count, notes);
	if (sanitized.empty() || ExceedsMaxChartTime(sanitized)) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	const auto ffi_notes = ToFfiNotes(sanitized);
	MkcSweep14Result raw{};
	const int32_t rc = mkc_sweep_14_rates(
	  key_count, ffi_notes.data(), ffi_notes.size(), NormalizeOd(od), &raw);
	if (rc < 0) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	if (rc == 0 || raw.valid == 0) {
		result.status = CalcStatus::Error;
		return result;
	}
	result.valid = true;
	result.status = CalcStatus::Valid;
	result.ln_ratio = raw.ln_ratio;
	for (int i = 0; i < kRateCount; ++i) {
		result.rates[static_cast<size_t>(i)].overall = raw.rates[i].overall;
		for (int a = 0; a < kAxisCount; ++a) {
			result.rates[static_cast<size_t>(i)].axes[static_cast<size_t>(a)] =
			  raw.rates[i].axes[a];
		}
	}
	return result;
}

std::optional<RateRatings>
EvalMultiKeySSR(int32_t key_count,
				const std::vector<NoteEvent>& notes,
				double rate,
				double od,
				double goal)
{
	if (key_count < 6 || key_count > 8) {
		return std::nullopt;
	}
	if (!std::isfinite(goal) || goal <= 0.80) {
		return RateRatings{};
	}
	const auto sanitized = SanitizeNotes(key_count, notes);
	if (sanitized.empty() || ExceedsMaxChartTime(sanitized)) {
		return std::nullopt;
	}
	const double eff_rate =
	  (std::isfinite(rate) && rate > 0.0) ? std::clamp(rate, 0.05, 10.0) : 1.0;
	const auto ffi_notes = ToFfiNotes(sanitized);
	MkcRateRow raw{};
	const int32_t rc = mkc_eval_ssr(key_count,
									ffi_notes.data(),
									ffi_notes.size(),
									eff_rate,
									NormalizeOd(od),
									goal,
									&raw);
	if (rc <= 0) {
		return std::nullopt;
	}
	RateRatings out{};
	out.overall = std::isfinite(raw.overall) ? raw.overall : 0.0f;
	for (int a = 0; a < kAxisCount; ++a) {
		out.axes[static_cast<size_t>(a)] =
		  std::isfinite(raw.axes[a]) ? raw.axes[a] : 0.0f;
	}
	return out;
}

DanEstimate
EstimateDan(int32_t key_count,
			const std::vector<NoteEvent>& notes,
			double rate,
			double od)
{
	DanEstimate result;
	if (key_count != 4 && key_count != 6 && key_count != 7 && key_count != 10) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	const auto sanitized = SanitizeNotes(key_count, notes);
	if (sanitized.size() < 2 || ExceedsMaxChartTime(sanitized)) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	const double eff_rate =
	  (std::isfinite(rate) && rate > 0.0) ? std::clamp(rate, 0.05, 10.0) : 1.0;
	const auto ffi_notes = ToFfiNotes(sanitized);
	MkcDanResult raw{};
	const int32_t rc = mkc_estimate_dan(key_count,
										ffi_notes.data(),
										ffi_notes.size(),
										eff_rate,
										NormalizeOd(od),
										&raw);
	if (rc < 0) {
		result.status = CalcStatus::Unsupported;
		return result;
	}
	if (rc == 0 || raw.valid == 0) {
		result.status = CalcStatus::Error;
		return result;
	}
	result.valid = true;
	result.status = CalcStatus::Valid;
	result.category = ReadFixedString(raw.category, sizeof(raw.category));
	result.ln_ratio = raw.ln_ratio;
	result.show_ln = raw.show_ln != 0;
	result.sunny_sr = raw.sunny_sr;
	result.ln_sr = raw.ln_sr;
	result.regular_dan = UnpackDanHalf(raw.regular_dan);
	if (raw.ln_dan.has_value != 0) {
		result.ln_dan = UnpackDanHalf(raw.ln_dan);
	}
	return result;
}

} // namespace MultiKeyCalc
