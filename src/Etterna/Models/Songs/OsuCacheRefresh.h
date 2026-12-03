#ifndef OSU_CACHE_REFRESH_H
#define OSU_CACHE_REFRESH_H

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

/* The rule that decides which cached songs the engine reads again after the
 * osu! loader changes what it stores.
 *
 * A cache row is keyed by the song folder and its files, so a new engine build
 * cannot tell that an old row was written by an older loader. The cache
 * database therefore keeps the loader version that wrote its osu! rows, and
 * the songs of that format are read again when the stored version is lower than
 * the one this build writes.
 *
 * Like OsuChartRules.h, this unit needs nothing beyond the C++ standard
 * library, so the standalone tests compile it without the engine. */
namespace OsuCacheRefresh {

/* Rises by one whenever the osu! loader changes what it stores for a song or
 * its charts. A cache database without a stored version counts as version
 * zero. */
inline constexpr int loaderVersion = 1;

namespace detail {

inline auto
lowerAscii(char c) -> char
{
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace detail

/* True when the file name ends in ".osu", whatever the case. Only the last path
 * component counts, so a dot in a folder name is not an extension. */
inline auto
isOsuSongFile(std::string_view songFile) -> bool
{
	constexpr std::string_view extension = ".osu";
	const auto slash = songFile.find_last_of("/\\");
	const auto name =
	  slash == std::string_view::npos ? songFile : songFile.substr(slash + 1);
	if (name.size() <= extension.size()) {
		return false;
	}
	const auto tail = name.substr(name.size() - extension.size());
	for (std::size_t i = 0; i < extension.size(); ++i) {
		if (detail::lowerAscii(tail[i]) != extension[i]) {
			return false;
		}
	}
	return true;
}

/* True when a cached song comes from an osu! file. Every chart row names the
 * file it was read from, and the loader that wrote the oldest rows left the
 * song's own file name as a title without an extension, so the charts are
 * checked as well as the song. */
inline auto
isOsuSong(std::string_view songFile, const std::vector<std::string>& chartFiles)
  -> bool
{
	if (isOsuSongFile(songFile)) {
		return true;
	}
	return std::any_of(
	  chartFiles.begin(), chartFiles.end(), [](const std::string& file) {
		  return isOsuSongFile(file);
	  });
}

/* True when a cached song has to be read from its folder again: the database
 * was written by an older osu! loader and the song comes from an osu! file.
 * Songs of every other format are never refreshed. */
inline auto
needsRefresh(int storedVersion,
			 int currentVersion,
			 std::string_view songFile,
			 const std::vector<std::string>& chartFiles) -> bool
{
	return storedVersion < currentVersion && isOsuSong(songFile, chartFiles);
}

} // namespace OsuCacheRefresh

#endif
