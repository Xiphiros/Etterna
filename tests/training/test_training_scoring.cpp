// sources: src/Etterna/Models/Training/TrainingAttemptEvaluator.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/RulesetEngine/RulesetEngine.cpp
//
// Standalone test of the osu! Lazer scoring tracks and play scoring: three
// shipped tracks (OD 9 1.0x, HR, 0.5x), exact tap windows and tier weights
// matching RulesetEngine, legacy track normalization, and rate-only counting.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingAttemptEvaluator.h"
#include "Etterna/Models/Training/TrainingScoring.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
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

void
checkWindows(const std::array<double, 6>& got,
			 const std::array<double, 6>& want,
			 const std::string& label)
{
	for (std::size_t i = 0; i < 6; ++i) {
		check(std::fabs(got[i] - want[i]) <= 1e-9,
			  label + " w" + std::to_string(i));
	}
}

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
testDefaultAndFamilyScoring()
{
	const auto spec = Training::trainingPlayScoring();
	check(spec.family == RulesetEngine::Family::OsuManiaLazer,
		  "default scoring family is OsuManiaLazer");
	check(spec.od == 9.0, "default scoring OD is 9.0");
	check(!spec.auto_od, "default scoring disables auto_od");
	check(std::fabs(spec.window_scale - 1.0) <= 1e-12,
		  "default scoring window_scale is 1.0");

	const auto hr = Training::trainingPlayScoring(
	  RulesetEngine::Family::OsuManiaLazer, "osu_lazer:od9:hr", false);
	check(hr.od == 9.0 && std::fabs(hr.window_scale - (1.0 / 1.4)) <= 1e-12,
		  "HR track uses OD 9 and 1/1.4 scale");

	const auto x05Ln = Training::trainingPlayScoring(
	  RulesetEngine::Family::OsuManiaLazer, "osu_lazer:od9:x05", true);
	check(x05Ln.od == 5.0 && std::fabs(x05Ln.window_scale - 0.5) <= 1e-12,
		  "LN flag selects track.lnOd (OD 5) with 0.5 scale");

	for (const auto family :
		 { RulesetEngine::Family::Wife3, RulesetEngine::Family::Wife3Ln }) {
		const auto explicitSpec = Training::trainingPlayScoring(family);
		check(explicitSpec.family == family && explicitSpec.judge == 4,
			  "explicit Wife family retains judge 4");
	}

	Benchmark::FamilyDef family;
	family.pillarId = "held";
	family.hand = "left";
	family.titleStem = "Held";
	family.sections = { { "holds", 1, "{1:4}2.......", 2 } };
	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	check(Training::trainingPlayScoring(
			Benchmark::buildChart(family, layout, 120, {}).scoring)
			  .family == RulesetEngine::Family::OsuManiaLazer,
		  "default catalog family scores as OsuManiaLazer");
	family.scoring = RulesetEngine::Family::Wife3Ln;
	check(Training::trainingPlayScoring(
			Benchmark::buildChart(family, layout, 120, {}).scoring)
			  .family == RulesetEngine::Family::Wife3Ln,
		  "explicit Wife3Ln family scores as Wife3Ln");
}

void
testWindowsAndWeights()
{
	const auto wOd9 = Training::lazerTapWindowsMs(9.0, 1.0);
	const auto wOd9Hr = Training::lazerTapWindowsMs(9.0, 1.0 / 1.4);
	const auto wOd9X05 = Training::lazerTapWindowsMs(9.0, 0.5);
	checkWindows(wOd9, { 14.5, 37.5, 70.5, 100.5, 124.5, 161.5 }, "OD9 1.0x");
	checkWindows(wOd9Hr, { 10.5, 26.5, 50.5, 71.5, 88.5, 161.5 }, "OD9 HR");
	checkWindows(wOd9X05, { 7.5, 18.5, 35.5, 50.5, 62.5, 161.5 }, "OD9 0.5x");

	checkWindows(Training::lazerTapWindowsMs(5.0, 1.0),
				 { 19.5, 49.5, 82.5, 112.5, 136.5, 173.5 },
				 "OD5 1.0x");
	checkWindows(Training::lazerTapWindowsMs(5.0, 1.0 / 1.4),
				 { 13.5, 35.5, 58.5, 80.5, 97.5, 173.5 },
				 "OD5 HR");
	checkWindows(Training::lazerTapWindowsMs(5.0, 0.5),
				 { 9.5, 24.5, 41.5, 56.5, 68.5, 173.5 },
				 "OD5 0.5x");

	check(Training::lazerTapWeight(0.0145, wOd9) == 305.0, "OD9 14.5ms = 305");
	check(Training::lazerTapWeight(-0.0145, wOd9) == 305.0,
		  "OD9 -14.5ms = 305");
	check(Training::lazerTapWeight(0.0146, wOd9) == 300.0, "OD9 14.6ms = 300");
	check(Training::lazerTapWeight(0.0105, wOd9Hr) == 305.0, "HR 10.5ms = 305");
	check(Training::lazerTapWeight(0.0106, wOd9Hr) == 300.0, "HR 10.6ms = 300");
	check(Training::lazerTapWeight(0.0075, wOd9X05) == 305.0,
		  "0.5x 7.5ms = 305");
	check(Training::lazerTapWeight(0.0076, wOd9X05) == 300.0,
		  "0.5x 7.6ms = 300");
	check(Training::lazerTapWeight(0.020, wOd9X05) == 200.0,
		  "0.5x 20ms = 200");
	check(Training::lazerTapWeight(0.150, wOd9) == 0.0, "150ms = miss 0");
	check(Training::lazerTapWeight(std::numeric_limits<double>::quiet_NaN(),
								   wOd9) == 0.0,
		  "NaN offset = 0");
}

void
testTracksTableAndCounting()
{
	check(Training::tracks.size() == 3, "three shipped Lazer tracks");
	check(Training::defaultTrackId == "osu_lazer:od9",
		  "default track is osu_lazer:od9");
	const std::array<std::string_view, 3> expectedIds = {
		"osu_lazer:od9", "osu_lazer:od9:hr", "osu_lazer:od9:x05"
	};
	for (std::size_t i = 0; i < Training::tracks.size(); ++i) {
		const auto& track = Training::tracks[i];
		check(track.id == expectedIds[i],
			  "track id " + std::string(expectedIds[i]));
		check(track.od == 9.0 && track.lnOd == 5.0, "track OD 9 / LN OD 5");
		check(Training::findTrack(track.id) == &track, "findTrack exact match");
		check(Training::validTrackId(track.id) == track.id,
			  "validTrackId keeps shipped id");
	}
	for (const char* legacy :
		 { "wife3:j4", "wife3:j5", "wife3:j7", "wife3:j9", "bogus", "" }) {
		check(Training::findTrack(legacy) == nullptr,
			  std::string("legacy/unknown not in table: ") + legacy);
		check(Training::validTrackId(legacy) == "osu_lazer:od9",
			  std::string("legacy/unknown falls back to default: ") + legacy);
	}
	for (const double scale : { 0.0, 0.4, 0.75, 1.0, 1.5 }) {
		check(Training::isCountedPlay(playSavedAtScale(scale)),
			  "1.0x play counts regardless of saved judgeScale");
	}
}

} // namespace

int
main()
{
	testDefaultAndFamilyScoring();
	testWindowsAndWeights();
	testTracksTableAndCounting();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all training scoring checks passed\n");
	return 0;
}
