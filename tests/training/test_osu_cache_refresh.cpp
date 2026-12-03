// Standalone test of the rule that picks the cached songs to read again after
// the osu! loader changes: only songs from an osu! file, and only when the
// stored loader version is lower than the one this build writes. Run from the
// repository root.

#include "Etterna/Models/Songs/OsuCacheRefresh.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace OsuCacheRefresh;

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
checkSongFileNames()
{
	check(isOsuSongFile("/Songs/Pack/Song/chart.osu"), "plain osu file");
	check(isOsuSongFile("/Songs/Pack/Song/CHART.OSU"), "upper case extension");
	check(isOsuSongFile("/Songs/Pack/Song/chart.Osu"), "mixed case extension");
	check(isOsuSongFile("chart.osu"), "no folder");
	check(isOsuSongFile("C:\\Songs\\Song\\chart.osu"), "backslash separators");
	check(isOsuSongFile("/Songs/Pack/Song/a.b.osu"), "dots in the name");

	check(!isOsuSongFile(""), "empty name");
	check(!isOsuSongFile(".osu"), "extension without a name");
	check(!isOsuSongFile("/Songs/Pack/Song/.osu"), "hidden file named osu");
	check(!isOsuSongFile("/Songs/Pack/Song/chart.ssc"), "ssc file");
	check(!isOsuSongFile("/Songs/Pack/Song/chart.sm"), "sm file");
	check(!isOsuSongFile("/Songs/Pack/Song/chart.osu.sm"),
		  "osu inside the name, sm at the end");
	check(!isOsuSongFile("/Songs/Pack/Song/chart.osux"), "longer extension");
	check(!isOsuSongFile("/Songs/Pack/Song/chartosu"), "no dot before osu");
	check(!isOsuSongFile("/Songs/pack.osu/Song/chart.sm"),
		  "a dot in a folder name is not an extension");
	check(!isOsuSongFile("/Songs/Pack/Song.osu/"), "folder that ends in osu");
}

void
checkSongs()
{
	const std::string osu = "/Songs/Pack/Song/chart.osu";
	const std::string sm = "/Songs/Pack/Song/chart.sm";
	// The oldest loader stored the title behind the folder as the song file.
	const std::string titleOnly = "/Songs/Pack/Song/Some Title";

	check(isOsuSong(osu, {}), "song file from an osu file");
	check(isOsuSong(titleOnly, { osu, "/Songs/Pack/Song/easy.OSU" }),
		  "charts from osu files, song file without an extension");
	check(isOsuSong(sm, { sm, osu }), "one osu chart is enough");
	check(!isOsuSong(sm, { sm, "/Songs/Pack/Song/other.sm" }),
		  "simfile with simfile charts");
	check(!isOsuSong(titleOnly, {}), "no osu file anywhere");
	check(!isOsuSong("", {}), "nothing stored");
}

void
checkNeedsRefresh()
{
	const std::string osu = "/Songs/Pack/Song/chart.osu";
	const std::string sm = "/Songs/Pack/Song/chart.sm";
	const std::vector<std::string> osuCharts = { osu };
	const std::vector<std::string> smCharts = { sm };

	check(needsRefresh(0, 1, osu, osuCharts),
		  "a database without a version is older");
	check(needsRefresh(1, 2, osu, osuCharts), "an older stored version");
	check(!needsRefresh(1, 1, osu, osuCharts), "the same version is current");
	check(!needsRefresh(2, 1, osu, osuCharts),
		  "a newer stored version is left alone");

	check(!needsRefresh(0, 1, sm, smCharts),
		  "other formats are never read again");
	check(!needsRefresh(0, 1, "", {}), "a song without a file is left alone");
	check(needsRefresh(0, 1, "/Songs/Pack/Song/Some Title", osuCharts),
		  "the oldest loader's rows are read again");

	check(needsRefresh(0, loaderVersion, osu, osuCharts),
		  "this build refreshes a database that has no marker");
	check(!needsRefresh(loaderVersion, loaderVersion, osu, osuCharts),
		  "this build leaves its own marker alone");
	check(loaderVersion >= 1, "the first version is 1");
}

} // namespace

int
main()
{
	checkSongFileNames();
	checkSongs();
	checkNeedsRefresh();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all osu cache refresh checks passed\n");
	return 0;
}
