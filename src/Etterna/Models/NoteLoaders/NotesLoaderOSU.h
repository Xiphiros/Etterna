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

} // namespace OsuLoader

#endif
