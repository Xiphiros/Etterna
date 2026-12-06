#ifndef OSU_SOUND_RULES_H
#define OSU_SOUND_RULES_H

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/* Rules the osu! loader applies to the sounds a chart names: the sample file
 * of a hit object, the sample events of a storyboard, how a sound name finds
 * its file, and how a file gets its place in a song's keysound list.
 *
 * Like OsuChartRules.h, this unit needs nothing beyond the C++ standard
 * library, so the standalone tests compile it without the engine. */
namespace OsuSoundRules {

/* Storyboard layers in the numbering of the osu! file format. */
enum class StoryLayer
{
	Background = 0,
	Fail = 1,
	Pass = 2,
	Foreground = 3,
	Overlay = 4,
	Video = 5
};

constexpr int maxVolume = 100;

struct StoryboardSample
{
	double timeMs;
	StoryLayer layer;
	/* Relative to the song folder, with '/' as the separator. */
	std::string path;
	/* 0 to maxVolume. */
	int volume;
};

namespace detail {

constexpr std::string_view trimmedCharacters = "\r\n\t ";
constexpr int circleFlag = 1;
constexpr int holdFlag = 128;
/* Position of the sample file name inside the colon-separated sample fields:
 * normalSet:additionSet:index:volume:filename. */
constexpr std::size_t sampleFileField = 4;
/* Fields before the hit object extras that hold the type. */
constexpr std::size_t typeField = 3;
constexpr std::size_t extrasField = 5;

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

inline auto
trim(std::string_view text, std::string_view characters = trimmedCharacters)
  -> std::string_view
{
	const auto first = text.find_first_not_of(characters);
	if (first == std::string_view::npos) {
		return {};
	}
	const auto last = text.find_last_not_of(characters);
	return text.substr(first, last - first + 1);
}

/* Splits like a plain comma split: empty fields are kept. */
inline auto
split(std::string_view text, char separator) -> std::vector<std::string_view>
{
	std::vector<std::string_view> fields;
	std::size_t start = 0;
	while (true) {
		const auto at = text.find(separator, start);
		if (at == std::string_view::npos) {
			fields.push_back(text.substr(start));
			return fields;
		}
		fields.push_back(text.substr(start, at - start));
		start = at + 1;
	}
}

inline auto
parseDouble(std::string_view text, double& out) -> bool
{
	const std::string copy(trim(text));
	if (copy.empty()) {
		return false;
	}
	errno = 0;
	char* end = nullptr;
	const double value = std::strtod(copy.c_str(), &end);
	if (end == copy.c_str() || *end != '\0' || errno == ERANGE ||
		!std::isfinite(value)) {
		return false;
	}
	out = value;
	return true;
}

inline auto
parseInt(std::string_view text, int& out) -> bool
{
	const std::string copy(trim(text));
	if (copy.empty()) {
		return false;
	}
	errno = 0;
	char* end = nullptr;
	const long value = std::strtol(copy.c_str(), &end, 10);
	if (end == copy.c_str() || *end != '\0' || errno == ERANGE ||
		value < -2147483647L || value > 2147483647L) {
		return false;
	}
	out = static_cast<int>(value);
	return true;
}

inline auto
parseLayer(std::string_view text) -> std::optional<StoryLayer>
{
	const auto name = trim(text);
	if (name == "Background") {
		return StoryLayer::Background;
	}
	if (name == "Fail") {
		return StoryLayer::Fail;
	}
	if (name == "Pass") {
		return StoryLayer::Pass;
	}
	if (name == "Foreground") {
		return StoryLayer::Foreground;
	}
	if (name == "Overlay") {
		return StoryLayer::Overlay;
	}
	if (name == "Video") {
		return StoryLayer::Video;
	}
	int number = 0;
	if (parseInt(name, number) && number >= 0 &&
		number <= static_cast<int>(StoryLayer::Video)) {
		return static_cast<StoryLayer>(number);
	}
	return std::nullopt;
}

inline auto
hasParentSegment(std::string_view path) -> bool
{
	for (const auto segment : split(path, '/')) {
		if (segment == "..") {
			return true;
		}
	}
	return false;
}

/* Removes the extension of the last path segment, if it has one. */
inline auto
stripExtension(std::string_view path) -> std::string
{
	const auto dot = path.rfind('.');
	const auto slash = path.rfind('/');
	if (dot == std::string_view::npos ||
		(slash != std::string_view::npos && dot < slash)) {
		return std::string(path);
	}
	return std::string(path.substr(0, dot));
}

} // namespace detail

/* Returns the sample file a mania hit object names for itself, or an empty
 * string when it names none. The file is the last of the colon-separated
 * sample fields. A tap carries them as the whole extras field; a hold carries
 * its end time first, so its sample fields start one place later:
 *   x,y,time,1,hitSound,normalSet:additionSet:index:volume:filename
 *   x,y,time,128,hitSound,endTime:normalSet:additionSet:index:volume:filename
 * Any other object type names no file here. */
inline auto
hitSampleName(std::string_view hitObjectLine) -> std::string
{
	const auto fields = detail::split(hitObjectLine, ',');
	if (fields.size() <= detail::extrasField) {
		return {};
	}
	int type = 0;
	if (!detail::parseInt(fields[detail::typeField], type) || type < 0) {
		return {};
	}
	std::size_t firstSampleField = 0;
	if ((type & detail::holdFlag) != 0) {
		firstSampleField = 1;
	} else if ((type & detail::circleFlag) == 0) {
		return {};
	}
	const auto parts = detail::split(fields[detail::extrasField], ':');
	const auto at = firstSampleField + detail::sampleFileField;
	if (at >= parts.size()) {
		return {};
	}
	return std::string(parts[at]);
}

/* Returns a storyboard file path as the song stores it: doubled backslashes
 * count as one (a common typing error), surrounding quotes and whitespace are
 * removed, and backslashes become slashes. */
inline auto
cleanStoryboardPath(std::string_view raw) -> std::string
{
	std::string collapsed;
	collapsed.reserve(raw.size());
	for (std::size_t i = 0; i < raw.size(); ++i) {
		if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') {
			++i;
		}
		collapsed.push_back(raw[i]);
	}
	auto path = std::string(detail::trim(detail::trim(collapsed), "\""));
	std::replace(path.begin(), path.end(), '\\', '/');
	return path;
}

/* Parses an [Events] line of the form
 *   Sample,time,layer,"path",volume
 * where the event can also be written as 5, the layer as its number, and the
 * volume is optional and defaults to maxVolume. Returns nothing for any other
 * line or for a line with a field that cannot be read. A volume above
 * maxVolume counts as maxVolume. Fields are split at plain commas, so a path
 * that contains a comma is not readable. */
inline auto
parseStoryboardSample(std::string_view eventLine)
  -> std::optional<StoryboardSample>
{
	const auto fields = detail::split(eventLine, ',');
	if (fields.size() < 4) {
		return std::nullopt;
	}
	const auto kind = detail::trim(fields[0]);
	if (kind != "Sample" && kind != "5") {
		return std::nullopt;
	}
	StoryboardSample sample{ 0.0, StoryLayer::Background, {}, maxVolume };
	if (!detail::parseDouble(fields[1], sample.timeMs)) {
		return std::nullopt;
	}
	const auto layer = detail::parseLayer(fields[2]);
	if (!layer.has_value()) {
		return std::nullopt;
	}
	sample.layer = *layer;
	sample.path = cleanStoryboardPath(fields[3]);
	if (sample.path.empty()) {
		return std::nullopt;
	}
	if (fields.size() > 4) {
		double volume = 0.0;
		if (!detail::parseDouble(fields[4], volume)) {
			return std::nullopt;
		}
		sample.volume = static_cast<int>(
		  std::clamp(volume, 0.0, static_cast<double>(maxVolume)));
	}
	return sample;
}

/* Tells whether a storyboard sample sounds during play. The Fail layer is for
 * the failing state of a storyboard, and gameplay does not switch storyboard
 * layers, so its samples are left out. A sample at volume 0 is silent, and the
 * sound chain has no per-sound volume, so it must be dropped instead of played
 * at full volume. */
inline auto
soundsDuringPlay(const StoryboardSample& sample) -> bool
{
	return sample.layer != StoryLayer::Fail && sample.volume > 0;
}

/* Tells whether a song's storyboard sounds join its sound chain. Over music
 * they are mostly hit sounds a mapper placed by time, so they follow the
 * chart hit sounds preference. A song without a music file has no other
 * sound, so its storyboard sounds play whatever the preference says. */
inline auto
storyboardSoundsPlay(bool chartHitSounds, bool hasMusic) -> bool
{
	return chartHitSounds || !hasMusic;
}

/* Returns the file a sound name stands for, or an empty string. `exists` is
 * called with a path relative to the song folder and tells whether a sound
 * file is there; the engine answers it case-insensitively. Candidates are
 * tried in the order the osu! game client uses: the name as given, then the
 * name with .wav, .mp3 and .ogg added, and the same again for the name
 * without its extension, so a chart that names "hit.wav" still finds
 * "hit.ogg". A name that leaves the song folder or contains a comma is
 * refused: the song cache stores its keysound list comma-joined. */
template<typename Exists>
auto
resolveSoundName(std::string_view rawName, Exists&& exists) -> std::string
{
	std::string name(detail::trim(rawName));
	std::replace(name.begin(), name.end(), '\\', '/');
	if (name.empty() || name.front() == '/' ||
		name.find(',') != std::string::npos || detail::hasParentSegment(name)) {
		return {};
	}

	std::vector<std::string> candidates;
	const auto addWithExtensions = [&candidates](const std::string& base) {
		if (base.empty()) {
			return;
		}
		for (const auto* extension : { "", ".wav", ".mp3", ".ogg" }) {
			auto candidate = base + extension;
			if (std::find(candidates.begin(), candidates.end(), candidate) ==
				candidates.end()) {
				candidates.push_back(std::move(candidate));
			}
		}
	};
	addWithExtensions(name);
	addWithExtensions(detail::stripExtension(name));

	for (const auto& candidate : candidates) {
		if (exists(candidate)) {
			return candidate;
		}
	}
	return {};
}

/* Returns the place of a file in a song's keysound list, or -1 when it is not
 * listed. File names are compared without regard to case because the engine
 * resolves song folder paths that way. */
inline auto
findSound(const std::vector<std::string>& list, std::string_view file) -> int
{
	if (file.empty() || file.find(',') != std::string_view::npos) {
		return -1;
	}
	for (std::size_t i = 0; i < list.size(); ++i) {
		if (detail::equalsIgnoreCase(list[i], file)) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

/* Returns the place of a file in a song's keysound list, adding it at the end
 * when it is not there yet; -1 for a name the cache cannot store. */
inline auto
allocateSound(std::vector<std::string>& list, std::string_view file) -> int
{
	if (file.empty() || file.find(',') != std::string_view::npos) {
		return -1;
	}
	const int found = findSound(list, file);
	if (found >= 0) {
		return found;
	}
	list.emplace_back(file);
	return static_cast<int>(list.size()) - 1;
}

/* Returns the second at which the sound chain starts a sample that the chart
 * places at timeMs. The chain adds the output latency the same way it does
 * for keysound notes, and cannot place a sound behind its read position, so a
 * sample before the start of the song starts at 0. */
inline auto
chainStartSeconds(double timeMs, double latencySeconds) -> double
{
	return std::max(0.0, timeMs / 1000.0 + latencySeconds);
}

} // namespace OsuSoundRules

#endif
