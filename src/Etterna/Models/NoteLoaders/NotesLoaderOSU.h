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

bool
LoadNoteDataFromSimfile(const std::string& path, Steps& out);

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
