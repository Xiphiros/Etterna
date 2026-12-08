#include "RulesetEngine.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>

namespace RulesetEngine {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kEpsMs = 1e-9;
constexpr double kEpsSec = 1e-12;
constexpr double kMinRate = 1e-6;
constexpr double kMaxRate = 1e6;
constexpr double kWifeMineWeight = -7.0;
constexpr double kWifeHoldDropWeight = -4.5;
// Offset in ms, at timing scale 1, where the Wife curve reaches zero points.
constexpr double kWifeZeroPointMs = 65.0;
// The persisted id of the Wife3Ln family; the only place the string is spelled.
constexpr std::string_view kWife3LnFamilyId = "wife3_ln";
// Real-time span a roll survives without a press; the engine's ROLL_DROP_SEC.
// It is not scaled by the judge.
constexpr double kRollDropSec = 0.500;
constexpr double kWifeMineWindowMs = 75.0;
constexpr double kScCbrushMs = 90.0;

auto
IsValidTimestamp(double t) -> bool
{
	return std::isfinite(t) && std::abs(t) <= kMaxChartTimeSec;
}

auto
SanitizeRate(double r) -> double
{
	if (!std::isfinite(r) || r <= 0.0) {
		return 1.0;
	}
	return std::clamp(r, kMinRate, kMaxRate);
}

auto
ClampDouble(double v, double lo, double hi) -> double
{
	if (!std::isfinite(v)) {
		return lo;
	}
	return std::clamp(v, lo, hi);
}

auto
ResolveWindowScale(double raw) -> double
{
	if (!std::isfinite(raw) || raw <= 0.0) {
		return 1.0;
	}
	return ClampDouble(raw, 0.1, 2.0);
}

auto
FormatOd(double od) -> std::string
{
	const double rounded = std::round(od * 10.0) / 10.0;
	const double nearest_int = std::round(rounded);
	char buf[32];
	if (std::abs(rounded - nearest_int) < 1e-6) {
		std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(nearest_int));
	} else {
		std::snprintf(buf, sizeof(buf), "%.1f", rounded);
	}
	return std::string(buf);
}

auto
QuaverPresetFull(int idx) -> const char*
{
	static constexpr std::array<const char*, 8> kNames = {
		"Peaceful", "Lenient", "Chill",	  "Standard",
		"Strict",	"Tough",   "Extreme", "Impossible"
	};
	return kNames[static_cast<size_t>(std::clamp(idx, 0, 7))];
}

auto
QuaverPresetShort(int idx) -> const char*
{
	static constexpr std::array<const char*, 8> kShort = { "PC",  "LN",	 "CH",
														   "STD", "STR", "TGH",
														   "EXT", "IMP" };
	return kShort[static_cast<size_t>(std::clamp(idx, 0, 7))];
}

auto
QuaverWindows(int idx) -> std::array<double, 6>
{
	static constexpr std::array<std::array<double, 6>, 8> kTable = { {
	  { 23.0, 57.0, 101.0, 141.0, 169.0, 218.0 },
	  { 21.0, 52.0, 91.0, 128.0, 153.0, 198.0 },
	  { 19.0, 47.0, 83.0, 116.0, 139.0, 180.0 },
	  { 18.0, 43.0, 76.0, 106.0, 127.0, 164.0 },
	  { 16.0, 39.0, 69.0, 96.0, 127.0, 164.0 },
	  { 14.0, 35.0, 62.0, 87.0, 127.0, 164.0 },
	  { 13.0, 32.0, 57.0, 79.0, 127.0, 164.0 },
	  { 8.0, 20.0, 35.0, 49.0, 127.0, 164.0 },
	} };
	return kTable[static_cast<size_t>(std::clamp(idx, 0, 7))];
}

auto
ErfAS7126(double x) -> double
{
	static constexpr double a1 = 0.254829592;
	static constexpr double a2 = -0.284496736;
	static constexpr double a3 = 1.421413741;
	static constexpr double a4 = -1.453152027;
	static constexpr double a5 = 1.061405429;
	static constexpr double p = 0.3275911;

	const double sign = (x < 0.0) ? -1.0 : 1.0;
	const double ax = std::abs(x);
	const double t = 1.0 / (1.0 + p * ax);
	const double y = 1.0 - (((((a5 * t + a4) * t) + a3) * t + a2) * t + a1) *
							 t * std::exp(-ax * ax);
	return sign * y;
}

} // namespace

auto
FamilyToString(Family family) -> std::string_view
{
	switch (family) {
		case Family::Wife3:
			return "wife3";
		case Family::OsuManiaV1:
			return "osu_v1";
		case Family::OsuManiaLazer:
			return "osu_lazer";
		case Family::EtternaSC:
			return "sc";
		case Family::Quaver:
			return "quaver";
		case Family::Wife3Ln:
			return kWife3LnFamilyId;
	}
	return "wife3";
}

auto
ParseFamily(std::string_view text) -> std::optional<Family>
{
	std::string lower;
	lower.reserve(text.size());
	for (unsigned char ch : text) {
		lower.push_back(static_cast<char>(std::tolower(ch)));
	}
	if (lower == "wife3" || lower == "etterna") {
		return Family::Wife3;
	}
	if (lower == "osu_v1" || lower == "osumaniav1" || lower == "osu_classic") {
		return Family::OsuManiaV1;
	}
	if (lower == "osu_lazer" || lower == "osumanialazer" || lower == "osu_v2") {
		return Family::OsuManiaLazer;
	}
	if (lower == "sc" || lower == "etternasc") {
		return Family::EtternaSC;
	}
	if (lower == "quaver") {
		return Family::Quaver;
	}
	if (lower == kWife3LnFamilyId) {
		return Family::Wife3Ln;
	}
	return std::nullopt;
}

auto
Wife3TimingScale(int judge) -> double
{
	static constexpr std::array<double, 6> kScales = { 1.00, 0.84, 0.66,
													   0.50, 0.33, 0.20 };
	const int clamped = std::clamp(judge, 4, 9);
	return kScales[static_cast<size_t>(clamped - 4)];
}

auto
Wife3Curve(double offset_ms, double timing_scale) -> double
{
	const double ts = ClampDouble(timing_scale, 0.001, 1.0);
	const double ridic = 5.0 * ts;
	const double max_boo_weight = 180.0 * ts;
	const double ax = std::abs(offset_ms);
	if (ax <= ridic) {
		return kWifeMaxPoints;
	}
	const double ts_pow = std::pow(ts, 0.75);
	const double zero = kWifeZeroPointMs * ts_pow;
	const double dev = 22.7 * ts_pow;
	if (ax <= zero) {
		return kWifeMaxPoints * ErfAS7126((zero - ax) / dev);
	}
	if (ax <= max_boo_weight) {
		return (ax - zero) * kWifeMissWeight / (max_boo_weight - zero);
	}
	return kWifeMissWeight;
}

auto
ResolveEffectiveOd(const RulesetSpec& spec, double chart_od) -> double
{
	if (spec.auto_od && std::isfinite(chart_od) && chart_od >= 0.0) {
		return ClampDouble(chart_od, 0.0, 10.0);
	}
	return ClampDouble(spec.od, 0.0, 10.0);
}

auto
DescribeRuleset(const RulesetSpec& spec, double chart_od) -> RulesetMetadata
{
	RulesetMetadata meta;
	meta.family = spec.family;
	meta.family_id = std::string(FamilyToString(spec.family));
	meta.od = ClampDouble(spec.od, 0.0, 10.0);
	meta.auto_od = spec.auto_od;
	meta.effective_od = ResolveEffectiveOd(spec, chart_od);
	meta.window_scale = (spec.family == Family::OsuManiaLazer)
						  ? ResolveWindowScale(spec.window_scale)
						  : 1.0;

	switch (spec.family) {
		case Family::Wife3: {
			meta.judge = std::clamp(spec.judge, 4, 9);
			meta.short_label = "J" + std::to_string(meta.judge);
			meta.full_label = "Wife3 J" + std::to_string(meta.judge);
			meta.tier_labels = { "W1", "W2", "W3", "W4", "W5", "Miss" };
			break;
		}
		case Family::Wife3Ln: {
			meta.judge = std::clamp(spec.judge, 4, 9);
			meta.short_label = "LN J" + std::to_string(meta.judge);
			meta.full_label = "Wife3 LN J" + std::to_string(meta.judge);
			meta.tier_labels = { "W1", "W2", "W3", "W4", "W5", "Miss" };
			break;
		}
		case Family::OsuManiaV1: {
			meta.judge = std::clamp(spec.judge, 4, 9);
			const std::string od_str = FormatOd(meta.effective_od);
			meta.short_label = "V1 OD" + od_str;
			meta.full_label = "osu! V1 OD" + od_str;
			meta.tier_labels = { "MAX", "300", "200", "100", "50", "Miss" };
			break;
		}
		case Family::OsuManiaLazer: {
			meta.judge = std::clamp(spec.judge, 4, 9);
			const std::string od_str = FormatOd(meta.effective_od);
			const double ws = meta.window_scale;
			if (std::abs(ws - 1.0) <= 1e-4) {
				meta.short_label = "LZ OD" + od_str;
				meta.full_label = "osu! Lazer OD" + od_str;
			} else if (std::abs(ws - (1.0 / 1.4)) <= 1e-4) {
				meta.short_label = "LZ OD" + od_str + " HR";
				meta.full_label = "osu! Lazer OD" + od_str + " HR";
			} else if (std::abs(ws - 0.5) <= 1e-4) {
				meta.short_label = "LZ OD" + od_str + " 0.5x";
				meta.full_label = "osu! Lazer OD" + od_str + " (0.5x)";
			} else {
				const std::string ws_str = FormatOd(ws);
				meta.short_label = "LZ OD" + od_str + " " + ws_str + "x";
				meta.full_label =
				  "osu! Lazer OD" + od_str + " (" + ws_str + "x)";
			}
			meta.tier_labels = { "MAX", "300", "200", "100", "50", "Miss" };
			break;
		}
		case Family::EtternaSC: {
			meta.judge = std::clamp(spec.judge, 4, 8);
			meta.short_label = "SC J" + std::to_string(meta.judge);
			meta.full_label = "SC J" + std::to_string(meta.judge);
			meta.tier_labels = {
				"Marv", "Perf", "Great", "Good", "Bad", "Miss"
			};
			break;
		}
		case Family::Quaver: {
			meta.judge = std::clamp(spec.judge, 0, 7);
			meta.short_label =
			  std::string("QV ") + QuaverPresetShort(meta.judge);
			meta.full_label =
			  std::string("Quaver ") + QuaverPresetFull(meta.judge);
			meta.tier_labels = {
				"Marv", "Perf", "Great", "Good", "Okay", "Miss"
			};
			break;
		}
	}
	return meta;
}

auto
ComputeGrade(Family family,
			 double accuracy_pct,
			 const std::array<int32_t, 6>& counts) -> std::string
{
	const int64_t total = static_cast<int64_t>(counts[0]) + counts[1] +
						  counts[2] + counts[3] + counts[4] + counts[5];
	const bool perfect_two = total > 0 && counts[2] == 0 && counts[3] == 0 &&
							 counts[4] == 0 && counts[5] == 0;

	switch (family) {
		case Family::Wife3:
		case Family::Wife3Ln:
			if (accuracy_pct >= 99.955)
				return "AAAA";
			if (accuracy_pct >= 99.70)
				return "AAA";
			if (accuracy_pct >= 93.0)
				return "AA";
			if (accuracy_pct >= 80.0)
				return "A";
			if (accuracy_pct >= 70.0)
				return "B";
			if (accuracy_pct >= 60.0)
				return "C";
			return "D";
		case Family::OsuManiaV1:
			if (accuracy_pct >= 100.0 - 1e-9 || perfect_two)
				return "SS";
			if (accuracy_pct > 95.0)
				return "S";
			if (accuracy_pct > 90.0)
				return "A";
			if (accuracy_pct > 80.0)
				return "B";
			if (accuracy_pct > 70.0)
				return "C";
			return "D";
		case Family::OsuManiaLazer:
			if (perfect_two)
				return "SS";
			if (accuracy_pct >= 95.0)
				return "S";
			if (accuracy_pct >= 90.0)
				return "A";
			if (accuracy_pct >= 80.0)
				return "B";
			if (accuracy_pct >= 70.0)
				return "C";
			return "D";
		case Family::EtternaSC:
			if (accuracy_pct >= 98.995)
				return "S+";
			if (accuracy_pct >= 97.995)
				return "S";
			if (accuracy_pct >= 96.995)
				return "S-";
			if (accuracy_pct >= 95.995)
				return "A+";
			if (accuracy_pct >= 94.995)
				return "A";
			if (accuracy_pct >= 93.995)
				return "A-";
			if (accuracy_pct >= 92.995)
				return "B";
			if (accuracy_pct >= 91.995)
				return "B-";
			if (accuracy_pct >= 90.995)
				return "C";
			if (accuracy_pct >= 89.995)
				return "C-";
			return "D";
		case Family::Quaver:
			if (accuracy_pct >= 100.0 - 1e-9)
				return "X";
			if (accuracy_pct >= 99.0)
				return "SS";
			if (accuracy_pct >= 95.0)
				return "S";
			if (accuracy_pct >= 90.0)
				return "A";
			if (accuracy_pct >= 80.0)
				return "B";
			if (accuracy_pct >= 70.0)
				return "C";
			return "D";
	}
	return "D";
}

LiveSession::LiveSession(const std::vector<ChartNote>& notes,
						 double music_rate,
						 double chart_od,
						 const RulesetSpec& spec)
  : metadata_(DescribeRuleset(spec, chart_od))
  , rate_(SanitizeRate(music_rate))
  , last_advance_sec_(-kInf)
{
	BuildTimingConfig();
	// Roll deadlines built from this window are compared against the tail time
	// and the clock, so the product is rounded to a double here instead of
	// being fused into a later add.
	volatile double roll_window = kRollDropSec * rate_;
	roll_window_sec_ = roll_window;
	// Same rounding rule for the grace that bounds a pending release.
	volatile double hold_grace = kWifeHoldGraceSec * rate_;
	hold_grace_sec_ = hold_grace;
	// The end of the release window is compared against the clock, so its
	// span is rounded here rather than fused into the sum with the tail time.
	volatile double release_window = (cfg_.late_release_ms / 1000.0) * rate_;
	release_window_sec_ = release_window;

	int32_t max_col = -1;
	for (const auto& n : notes) {
		if (n.col < 0 || n.col >= kMaxColumns ||
			!IsValidTimestamp(n.head_sec)) {
			continue;
		}
		if (n.col > max_col) {
			max_col = n.col;
		}
	}
	if (max_col >= 0) {
		columns_.resize(static_cast<size_t>(max_col) + 1);
	}
	for (const auto& n : notes) {
		if (n.col < 0 || n.col >= kMaxColumns ||
			!IsValidTimestamp(n.head_sec)) {
			continue;
		}
		auto& cs = columns_[static_cast<size_t>(n.col)];
		if (n.is_mine) {
			cs.mines.push_back(MineNote{ n.head_sec, false });
		} else {
			ColNote cn;
			cn.head_sec = n.head_sec;
			if (n.is_hold && IsValidTimestamp(n.tail_sec) &&
				n.tail_sec > n.head_sec) {
				cn.tail_sec = n.tail_sec;
				cn.is_hold = true;
				// The Wife families judge a roll as a plain hold; Wife3Ln keeps
				// the mark to leave a roll without a release of its own.
				cn.is_roll = n.is_roll && !IsWifeFamily(metadata_.family);
				cn.wife_roll = n.is_roll && metadata_.family == Family::Wife3Ln;
			} else {
				cn.tail_sec = n.head_sec;
				cn.is_hold = false;
			}
			cs.notes.push_back(cn);
		}
	}
	for (auto& cs : columns_) {
		std::sort(cs.notes.begin(),
				  cs.notes.end(),
				  [](const ColNote& a, const ColNote& b) {
					  return a.head_sec < b.head_sec;
				  });
		std::sort(cs.mines.begin(),
				  cs.mines.end(),
				  [](const MineNote& a, const MineNote& b) {
					  return a.time_sec < b.time_sec;
				  });
		cs.key_down_since_sec = kInf;
		cs.wife_drop_deadline_sec = kInf;
		cs.roll_deadline_sec = kInf;
	}
}

void
LiveSession::BuildTimingConfig()
{
	switch (metadata_.family) {
		case Family::Wife3:
		case Family::Wife3Ln: {
			cfg_.wife_ts = Wife3TimingScale(metadata_.judge);
			const double max_hit = std::max(180.0 * cfg_.wife_ts, 180.0);
			cfg_.tap_windows_ms = { 22.5 * cfg_.wife_ts,
									45.0 * cfg_.wife_ts,
									90.0 * cfg_.wife_ts,
									135.0 * cfg_.wife_ts,
									max_hit,
									max_hit };
			cfg_.early_note_ms = -max_hit;
			cfg_.late_note_ms = max_hit;
			cfg_.early_release_ms = -250.0;
			cfg_.late_release_ms = 250.0;
			if (metadata_.family == Family::Wife3Ln) {
				// The tap miss window does not shrink with the judge, so
				// neither does the release window.
				const double window = kWife3LnReleaseFactor * max_hit;
				cfg_.early_release_ms = -window;
				cfg_.late_release_ms = window;
			}
			cfg_.max_weight = kWifeMaxPoints;
			break;
		}
		case Family::OsuManiaV1: {
			const double od = metadata_.effective_od;
			const double r0 = 16.0;
			const double r1 = 64.0 - 3.0 * od;
			const double r2 = 97.0 - 3.0 * od;
			const double r3 = 127.0 - 3.0 * od;
			const double r4 = 151.0 - 3.0 * od;
			const double r5 = 188.0 - 3.0 * od;
			cfg_.tap_windows_ms = {
				std::floor(r0) + 0.5, std::floor(r1) + 0.5,
				std::floor(r2) + 0.5, std::floor(r3) + 0.5,
				std::floor(r4) + 0.5, std::floor(r5) + 0.5
			};
			cfg_.early_note_ms = -cfg_.tap_windows_ms[5];
			cfg_.late_note_ms = cfg_.tap_windows_ms[3] - 1.0;
			cfg_.osu_ln_320 = std::floor(std::floor(r0) * 1.2) + 0.5;
			cfg_.osu_ln_300 = std::floor(std::floor(r1) * 1.1) + 0.5;
			cfg_.osu_ln_200 = cfg_.tap_windows_ms[2];
			cfg_.osu_ln_100 = cfg_.tap_windows_ms[3];
			cfg_.osu_ln_50 = cfg_.tap_windows_ms[4];
			cfg_.osu_overhold_200 = std::floor(43.0 - 3.0 * od) + 0.5;
			cfg_.osu_overhold_100 = std::floor(103.0 - 3.0 * od) + 0.5;
			cfg_.early_release_ms = -cfg_.tap_windows_ms[5];
			cfg_.late_release_ms = cfg_.tap_windows_ms[3] - 1.0;
			cfg_.weights = { 300.0, 300.0, 200.0, 100.0, 50.0, 0.0 };
			cfg_.max_weight = 300.0;
			break;
		}

		case Family::OsuManiaLazer: {
			const double od = metadata_.effective_od;
			const double r0 =
			  (od <= 5.0) ? (22.4 - 0.6 * od) : (19.4 - 1.1 * (od - 5.0));
			const double r1 = 64.0 - 3.0 * od;
			const double r2 = 97.0 - 3.0 * od;
			const double r3 = 127.0 - 3.0 * od;
			const double r4 = 151.0 - 3.0 * od;
			const double r5 = 188.0 - 3.0 * od;
			const double ws = metadata_.window_scale;
			// Shrink hit tiers r0..r4 under ws < 1.0 while keeping the early-miss
			// claim ceiling r5 unshrunk so early presses still register as misses.
			const double r5_scaled = (ws < 1.0) ? r5 : (r5 * ws);
			cfg_.tap_windows_ms = {
				std::floor(r0 * ws) + 0.5, std::floor(r1 * ws) + 0.5,
				std::floor(r2 * ws) + 0.5, std::floor(r3 * ws) + 0.5,
				std::floor(r4 * ws) + 0.5, std::floor(r5_scaled) + 0.5
			};
			cfg_.early_note_ms = -cfg_.tap_windows_ms[5];
			cfg_.late_note_ms = cfg_.tap_windows_ms[4];
			cfg_.early_release_ms = -cfg_.tap_windows_ms[5] * 1.5;
			cfg_.late_release_ms = cfg_.tap_windows_ms[4] * 1.5;
			cfg_.weights = { 305.0, 300.0, 200.0, 100.0, 50.0, 0.0 };
			cfg_.max_weight = 305.0;
			break;
		}
		case Family::EtternaSC: {
			const double pw = 45.0 * (10.0 - metadata_.judge) / 6.0;
			const double bad = std::max(4.0 * pw, 180.0);
			cfg_.tap_windows_ms = {
				0.5 * pw, pw, 2.0 * pw, 3.0 * pw, bad, bad
			};
			cfg_.early_note_ms = -bad;
			cfg_.late_note_ms = bad;
			cfg_.early_release_ms = -180.0;
			cfg_.late_release_ms = 180.0;
			cfg_.weights = { 1.0, 0.9, 0.5, -0.5, -2.0, -2.0 };
			cfg_.max_weight = 1.0;
			break;
		}
		case Family::Quaver: {
			cfg_.tap_windows_ms = QuaverWindows(metadata_.judge);
			cfg_.early_note_ms = -cfg_.tap_windows_ms[5];
			cfg_.late_note_ms = cfg_.tap_windows_ms[5];
			cfg_.release_windows_ms = { cfg_.tap_windows_ms[0] * 1.5,
										cfg_.tap_windows_ms[1] * 1.5,
										cfg_.tap_windows_ms[2] * 1.5,
										cfg_.tap_windows_ms[4] * 1.5,
										0.0,
										0.0 };
			cfg_.early_release_ms = -cfg_.tap_windows_ms[4] * 1.5;
			cfg_.late_release_ms = cfg_.tap_windows_ms[4] * 1.5;
			cfg_.weights = { 1.0, 0.9825, 0.65, 0.25, -1.0, -0.5 };
			cfg_.max_weight = 1.0;
			break;
		}
	}
}

auto
LiveSession::ClassifyTap(double offset_ms) const -> int
{
	const double ax = std::abs(offset_ms);
	if (metadata_.family == Family::OsuManiaV1) {
		if (offset_ms > cfg_.late_note_ms + kEpsMs ||
			offset_ms < cfg_.early_note_ms - kEpsMs) {
			return 5;
		}
		if (ax <= cfg_.tap_windows_ms[0] + kEpsMs)
			return 0;
		if (ax <= cfg_.tap_windows_ms[1] + kEpsMs)
			return 1;
		if (ax <= cfg_.tap_windows_ms[2] + kEpsMs)
			return 2;
		if (offset_ms >= -cfg_.tap_windows_ms[3] - kEpsMs)
			return 3;
		if (offset_ms >= -cfg_.tap_windows_ms[4] - kEpsMs)
			return 4;
		return 5;
	}
	if (metadata_.family == Family::OsuManiaLazer) {
		if (offset_ms > cfg_.late_note_ms + kEpsMs ||
			offset_ms < cfg_.early_note_ms - kEpsMs) {
			return 5;
		}
		for (int t = 0; t < 5; ++t) {
			if (ax <= cfg_.tap_windows_ms[static_cast<size_t>(t)] + kEpsMs) {
				return t;
			}
		}
		return 5;
	}
	for (int t = 0; t < 5; ++t) {
		if (ax <= cfg_.tap_windows_ms[static_cast<size_t>(t)] + kEpsMs) {
			return t;
		}
	}
	return 5;
}

auto
LiveSession::TapPoints(int tier, double offset_ms) const -> double
{
	if (IsWifeFamily(metadata_.family)) {
		if (tier >= 5) {
			return kWifeMissWeight;
		}
		return Wife3Curve(offset_ms, cfg_.wife_ts);
	}
	return cfg_.weights[static_cast<size_t>(std::clamp(tier, 0, 5))];
}

void
LiveSession::RecordOffsetStat(double offset_ms)
{
	if (!std::isfinite(offset_ms)) {
		return;
	}
	++stat_count_;
	const double delta = offset_ms - stat_mean_;
	stat_mean_ += delta / static_cast<double>(stat_count_);
	const double delta2 = offset_ms - stat_mean_;
	stat_m2_ += delta * delta2;
}

auto
LiveSession::CurrentAccuracy() const -> double
{
	if (max_points_ <= 0.0) {
		return 100.0;
	}
	return (points_scored_ / max_points_) * 100.0;
}

auto
LiveSession::CurrentSd() const -> double
{
	if (stat_count_ <= 1) {
		return 0.0;
	}
	return std::sqrt(
	  std::max(0.0, stat_m2_ / static_cast<double>(stat_count_)));
}

auto
LiveSession::KeepsComboTier(int tier) const -> bool
{
	if (IsWifeFamily(metadata_.family) ||
		metadata_.family == Family::EtternaSC) {
		return tier <= 2;
	}
	return tier < 5;
}

// A release earlier than this offset (negative, in ms at rate 1) waits for a
// press that could continue the hold; a release at or after it is final. The
// edge is 1.5 times the offset where the Wife curve reaches zero, which is
// where an early release starts to lose points.
auto
LiveSession::SecondChanceEdgeMs() const -> double
{
	// Callers subtract a tolerance from the edge before comparing against it;
	// rounding the product here keeps that from becoming a fused multiply-add.
	const volatile double edge =
	  -kWife3LnReleaseFactor *
	  (kWifeZeroPointMs * std::pow(cfg_.wife_ts, 0.75));
	return edge;
}

// Wife3 ends a hold without a release judgment. Wife3Ln does the same for a
// roll, so a roll scores exactly as it does under Wife3.
auto
LiveSession::UsesWife3Hold(const ColNote& note) const -> bool
{
	return metadata_.family == Family::Wife3 ||
		   (metadata_.family == Family::Wife3Ln && note.wife_roll);
}

auto
LiveSession::UsesTimedRelease(const ColNote& note) const -> bool
{
	return metadata_.family == Family::Wife3Ln && !note.wife_roll;
}

auto
LiveSession::ActiveHoldUsesWife3(const ColumnState& cs) const -> bool
{
	if (metadata_.family == Family::Wife3) {
		return true;
	}
	return cs.hold_state != HoldState::None &&
		   UsesWife3Hold(cs.notes[cs.hold_note_idx]);
}

void
LiveSession::IncrementCombo()
{
	++combo_;
	if (combo_ > max_combo_) {
		max_combo_ = combo_;
	}
}

void
LiveSession::BreakCombo()
{
	combo_ = 0;
	++combo_breaks_;
}

auto
LiveSession::MakeEvent(int32_t col,
					   int tier,
					   double offset_ms,
					   bool is_release,
					   bool is_miss,
					   bool is_overhold,
					   bool is_hold_drop,
					   bool is_mine_hit,
					   bool is_hold_break,
					   bool is_head_visual_only) const -> JudgementEvent
{
	JudgementEvent ev;
	ev.col = col;
	ev.tier = std::clamp(tier, 0, 5);
	ev.label = metadata_.tier_labels[static_cast<size_t>(ev.tier)];
	ev.offset_ms = offset_ms;
	ev.is_release = is_release;
	ev.is_miss = is_miss;
	ev.is_overhold = is_overhold;
	ev.is_hold_drop = is_hold_drop;
	ev.is_mine_hit = is_mine_hit;
	ev.is_hold_break = is_hold_break;
	ev.is_head_visual_only = is_head_visual_only;
	ev.accuracy = CurrentAccuracy();
	ev.grade = ComputeGrade(metadata_.family, ev.accuracy, counts_);
	ev.counts = counts_;
	ev.hold_drops = hold_drops_;
	ev.combo = combo_;
	ev.max_combo = max_combo_;
	ev.combo_breaks = combo_breaks_;
	ev.mean_ms = stat_mean_;
	ev.sd_ms = CurrentSd();
	return ev;
}

auto
LiveSession::FindHitCandidate(ColumnState& cs, double time_sec) -> int64_t
{
	if (!IsValidTimestamp(time_sec)) {
		return -1;
	}
	const double early_sec = (cfg_.early_note_ms / 1000.0) * rate_;
	const double late_sec = (cfg_.late_note_ms / 1000.0) * rate_;
	const double min_head = time_sec - late_sec - kEpsSec;
	const double max_head = time_sec - early_sec + kEpsSec;

	if (IsWifeFamily(metadata_.family)) {
		int64_t best_idx = -1;
		double best_abs = kInf;
		for (size_t i = cs.head_cursor; i < cs.notes.size(); ++i) {
			const auto& n = cs.notes[i];
			if (n.head_sec > max_head)
				break;
			if (n.head_judged || n.head_sec < min_head)
				continue;
			const double d = std::abs(time_sec - n.head_sec);
			if (d < best_abs) {
				best_abs = d;
				best_idx = static_cast<int64_t>(i);
			}
		}
		return best_idx;
	}

	if (metadata_.family == Family::EtternaSC) {
		const double cbrush_sec = (kScCbrushMs / 1000.0) * rate_;
		int64_t best_idx = -1;
		double best_abs = late_sec + 1.0;
		double bad_abs = late_sec + 1.0;
		for (size_t i = cs.head_cursor; i < cs.notes.size(); ++i) {
			const auto& n = cs.notes[i];
			if (n.head_sec > max_head)
				break;
			if (n.head_sec < min_head)
				continue;
			const double d = std::abs(time_sec - n.head_sec);
			if (!n.head_judged) {
				if (best_idx < 0 || d < best_abs) {
					best_idx = static_cast<int64_t>(i);
					best_abs = d;
				}
				if (best_abs < cbrush_sec)
					break;
			} else if (n.head_offset_ms <= -kScCbrushMs) {
				if (d < bad_abs)
					bad_abs = d;
			}
		}
		if (best_idx >= 0 && bad_abs >= best_abs) {
			return best_idx;
		}
		return -1;
	}

	// Earliest-unhit priority (osu!mania V1/Lazer and Quaver)
	for (size_t i = cs.head_cursor; i < cs.notes.size(); ++i) {
		const auto& n = cs.notes[i];
		if (n.head_sec > max_head)
			break;
		if (n.head_sec < min_head)
			continue;
		if (n.head_judged) {
			if (time_sec < n.head_sec) {
				return -1;
			}
			continue;
		}
		return static_cast<int64_t>(i);
	}
	return -1;
}

void
LiveSession::KillActiveHold(int32_t col, std::vector<JudgementEvent>& out)
{
	auto& cs = columns_[static_cast<size_t>(col)];
	if (cs.hold_state == HoldState::None) {
		return;
	}
	if (UsesWife3Hold(cs.notes[cs.hold_note_idx])) {
		cs.notes[cs.hold_note_idx].tail_judged = true;
		cs.hold_state = HoldState::None;
		cs.wife_drop_deadline_sec = kInf;
		return;
	}
	if (metadata_.family == Family::Wife3Ln) {
		// A hold never ends without a release judgment: a pending release is
		// judged at its own offset, a key still down counts as overheld.
		if (cs.hold_state == HoldState::Dropped) {
			ResolveWifeLnRelease(col, cs.ln_pending_release_ms, false, out);
		} else {
			ResolveWifeLnRelease(col, cfg_.late_release_ms, true, out);
		}
		return;
	}
	if (cs.notes[cs.hold_note_idx].is_roll) {
		ResolveRollTail(col, out);
		return;
	}
	ResolveHoldRelease(col, cfg_.late_release_ms, true, false, out);
}

// Books one release as a note of its own. A release that is not timed scores
// the miss weight whatever its offset, because it never comes off the curve.
void
LiveSession::ScoreWifeLnRelease(int32_t col,
								int tier,
								double points,
								double offset_ms,
								ReleaseEnd end,
								std::vector<JudgementEvent>& out)
{
	const bool overheld = (end == ReleaseEnd::Overheld);
	const bool dropped = (end == ReleaseEnd::Dropped);
	if (overheld) {
		++overholds_;
	}
	if (dropped) {
		++hold_drops_;
	}
	++counts_[static_cast<size_t>(tier)];
	++release_counts_[static_cast<size_t>(tier)];
	points_scored_ += points;
	max_points_ += cfg_.max_weight;
	if (end == ReleaseEnd::Timed && tier < 5) {
		RecordOffsetStat(offset_ms);
	}
	if (KeepsComboTier(tier)) {
		IncrementCombo();
	} else {
		BreakCombo();
	}
	out.push_back(MakeEvent(
	  col, tier, offset_ms, true, tier == 5, overheld, dropped, false));
}

// Judges the release of the active hold at the offset it was made, or at the
// end of the release window when the key is still down. This is the single
// place the release of a hold whose head was hit is judged: a final release, an
// early release whose wait for a press ran out, and a release cut off by the
// next head or the end of the session all take the same path.
void
LiveSession::ResolveWifeLnRelease(int32_t col,
								  double rel_ms,
								  bool overheld,
								  std::vector<JudgementEvent>& out)
{
	auto& cs = columns_[static_cast<size_t>(col)];
	if (cs.hold_state == HoldState::None) {
		return;
	}
	if (overheld || rel_ms < cfg_.early_release_ms - kEpsMs) {
		ScoreWifeLnRelease(col,
						   5,
						   kWifeMissWeight,
						   rel_ms,
						   overheld ? ReleaseEnd::Overheld
									: ReleaseEnd::Dropped,
						   out);
	} else {
		const double scaled_ms = rel_ms / kWife3LnReleaseFactor;
		int tier = ClassifyTap(scaled_ms);
		double points = Wife3Curve(scaled_ms, cfg_.wife_ts);
		if (cs.ln_broken) {
			tier = std::max(tier, kWife3LnBrokenReleaseTier);
			points = std::min(points, kWife3LnBrokenReleaseCap);
		}
		ScoreWifeLnRelease(col, tier, points, rel_ms, ReleaseEnd::Timed, out);
	}
	cs.notes[cs.hold_note_idx].tail_judged = true;
	cs.hold_state = HoldState::None;
	cs.wife_drop_deadline_sec = kInf;
	cs.ln_pending_release_ms = 0.0;
	cs.ln_broken = false;
}

// A roll tail is judged once, at the tail time, from the roll's state alone:
// a roll still alive scores the tier of its head, a dropped roll or one whose
// head was missed scores a Miss. The key state at the tail is irrelevant, so
// no release offset is recorded and nothing counts as an overhold.
void
LiveSession::ResolveRollTail(int32_t col, std::vector<JudgementEvent>& out)
{
	auto& cs = columns_[static_cast<size_t>(col)];
	auto& note = cs.notes[cs.hold_note_idx];
	const int tier = (cs.hold_state == HoldState::Holding) ? note.head_tier : 5;

	++counts_[static_cast<size_t>(tier)];
	++release_counts_[static_cast<size_t>(tier)];
	points_scored_ += TapPoints(tier, 0.0);
	max_points_ += cfg_.max_weight;
	if (metadata_.family == Family::EtternaSC) {
		if (KeepsComboTier(tier)) {
			IncrementCombo();
		} else {
			BreakCombo();
		}
	} else if (tier < 5) {
		IncrementCombo();
	} else {
		// The drop or the missed head already counted the break.
		combo_ = 0;
	}
	note.tail_judged = true;
	cs.hold_state = HoldState::None;
	cs.roll_deadline_sec = kInf;
	out.push_back(
	  MakeEvent(col, tier, 0.0, true, tier == 5, false, false, false));
}

void
LiveSession::ResolveHoldRelease(int32_t col,
								double rel_ms,
								bool expired,
								bool overheld,
								std::vector<JudgementEvent>& out)
{
	auto& cs = columns_[static_cast<size_t>(col)];
	if (cs.hold_state == HoldState::None) {
		return;
	}
	auto& note = cs.notes[cs.hold_note_idx];
	const bool dropped = (cs.hold_state != HoldState::Holding);
	const bool missed_head = (cs.hold_state == HoldState::MissedHeadDropped ||
							  cs.hold_state == HoldState::MissedHeadRegrabbed);

	int tier = 5;
	bool count_overhold = false;
	if (metadata_.family == Family::OsuManiaV1) {
		if (expired && !overheld) {
			tier = 5;
		} else if (overheld) {
			count_overhold = true;
			if (dropped) {
				tier = 4;
			} else {
				const double ah = std::abs(note.head_offset_ms);
				if (ah < cfg_.osu_overhold_200)
					tier = 2;
				else if (ah < cfg_.osu_overhold_100)
					tier = 3;
				else
					tier = 4;
			}
		} else if (dropped) {
			tier = (rel_ms < -cfg_.osu_ln_50) ? 5 : 4;
		} else {
			const double ah = std::abs(note.head_offset_ms);
			const double mean = (ah + std::abs(rel_ms)) * 0.5;
			if (rel_ms < -cfg_.osu_ln_50)
				tier = 5;
			else if (ah < cfg_.osu_ln_320 && mean < cfg_.osu_ln_320)
				tier = 0;
			else if (ah < cfg_.osu_ln_300 && mean < cfg_.osu_ln_300)
				tier = 1;
			else if (ah < cfg_.osu_ln_200 && mean < cfg_.osu_ln_200)
				tier = 2;
			else if (ah < cfg_.osu_ln_100 && mean < cfg_.osu_ln_100)
				tier = 3;
			else
				tier = 4;
		}
	}

	else if (metadata_.family == Family::OsuManiaLazer) {
		if (expired || overheld) {
			tier = 5;
			if (overheld)
				count_overhold = true;
		} else if (rel_ms < -cfg_.tap_windows_ms[4] * 1.5 - kEpsMs) {
			tier = 5;
		} else {
			const double scaled = std::abs(rel_ms) / 1.5;
			tier = 5;
			for (int t = 0; t < 5; ++t) {
				if (scaled <=
					cfg_.tap_windows_ms[static_cast<size_t>(t)] + kEpsMs) {
					tier = t;
					break;
				}
			}
			if ((missed_head || dropped) && tier < 4) {
				tier = 4;
			}
		}
	} else if (metadata_.family == Family::EtternaSC) {
		const int ht = missed_head ? 5 : note.head_tier;
		if (missed_head) {
			tier = 5;
		} else if (overheld) {
			count_overhold = true;
			tier = std::max(ht, 3);
		} else if (expired) {
			tier = 5;
		} else if (dropped) {
			tier = std::max(ht, 3);
		} else {
			tier = ht;
		}
	} else if (metadata_.family == Family::Quaver) {
		if (dropped || missed_head) {
			tier = 5;
		} else if (overheld) {
			count_overhold = true;
			tier = 4;
		} else if (expired) {
			tier = 5;
		} else {
			const double ar = std::abs(rel_ms);
			tier = 5;
			for (int t = 0; t < 4; ++t) {
				if (ar <=
					cfg_.release_windows_ms[static_cast<size_t>(t)] + kEpsMs) {
					tier = t;
					break;
				}
			}
		}
	}

	if (count_overhold) {
		++overholds_;
	}
	++counts_[static_cast<size_t>(tier)];
	++release_counts_[static_cast<size_t>(tier)];
	points_scored_ += TapPoints(tier, rel_ms);
	max_points_ += cfg_.max_weight;
	if (!expired && !overheld && tier < 5) {
		RecordOffsetStat(rel_ms);
	}
	if (metadata_.family == Family::EtternaSC) {
		if (KeepsComboTier(tier)) {
			IncrementCombo();
		} else {
			BreakCombo();
		}
	} else {
		if (tier < 5) {
			IncrementCombo();
		} else {
			combo_ = 0;
			if (!dropped) {
				++combo_breaks_;
			}
		}
	}
	note.tail_judged = true;
	cs.hold_state = HoldState::None;
	out.push_back(MakeEvent(
	  col, tier, rel_ms, true, tier == 5, count_overhold, false, false));
}

auto
LiveSession::NextColumnDue(int32_t col, double limit_sec) -> ColumnDue
{
	auto& cs = columns_[static_cast<size_t>(col)];
	const double late_note_sec = (cfg_.late_note_ms / 1000.0) * rate_;
	const double late_rel_sec = (cfg_.late_release_ms / 1000.0) * rate_;
	const bool is_finish = !std::isfinite(limit_sec);

	ColumnDue best{ DueKind::None, kInf };
	if (IsWifeFamily(metadata_.family)) {
		const double mine_sec = (kWifeMineWindowMs / 1000.0) * rate_;
		while (cs.mine_cursor < cs.mines.size()) {
			const auto& m = cs.mines[cs.mine_cursor];
			if (m.hit) {
				++cs.mine_cursor;
				continue;
			}
			if (!cs.key_down) {
				if (is_finish || m.time_sec + mine_sec + kEpsSec < limit_sec) {
					++cs.mine_cursor;
					continue;
				}
				break;
			}
			if (m.time_sec + mine_sec + kEpsSec < cs.key_down_since_sec) {
				++cs.mine_cursor;
				continue;
			}
			const double t_hit =
			  std::max(cs.key_down_since_sec, m.time_sec - mine_sec);
			const double mine_thresh = t_hit - kEpsSec;
			if (t_hit <= m.time_sec + mine_sec + kEpsSec &&
				(is_finish || mine_thresh <= limit_sec)) {
				best = ColumnDue{ DueKind::Mine, mine_thresh };
			}
			break;
		}
	}

	while (cs.head_cursor < cs.notes.size() &&
		   cs.notes[cs.head_cursor].head_judged) {
		++cs.head_cursor;
	}
	if (cs.hold_state != HoldState::None) {
		const auto& hn = cs.notes[cs.hold_note_idx];
		double hold_due = hn.tail_sec + late_rel_sec;
		if (UsesWife3Hold(hn)) {
			hold_due = std::min(cs.wife_drop_deadline_sec, hn.tail_sec);
		} else if (metadata_.family == Family::Wife3Ln) {
			// A held key is judged at the end of the release window; a
			// pending release at the end of its wait.
			hold_due = (cs.hold_state == HoldState::Dropped)
						 ? cs.wife_drop_deadline_sec
						 : hn.tail_sec + release_window_sec_;
		} else if (hn.is_roll) {
			// A roll is judged at its tail, or earlier when it runs out of
			// life; only a live roll has a deadline.
			hold_due = (cs.hold_state == HoldState::Holding)
						 ? std::min(cs.roll_deadline_sec, hn.tail_sec)
						 : hn.tail_sec;
		}
		if (std::isfinite(hold_due)) {
			const double hold_thresh = std::nextafter(hold_due + kEpsSec, kInf);
			if ((is_finish || hold_thresh <= limit_sec) &&
				hold_thresh < best.time_sec) {
				best = ColumnDue{ DueKind::Hold, hold_thresh };
			}
		}
	}
	if (cs.head_cursor < cs.notes.size()) {
		const double head_due =
		  cs.notes[cs.head_cursor].head_sec + late_note_sec;
		const double head_thresh = std::nextafter(head_due + kEpsSec, kInf);
		if ((is_finish || head_thresh <= limit_sec) &&
			head_thresh < best.time_sec) {
			best = ColumnDue{ DueKind::Head, head_thresh };
		}
	}
	return best;
}

void
LiveSession::FireColumnDue(int32_t col,
						   const ColumnDue& due,
						   double limit_sec,
						   std::vector<JudgementEvent>& out)
{
	auto& cs = columns_[static_cast<size_t>(col)];
	if (due.kind == DueKind::Mine) {
		auto& m = cs.mines[cs.mine_cursor++];
		m.hit = true;
		++mines_hit_;
		points_scored_ += kWifeMineWeight;
		out.push_back(MakeEvent(col, 5, 0.0, false, false, false, false, true));
		return;
	}
	if (due.kind == DueKind::Hold) {
		auto& hn = cs.notes[cs.hold_note_idx];
		if (UsesWife3Hold(hn)) {
			const bool is_finish = !std::isfinite(limit_sec);
			if (cs.wife_drop_deadline_sec < hn.tail_sec &&
				(is_finish ||
				 cs.wife_drop_deadline_sec + kEpsSec < limit_sec)) {
				++hold_drops_;
				points_scored_ += kWifeHoldDropWeight;
				hn.tail_judged = true;
				cs.hold_state = HoldState::None;
				cs.wife_drop_deadline_sec = kInf;
				out.push_back(
				  MakeEvent(col, 5, 0.0, true, false, false, true, false));
			} else {
				hn.tail_judged = true;
				cs.hold_state = HoldState::None;
				cs.wife_drop_deadline_sec = kInf;
			}
		} else if (metadata_.family == Family::Wife3Ln) {
			if (cs.hold_state == HoldState::Dropped) {
				ResolveWifeLnRelease(col, cs.ln_pending_release_ms, false, out);
			} else {
				ResolveWifeLnRelease(col, cfg_.late_release_ms, true, out);
			}
		} else if (hn.is_roll) {
			if (cs.hold_state == HoldState::Holding &&
				cs.roll_deadline_sec < hn.tail_sec) {
				cs.hold_state = HoldState::Dropped;
				++hold_drops_;
				// EtternaSC reports a released hold only through its tail, so
				// a dropped roll's combo break comes with its Miss tail.
				if (metadata_.family != Family::EtternaSC) {
					BreakCombo();
					out.push_back(MakeEvent(
					  col,
					  5,
					  (cs.roll_deadline_sec - hn.tail_sec) * 1000.0 / rate_,
					  true,
					  false,
					  false,
					  true,
					  false,
					  true,
					  false));
				}
			} else {
				ResolveRollTail(col, out);
			}
		} else {
			const bool active_key =
			  cs.key_down && (cs.hold_state == HoldState::Holding ||
							  cs.hold_state == HoldState::Regrabbed ||
							  cs.hold_state == HoldState::MissedHeadRegrabbed);
			ResolveHoldRelease(
			  col, cfg_.late_release_ms, true, active_key, out);
		}
		return;
	}
	if (due.kind == DueKind::Head) {
		const size_t idx = cs.head_cursor++;
		auto& n = cs.notes[idx];
		n.head_judged = true;
		n.head_missed = true;
		n.head_offset_ms = cfg_.late_note_ms;
		n.head_tier = 5;
		if (!n.is_hold) {
			++counts_[5];
			points_scored_ += TapPoints(5, cfg_.late_note_ms);
			max_points_ += cfg_.max_weight;
			BreakCombo();
			out.push_back(MakeEvent(
			  col, 5, cfg_.late_note_ms, false, true, false, false, false));
		} else if (UsesWife3Hold(n)) {
			// A timed hold on the key keeps its own due time.
			if (cs.hold_state != HoldState::None &&
				!UsesTimedRelease(cs.notes[cs.hold_note_idx])) {
				KillActiveHold(col, out);
			}
			++counts_[5];
			++hold_drops_;
			points_scored_ += kWifeMissWeight + kWifeHoldDropWeight;
			max_points_ += kWifeMaxPoints;
			n.tail_judged = true;
			BreakCombo();
			out.push_back(MakeEvent(
			  col, 5, cfg_.late_note_ms, false, true, false, true, false));
		} else if (UsesTimedRelease(n)) {
			// The hold is over, and its release is missed with its head. An
			// earlier hold on the key keeps its own due time.
			++counts_[5];
			points_scored_ += kWifeMissWeight;
			max_points_ += kWifeMaxPoints;
			BreakCombo();
			out.push_back(MakeEvent(
			  col, 5, cfg_.late_note_ms, false, true, false, false, false));
			n.tail_judged = true;
			ScoreWifeLnRelease(col,
							   5,
							   kWifeMissWeight,
							   cfg_.late_release_ms,
							   ReleaseEnd::Dropped,
							   out);
		} else if (metadata_.family == Family::OsuManiaLazer ||
				   metadata_.family == Family::Quaver) {
			KillActiveHold(col, out);
			++counts_[5];
			points_scored_ += TapPoints(5, cfg_.late_note_ms);
			max_points_ += cfg_.max_weight;
			cs.hold_state = HoldState::MissedHeadDropped;
			cs.hold_note_idx = idx;
			BreakCombo();
			out.push_back(MakeEvent(
			  col, 5, cfg_.late_note_ms, false, true, false, false, false));
		} else if (metadata_.family == Family::OsuManiaV1) {
			KillActiveHold(col, out);
			cs.hold_state = HoldState::MissedHeadDropped;
			cs.hold_note_idx = idx;
			BreakCombo();
			out.push_back(MakeEvent(col,
									5,
									cfg_.late_note_ms,
									false,
									true,
									false,
									false,
									false,
									false,
									true));
		} else {
			KillActiveHold(col, out);
			cs.hold_state = HoldState::MissedHeadDropped;
			cs.hold_note_idx = idx;
		}
	}
}

void
LiveSession::AdvanceTo(double time_sec, std::vector<JudgementEvent>& out)
{
	if (std::isnan(time_sec) || time_sec == -kInf) {
		return;
	}
	if (std::isfinite(time_sec) && time_sec < -kMaxChartTimeSec) {
		return;
	}
	const double limit_sec =
	  (std::isfinite(time_sec) && time_sec > kMaxChartTimeSec) ? kInf
															   : time_sec;
	if (limit_sec < last_advance_sec_) {
		return;
	}
	last_advance_sec_ = limit_sec;

	for (;;) {
		int32_t best_col = -1;
		ColumnDue best_due{ DueKind::None, kInf };
		for (size_t c = 0; c < columns_.size(); ++c) {
			const ColumnDue d =
			  NextColumnDue(static_cast<int32_t>(c), limit_sec);
			if (d.kind != DueKind::None &&
				(best_col < 0 || d.time_sec < best_due.time_sec)) {
				best_col = static_cast<int32_t>(c);
				best_due = d;
			}
		}
		if (best_col < 0) {
			break;
		}
		FireColumnDue(best_col, best_due, limit_sec, out);
	}
}

auto
LiveSession::AdvanceTo(double time_sec) -> std::vector<JudgementEvent>
{
	std::vector<JudgementEvent> out;
	AdvanceTo(time_sec, out);
	return out;
}

void
LiveSession::Finish(std::vector<JudgementEvent>& out)
{
	AdvanceTo(kInf, out);
}

auto
LiveSession::Finish() -> std::vector<JudgementEvent>
{
	std::vector<JudgementEvent> out;
	Finish(out);
	return out;
}

void
LiveSession::OnInput(int32_t col,
					 double time_sec,
					 bool is_press,
					 std::vector<JudgementEvent>& out)
{
	if (!IsValidTimestamp(time_sec)) {
		return;
	}
	if (time_sec >= last_advance_sec_) {
		AdvanceTo(time_sec, out);
	}
	if (col < 0 || col >= kMaxColumns ||
		static_cast<size_t>(col) >= columns_.size()) {
		return;
	}
	auto& cs = columns_[static_cast<size_t>(col)];

	if (is_press) {
		if (!cs.key_down) {
			cs.key_down = true;
			cs.key_down_since_sec = time_sec;
		}
		if (IsWifeFamily(metadata_.family)) {
			const double mine_sec = (kWifeMineWindowMs / 1000.0) * rate_;
			for (size_t i = cs.mine_cursor; i < cs.mines.size(); ++i) {
				auto& m = cs.mines[i];
				if (m.time_sec - mine_sec - kEpsSec > time_sec)
					break;
				if (!m.hit &&
					std::abs(time_sec - m.time_sec) <= mine_sec + kEpsSec) {
					m.hit = true;
					++mines_hit_;
					points_scored_ += kWifeMineWeight;
					out.push_back(
					  MakeEvent(col, 5, 0.0, false, false, false, false, true));
				}
			}
		}
		const int64_t idx = FindHitCandidate(cs, time_sec);
		if (idx >= 0) {
			KillActiveHold(col, out);
			auto& n = cs.notes[static_cast<size_t>(idx)];
			const double offset_ms = (time_sec - n.head_sec) * 1000.0 / rate_;
			const int tier = ClassifyTap(offset_ms);
			n.head_judged = true;
			n.head_offset_ms = offset_ms;
			n.head_tier = tier;
			n.head_missed = (tier == 5);
			if (!n.is_hold) {
				++counts_[static_cast<size_t>(tier)];
				points_scored_ += TapPoints(tier, offset_ms);
				max_points_ += cfg_.max_weight;
				if (tier < 5)
					RecordOffsetStat(offset_ms);
				if (KeepsComboTier(tier)) {
					IncrementCombo();
				} else {
					BreakCombo();
				}
				out.push_back(MakeEvent(
				  col, tier, offset_ms, false, tier == 5, false, false, false));
			} else if (IsWifeFamily(metadata_.family)) {
				++counts_[static_cast<size_t>(tier)];
				points_scored_ += TapPoints(tier, offset_ms);
				max_points_ += kWifeMaxPoints;
				if (tier < 5)
					RecordOffsetStat(offset_ms);
				if (KeepsComboTier(tier)) {
					IncrementCombo();
				} else {
					BreakCombo();
				}
				cs.hold_state = HoldState::Holding;
				cs.hold_note_idx = static_cast<size_t>(idx);
				cs.wife_drop_deadline_sec = kInf;
				cs.ln_pending_release_ms = 0.0;
				cs.ln_broken = false;
				out.push_back(MakeEvent(
				  col, tier, offset_ms, false, tier == 5, false, false, false));
			} else if (metadata_.family == Family::OsuManiaLazer ||
					   metadata_.family == Family::Quaver) {
				++counts_[static_cast<size_t>(tier)];
				points_scored_ += TapPoints(tier, offset_ms);
				max_points_ += cfg_.max_weight;
				if (tier < 5) {
					RecordOffsetStat(offset_ms);
					IncrementCombo();
				} else {
					BreakCombo();
				}
				cs.hold_state = (tier == 5) ? HoldState::MissedHeadRegrabbed
											: HoldState::Holding;
				cs.hold_note_idx = static_cast<size_t>(idx);
				out.push_back(MakeEvent(
				  col, tier, offset_ms, false, tier == 5, false, false, false));
			} else if (metadata_.family == Family::OsuManiaV1) {
				if (tier < 5) {
					RecordOffsetStat(offset_ms);
					IncrementCombo();
				} else {
					BreakCombo();
				}
				cs.hold_state = (tier == 5) ? HoldState::MissedHeadRegrabbed
											: HoldState::Holding;
				cs.hold_note_idx = static_cast<size_t>(idx);
				out.push_back(MakeEvent(col,
										tier,
										offset_ms,
										false,
										tier == 5,
										false,
										false,
										false,
										false,
										true));
			} else {
				if (tier < 5)
					RecordOffsetStat(offset_ms);
				cs.hold_state = (tier == 5) ? HoldState::MissedHeadRegrabbed
											: HoldState::Holding;
				cs.hold_note_idx = static_cast<size_t>(idx);
			}
			if (n.is_roll) {
				// The roll's life drains from the head time, so an early hit
				// does not start the clock before the head.
				cs.roll_deadline_sec =
				  std::max(n.head_sec, time_sec) + roll_window_sec_;
			}
		} else if (ActiveHoldUsesWife3(cs)) {
			if (cs.hold_state == HoldState::Holding &&
				std::isfinite(cs.wife_drop_deadline_sec) &&
				time_sec <= cs.wife_drop_deadline_sec + kEpsSec) {
				cs.wife_drop_deadline_sec = kInf;
			}
		} else if (metadata_.family == Family::Wife3Ln) {
			// A press that hits no head continues a pending hold, which stays
			// broken from then on.
			if (cs.hold_state == HoldState::Dropped &&
				time_sec <= cs.wife_drop_deadline_sec + kEpsSec) {
				cs.hold_state = HoldState::Holding;
				cs.wife_drop_deadline_sec = kInf;
				cs.ln_broken = true;
			}
		} else if (cs.hold_state != HoldState::None &&
				   cs.notes[cs.hold_note_idx].is_roll) {
			// Any press restores a live roll; a dropped roll stays dropped.
			if (cs.hold_state == HoldState::Holding) {
				cs.roll_deadline_sec =
				  std::max(cs.notes[cs.hold_note_idx].head_sec, time_sec) +
				  roll_window_sec_;
			}
		} else if (metadata_.family != Family::Quaver) {
			if (cs.hold_state == HoldState::Dropped) {
				cs.hold_state = HoldState::Regrabbed;
			} else if (cs.hold_state == HoldState::MissedHeadDropped) {
				cs.hold_state = HoldState::MissedHeadRegrabbed;
			}
		}
		return;
	}

	cs.key_down = false;
	cs.key_down_since_sec = kInf;
	if (cs.hold_state == HoldState::None) {
		return;
	}
	if (ActiveHoldUsesWife3(cs)) {
		auto& hn = cs.notes[cs.hold_note_idx];
		if (time_sec + kEpsSec >= hn.tail_sec) {
			hn.tail_judged = true;
			cs.hold_state = HoldState::None;
			cs.wife_drop_deadline_sec = kInf;
		} else {
			cs.wife_drop_deadline_sec = time_sec + kWifeHoldGraceSec * rate_;
		}
		return;
	}
	if (metadata_.family == Family::Wife3Ln) {
		if (cs.hold_state == HoldState::Holding) {
			const auto& hn = cs.notes[cs.hold_note_idx];
			const double rel_ms = (time_sec - hn.tail_sec) * 1000.0 / rate_;
			if (rel_ms >= SecondChanceEdgeMs() - kEpsMs) {
				const bool overheld = (rel_ms > cfg_.late_release_ms + kEpsMs);
				ResolveWifeLnRelease(col, rel_ms, overheld, out);
			} else {
				// The wait ends at the hold's end at the latest, where an
				// early release is judged at its own offset.
				cs.hold_state = HoldState::Dropped;
				cs.ln_pending_release_ms = rel_ms;
				cs.wife_drop_deadline_sec =
				  std::min(time_sec + hold_grace_sec_, hn.tail_sec);
			}
		}
		return;
	}
	// Releasing a roll changes nothing; only its life and tail time matter.
	if (cs.notes[cs.hold_note_idx].is_roll) {
		return;
	}
	if (cs.hold_state == HoldState::Holding ||
		cs.hold_state == HoldState::Regrabbed ||
		cs.hold_state == HoldState::MissedHeadRegrabbed) {
		const auto& hn = cs.notes[cs.hold_note_idx];
		const double rel_ms = (time_sec - hn.tail_sec) * 1000.0 / rate_;
		if (rel_ms >= cfg_.early_release_ms - kEpsMs) {
			const bool overheld = (rel_ms > cfg_.late_release_ms + kEpsMs);
			ResolveHoldRelease(col, rel_ms, false, overheld, out);
		} else {
			if (cs.hold_state == HoldState::Holding ||
				cs.hold_state == HoldState::Regrabbed) {
				cs.hold_state = HoldState::Dropped;
				++hold_drops_;
				if (metadata_.family == Family::OsuManiaV1 ||
					metadata_.family == Family::OsuManiaLazer ||
					metadata_.family == Family::Quaver) {
					BreakCombo();
					out.push_back(MakeEvent(col,
											5,
											rel_ms,
											true,
											false,
											false,
											true,
											false,
											true,
											false));
				}
			} else {
				cs.hold_state = HoldState::MissedHeadDropped;
			}
		}
	}
}

auto
LiveSession::OnInput(int32_t col, double time_sec, bool is_press)
  -> std::vector<JudgementEvent>
{
	std::vector<JudgementEvent> out;
	OnInput(col, time_sec, is_press, out);
	return out;
}

auto
LiveSession::Snapshot(std::string_view source, bool has_timed_ln) const
  -> EvaluationResult
{
	EvaluationResult res;
	res.valid = (max_points_ > 0.0);
	res.source = std::string(source);
	res.has_timed_ln = has_timed_ln;
	res.metadata = metadata_;
	res.accuracy = CurrentAccuracy();
	res.grade = ComputeGrade(metadata_.family, res.accuracy, counts_);
	res.counts = counts_;
	res.release_counts = release_counts_;
	res.hold_drops = hold_drops_;
	res.overholds = overholds_;
	res.mines_hit = mines_hit_;
	res.combo = combo_;
	res.max_combo = max_combo_;
	res.combo_breaks = combo_breaks_;
	res.mean_ms = stat_mean_;
	res.sd_ms = CurrentSd();
	return res;
}

auto
EvaluateReplay(const std::vector<ChartNote>& notes,
			   const std::vector<InputSample>& inputs,
			   double music_rate,
			   double chart_od,
			   const RulesetSpec& spec) -> EvaluationResult
{
	LiveSession session(notes, music_rate, chart_od, spec);
	std::vector<InputSample> sorted_inputs;
	sorted_inputs.reserve(inputs.size());
	for (const auto& ev : inputs) {
		if (ev.col >= 0 && ev.col < kMaxColumns &&
			IsValidTimestamp(ev.time_sec)) {
			sorted_inputs.push_back(ev);
		}
	}
	std::stable_sort(sorted_inputs.begin(),
					 sorted_inputs.end(),
					 [](const InputSample& a, const InputSample& b) {
						 return a.time_sec < b.time_sec;
					 });
	std::vector<JudgementEvent> scratch;
	scratch.reserve(16);
	for (const auto& ev : sorted_inputs) {
		scratch.clear();
		session.OnInput(ev.col, ev.time_sec, ev.is_press, scratch);
	}
	scratch.clear();
	session.Finish(scratch);
	return session.Snapshot("input_data", true);
}

auto
EvaluateTapOffsetsFallback(const std::vector<double>& tap_offsets_sec,
						   int32_t holds_let_go,
						   int32_t holds_held,
						   int32_t mines_hit,
						   double music_rate,
						   double chart_od,
						   const RulesetSpec& spec) -> EvaluationResult
{
	(void)holds_held;
	(void)music_rate;

	if (spec.family == Family::Wife3Ln) {
		// The offsets of the taps say nothing about when holds were released,
		// so there is nothing to score the releases with.
		EvaluationResult none;
		none.valid = false;
		none.source = "tap_offsets";
		none.has_timed_ln = false;
		none.metadata = DescribeRuleset(spec, chart_od);
		return none;
	}

	std::vector<ChartNote> synth_notes;
	std::vector<InputSample> synth_inputs;
	synth_notes.reserve(tap_offsets_sec.size());
	synth_inputs.reserve(tap_offsets_sec.size());

	constexpr double kStepSec = 5.0;
	for (size_t i = 0; i < tap_offsets_sec.size(); ++i) {
		const double t_note = static_cast<double>(i + 1) * kStepSec;
		ChartNote cn;
		cn.col = 0;
		cn.head_sec = t_note;
		cn.tail_sec = t_note;
		cn.is_hold = false;
		cn.is_mine = false;
		synth_notes.push_back(cn);

		const double off_sec = tap_offsets_sec[i];
		if (std::isfinite(off_sec) && std::abs(off_sec) < 1.0) {
			synth_inputs.push_back(InputSample{ 0, t_note + off_sec, true });
		}
	}

	LiveSession session(synth_notes, 1.0, chart_od, spec);
	std::vector<JudgementEvent> scratch;
	scratch.reserve(16);
	for (const auto& ev : synth_inputs) {
		scratch.clear();
		session.OnInput(ev.col, ev.time_sec, ev.is_press, scratch);
	}
	scratch.clear();
	session.Finish(scratch);

	EvaluationResult res = session.Snapshot("tap_offsets", false);
	const int32_t clamped_drops = std::max<int32_t>(0, holds_let_go);
	const int32_t clamped_mines = std::max<int32_t>(0, mines_hit);
	res.hold_drops = clamped_drops;
	res.mines_hit = clamped_mines;
	if (spec.family == Family::Wife3 &&
		(clamped_drops > 0 || clamped_mines > 0) && !tap_offsets_sec.empty()) {
		const double max_pts =
		  kWifeMaxPoints * static_cast<double>(tap_offsets_sec.size());
		const double cur_pts =
		  (res.accuracy / 100.0) * max_pts +
		  kWifeHoldDropWeight * static_cast<double>(clamped_drops) +
		  kWifeMineWeight * static_cast<double>(clamped_mines);
		res.accuracy = (cur_pts / max_pts) * 100.0;
		res.grade = ComputeGrade(Family::Wife3, res.accuracy, res.counts);
	}
	return res;
}

} // namespace RulesetEngine
