// sources: src/Etterna/Models/Training/TrainingAttemptEvaluator.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
//
// Standalone test of the scoring tracks and play scoring: six shipped Wife
// judge tracks (J4..J9), Wife and Wife3Ln family specs per judge, and judge
// scale matching with tolerance 0.005 (0 -> J4, unshipped scales rejected).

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
testTracksTableAndLookup()
{
	check(Training::tracks.size() == 6, "six shipped judge tracks");
	check(Training::defaultTrackId == "wife3:j4", "default track is wife3:j4");
	for (std::size_t i = 0; i < Training::tracks.size(); ++i) {
		const auto& track = Training::tracks[i];
		const int expectedJudge = static_cast<int>(4 + i);
		const std::string expectedId =
		  "wife3:j" + std::to_string(expectedJudge);
		check(track.id == expectedId, "track id " + expectedId);
		check(track.judge == expectedJudge, "track judge " + expectedId);
		check(track.judgeScale == RulesetEngine::Wife3TimingScale(track.judge),
			  "track scale matches RulesetEngine for " + expectedId);
		check(Training::findTrack(track.id) == &track,
			  "findTrack finds " + expectedId);
		check(Training::validTrackId(track.id) == expectedId,
			  "validTrackId keeps " + expectedId);
		check(Training::trackForJudgeScale(track.judgeScale) == &track,
			  "trackForJudgeScale matches " + expectedId);
		check(Training::isCountedPlay(playSavedAtScale(track.judgeScale)),
			  "isCountedPlay accepts " + expectedId);
		for (const auto family :
			 { RulesetEngine::Family::Wife3, RulesetEngine::Family::Wife3Ln }) {
			const auto spec =
			  Training::trainingPlayScoring(family, track.judge);
			check(spec.family == family && spec.judge == track.judge,
				  "trainingPlayScoring carries family and judge for " +
					expectedId);
		}
	}
	check(Training::findTrack("wife3:j3") == nullptr, "j3 is unknown");
	check(Training::findTrack("wife3:j10") == nullptr, "j10 is unknown");
	check(Training::validTrackId("bogus") == "wife3:j4",
		  "unknown track falls back to wife3:j4");
	check(Training::trackForJudgeScale(0.0) == &Training::tracks[0],
		  "judge scale 0 maps to wife3:j4");
	check(Training::trackForJudgeScale(0.75) == nullptr,
		  "unshipped judge scale 0.75 maps to null");
	check(!Training::isCountedPlay(playSavedAtScale(0.75)),
		  "unshipped judge scale 0.75 is not counted");
	check(
	  Training::trainingPlayScoring(RulesetEngine::Family::Wife3, 2).judge == 4,
	  "judge below 4 clamps to 4");
	check(
	  Training::trainingPlayScoring(RulesetEngine::Family::Wife3, 12).judge ==
		9,
	  "judge above 9 clamps to 9");
}

} // namespace

int
main()
{
	testScoringIsWifeJudgeFour();
	testScoringOfAFamily();
	testScoringIsCounted();
	testTracksTableAndLookup();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all training scoring checks passed\n");
	return 0;
}
