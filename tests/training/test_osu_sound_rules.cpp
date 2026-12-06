// Standalone test of the osu! sound rules: the sample file a hit object names,
// the storyboard sample events, how a sound name finds its file, and how a file
// gets its place in a song's keysound list. A reload of a chart's note data
// must give each note the index the song's cached list already holds, so the
// list helpers are checked against a list that is filled before the lookup. Run
// from the repository root.

#include "Etterna/Models/NoteLoaders/OsuSoundRules.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace OsuSoundRules;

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
checkInt(int got, int want, const char* what)
{
	check(got == want,
		  std::string(what) + ": got " + std::to_string(got) + ", want " +
			std::to_string(want));
}

void
checkNear(double got, double want, const char* what)
{
	check(std::fabs(got - want) < 1e-9,
		  std::string(what) + ": got " + std::to_string(got) + ", want " +
			std::to_string(want));
}

std::string
lowerCopy(std::string text)
{
	std::transform(text.begin(), text.end(), text.begin(), [](char c) {
		return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
	});
	return text;
}

// A song folder that answers like the engine: file names match without regard
// to case.
class Folder
{
  public:
	explicit Folder(const std::vector<std::string>& files)
	{
		for (const auto& file : files) {
			names.insert(lowerCopy(file));
		}
	}

	std::string resolve(const std::string& name) const
	{
		return resolveSoundName(name, [this](const std::string& candidate) {
			return names.count(lowerCopy(candidate)) != 0;
		});
	}

  private:
	std::set<std::string> names;
};

void
checkHitSampleName()
{
	checkText(hitSampleName("64,192,1000,1,0"), "", "tap without extras");
	checkText(hitSampleName("64,192,1000,1,0,0:0:0:0:"),
			  "",
			  "tap with an empty sample name");
	checkText(hitSampleName("64,192,1000,1,0,0:0:0:0"),
			  "",
			  "tap with extras that stop before the name");
	checkText(hitSampleName("64,192,1000,1,0,0:0:0:80:kick.wav"),
			  "kick.wav",
			  "tap with a sample name");
	checkText(hitSampleName("64,192,1000,5,0,2:1:3:60:Sub\\Kick.wav"),
			  "Sub\\Kick.wav",
			  "tap with a new-combo bit keeps the name as written");
	checkText(hitSampleName("64,192,1000,128,0,1500"),
			  "",
			  "hold without sample fields");
	checkText(hitSampleName("64,192,1000,128,0,1500:0:0:0:0:"),
			  "",
			  "hold with an empty sample name");
	checkText(hitSampleName("64,192,1000,128,0,1500:0:0:0:70:snare.wav"),
			  "snare.wav",
			  "hold with a sample name");
	checkText(hitSampleName("64,192,1000,128,0,1500:0:0:70:snare.wav"),
			  "",
			  "hold fields are read from after the end time");
	checkText(hitSampleName("64,192,1000,2,0,L|1:1,1,10,0:0:0:0:x.wav"),
			  "",
			  "other object types name no file");
	checkText(
	  hitSampleName("64,192,1000,x,0,0:0:0:0:kick.wav"), "", "unreadable type");
	checkText(hitSampleName(""), "", "empty line");
}

void
checkStoryboardPath()
{
	checkText(cleanStoryboardPath("\"sb\\hit.wav\""),
			  "sb/hit.wav",
			  "quoted, backslash");
	checkText(cleanStoryboardPath("\"sb\\\\hit.wav\""),
			  "sb/hit.wav",
			  "quoted, doubled backslash");
	checkText(cleanStoryboardPath("hit.wav"), "hit.wav", "plain");
	checkText(cleanStoryboardPath("  \"hit.wav\"  "), "hit.wav", "padded");
	checkText(cleanStoryboardPath("\"\""), "", "empty quotes");
	checkText(cleanStoryboardPath("\"a\\\\\\b.wav\""),
			  "a//b.wav",
			  "three backslashes keep one pair and one single");
}

void
checkStoryboardSample()
{
	const auto plain = parseStoryboardSample("Sample,1500,0,\"hit.wav\",80");
	check(plain.has_value(), "sample line parses");
	if (plain.has_value()) {
		checkNear(plain->timeMs, 1500.0, "sample time");
		check(plain->layer == StoryLayer::Background, "sample layer");
		checkText(plain->path, "hit.wav", "sample path");
		checkInt(plain->volume, 80, "sample volume");
	}

	const auto numbered =
	  parseStoryboardSample("5,2000.5,3,\"sb\\\\boom.ogg\"");
	check(numbered.has_value(), "numbered event and layer parse");
	if (numbered.has_value()) {
		checkNear(numbered->timeMs, 2000.5, "numbered time");
		check(numbered->layer == StoryLayer::Foreground, "numbered layer");
		checkText(numbered->path, "sb/boom.ogg", "backslashed path");
		checkInt(numbered->volume, 100, "volume defaults to the maximum");
	}

	const auto named =
	  parseStoryboardSample("Sample,-250,Overlay,\"a.wav\",50");
	check(named.has_value(), "named layer and negative time parse");
	if (named.has_value()) {
		checkNear(named->timeMs, -250.0, "negative time");
		check(named->layer == StoryLayer::Overlay, "named layer");
	}

	const auto loud = parseStoryboardSample("Sample,0,0,\"a.wav\",150");
	check(loud.has_value() && loud->volume == 100, "volume above 100 clamps");
	const auto quiet = parseStoryboardSample("Sample,0,0,\"a.wav\",-5");
	check(quiet.has_value() && quiet->volume == 0, "negative volume clamps");

	check(!parseStoryboardSample("0,0,\"bg.jpg\",0,0").has_value(),
		  "background event is not a sample");
	check(!parseStoryboardSample("Sprite,Background,Centre,\"a.png\",0,0")
			 .has_value(),
		  "sprite event is not a sample");
	check(!parseStoryboardSample("Sample,0,0").has_value(), "too few fields");
	check(!parseStoryboardSample("Sample,soon,0,\"a.wav\",50").has_value(),
		  "unreadable time");
	check(!parseStoryboardSample("Sample,0,Sideways,\"a.wav\",50").has_value(),
		  "unknown layer name");
	check(!parseStoryboardSample("Sample,0,9,\"a.wav\",50").has_value(),
		  "layer number out of range");
	check(!parseStoryboardSample("Sample,0,0,\"\",50").has_value(),
		  "empty path");
	check(!parseStoryboardSample("Sample,0,0,\"a.wav\",loud").has_value(),
		  "unreadable volume");
	check(!parseStoryboardSample("").has_value(), "empty line");
}

void
checkLayerFilter()
{
	const auto sounds = [](const char* line) {
		const auto sample = parseStoryboardSample(line);
		return sample.has_value() && soundsDuringPlay(*sample);
	};
	check(sounds("Sample,0,0,\"a.wav\",100"), "background layer sounds");
	check(!sounds("Sample,0,1,\"a.wav\",100"), "fail layer by number is out");
	check(!sounds("Sample,0,Fail,\"a.wav\",100"), "fail layer by name is out");
	check(sounds("Sample,0,2,\"a.wav\",100"), "pass layer sounds");
	check(sounds("Sample,0,Foreground,\"a.wav\",100"), "foreground sounds");
	check(sounds("Sample,0,4,\"a.wav\",100"), "overlay sounds");
	check(!sounds("Sample,0,0,\"a.wav\",0"), "volume 0 is silent");
}

void
checkStoryboardSoundsPlay()
{
	check(storyboardSoundsPlay(true, true),
		  "hit sounds on, music: storyboard sounds play");
	check(storyboardSoundsPlay(true, false),
		  "hit sounds on, no music: storyboard sounds play");
	check(!storyboardSoundsPlay(false, true),
		  "hit sounds off, music: storyboard sounds are left out");
	check(storyboardSoundsPlay(false, false),
		  "hit sounds off, no music: storyboard sounds are the only sound");
}

void
checkResolution()
{
	const Folder folder({ "hit.wav",
						  "Snare.OGG",
						  "sb/boom.mp3",
						  "kick.ogg",
						  "a,b.wav",
						  "x.wav",
						  "x.mp3",
						  "y.wav",
						  "y",
						  "sb.v2/tom.wav" });

	checkText(folder.resolve("hit.wav"), "hit.wav", "name as given");
	checkText(folder.resolve("HIT.WAV"),
			  "HIT.WAV",
			  "case differs from the file, spelling as given");
	checkText(folder.resolve("hit"), "hit.wav", "extension added");
	checkText(folder.resolve("snare"),
			  "snare.ogg",
			  "extension added, file in other case");
	checkText(
	  folder.resolve("kick.wav"), "kick.ogg", "named wav, shipped as ogg");
	checkText(
	  folder.resolve("kick.mp3"), "kick.ogg", "named mp3, shipped as ogg");
	checkText(folder.resolve("sb\\boom.wav"),
			  "sb/boom.mp3",
			  "backslash path, other extension");
	checkText(folder.resolve("sb.v2/tom"),
			  "sb.v2/tom.wav",
			  "a dot in a folder name is not an extension");
	checkText(folder.resolve("  hit.wav "), "hit.wav", "padded name");
	checkText(folder.resolve("x"), "x.wav", "wav before mp3");
	checkText(
	  folder.resolve("y.wav"), "y.wav", "name as given before stripped");
	checkText(folder.resolve("missing.wav"), "", "no such file");
	checkText(folder.resolve(""), "", "empty name");
	checkText(folder.resolve("../hit.wav"), "", "parent folder");
	checkText(
	  folder.resolve("sb/../hit.wav"), "", "parent folder in the middle");
	checkText(folder.resolve("/hit.wav"), "", "absolute path");
	checkText(folder.resolve("a,b.wav"), "", "name with a comma is skipped");

	std::vector<std::string> asked;
	const auto none =
	  resolveSoundName("kick.wav", [&asked](const std::string& c) {
		  asked.push_back(c);
		  return false;
	  });
	checkText(none, "", "nothing exists");
	const std::vector<std::string> wantOrder{ "kick.wav",	  "kick.wav.wav",
											  "kick.wav.mp3", "kick.wav.ogg",
											  "kick",		  "kick.mp3",
											  "kick.ogg" };
	check(asked == wantOrder, "candidates are tried in the client's order");
}

void
checkKeysoundList()
{
	std::vector<std::string> list{ "a.wav", "B.ogg" };

	checkInt(findSound(list, "a.wav"), 0, "find exact");
	checkInt(findSound(list, "b.OGG"), 1, "find in other case");
	checkInt(findSound(list, "c.wav"), -1, "find missing");
	checkInt(findSound(list, ""), -1, "find empty");
	checkInt(findSound(list, "x,y.wav"), -1, "find a name with a comma");

	checkInt(allocateSound(list, "B.OGG"), 1, "allocate existing");
	check(list.size() == 2, "allocating an existing file adds nothing");
	checkText(list[1], "B.ogg", "the first spelling stays");
	checkInt(allocateSound(list, "c.wav"), 2, "allocate new");
	checkInt(allocateSound(list, "C.WAV"), 2, "allocate the new one again");
	check(list.size() == 3, "one entry for one file");
	checkInt(allocateSound(list, ""), -1, "allocate empty");
	checkInt(
	  allocateSound(list, "d,e.wav"), -1, "allocate a name with a comma");
	check(list.size() == 3, "refused names add nothing");

	// A song read from the cache already holds its list. A reload of a chart
	// finds each file in that list and adds nothing, so the index of a note is
	// the one the first load gave it.
	const Folder folder({ "hit.wav", "Snare.OGG", "kick.ogg" });
	std::vector<std::string> loaded;
	const char* names[] = { "hit", "snare.wav", "hit.wav", "kick" };
	std::vector<int> firstLoad;
	for (const auto* name : names) {
		firstLoad.push_back(allocateSound(loaded, folder.resolve(name)));
	}
	const std::vector<std::string> cached = loaded;
	std::vector<int> reload;
	for (const auto* name : names) {
		reload.push_back(findSound(cached, folder.resolve(name)));
	}
	check(firstLoad == reload, "a reload against the cached list agrees");
	check(firstLoad == std::vector<int>({ 0, 1, 0, 2 }),
		  "indices follow first use");
	checkInt(findSound(cached, folder.resolve("missing")),
			 -1,
			 "an unresolved name has no index");
}

void
checkChainTime()
{
	checkNear(chainStartSeconds(1500.0, 0.0), 1.5, "plain time");
	checkNear(chainStartSeconds(1500.0, 0.25), 1.75, "latency is added");
	checkNear(chainStartSeconds(-200.0, 0.0), 0.0, "before the start");
	checkNear(chainStartSeconds(-200.0, 0.5), 0.3, "latency can bring it back");
	checkNear(chainStartSeconds(-200.0, 0.1), 0.0, "still before the start");
}

} // namespace

int
main()
{
	checkHitSampleName();
	checkStoryboardPath();
	checkStoryboardSample();
	checkLayerFilter();
	checkStoryboardSoundsPlay();
	checkResolution();
	checkKeysoundList();
	checkChainTime();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all osu sound rule checks passed\n");
	return 0;
}
