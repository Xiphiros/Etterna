// Standalone test of the osu! chart rules: which audio file a chart carries
// for itself, and the order in which charts take difficulty slots. A song whose
// charts share one audio file must get no per-chart file, and equal ratings
// must keep the order they were given in. Run from the repository root.

#include "Etterna/Models/NoteLoaders/OsuChartRules.h"

#include <cstddef>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace OsuChartRules;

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
checkText(const std::string& got, const std::string& want, const char* what)
{
	check(got == want,
		  std::string(what) + ": got \"" + got + "\", want \"" + want + "\"");
}

void
checkOrder(const std::vector<float>& ratings,
		   const std::vector<std::size_t>& want,
		   const char* what)
{
	check(difficultyOrder(ratings) == want, what);
}

void
checkAudioRules()
{
	checkText(normalizeAudioName("  a.mp3 \r\n"), "a.mp3", "trim");
	checkText(normalizeAudioName("sub\\a.mp3"), "sub/a.mp3", "backslash");
	checkText(normalizeAudioName(" \t "), "", "blank");

	checkText(chartMusicFile("a.mp3", "a.mp3"), "", "same file");
	checkText(chartMusicFile("A.MP3", "a.mp3"), "", "same file, other case");
	checkText(chartMusicFile(" a.mp3 ", "a.mp3"), "", "same file, padded");
	checkText(chartMusicFile("sub\\a.mp3", "sub/a.mp3"),
			  "",
			  "same file, other separator");
	checkText(chartMusicFile("b.mp3", "a.mp3"), "b.mp3", "other file");
	checkText(
	  chartMusicFile(" b.mp3 ", "a.mp3"), "b.mp3", "other file, padded");
	checkText(chartMusicFile("Sub\\B.ogg", "a.mp3"),
			  "Sub/B.ogg",
			  "other file keeps its case");
	checkText(chartMusicFile("", "a.mp3"), "", "no audio name");
	checkText(chartMusicFile("   ", "a.mp3"), "", "blank audio name");
	checkText(chartMusicFile("virtual", "a.mp3"), "", "virtual");
	checkText(chartMusicFile(" Virtual ", "a.mp3"), "", "virtual, other case");
	checkText(chartMusicFile("b.mp3", ""), "b.mp3", "song without audio");
	checkText(
	  chartMusicFile("b.mp3", "virtual"), "b.mp3", "song with virtual audio");
	checkText(chartMusicFile("virtual.mp3", "a.mp3"),
			  "virtual.mp3",
			  "name that only starts with virtual");
}

void
checkOrdering()
{
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();

	checkOrder({}, {}, "no charts");
	checkOrder({ 12.5F }, { 0 }, "one chart");
	checkOrder({ 3.0F, 1.0F, 2.0F }, { 1, 2, 0 }, "easiest first");
	checkOrder({ 1.0F, 2.0F, 3.0F }, { 0, 1, 2 }, "already ordered");
	checkOrder({ 3.0F, 2.0F, 1.0F }, { 2, 1, 0 }, "reversed");
	checkOrder({ 0.0F, 0.0F, 0.0F, 0.0F },
			   { 0, 1, 2, 3 },
			   "all equal keeps given order");
	checkOrder({ 5.0F, 2.0F, 5.0F, 2.0F, 5.0F },
			   { 1, 3, 0, 2, 4 },
			   "ties keep given order");
	checkOrder({ 4.0F, nan, 2.0F }, { 1, 2, 0 }, "not a number counts as zero");
	checkOrder({ inf, 1.0F, -inf }, { 0, 2, 1 }, "infinite counts as zero");

	// Ten charts whose file-name order is the reverse of their difficulty.
	std::vector<float> ratings;
	std::vector<std::size_t> want;
	for (std::size_t i = 0; i < 10; ++i) {
		ratings.push_back(static_cast<float>(10 - i));
		want.push_back(9 - i);
	}
	checkOrder(ratings, want, "ten charts in reverse");
}

} // namespace

int
main()
{
	checkAudioRules();
	checkOrdering();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all osu chart rule checks passed\n");
	return 0;
}
