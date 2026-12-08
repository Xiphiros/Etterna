#ifndef TRAINING_SCORING_H
#define TRAINING_SCORING_H

#include "Etterna/RulesetEngine/RulesetEngine.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

/* The scoring tracks and play scoring for benchmark charts. Each track pairs
 * osu! Lazer with OD 9 (OD 5 for long notes) and one timing window scale
 * (1.0x, HR 1/1.4x, or 0.5x). Includes only the C++ standard library and the
 * standalone ruleset header. */
namespace Training {

/** One selectable osu! Lazer track with its persisted id, OD targets, and
 * timing window scale. */
struct TrackDef
{
	std::string_view id;
	double od = 9.0;
	double lnOd = 5.0;
	double windowScale = 1.0;
};

constexpr std::string_view defaultTrackId = "osu_lazer:od9";

constexpr std::array<TrackDef, 3> tracks = { {
  { "osu_lazer:od9", 9.0, 5.0, 1.0 },
  { "osu_lazer:od9:hr", 9.0, 5.0, 1.0 / 1.4 },
  { "osu_lazer:od9:x05", 9.0, 5.0, 0.5 },
} };

constexpr double kLazerMaxPoints = 305.0;
constexpr std::array<double, 6> kLazerTierWeights = {
	305.0, 300.0, 200.0, 100.0, 50.0, 0.0,
};
constexpr double kLazerWindowEpsMs = 1e-9;

/** The track with this exact id, or null when unknown. */
constexpr auto
findTrack(std::string_view id) -> const TrackDef*
{
	for (const auto& track : tracks) {
		if (track.id == id) {
			return &track;
		}
	}
	return nullptr;
}

/** The exact id when it names a shipped track, otherwise defaultTrackId. */
inline auto
validTrackId(std::string_view id) -> std::string
{
	if (findTrack(id) != nullptr) {
		return std::string(id);
	}
	return std::string(defaultTrackId);
}

/** The matching track, or the default track (OD 9 1.0x) when id is unknown. */
constexpr auto
trackOrDefault(std::string_view id) -> const TrackDef&
{
	if (const auto* track = findTrack(id)) {
		return *track;
	}
	return tracks[0];
}

/** Tap timing windows in milliseconds for osu! Lazer at (od, windowScale),
 * matching RulesetEngine::LiveSession::BuildTimingConfig() bit-for-bit:
 * r0..r4 scale before floor + 0.5, while r5 stays unshrunk when
 * windowScale < 1.0 so early presses still register as misses. */
inline auto
lazerTapWindowsMs(double od, double windowScale = 1.0) -> std::array<double, 6>
{
	const double safeOd =
	  !std::isfinite(od) ? 9.0 : (od < 0.0 ? 0.0 : (od > 10.0 ? 10.0 : od));
	const double ws = (!std::isfinite(windowScale) || windowScale <= 0.0)
						? 1.0
						: (windowScale < 0.1
							 ? 0.1
							 : (windowScale > 2.0 ? 2.0 : windowScale));
	const double r0 =
	  (safeOd <= 5.0) ? (22.4 - 0.6 * safeOd) : (19.4 - 1.1 * (safeOd - 5.0));
	const double r1 = 64.0 - 3.0 * safeOd;
	const double r2 = 97.0 - 3.0 * safeOd;
	const double r3 = 127.0 - 3.0 * safeOd;
	const double r4 = 151.0 - 3.0 * safeOd;
	const double r5 = 188.0 - 3.0 * safeOd;
	const double r5Scaled = (ws < 1.0) ? r5 : (r5 * ws);
	return {
		std::floor(r0 * ws) + 0.5, std::floor(r1 * ws) + 0.5,
		std::floor(r2 * ws) + 0.5, std::floor(r3 * ws) + 0.5,
		std::floor(r4 * ws) + 0.5, std::floor(r5Scaled) + 0.5,
	};
}

/** Points awarded by osu! Lazer for a tap hit at offsetSeconds under
 * windowsMs: [305, 300, 200, 100, 50, 0]. Non-finite offsets or offsets
 * outside the 50 window score 0 (miss). */
inline auto
lazerTapWeight(double offsetSeconds, const std::array<double, 6>& windowsMs)
  -> double
{
	if (!std::isfinite(offsetSeconds)) {
		return 0.0;
	}
	const double axMs = std::fabs(offsetSeconds) * 1000.0;
	for (std::size_t t = 0; t < 5; ++t) {
		if (axMs <= windowsMs[t] + kLazerWindowEpsMs) {
			return kLazerTierWeights[t];
		}
	}
	return 0.0;
}

/** The scoring of a training play for the given ruleset family and track id.
 * Defaults to osu! Lazer on the default OD 9 1.0x track. For OsuManiaLazer,
 * isLongNote selects track.lnOd (OD 5) instead of track.od (OD 9) while
 * preserving track.windowScale. */
constexpr auto
trainingPlayScoring(RulesetEngine::Family family =
					  RulesetEngine::Family::OsuManiaLazer,
					std::string_view trackId = defaultTrackId,
					bool isLongNote = false) -> RulesetEngine::RulesetSpec
{
	const auto& track = trackOrDefault(trackId);
	RulesetEngine::RulesetSpec spec;
	spec.family = family;
	spec.judge = 4;
	if (family == RulesetEngine::Family::OsuManiaLazer) {
		spec.od = isLongNote ? track.lnOd : track.od;
		spec.auto_od = false;
		spec.window_scale = track.windowScale;
	}
	return spec;
}

} // namespace Training

#endif
