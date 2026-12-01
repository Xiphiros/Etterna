#include "Etterna/Globals/global.h"
#include "TrainingManager.h"

#include "Core/Services/Locator.hpp"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/Models/Songs/SongCacheIndex.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/Training/BenchmarkChartWriter.h"
#include "Etterna/Models/Training/BenchmarkKeySet.h"
#include "Etterna/Models/Training/ClickTrackOggEncoder.h"
#include "Etterna/Models/Training/ClickTrackSynth.h"
#include "Etterna/Models/Training/PrivateChartRoot.h"
#include "Etterna/Screen/Network/ScreenNetSelectMusic.h"
#include "Etterna/Screen/Others/ScreenSelectMusic.h"
#include "Etterna/Singletons/CryptManager.h"
#include "Etterna/Singletons/GameState.h"
#include "Etterna/Singletons/MessageManager.h"
#include "Etterna/Singletons/ScreenManager.h"
#include "Etterna/Singletons/SongManager.h"
#include "RageUtil/File/RageFile.h"
#include "RageUtil/File/RageFileManager.h"
#include "RageUtil/Utils/RageUtil.h"

#include <array>
#include <cstddef>
#include <vector>

TrainingManager* TRAININGMAN = nullptr;

namespace {

/** Names inside one chart folder. */
const std::string kChartFileName = "chart.sm";
const std::string kMusicFileName = "click.ogg";
/** Prefix of the staging folder next to the final one. */
const std::string kStagingPrefix = "tmp-";
/** Shown wherever the chart text carries an artist, credit or description. */
const std::string kNeutralText = "Benchmark";

void
LogError(const char* code, const std::string& detail)
{
	Locator::getLogger()->error("{} {}", code, detail);
}

auto
WithoutTrailingSlash(const std::string& dir) -> std::string
{
	return dir.empty() || dir.back() != '/' ? dir
											: dir.substr(0, dir.size() - 1);
}

/** Writes one file and checks, from a fresh directory listing, that it landed
 * with the size written: a safe write that fails in its final rename is not
 * reported by RageFile::Close.
 *
 * The file is synced to disk before it is closed (SLOW_FLUSH). The song cache
 * trusts an existing chart folder at start without reading its files, so a
 * folder must never be moved into place before its data is on disk: after a
 * power loss it could otherwise come back with empty files under a surviving
 * cache row. */
auto
WriteFileChecked(const std::string& path, const void* data, std::size_t size)
  -> bool
{
	RageFile file;
	if (!file.Open(path, RageFile::WRITE | RageFile::SLOW_FLUSH)) {
		LogError("ERR_TRAINING_WRITE_OPEN", path + ": " + file.GetError());
		return false;
	}
	const auto written = file.Write(data, size);
	const auto flushed = file.Flush();
	file.Close();
	if (written != static_cast<int>(size) || flushed < 0) {
		LogError("ERR_TRAINING_WRITE_FAILED", path);
		return false;
	}
	FILEMAN->FlushDirCache(Benchmark::kPrivateChartRoot);
	if (FILEMAN->GetFileSizeInBytes(path) != static_cast<int>(size)) {
		LogError("ERR_TRAINING_WRITE_SIZE", path);
		return false;
	}
	return true;
}

/** Removes a chart folder. A chart folder holds plain files; an entry that
 * cannot be removed (a non-empty subfolder, for one) is logged by name and
 * keeps the folder in place. Returns true when the folder is gone afterwards,
 * including when it never existed. */
auto
RemoveChartFolder(const std::string& folder) -> bool
{
	std::vector<std::string> names;
	FILEMAN->GetDirListing(folder + "*", names, ANY_TYPE);
	for (const auto& name : names) {
		if (!FILEMAN->Remove(folder + name)) {
			LogError("ERR_TRAINING_REMOVE_ENTRY", folder + name);
		}
	}
	const auto folderNoSlash = WithoutTrailingSlash(folder);
	FILEMAN->Remove(folderNoSlash);
	FILEMAN->FlushDirCache(Benchmark::kPrivateChartRoot);
	return !FILEMAN->IsADirectory(folderNoSlash);
}

/** True when the folder holds a non-empty chart file and music file. The
 * listing is read fresh from disk. */
auto
ChartFolderHasFiles(const std::string& folder) -> bool
{
	FILEMAN->FlushDirCache(Benchmark::kPrivateChartRoot);
	return FILEMAN->GetFileSizeInBytes(folder + kChartFileName) > 0 &&
		   FILEMAN->GetFileSizeInBytes(folder + kMusicFileName) > 0;
}

auto
Lua_StringArg(lua_State* L, int index, std::string& out) -> bool
{
	if (lua_type(L, index) != LUA_TSTRING) {
		return false;
	}
	std::size_t length = 0;
	const char* text = lua_tolstring(L, index, &length);
	if (text == nullptr) {
		return false;
	}
	out.assign(text, length);
	return true;
}

} // namespace

/** What StartChart replaced, kept until song select is entered again. */
struct TrainingManager::PlaySession
{
	Song* pPrivateSong = nullptr;
	Song* pPreviousSong = nullptr;
	Steps* pPreviousSteps = nullptr;
	/** Preferred, Song, Current and Stage levels, in that order. */
	std::array<float, 4> previousRates{};
};

TrainingManager::TrainingManager()
{
	// Register with Lua.
	{
		Lua* L = LUA->Get();
		lua_pushstring(L, "TRAININGMAN");
		this->PushSelf(L);
		lua_settable(L, LUA_GLOBALSINDEX);
		LUA->Release(L);
	}
}

TrainingManager::~TrainingManager()
{
	// Unregister with Lua.
	LUA->UnsetGlobal("TRAININGMAN");
}

void
TrainingManager::Update(float /* fDeltaTime */)
{
	// Installation is synchronous, so nothing is pending between frames.
}

auto
TrainingManager::GetCatalog() -> const Benchmark::CatalogIndex&
{
	if (!m_bCatalogBuilt) {
		// Same hashing as Steps::GenerateChartKey, so catalog keys equal the
		// keys of the loaded charts.
		const Benchmark::Sha1HexFn sha1Hex = [](const std::string& bytes) {
			return BinaryToHex(CryptManager::GetSHA1ForString(bytes));
		};
		m_Catalog = Benchmark::indexCatalog(Benchmark::buildCatalog(sha1Hex));
		m_bCatalogBuilt = true;
	}
	return m_Catalog;
}

auto
TrainingManager::FindChart(const std::string& chartKey)
  -> const Benchmark::Chart*
{
	return Benchmark::findChart(GetCatalog(), chartKey);
}

auto
TrainingManager::IsChartInstalled(const std::string& chartKey) const -> bool
{
	return SONGMAN != nullptr &&
		   SONGMAN->GetPrivateStepsByChartkey(chartKey) != nullptr;
}

auto
TrainingManager::LoadChartFolder(const std::string& folder,
								 const std::string& chartKey) -> bool
{
	const std::string dir = Benchmark::kPrivateChartRoot + folder + "/";

	auto song = std::make_unique<Song>();
	if (!song->LoadFromSongDir(dir)) {
		LogError("ERR_TRAINING_LOAD_FAILED", dir);
		return false;
	}
	bool holdsChart = false;
	for (const auto* steps : song->GetAllSteps()) {
		if (steps != nullptr && steps->GetChartKey() == chartKey) {
			holdsChart = true;
		}
	}
	if (!holdsChart) {
		LogError("ERR_TRAINING_CHART_MISMATCH", dir);
		return false;
	}
	if (!SONGMAN->AddPrivateSong(song.get())) {
		LogError("ERR_TRAINING_REGISTER_FAILED", dir);
		return false;
	}
	// SongManager owns the song from here on.
	song.release();
	return true;
}

auto
TrainingManager::GenerateChartFolder(const Benchmark::Chart& chart,
									 const std::string& folder) -> bool
{
	const std::string stagingDir =
	  Benchmark::kPrivateChartRoot + kStagingPrefix + folder + "/";
	const std::string finalDir = Benchmark::kPrivateChartRoot + folder + "/";

	if (chart.layout == nullptr) {
		LogError("ERR_TRAINING_NO_LAYOUT", chart.title);
		return false;
	}

	// The chart text and the audio are built before anything touches the disk.
	Benchmark::ChartFileOptions options;
	options.artist = kNeutralText;
	options.credit = kNeutralText;
	options.description = kNeutralText;
	options.musicFile = kMusicFileName;
	const std::string chartText = Benchmark::writeChartFile(chart, options);

	// Pattern clicks for every chart: the catalog does not say which families
	// want a plain metronome.
	ClickTrackSynth::Input input;
	input.bpm = chart.bpm;
	input.rows = chart.layout->rows;
	input.rowsPerBar = Benchmark::rowsPerBar;
	input.mode = ClickTrackSynth::Mode::Pattern;
	if (!ClickTrackSynth::isValid(input)) {
		LogError("ERR_TRAINING_SYNTH_INPUT", chart.title);
		return false;
	}
	const auto samples = ClickTrackSynth::synthesize(input);
	const auto ogg = ClickTrackOggEncoder::encodeOggVorbis(
	  samples, ClickTrackSynth::kSampleRate);
	if (ogg.empty()) {
		LogError("ERR_TRAINING_ENCODE_FAILED", chart.title);
		return false;
	}

	// A staging folder left by an earlier run is cleared first, so a file
	// from that run cannot end up in this chart's folder.
	if (!RemoveChartFolder(stagingDir)) {
		LogError("ERR_TRAINING_STAGING_CLEAR", stagingDir);
		return false;
	}
	const bool written =
	  WriteFileChecked(
		stagingDir + kChartFileName, chartText.data(), chartText.size()) &&
	  WriteFileChecked(stagingDir + kMusicFileName, ogg.data(), ogg.size());
	if (!written) {
		RemoveChartFolder(stagingDir);
		return false;
	}

	// A folder that exists here did not load as this chart, so it is replaced.
	if (!RemoveChartFolder(finalDir)) {
		LogError("ERR_TRAINING_FOLDER_CLEAR", finalDir);
		RemoveChartFolder(stagingDir);
		return false;
	}
	FILEMAN->FlushDirCache(Benchmark::kPrivateChartRoot);
	const bool moved = FILEMAN->Move(WithoutTrailingSlash(stagingDir),
									 WithoutTrailingSlash(finalDir));
	// Move registers the new folder name as a file in the directory cache.
	FILEMAN->FlushDirCache(Benchmark::kPrivateChartRoot);
	if (!moved || !FILEMAN->IsAFile(finalDir + kChartFileName) ||
		!FILEMAN->IsAFile(finalDir + kMusicFileName)) {
		LogError("ERR_TRAINING_MOVE_FAILED", finalDir);
		RemoveChartFolder(stagingDir);
		RemoveChartFolder(finalDir);
		return false;
	}
	return true;
}

auto
TrainingManager::EnsureChartInstalled(const std::string& chartKey) -> bool
{
	if (SONGMAN == nullptr || FILEMAN == nullptr) {
		LogError("ERR_TRAINING_NOT_READY", chartKey);
		return false;
	}
	if (IsChartInstalled(chartKey)) {
		return true;
	}
	const auto* chart = FindChart(chartKey);
	if (chart == nullptr) {
		LogError("ERR_TRAINING_UNKNOWN_CHART", chartKey);
		return false;
	}

	const std::string folder = Benchmark::chartFolderName(*chart);
	const std::string dir = Benchmark::kPrivateChartRoot + folder + "/";

	// The folder can exist while its chart is not loaded: the song cache is
	// off, or its row was dropped or failed the folder check at start. It is
	// used only when both files are present and not empty: a load accepts an
	// empty music file, and the chart would then be registered, cached as it
	// is and refused by StartChart at every start of the game.
	if (FILEMAN->IsADirectory(WithoutTrailingSlash(dir)) &&
		ChartFolderHasFiles(dir) && LoadChartFolder(folder, chartKey)) {
		return true;
	}

	if (!GenerateChartFolder(*chart, folder)) {
		return false;
	}
	if (!LoadChartFolder(folder, chartKey)) {
		// A load that parsed the folder wrote a song cache row, even when the
		// chart then did not match or register.
		if (SONGINDEX != nullptr) {
			SONGINDEX->DeleteSongFromDBByDir(dir);
		}
		RemoveChartFolder(dir);
		return false;
	}
	return true;
}

auto
TrainingManager::StartChart(const std::string& chartKey) -> bool
{
	if (m_pSession != nullptr) {
		LogError("ERR_TRAINING_START_BUSY", chartKey);
		return false;
	}
	if (SCREENMAN == nullptr || GAMESTATE == nullptr || SONGMAN == nullptr) {
		LogError("ERR_TRAINING_NOT_READY", chartKey);
		return false;
	}
	auto* top = SCREENMAN->GetTopScreen();
	auto* select = dynamic_cast<ScreenSelectMusic*>(top);
	if (select == nullptr ||
		dynamic_cast<ScreenNetSelectMusic*>(top) != nullptr) {
		LogError("ERR_TRAINING_START_SCREEN", chartKey);
		return false;
	}

	if (!EnsureChartInstalled(chartKey)) {
		return false;
	}
	// The manager's own copy, never the public lookup: an ordinary pack may
	// hold the same chart and own the public key.
	auto* song = SONGMAN->GetPrivateSongByChartkey(chartKey);
	auto* steps = SONGMAN->GetPrivateStepsByChartkey(chartKey);
	if (song == nullptr || steps == nullptr) {
		LogError("ERR_TRAINING_START_NOT_LOADED", chartKey);
		return false;
	}
	// A registered chart is trusted at start; its files are checked here, since
	// gameplay would stop the game on a missing music file.
	if (!ChartFolderHasFiles(song->GetSongDir())) {
		LogError("ERR_TRAINING_START_FILES", song->GetSongDir());
		return false;
	}

	auto session = std::make_unique<PlaySession>();
	session->pPrivateSong = song;
	session->pPreviousSong = GAMESTATE->m_pCurSong;
	session->pPreviousSteps = GAMESTATE->m_pCurSteps;
	session->previousRates = {
		GAMESTATE->m_SongOptions.GetPreferred().m_fMusicRate,
		GAMESTATE->m_SongOptions.GetSong().m_fMusicRate,
		GAMESTATE->m_SongOptions.GetCurrent().m_fMusicRate,
		GAMESTATE->m_SongOptions.GetStage().m_fMusicRate,
	};
	if (!select->StartPrivateChart(song, steps)) {
		LogError("ERR_TRAINING_START_REFUSED", chartKey);
		return false;
	}
	m_pSession = std::move(session);
	return true;
}

void
TrainingManager::RestoreAfterPlay()
{
	if (m_pSession == nullptr) {
		return;
	}
	const auto session = std::move(m_pSession);

	// After a visit to the title screen the game state was reset, and what it
	// holds now is not ours to overwrite.
	if (GAMESTATE != nullptr &&
		GAMESTATE->m_pCurSong == session->pPrivateSong) {
		// A song unlisted during the play stays allocated but the wheel cannot
		// show it; the wheel then picks its own.
		const bool previousListed =
		  session->pPreviousSong != nullptr && SONGMAN != nullptr &&
		  SONGMAN->GetSongFromDir(session->pPreviousSong->GetSongDir()) ==
			session->pPreviousSong;
		GAMESTATE->m_pCurSong.Set(previousListed ? session->pPreviousSong
												 : nullptr);
		GAMESTATE->m_pCurSteps.Set(previousListed ? session->pPreviousSteps
												  : nullptr);
		GAMESTATE->m_SongOptions.GetPreferred().m_fMusicRate =
		  session->previousRates[0];
		GAMESTATE->m_SongOptions.GetSong().m_fMusicRate =
		  session->previousRates[1];
		GAMESTATE->m_SongOptions.GetCurrent().m_fMusicRate =
		  session->previousRates[2];
		GAMESTATE->m_SongOptions.GetStage().m_fMusicRate =
		  session->previousRates[3];
		MESSAGEMAN->Broadcast("RateChanged");
	}
}

// lua start
#include "Etterna/Models/Lua/LuaBinding.h"

class LunaTrainingManager : public Luna<TrainingManager>
{
  public:
	static int IsBenchmarkChart(T* /* p */, lua_State* L)
	{
		std::string chartKey;
		lua_pushboolean(L,
						Lua_StringArg(L, 1, chartKey) &&
						  Benchmark::IsBenchmarkChart(chartKey));
		return 1;
	}

	static int EnsureChartInstalled(T* p, lua_State* L)
	{
		std::string chartKey;
		lua_pushboolean(L,
						Lua_StringArg(L, 1, chartKey) &&
						  p->EnsureChartInstalled(chartKey));
		return 1;
	}

	static int StartChart(T* p, lua_State* L)
	{
		std::string chartKey;
		lua_pushboolean(
		  L, Lua_StringArg(L, 1, chartKey) && p->StartChart(chartKey));
		return 1;
	}

	static int IsChartInstalled(T* p, lua_State* L)
	{
		std::string chartKey;
		lua_pushboolean(
		  L, Lua_StringArg(L, 1, chartKey) && p->IsChartInstalled(chartKey));
		return 1;
	}

	static int GetChartCount(T* p, lua_State* L)
	{
		lua_pushinteger(
		  L, static_cast<lua_Integer>(p->GetCatalog().charts.size()));
		return 1;
	}

	static int GetCharts(T* p, lua_State* L)
	{
		const auto& charts = p->GetCatalog().charts;
		lua_createtable(L, static_cast<int>(charts.size()), 0);
		int index = 1;
		for (const auto& chart : charts) {
			lua_createtable(L, 0, 6);
			LuaHelpers::Push(L, chart.chartKey);
			lua_setfield(L, -2, "chartKey");
			LuaHelpers::Push(L, chart.pillarId);
			lua_setfield(L, -2, "pillarId");
			LuaHelpers::Push(L, chart.hand);
			lua_setfield(L, -2, "hand");
			lua_pushinteger(L, chart.bpm);
			lua_setfield(L, -2, "bpm");
			LuaHelpers::Push(L, chart.title);
			lua_setfield(L, -2, "title");
			lua_pushboolean(L, p->IsChartInstalled(chart.chartKey));
			lua_setfield(L, -2, "installed");
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The next three answer "nothing yet", which a theme reads as no rating and
	// no routine: GetRatingSummary a table whose rating is 0, GetDailyRoutine
	// nil, StartDailyRoutine false. They exist so theme calls never fail.
	static int GetRatingSummary(T* /* p */, lua_State* L)
	{
		lua_createtable(L, 0, 1);
		lua_pushnumber(L, 0);
		lua_setfield(L, -2, "rating");
		return 1;
	}

	static int GetDailyRoutine(T* /* p */, lua_State* L)
	{
		lua_pushnil(L);
		return 1;
	}

	static int StartDailyRoutine(T* /* p */, lua_State* L)
	{
		lua_pushboolean(L, false);
		return 1;
	}

	LunaTrainingManager()
	{
		ADD_METHOD(IsBenchmarkChart);
		ADD_METHOD(EnsureChartInstalled);
		ADD_METHOD(StartChart);
		ADD_METHOD(IsChartInstalled);
		ADD_METHOD(GetChartCount);
		ADD_METHOD(GetCharts);
		ADD_METHOD(GetRatingSummary);
		ADD_METHOD(GetDailyRoutine);
		ADD_METHOD(StartDailyRoutine);
	}
};

LUA_REGISTER_CLASS(TrainingManager)
// lua end
