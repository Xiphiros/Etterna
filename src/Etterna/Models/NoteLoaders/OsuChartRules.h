#ifndef OSU_CHART_RULES_H
#define OSU_CHART_RULES_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

/* Rules the osu! loader applies to the charts of one song folder: which
 * charts carry their own music file, and in which order they take the
 * difficulty slots.
 *
 * Like TrainingIds.h, this unit needs nothing beyond the C++ standard
 * library, so the standalone tests compile it without the engine. */
namespace OsuChartRules {

/* An AudioFilename of "virtual" marks a chart that has no audio of its own. */
constexpr std::string_view virtualAudioName = "virtual";

namespace detail {

constexpr std::string_view trimmedCharacters = "\r\n\t ";

inline auto
lowerAscii(char c) -> char
{
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline auto
equalsIgnoreCase(std::string_view a, std::string_view b) -> bool
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::size_t i = 0; i < a.size(); ++i) {
		if (lowerAscii(a[i]) != lowerAscii(b[i])) {
			return false;
		}
	}
	return true;
}

} // namespace detail

/* Returns a file name as the song stores it after loading: surrounding
 * whitespace removed and backslashes turned into slashes. */
inline auto
normalizeAudioName(std::string_view raw) -> std::string
{
	const auto first = raw.find_first_not_of(detail::trimmedCharacters);
	if (first == std::string_view::npos) {
		return {};
	}
	const auto last = raw.find_last_not_of(detail::trimmedCharacters);
	std::string name(raw.substr(first, last - first + 1));
	std::replace(name.begin(), name.end(), '\\', '/');
	return name;
}

/* Returns the music file a chart needs for itself, or an empty string when
 * the chart plays the song's music. File names are compared without regard
 * to case because the engine resolves song folder paths that way, so two
 * spellings of one file never count as two files. A chart with no audio
 * name or the virtual marker has no file of its own. */
inline auto
chartMusicFile(std::string_view chartAudio, std::string_view songAudio)
  -> std::string
{
	auto chartFile = normalizeAudioName(chartAudio);
	if (chartFile.empty() ||
		detail::equalsIgnoreCase(chartFile, virtualAudioName)) {
		return {};
	}
	if (detail::equalsIgnoreCase(chartFile, normalizeAudioName(songAudio))) {
		return {};
	}
	return chartFile;
}

/* Returns the indices of the given ratings from the easiest chart to the
 * hardest. Charts with equal ratings keep their given order, so a caller
 * that passes file-name order gets file-name order for ties. A rating that is
 * not a finite number counts as 0 so that the ordering stays strict-weak. */
inline auto
difficultyOrder(const std::vector<float>& ratings) -> std::vector<std::size_t>
{
	std::vector<std::size_t> order(ratings.size());
	std::iota(order.begin(), order.end(), std::size_t{ 0 });
	const auto rated = [&ratings](std::size_t i) -> float {
		return std::isfinite(ratings[i]) ? ratings[i] : 0.0F;
	};
	std::stable_sort(
	  order.begin(), order.end(), [&rated](std::size_t a, std::size_t b) {
		  return rated(a) < rated(b);
	  });
	return order;
}

} // namespace OsuChartRules

#endif
