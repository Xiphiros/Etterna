#ifndef TRAINING_SCORING_H
#define TRAINING_SCORING_H

#include "Etterna/RulesetEngine/RulesetEngine.h"

#include <array>
#include <cmath>
#include <string>
#include <string_view>

/* The scoring tracks and play scoring for benchmark charts. Each track pairs
 * the Wife ruleset with one judge from 4 to 9; long note charts score under
 * Wife3Ln at the active track's judge. Includes only the C++ standard library
 * and the standalone ruleset header. */
namespace Training {

/** One selectable judge track with its persisted id and timing scale. */
struct TrackDef
{
	std::string_view id;
	int judge = 4;
	double judgeScale = 1.0;
};

constexpr double trackJudgeScaleTolerance = 0.005;
constexpr std::string_view defaultTrackId = "wife3:j4";

constexpr std::array<TrackDef, 6> tracks = { {
  { "wife3:j4", 4, 1.00 },
  { "wife3:j5", 5, 0.84 },
  { "wife3:j6", 6, 0.66 },
  { "wife3:j7", 7, 0.50 },
  { "wife3:j8", 8, 0.33 },
  { "wife3:j9", 9, 0.20 },
} };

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

/** The matching track, or the default track (judge 4) when id is unknown. */
constexpr auto
trackOrDefault(std::string_view id) -> const TrackDef&
{
	if (const auto* track = findTrack(id)) {
		return *track;
	}
	return tracks[0];
}

/** The track whose timing scale matches judgeScale within tolerance, or null.
 * A saved scale of 0 maps to judge 4 (older saves wrote no scale). */
inline auto
trackForJudgeScale(double judgeScale,
				   double tolerance = trackJudgeScaleTolerance)
  -> const TrackDef*
{
	if (!std::isfinite(judgeScale)) {
		return nullptr;
	}
	if (judgeScale == 0.0) {
		return &tracks[0];
	}
	for (const auto& track : tracks) {
		if (std::fabs(judgeScale - track.judgeScale) <= tolerance) {
			return &track;
		}
	}
	return nullptr;
}

/** The scoring of a play of a family scored on presses alone at judge 4. */
constexpr auto
trainingPlayScoring() -> RulesetEngine::RulesetSpec
{
	RulesetEngine::RulesetSpec spec;
	spec.family = RulesetEngine::Family::Wife3;
	spec.judge = 4;
	return spec;
}

/** The scoring of a play for the given ruleset family and track judge (4..9).
 */
constexpr auto
trainingPlayScoring(RulesetEngine::Family family, int judge = 4)
  -> RulesetEngine::RulesetSpec
{
	auto spec = trainingPlayScoring();
	spec.family = family;
	spec.judge = judge < 4 ? 4 : judge > 9 ? 9 : judge;
	return spec;
}

} // namespace Training

#endif
