// sources: src/Etterna/Models/Training/TrainingAttemptEvaluator.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
//
// Standalone test of the scoring a training play is judged with: it is the
// Wife family at judge 4, and a play saved with the timing scale of that
// scoring is counted by the progress rules while a play saved at the scale of
// judge 7 is not. Run from the repository root.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingAttemptEvaluator.h"
#include "Etterna/Models/Training/TrainingScoring.h"

#include <cstdio>
#include <memory>
#include <string>

namespace {

int failures = 0;

void
check(bool ok, const std::string& what)
{
	if (!ok) {
		++failures;
		std::printf("[FAIL] %s\n", what.c_str());
	}
}

/** A play at rate 1.0 with a finite accuracy, saved with the given judge
 * scale. */
auto
playSavedAtScale(double judgeScale) -> Training::PlayFacts
{
	Training::PlayFacts facts;
	facts.scoreKey = "k";
	facts.groupRate = 1.0;
	facts.rate = 1.0;
	facts.judgeScale = judgeScale;
	facts.wifeScore = 0.98;
	return facts;
}

void
testScoringIsWifeJudgeFour()
{
	const auto spec = Training::trainingPlayScoring();
	check(spec.family == RulesetEngine::Family::Wife3,
		  "scoring family is Wife3");
	check(spec.judge == 4, "scoring judge is 4");
}

// The scoring of a family keeps the judge and every other field of the
// no-argument form and changes only the family.
void
testScoringOfAFamily()
{
	const auto plain = Training::trainingPlayScoring();
	for (const auto family :
		 { RulesetEngine::Family::Wife3, RulesetEngine::Family::Wife3Ln }) {
		const auto spec = Training::trainingPlayScoring(family);
		const std::string name(RulesetEngine::FamilyToString(family));
		check(spec.family == family, "the scoring names the family " + name);
		check(spec.judge == 4, "the scoring of " + name + " is judge 4");
		check(spec.od == plain.od && spec.auto_od == plain.auto_od,
			  "the scoring of " + name + " keeps the other defaults");
		check(RulesetEngine::Wife3TimingScale(spec.judge) == 1.0,
			  name + " has timing scale 1.0 at its judge");
		check(Training::isCountedPlay(
				playSavedAtScale(RulesetEngine::Wife3TimingScale(spec.judge))),
			  "a play saved with the scoring of " + name + " is counted");
	}
	check(Training::trainingPlayScoring(RulesetEngine::Family::Wife3).family ==
			plain.family,
		  "the Wife3 family gives the no-argument scoring");

	// The scoring of a chart is the one its family names.
	Benchmark::FamilyDef family;
	family.pillarId = "held";
	family.hand = "left";
	family.titleStem = "Held";
	family.sections = { { "holds", 1, "{1:4}2.......", 2 } };
	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	check(Training::trainingPlayScoring(
			Benchmark::buildChart(family, layout, 120, {}).scoring)
			  .family == RulesetEngine::Family::Wife3,
		  "a chart of a default family scores as Wife3");
	family.scoring = RulesetEngine::Family::Wife3Ln;
	check(Training::trainingPlayScoring(
			Benchmark::buildChart(family, layout, 120, {}).scoring)
			  .family == RulesetEngine::Family::Wife3Ln,
		  "a chart of a long note family scores as Wife3Ln");
}

void
testScoringIsCounted()
{
	const auto spec = Training::trainingPlayScoring();
	const auto scale = RulesetEngine::Wife3TimingScale(spec.judge);
	check(scale == 1.0, "judge 4 has timing scale 1.0");
	check(Training::isCountedPlay(playSavedAtScale(scale)),
		  "a play saved with the training scoring is counted");
}

void
testOtherJudgeIsNotCounted()
{
	const auto scale = RulesetEngine::Wife3TimingScale(7);
	check(scale != RulesetEngine::Wife3TimingScale(4),
		  "judge 7 has another timing scale than judge 4");
	check(!Training::isCountedPlay(playSavedAtScale(scale)),
		  "a play saved at judge 7 is not counted");
}

} // namespace

int
main()
{
	testScoringIsWifeJudgeFour();
	testScoringOfAFamily();
	testScoringIsCounted();
	testOtherJudgeIsNotCounted();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all training scoring checks passed\n");
	return 0;
}
