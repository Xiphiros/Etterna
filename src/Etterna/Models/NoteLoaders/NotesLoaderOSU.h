#ifndef NOTES_LOADER_OSU_H
#define NOTES_LOADER_OSU_H

#include <string>
#include <vector>

class Song;
class Steps;

namespace OsuLoader {

void
GetApplicableFiles(const std::string& sPath, std::vector<std::string>& out);

bool
LoadFromDir(const std::string& sPath, Song& out);

/* Gives each tap and hold head the index of its sample file in the song's
 * keysound list, found by name in the list as it stands. The list is built by
 * LoadFromDir and may come from the song cache, so this never adds to it. */
bool
LoadNoteDataFromSimfile(const std::string& path, Steps& out);

/* A storyboard sample that sounds during play. */
struct StoryboardSound
{
	double timeMs;
	/* The sound file, relative to the song folder. */
	std::string file;
};

/* Reads the storyboard sample events of a chart file and returns those that
 * sound during play and whose file exists, in file order. Their volume is not
 * returned because the sound chain has no per-sound volume; samples at volume
 * 0 are left out. Storyboard sounds are not notes: adding them to the note
 * data would change the chart key and the score total, so they are read when
 * the chart is played. */
std::vector<StoryboardSound>
LoadStoryboardSounds(const std::string& chartPath);

/* Gives the osu! charts of each key count their difficulty slots and meters
 * in order of difficulty, easiest first, by Overall MSD at rate 1.0. Charts
 * with equal MSD keep the order they were loaded in. LoadFromDir can only
 * give provisional slots in file-name order, because MSD is computed after
 * loading, so Song::LoadFromSongDir calls this once the song has been tidied
 * and before it writes the cache. Charts of other formats are left alone. */
void
OrderChartsByDifficulty(Song& song);

} // namespace OsuLoader

#endif
