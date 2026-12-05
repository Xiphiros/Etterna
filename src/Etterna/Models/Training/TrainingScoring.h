#ifndef TRAINING_SCORING_H
#define TRAINING_SCORING_H

#include "Etterna/RulesetEngine/RulesetEngine.h"

/* The scoring every training play is judged, shown and saved with. Progress
 * counts only plays saved with the judge scale of Wife judge 4 (see
 * isCountedPlay in TrainingAttemptEvaluator.h), so a play scored any other way
 * counts for nothing.
 *
 * This is the one place that names the scoring: the play session and the
 * scripting layer take it from here. The unit includes only the ruleset
 * header, which needs nothing beyond the C++ standard library. */
namespace Training {

/** The scoring of a training play: the Wife family at judge 4, with every
 * other field at the RulesetSpec default. */
constexpr auto
trainingPlayScoring() -> RulesetEngine::RulesetSpec
{
	RulesetEngine::RulesetSpec spec;
	spec.family = RulesetEngine::Family::Wife3;
	spec.judge = 4;
	return spec;
}

} // namespace Training

#endif
