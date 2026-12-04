#ifndef SONG_CACHE_REPAIR_H
#define SONG_CACHE_REPAIR_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/* The rules for repairing chart rows that the song cache filed under the wrong
 * song, and for ordering the songs that are read again.
 *
 * Every chart row names the file it was read from, so a row whose file lies
 * outside the folder of the song that holds it was filed under the wrong song.
 * A new song row can also reuse the id that such a row still points at, which
 * makes the stray chart show up under an unrelated song. The check therefore
 * runs once, before any row is written, and the songs that lost or held a
 * chart are read again from their folders.
 *
 * Like OsuCacheRefresh.h, this unit needs nothing beyond the C++ standard
 * library, so the standalone tests compile it without the engine. */
namespace SongCacheRepair {

/* Rises by one whenever the check below learns to find another kind of bad
 * row. A cache database that stores a lower version, or none, is checked. */
inline constexpr int checkVersion = 1;

/* The folder part of a chart file: everything up to and including the last
 * '/'. A name without a '/' has no folder and gives an empty string. */
inline auto
chartFolder(std::string_view chartFile) -> std::string
{
	const auto slash = chartFile.find_last_of('/');
	if (slash == std::string_view::npos) {
		return {};
	}
	return std::string(chartFile.substr(0, slash + 1));
}

/* True when a chart row cannot belong to the song that holds it: the chart's
 * file does not lie in the song's folder. The song folder is the cached `DIR`
 * value and ends with '/', so a sibling folder that shares a name prefix does
 * not pass for the song's own. An empty file name or an empty song folder is no
 * evidence and never marks a row. */
inline auto
isMisfiled(std::string_view songDir, std::string_view chartFile) -> bool
{
	if (songDir.empty() || chartFile.empty()) {
		return false;
	}
	return chartFile.size() < songDir.size() ||
		   chartFile.compare(0, songDir.size(), songDir) != 0;
}

/* The order in which to hand a list of cached songs to the loader threads.
 *
 * The loader splits the list into one contiguous range per thread, and the
 * songs that are read again take far longer than the ones that are only
 * checked. `heavy[i]` says that item i is one of them. The result is a
 * permutation of 0..n-1 that lists the original index found at each position:
 * the j-th heavy item takes position floor(j * n / heavyCount), so every
 * contiguous window of the result holds its share of heavy items to within one.
 * Heavy items keep their relative order, and so do the others, which fill the
 * remaining positions. A list without heavy items, or with only heavy items,
 * keeps its order. */
inline auto
spreadOrder(const std::vector<bool>& heavy) -> std::vector<std::size_t>
{
	const std::size_t count = heavy.size();
	std::vector<std::size_t> heavyIndices;
	std::vector<std::size_t> lightIndices;
	for (std::size_t i = 0; i < count; ++i) {
		(heavy[i] ? heavyIndices : lightIndices).push_back(i);
	}

	constexpr std::size_t unfilled = static_cast<std::size_t>(-1);
	std::vector<std::size_t> order(count, unfilled);
	const auto heavyCount = static_cast<std::uint64_t>(heavyIndices.size());
	for (std::size_t j = 0; j < heavyIndices.size(); ++j) {
		// heavyCount <= count, so consecutive positions differ by at least one
		// and no two heavy items share a position.
		const auto position = static_cast<std::size_t>(
		  static_cast<std::uint64_t>(j) * static_cast<std::uint64_t>(count) /
		  heavyCount);
		order[position] = heavyIndices[j];
	}
	std::size_t nextLight = 0;
	for (auto& slot : order) {
		if (slot == unfilled) {
			slot = lightIndices[nextLight++];
		}
	}
	return order;
}

} // namespace SongCacheRepair

#endif
