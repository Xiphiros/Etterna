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

/** The scoring of a play of a family scored on presses alone: the Wife family
 * at judge 4, with every other field at the RulesetSpec default. */
constexpr auto
trainingPlayScoring() -> RulesetEngine::RulesetSpec
{
	RulesetEngine::RulesetSpec spec;
	spec.family = RulesetEngine::Family::Wife3;
	spec.judge = 4;
	return spec;
}

/** The scoring of a play of a chart whose family scores with the given ruleset
 * family (Benchmark::FamilyDef::scoring, copied to Benchmark::Chart::scoring):
 * that family at judge 4, with every other field at the RulesetSpec default.
 * The judge is the same for every family, so a play saved under any of them
 * carries the same timing scale. */
constexpr auto
trainingPlayScoring(RulesetEngine::Family family) -> RulesetEngine::RulesetSpec
{
	auto spec = trainingPlayScoring();
	spec.family = family;
	return spec;
}

} // namespace Training

#endif
