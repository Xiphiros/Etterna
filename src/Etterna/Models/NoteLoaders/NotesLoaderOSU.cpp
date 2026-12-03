#include "Etterna/Globals/global.h"
#include "NotesLoaderOSU.h"
#include "OsuChartRules.h"
#include "OsuSoundRules.h"
#include "Etterna/Actor/Base/ActorUtil.h"
#include "Etterna/Models/NoteData/NoteData.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Singletons/PrefsManager.h"
#include "RageUtil/File/RageFile.h"
#include "RageUtil/File/RageFileManager.h"
#include "RageUtil/Utils/RageUtil.h"
#include "RageUtil/Utils/RageUtil_CharConversions.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* kWhitespace = " \t\r\n\v\f";
constexpr double kMinTimestampMs = -3.6e6;
constexpr double kMaxTimestampMs = 8.64e7;
constexpr double kMinBpm = 0.01;
constexpr double kMaxBpm = 10000.0;
constexpr double kMinScroll = 0.01;
constexpr double kMaxScroll = 10.0;

struct ParsedOsuFile
{
	std::map<std::string, std::string> general;
	std::map<std::string, std::string> metadata;
	std::map<std::string, std::string> difficulty;
	std::vector<std::string> events;
	std::vector<std::string> timingPoints;
	std::vector<std::string> hitObjects;
};

struct OsuTimingPoint
{
	double timeMs;
	double bpm;
	float scrollRatio;
	bool isUninherited;
};

/* `sample` is the sample file name as the chart writes it, or empty. */
struct OsuTap
{
	double ms;
	int col;
	std::string sample;
};

struct OsuHold
{
	double msStart;
	double msEnd;
	int col;
	std::string sample;
};

/* A tap that is ready to be placed, with its place in the keysound list or
 * -1 for none. */
struct OsuTapRow
{
	int col;
	int row;
	int keysound;
};

std::string
TrimCopy(const std::string& input)
{
	const auto first = input.find_first_not_of(kWhitespace);
	if (first == std::string::npos) {
		return {};
	}
	const auto last = input.find_last_not_of(kWhitespace);
	return input.substr(first, last - first + 1);
}

std::vector<std::string>
SplitCsv(const std::string& line)
{
	std::vector<std::string> result;
	size_t start = 0;
	while (true) {
		const auto comma = line.find(',', start);
		if (comma == std::string::npos) {
			result.emplace_back(line.substr(start));
			break;
		}
		result.emplace_back(line.substr(start, comma - start));
		start = comma + 1;
	}
	return result;
}

bool
TryParseInt(const std::string& input, int& out)
{
	const auto trimmed = TrimCopy(input);
	if (trimmed.empty()) {
		return false;
	}
	errno = 0;
	char* end = nullptr;
	const long value = std::strtol(trimmed.c_str(), &end, 10);
	if (end == trimmed.c_str() || *end != '\0' || errno == ERANGE ||
		value < INT_MIN || value > INT_MAX) {
		return false;
	}
	out = static_cast<int>(value);
	return true;
}

bool
TryParseDouble(const std::string& input, double& out)
{
	const auto trimmed = TrimCopy(input);
	if (trimmed.empty()) {
		return false;
	}
	errno = 0;
	char* end = nullptr;
	const double value = std::strtod(trimmed.c_str(), &end);
	if (end == trimmed.c_str() || *end != '\0' || errno == ERANGE ||
		!std::isfinite(value)) {
		return false;
	}
	out = value;
	return true;
}

std::string
GetField(const std::map<std::string, std::string>& section,
		 const std::string& key)
{
	const auto it = section.find(key);
	return it != section.end() ? it->second : std::string();
}

ParsedOsuFile
ParseOsuFile(const std::string& rawContents)
{
	ParsedOsuFile parsed;
	size_t pos = 0;
	if (rawContents.size() >= 3 &&
		static_cast<unsigned char>(rawContents[0]) == 0xEF &&
		static_cast<unsigned char>(rawContents[1]) == 0xBB &&
		static_cast<unsigned char>(rawContents[2]) == 0xBF) {
		pos = 3;
	}

	std::string currentSection;
	while (pos <= rawContents.size()) {
		const auto nl = rawContents.find('\n', pos);
		const size_t end = (nl == std::string::npos) ? rawContents.size() : nl;
		std::string line = TrimCopy(rawContents.substr(pos, end - pos));
		pos = (nl == std::string::npos) ? rawContents.size() + 1 : nl + 1;

		if (line.empty() ||
			(line.size() >= 2 && line[0] == '/' && line[1] == '/')) {
			continue;
		}
		if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
			currentSection = TrimCopy(line.substr(1, line.size() - 2));
			continue;
		}

		if (currentSection == "General" || currentSection == "Metadata" ||
			currentSection == "Difficulty") {
			const auto colon = line.find(':');
			if (colon == std::string::npos) {
				continue;
			}
			const auto key = TrimCopy(line.substr(0, colon));
			const auto value = TrimCopy(line.substr(colon + 1));
			if (key.empty()) {
				continue;
			}
			if (currentSection == "General") {
				parsed.general[key] = value;
			} else if (currentSection == "Metadata") {
				parsed.metadata[key] = value;
			} else {
				parsed.difficulty[key] = value;
			}
		} else if (currentSection == "Events") {
			parsed.events.emplace_back(std::move(line));
		} else if (currentSection == "TimingPoints") {
			parsed.timingPoints.emplace_back(std::move(line));
		} else if (currentSection == "HitObjects") {
			parsed.hitObjects.emplace_back(std::move(line));
		}
	}
	return parsed;
}

StepsType
KeymodeToStepsType(int keymode)
{
	switch (keymode) {
		case 3:
			return StepsType_dance_threepanel;
		case 4:
			return StepsType_dance_single;
		case 5:
			return StepsType_pump_single;
		case 6:
			return StepsType_dance_solo;
		case 7:
			return StepsType_kb7_single;
		case 8:
			return StepsType_dance_double;
		case 9:
			return StepsType_popn_nine;
		case 10:
			return StepsType_pump_double;
		default:
			return StepsType_Invalid;
	}
}

bool
TryGetKeymode(const ParsedOsuFile& parsed, int& keymodeOut)
{
	int mode = -1;
	if (!TryParseInt(GetField(parsed.general, "Mode"), mode) || mode != 3) {
		return false;
	}
	double circleSize = 0.0;
	if (!TryParseDouble(GetField(parsed.difficulty, "CircleSize"),
						circleSize)) {
		return false;
	}
	const double rounded = std::round(circleSize);
	if (rounded < 3.0 || rounded > 10.0 ||
		std::fabs(circleSize - rounded) > 1e-3 || parsed.hitObjects.empty()) {
		return false;
	}
	keymodeOut = static_cast<int>(rounded);
	return true;
}

std::string
ParseBackgroundEvent(const std::vector<std::string>& events)
{
	for (const auto& line : events) {
		const auto firstComma = line.find(',');
		if (firstComma == std::string::npos) {
			continue;
		}
		if (TrimCopy(line.substr(0, firstComma)) != "0") {
			continue;
		}
		const auto secondComma = line.find(',', firstComma + 1);
		if (secondComma == std::string::npos) {
			continue;
		}
		const auto restStart =
		  line.find_first_not_of(kWhitespace, secondComma + 1);
		if (restStart == std::string::npos) {
			continue;
		}
		std::string filename;
		if (line[restStart] == '"') {
			const auto closeQuote = line.find('"', restStart + 1);
			if (closeQuote == std::string::npos) {
				continue;
			}
			filename =
			  TrimCopy(line.substr(restStart + 1, closeQuote - restStart - 1));
		} else {
			const auto nextComma = line.find(',', restStart);
			filename =
			  TrimCopy(nextComma == std::string::npos
						 ? line.substr(restStart)
						 : line.substr(restStart, nextComma - restStart));
		}
		if (!filename.empty()) {
			return filename;
		}
	}
	return {};
}

void
ParseHitObjects(const std::vector<std::string>& lines,
				int keymode,
				std::vector<OsuTap>& tapsOut,
				std::vector<OsuHold>& holdsOut)
{
	for (const auto& line : lines) {
		const auto values = SplitCsv(line);
		if (values.size() < 4) {
			continue;
		}
		double x = 0.0;
		double ms = 0.0;
		int typeInt = 0;
		if (!TryParseDouble(values[0], x) || !TryParseDouble(values[2], ms) ||
			!TryParseInt(values[3], typeInt) || typeInt < 0 ||
			ms < kMinTimestampMs || ms > kMaxTimestampMs) {
			continue;
		}
		const auto type = static_cast<unsigned int>(typeInt);
		const double rawCol =
		  std::floor(x * static_cast<double>(keymode) / 512.0);
		const int col = static_cast<int>(
		  std::clamp(rawCol, 0.0, static_cast<double>(keymode - 1)));

		if ((type & 128u) != 0u) {
			if (values.size() < 6) {
				continue;
			}
			const auto colon = values[5].find(':');
			const auto endStr = (colon == std::string::npos)
								  ? values[5]
								  : values[5].substr(0, colon);
			double endMs = 0.0;
			if (!TryParseDouble(endStr, endMs) || endMs < kMinTimestampMs ||
				endMs > kMaxTimestampMs) {
				continue;
			}
			holdsOut.push_back(
			  { ms, endMs, col, OsuSoundRules::hitSampleName(line) });
		} else if ((type & 1u) != 0u) {
			tapsOut.push_back({ ms, col, OsuSoundRules::hitSampleName(line) });
		}
	}
}

int
MsToNoteRow(double ms, const TimingData& timing)
{
	if (!std::isfinite(ms)) {
		return 0;
	}
	const float elapsedSec = static_cast<float>(
	  std::clamp(ms, kMinTimestampMs, kMaxTimestampMs) / 1000.0);
	const float beat = timing.GetBeatFromElapsedTimeNoOffset(elapsedSec);
	if (!std::isfinite(beat) || beat <= 0.0f) {
		return 0;
	}
	const double rawRow =
	  std::floor(static_cast<double>(beat) * ROWS_PER_BEAT + 0.5);
	return static_cast<int>(
	  std::clamp(rawRow, 0.0, static_cast<double>(MAX_NOTE_ROW - 2)));
}

void
BuildTimingData(const std::vector<std::string>& timingLines,
				double earliestNoteMs,
				TimingData& timingOut)
{
	std::vector<OsuTimingPoint> points;
	points.reserve(timingLines.size());

	for (const auto& line : timingLines) {
		const auto values = SplitCsv(line);
		if (values.size() < 2) {
			continue;
		}
		double timeMs = 0.0;
		double beatLength = 0.0;
		if (!TryParseDouble(values[0], timeMs) ||
			!TryParseDouble(values[1], beatLength) ||
			timeMs < kMinTimestampMs || timeMs > kMaxTimestampMs) {
			continue;
		}

		bool isUninherited = beatLength > 0.0;
		if (values.size() >= 7) {
			int uninherited = 0;
			if (TryParseInt(values[6], uninherited)) {
				isUninherited = (uninherited != 0);
			}
		}

		if (isUninherited) {
			if (beatLength <= 0.0) {
				continue;
			}
			const double rawBpm = 60000.0 / beatLength;
			if (std::isnan(rawBpm)) {
				continue;
			}
			const double bpm = std::clamp(rawBpm, kMinBpm, kMaxBpm);
			points.push_back({ timeMs, bpm, 1.0f, true });
		} else {
			if (beatLength >= 0.0) {
				continue;
			}
			const double rawScroll = -100.0 / beatLength;
			if (std::isnan(rawScroll)) {
				continue;
			}
			const float scroll =
			  static_cast<float>(std::clamp(rawScroll, kMinScroll, kMaxScroll));
			points.push_back({ timeMs, 0.0, scroll, false });
		}
	}

	std::stable_sort(points.begin(),
					 points.end(),
					 [](const OsuTimingPoint& a, const OsuTimingPoint& b) {
						 if (a.timeMs != b.timeMs) {
							 return a.timeMs < b.timeMs;
						 }
						 return a.isUninherited && !b.isUninherited;
					 });

	double tFirstRed = 0.0;
	double bpm0 = 120.0;
	for (const auto& tp : points) {
		if (tp.isUninherited) {
			tFirstRed = tp.timeMs;
			bpm0 = tp.bpm;
			break;
		}
	}

	double tMin = std::min(tFirstRed, earliestNoteMs);
	for (const auto& tp : points) {
		tMin = std::min(tMin, tp.timeMs);
	}

	double t0 = tFirstRed;
	if (tMin < tFirstRed) {
		const double beatLen0 = 60000.0 / bpm0;
		const double beatsBefore = std::ceil((tFirstRed - tMin) / beatLen0);
		t0 = tFirstRed - beatsBefore * beatLen0;
	}

	timingOut.Clear();
	timingOut.m_fBeat0OffsetInSeconds = static_cast<float>(-t0 / 1000.0);
	timingOut.AddSegment(BPMSegment(0, static_cast<float>(bpm0)));

	for (const auto& tp : points) {
		if (!tp.isUninherited) {
			continue;
		}
		const int row = MsToNoteRow(tp.timeMs, timingOut);
		timingOut.AddSegment(BPMSegment(row, static_cast<float>(tp.bpm)));
	}

	timingOut.AddSegment(ScrollSegment(0, 1.0f));
	for (const auto& tp : points) {
		const int row = MsToNoteRow(tp.timeMs, timingOut);
		timingOut.AddSegment(
		  ScrollSegment(row, tp.isUninherited ? 1.0f : tp.scrollRatio));
	}
}

double
FindEarliestNoteMs(const std::vector<OsuTap>& taps,
				   const std::vector<OsuHold>& holds)
{
	double earliest = std::numeric_limits<double>::infinity();
	for (const auto& tap : taps) {
		earliest = std::min(earliest, tap.ms);
	}
	for (const auto& hold : holds) {
		earliest = std::min(earliest, hold.msStart);
	}
	return std::isfinite(earliest) ? earliest : 0.0;
}

bool
ReadWholeFile(const std::string& path, std::string& contents)
{
	RageFile f;
	if (!f.Open(path)) {
		return false;
	}
	contents.clear();
	if (f.GetFileSize() > 0) {
		contents.reserve(static_cast<size_t>(f.GetFileSize()));
	}
	return f.Read(contents, -1) >= 0;
}

bool
IsSoundFile(const std::string& path)
{
	if (!IsAFile(path)) {
		return false;
	}
	const auto& extensions = ActorUtil::GetTypeExtensionList(FT_Sound);
	return std::find(extensions.begin(),
					 extensions.end(),
					 make_lower(GetExtension(path))) != extensions.end();
}

/* Finds the sound files a chart names and gives each a place in the song's
 * keysound list.
 *
 * The loader builds the list, so it may add files. A reload of a chart's note
 * data must not: the song's list can come from the cache, and the reload runs
 * on whichever thread decompresses the chart, which must not change the
 * Song. With a null list no note gets a sound. */
class SoundResolver
{
  public:
	SoundResolver(std::string songDir,
				  std::vector<std::string>* list,
				  bool mayAdd)
	  : m_songDir(std::move(songDir))
	  , m_list(list)
	  , m_mayAdd(mayAdd)
	{
	}

	/* Returns the file a sound name stands for, relative to the song folder,
	 * or an empty string. Names repeat across a chart, so answers are kept. */
	std::string File(const std::string& name)
	{
		const auto known = m_files.find(name);
		if (known != m_files.end()) {
			return known->second;
		}
		std::string file;
		// A name that is not valid UTF-8 names no sound; it is never looked
		// up, so it cannot reach the file system or the song cache.
		if (utf8_is_valid(name)) {
			file = OsuSoundRules::resolveSoundName(
			  name, [this](const std::string& candidate) {
				  return IsSoundFile(m_songDir + candidate);
			  });
		}
		m_files.emplace(name, file);
		return file;
	}

	/* Returns the place of a named sound in the keysound list, or -1. */
	int Index(const std::string& name)
	{
		if (m_list == nullptr || name.empty()) {
			return -1;
		}
		const auto file = File(name);
		return m_mayAdd ? OsuSoundRules::allocateSound(*m_list, file)
						: OsuSoundRules::findSound(*m_list, file);
	}

  private:
	std::string m_songDir;
	std::vector<std::string>* m_list;
	bool m_mayAdd;
	std::map<std::string, std::string> m_files;
};

/* Returns the storyboard samples of a chart's [Events] that sound during
 * play and that lie in the range of times the loader accepts. */
std::vector<OsuSoundRules::StoryboardSample>
ParseStoryboardSamples(const std::vector<std::string>& events)
{
	std::vector<OsuSoundRules::StoryboardSample> samples;
	for (const auto& line : events) {
		auto sample = OsuSoundRules::parseStoryboardSample(line);
		if (sample.has_value() && OsuSoundRules::soundsDuringPlay(*sample) &&
			sample->timeMs >= kMinTimestampMs &&
			sample->timeMs <= kMaxTimestampMs) {
			samples.push_back(std::move(*sample));
		}
	}
	return samples;
}

/* A song whose music names no playable file and that has sounds plays from
 * those sounds alone: its music name is cleared so that the song loader does
 * not take some sound file of the folder for music. Without any sound the
 * name stays, and the song is handled as before. */
void
ClearUnusableMusic(Song& song, const std::string& songDir)
{
	if (song.m_vsKeysoundFile.empty()) {
		return;
	}
	const auto music = OsuChartRules::chartMusicFile(song.m_sMusicFile, "");
	if (!music.empty() && IsAFile(Song::GetSongAssetPath(music, songDir))) {
		return;
	}
	song.m_sMusicFile.clear();
}

void
PopulateNoteData(Steps& out,
				 int keymode,
				 const TimingData& timing,
				 const std::vector<OsuTap>& taps,
				 const std::vector<OsuHold>& holds,
				 SoundResolver& sounds)
{
	NoteData newNoteData;
	newNoteData.SetNumTracks(keymode);
	const bool useLifts = PREFSMAN != nullptr && PREFSMAN->LiftsOnOsuHolds;

	std::vector<OsuHold> sortedHolds = holds;
	std::stable_sort(sortedHolds.begin(),
					 sortedHolds.end(),
					 [](const OsuHold& a, const OsuHold& b) {
						 if (a.msStart != b.msStart) {
							 return a.msStart < b.msStart;
						 }
						 return a.msEnd < b.msEnd;
					 });

	std::vector<OsuTapRow> tapRows;
	tapRows.reserve(taps.size());
	for (const auto& tap : taps) {
		tapRows.push_back(
		  { tap.col, MsToNoteRow(tap.ms, timing), sounds.Index(tap.sample) });
	}

	std::vector<std::pair<int, int>> liftRows;
	if (useLifts) {
		liftRows.reserve(sortedHolds.size());
	}

	for (const auto& hold : sortedHolds) {
		const int start = MsToNoteRow(hold.msStart, timing);
		int end = MsToNoteRow(hold.msEnd, timing);
		if (end - start > 0 && useLifts) {
			end -= 1;
		}
		// The sample plays when the note is pressed, so a hold carries it on
		// its head and a hold too short to exist becomes a tap that keeps it.
		const int keysound = sounds.Index(hold.sample);
		if (end <= start) {
			tapRows.push_back({ hold.col, start, keysound });
			continue;
		}
		auto head = TAP_ORIGINAL_HOLD_HEAD;
		head.iKeysoundIndex = keysound;
		newNoteData.AddHoldNote(hold.col, start, end, head);
		if (useLifts) {
			liftRows.emplace_back(hold.col, end + 1);
		}
	}

	for (const auto& [col, row, keysound] : tapRows) {
		if (!newNoteData.IsHoldHeadOrBodyAtRow(col, row, nullptr)) {
			auto tap = TAP_ORIGINAL_TAP;
			tap.iKeysoundIndex = keysound;
			newNoteData.SetTapNote(col, row, tap);
		}
	}

	for (const auto& [col, row] : liftRows) {
		if (newNoteData.GetTapNote(col, row).type == TapNoteType_Empty &&
			!newNoteData.IsHoldHeadOrBodyAtRow(col, row, nullptr)) {
			newNoteData.SetTapNote(col, row, TAP_ORIGINAL_LIFT);
		}
	}

	out.SetNoteData(newNoteData);
}

void
SetSongMetadata(const ParsedOsuFile& parsed,
				const std::string& songFilePath,
				Song& out)
{
	const auto title = GetField(parsed.metadata, "Title");
	const auto titleUnicode = GetField(parsed.metadata, "TitleUnicode");
	const auto artist = GetField(parsed.metadata, "Artist");
	const auto artistUnicode = GetField(parsed.metadata, "ArtistUnicode");
	const auto creator = GetField(parsed.metadata, "Creator");

	out.m_sMainTitle = !titleUnicode.empty() ? titleUnicode : title;
	out.m_sMainTitleTranslit = title;
	out.m_sSubTitle.clear();
	out.m_sSubTitleTranslit.clear();
	out.m_sArtist = !artistUnicode.empty() ? artistUnicode : artist;
	out.m_sArtistTranslit = artist;
	out.m_sCredit = creator;
	out.m_sGenre.clear();

	ConvertString(out.m_sMainTitle, "utf-8,english");
	ConvertString(out.m_sMainTitleTranslit, "utf-8,english");
	ConvertString(out.m_sArtist, "utf-8,english");
	ConvertString(out.m_sArtistTranslit, "utf-8,english");
	ConvertString(out.m_sCredit, "utf-8,english");

	out.m_sMusicFile = GetField(parsed.general, "AudioFilename");
	out.m_sBackgroundFile = ParseBackgroundEvent(parsed.events);
	out.m_sSongFileName = songFilePath;
	out.m_DisplayBPMType = DISPLAY_BPM_ACTUAL;

	double previewMs = -1.0;
	if (TryParseDouble(GetField(parsed.general, "PreviewTime"), previewMs) &&
		previewMs >= 0.0) {
		out.m_fMusicSampleStartSeconds = static_cast<float>(previewMs / 1000.0);
	} else {
		out.m_fMusicSampleStartSeconds = -1.0f;
	}
}

std::string
MakeUniqueChartName(const std::string& preferred,
					const std::string& fallback,
					std::set<std::string>& used)
{
	std::string base = !preferred.empty() ? preferred : fallback;
	if (used.insert(base).second) {
		return base;
	}
	if (!fallback.empty() && fallback != base) {
		const std::string withFallback = base + " (" + fallback + ")";
		if (used.insert(withFallback).second) {
			return withFallback;
		}
	}
	for (int suffix = 2; suffix < 10000; ++suffix) {
		const std::string candidate =
		  base + " (" + std::to_string(suffix) + ")";
		if (used.insert(candidate).second) {
			return candidate;
		}
	}
	return base;
}

float
ParseOverallDifficulty(const ParsedOsuFile& parsed)
{
	double od = -1.0;
	if (TryParseDouble(GetField(parsed.difficulty, "OverallDifficulty"), od) &&
		od >= 0.0 && od <= 20.0) {
		return static_cast<float>(od);
	}
	return -1.0f;
}

} // namespace

void
OsuLoader::GetApplicableFiles(const std::string& sPath,
							  std::vector<std::string>& out)
{
	FILEMAN->GetDirListing(sPath + std::string("*.osu"), out, ONLY_FILE);
}

bool
OsuLoader::LoadNoteDataFromSimfile(const std::string& path, Steps& out)
{
	std::string fileContents;
	if (!ReadWholeFile(path, fileContents)) {
		return false;
	}

	const auto parsed = ParseOsuFile(fileContents);
	int keymode = 0;
	if (!TryGetKeymode(parsed, keymode)) {
		return false;
	}
	if (out.m_StepsType != StepsType_Invalid &&
		KeymodeToStepsType(keymode) != out.m_StepsType) {
		return false;
	}

	std::vector<OsuTap> taps;
	std::vector<OsuHold> holds;
	ParseHitObjects(parsed.hitObjects, keymode, taps, holds);
	if (taps.empty() && holds.empty()) {
		return false;
	}

	const TimingData* timing =
	  !out.m_Timing.empty()
		? &out.m_Timing
		: (out.m_pSong != nullptr ? out.GetTimingData() : nullptr);
	TimingData fallbackTiming;
	if (timing == nullptr || timing->empty()) {
		BuildTimingData(
		  parsed.timingPoints, FindEarliestNoteMs(taps, holds), fallbackTiming);
		timing = &fallbackTiming;
	}

	if (out.GetOsuOD() < 0.0f) {
		const float od = ParseOverallDifficulty(parsed);
		if (od >= 0.0f) {
			out.SetOsuOD(od);
		}
	}

	// Find-only: the indices must agree with the list the song was loaded or
	// cached with.
	SoundResolver sounds(Dirname(path),
						 out.m_pSong != nullptr ? &out.m_pSong->m_vsKeysoundFile
												: nullptr,
						 false);
	PopulateNoteData(out, keymode, *timing, taps, holds, sounds);
	return !out.IsNoteDataEmpty();
}

std::vector<OsuLoader::StoryboardSound>
OsuLoader::LoadStoryboardSounds(const std::string& chartPath)
{
	std::vector<StoryboardSound> sounds;
	std::string fileContents;
	if (!ReadWholeFile(chartPath, fileContents)) {
		return sounds;
	}

	const auto parsed = ParseOsuFile(fileContents);
	SoundResolver resolver(Dirname(chartPath), nullptr, false);
	for (const auto& sample : ParseStoryboardSamples(parsed.events)) {
		auto file = resolver.File(sample.path);
		if (!file.empty()) {
			sounds.push_back({ sample.timeMs, std::move(file) });
		}
	}
	return sounds;
}

bool
OsuLoader::LoadFromDir(const std::string& sPath, Song& out)
{
	std::vector<std::string> aFileNames;
	GetApplicableFiles(sPath, aFileNames);
	std::sort(aFileNames.begin(), aFileNames.end());

	bool hasValidChart = false;
	std::map<StepsType, std::set<std::string>> usedChartNames;
	SoundResolver sounds(sPath, &out.m_vsKeysoundFile, true);

	for (const auto& filename : aFileNames) {
		const auto fullPath = sPath + filename;
		std::string fileContents;
		if (!ReadWholeFile(fullPath, fileContents)) {
			continue;
		}

		const auto parsed = ParseOsuFile(fileContents);
		int keymode = 0;
		if (!TryGetKeymode(parsed, keymode)) {
			continue;
		}
		const StepsType stepsType = KeymodeToStepsType(keymode);
		if (stepsType == StepsType_Invalid) {
			continue;
		}

		std::vector<OsuTap> taps;
		std::vector<OsuHold> holds;
		ParseHitObjects(parsed.hitObjects, keymode, taps, holds);
		if (taps.empty() && holds.empty()) {
			continue;
		}

		auto* chart = out.CreateSteps();
		chart->SetFilename(fullPath);
		chart->m_StepsType = stepsType;
		chart->SetOsuOD(ParseOverallDifficulty(parsed));
		BuildTimingData(parsed.timingPoints,
						FindEarliestNoteMs(taps, holds),
						chart->m_Timing);
		chart->m_Timing.m_sFile = fullPath;

		auto version = GetField(parsed.metadata, "Version");
		auto creator = GetField(parsed.metadata, "Creator");
		ConvertString(version, "utf-8,english");
		ConvertString(creator, "utf-8,english");

		// Provisional slots in file-name order; OrderChartsByDifficulty
		// replaces them once MSD exists.
		const size_t typeCount = out.GetStepsByStepsType(stepsType).size();
		const auto diff = static_cast<Difficulty>(
		  std::min(typeCount, static_cast<size_t>(Difficulty_Edit)));
		chart->SetDifficultyAndDescription(diff, version);
		chart->SetChartName(
		  MakeUniqueChartName(version, filename, usedChartNames[stepsType]));
		chart->SetCredit(creator);
		chart->SetMeter(static_cast<int>(typeCount) + 1);
		chart->TidyUpData();
		chart->SetSavedToDisk(true);

		PopulateNoteData(
		  *chart, keymode, *chart->GetTimingData(), taps, holds, sounds);
		if (chart->IsNoteDataEmpty()) {
			SAFE_DELETE(chart);
			continue;
		}

		// Storyboard sounds are not notes. They join the song's list so that
		// the song counts as having sound and the cache keeps their files; the
		// sounds themselves are read from the chart when it is played.
		for (const auto& sample : ParseStoryboardSamples(parsed.events)) {
			sounds.Index(sample.path);
		}

		if (!hasValidChart) {
			SetSongMetadata(parsed, fullPath, out);
			out.m_SongTiming = chart->m_Timing;
			hasValidChart = true;
		} else if (out.m_sBackgroundFile.empty()) {
			out.m_sBackgroundFile = ParseBackgroundEvent(parsed.events);
		}

		// Charts of one folder can name different audio files. The song's
		// music is the first chart's, so any other file is kept on the chart.
		// A named file that does not exist is ignored, so the chart
		// still plays the song's music instead of nothing.
		const auto chartMusic = OsuChartRules::chartMusicFile(
		  GetField(parsed.general, "AudioFilename"), out.m_sMusicFile);
		if (!chartMusic.empty() &&
			IsAFile(Song::GetSongAssetPath(chartMusic, sPath))) {
			chart->SetMusicFile(chartMusic);
		}

		out.AddSteps(chart);
	}

	if (hasValidChart) {
		ClearUnusableMusic(out, sPath);
	}
	return hasValidChart;
}

void
OsuLoader::OrderChartsByDifficulty(Song& song)
{
	FOREACH_ENUM(StepsType, stepsType)
	{
		std::vector<Steps*> charts;
		std::vector<float> ratings;
		for (auto* chart : song.GetStepsByStepsType(stepsType)) {
			if (make_lower(GetExtension(chart->GetFilename())) != "osu") {
				continue;
			}
			charts.push_back(chart);
			ratings.push_back(chart->GetMSD(1.0F, Skill_Overall));
		}

		const auto order = OsuChartRules::difficultyOrder(ratings);
		for (size_t rank = 0; rank < order.size(); ++rank) {
			auto* chart = charts[order[rank]];
			const auto slot =
			  std::min(rank, static_cast<size_t>(Difficulty_Edit));
			chart->SetDifficulty(static_cast<Difficulty>(slot));
			chart->SetMeter(static_cast<int>(rank) + 1);
		}
	}
}
