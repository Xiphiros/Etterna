#ifndef SONGMANAGER_H
#define SONGMANAGER_H

#include "Etterna/Models/Misc/Difficulty.h"
#include "Etterna/Models/Misc/GameConstantsAndTypes.h"
#include "Etterna/Models/Misc/ImageCache.h"
#include "RageUtil/Misc/RageTypes.h"
#include "RageUtil/Utils/RageUtil.h"
#include "Etterna/Models/Misc/ThemeMetric.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>

class LoadingWindow;
class Song;
class Style;
class Steps;
class PlayerOptions;
class Calc;
struct StepsModRatingCache;
struct lua_State;
struct GoalsForChart;

auto
SONG_GROUP_COLOR_NAME(size_t i) -> std::string;
auto
CompareNotesPointersForExtra(const Steps* n1, const Steps* n2) -> bool;

/** @brief The holder for the Songs and its Steps. */
class SongManager
{
  public:
	SongManager();
	~SongManager();

	void InitSongsFromDisk(LoadingWindow* ld);
	void BackfillMultiKeyRatings(LoadingWindow* ld = nullptr);
	void EnqueueModRatingCompute(const Steps* steps,
								 uint32_t modMask,
								 bool highPriority = false);
	[[nodiscard]] auto TryGetCompletedModRating(const std::string& chartkey,
												uint32_t modMask) const
	  -> std::shared_ptr<const StepsModRatingCache>;
	void StoreCompletedModRating(
	  const std::string& chartkey,
	  uint32_t modMask,
	  std::shared_ptr<const StepsModRatingCache> cache);
	void PumpModRatings();
	void StopModRatingWorker();
	[[nodiscard]] auto GetModRatingsGeneration() const -> uint64_t;
	[[nodiscard]] auto GetSongListGeneration() const -> uint64_t;
	void CalcTestStuff();
	void FreeSongs();
	void Cleanup();

	void UnlistSong(Song* song);
	auto PruneDeletedSongs() -> int;

	struct OsuLazerRefreshResult
	{
		bool ok = false;
		int added = 0;
		int removed = 0;
		std::string error;
	};

	[[nodiscard]] auto IsOsuLazerSyncAvailable() const -> bool;
	[[nodiscard]] auto GetOsuLazerPath() const -> std::string;
	auto ValidateOsuLazerPath(const std::string& rawPath,
							  std::string& outNormalizedOrReason) const -> bool;
	auto SetOsuLazerPath(const std::string& rawPath,
						 std::string& outNormalizedOrReason) -> bool;
	[[nodiscard]] auto DetectOsuLazerPath() const -> std::string;
	[[nodiscard]] auto BrowseOsuLazerPath() const -> std::string;
	auto RefreshOsuLazerLibrary() -> OsuLazerRefreshResult;
	static void PushOsuLazerRefreshResult(lua_State* L,
										  const OsuLazerRefreshResult& res);

	void Invalidate(const Song* pStaleSong);
	static auto GetPlaylists() -> std::map<std::string, Playlist>&;
	static void SaveEnabledSongsToPref();
	static void LoadEnabledSongsFromPref();

	void InitAll(LoadingWindow* ld); // songs, groups - everything.
	auto DifferentialReload() -> int;
	auto DifferentialReloadDir(std::string dir) -> int;

	auto IsGroupNeverCached(const std::string& group) const -> bool;
	void SetFavoritedStatus(std::set<std::string>& favs);
	void SetPermaMirroredStatus(std::set<std::string>& pmir);
	void SetHasGoal(std::unordered_map<std::string, GoalsForChart>& goalmap);

	auto GetSongGroupBannerPath(const std::string& sSongGroup) const
	  -> std::string;
	auto GetSongGroupBannerPaths() const -> std::vector<std::string>
	{
		return m_sSongGroupBannerPaths;
	}
	// std::string GetSongGroupBackgroundPath( std::string sSongGroup ) const;
	void GetSongGroupNames(std::vector<std::string>& AddTo) const;
	auto GetSongGroupNames() const -> const std::vector<std::string>&;
	auto DoesSongGroupExist(const std::string& sSongGroup) const -> bool;
	auto GetSongGroupColor(const std::string& sSongGroupName,
						   std::map<std::string, Playlist>& playlists =
							 GetPlaylists()) const -> RageColor;
	auto GetSongColor(const Song* pSong) const -> RageColor;

	// temporary solution to reorganizing the entire songid/stepsid system -
	// mina
	auto GetStepsByChartkey(const std::string& ck) -> Steps*;
	auto GetSongByChartkey(const std::string& ck) -> Song*;
	void UnloadAllCalcDebugOutput();
	auto IsChartLoaded(const std::string& ck) const -> bool
	{
		return SongsByKey.count(ck) == 1 &&
			   StepsByKey.count(ck) ==
				 1; // shouldn't be necessary but apparently it is -mina
	}

	void ResetGroupColors();

	static auto ShortenGroupName(const std::string& sLongGroupName)
	  -> std::string;

	// Lookup
	/**
	 * @brief Retrieve all of the songs that belong to a particular group.
	 * @param sGroupName the name of the group.
	 * @return the songs that belong in the group. */
	auto GetSongs(const std::string& sGroupName) const
	  -> const std::vector<Song*>&;
	void ForceReloadSongGroup(const std::string& sGroupName) const;
	void GenerateCachefilesForGroup(const std::string& sGroupName) const;
	/**
	 * @brief Retrieve all of the songs in the game.
	 * @return all of the songs. */
	auto GetAllSongs() const -> const std::vector<Song*>&
	{
		return GetSongs(GROUP_ALL);
	}
	/**
	 * @brief Retrieve all of the popular songs.
	 *
	 * Popularity is determined specifically by the number of times
	 * a song is chosen.
	 * @return all of the popular songs. */
	auto GetPopularSongs() const -> const std::vector<Song*>&
	{
		return m_pPopularSongs;
	}

	void GetFavoriteSongs(std::vector<Song*>& songs) const;
	/**
	 * @brief Retrieve the number of songs in the game.
	 * @return the number of songs. */
	auto GetNumSongs() const -> int;
	auto GetNumAdditionalSongs() const -> int;
	auto GetNumSongGroups() const -> int;
	// sm-ssc addition:
	auto GetSongGroupByIndex(const unsigned index) -> std::string
	{
		return m_sSongGroupNames[index];
	}

	static void DeleteSteps(Steps* pSteps); // transfers ownership of pSteps
	static auto WasLoadedFromAdditionalSongs(const Song* pSong) -> bool;

	auto GetSongFromDir(std::string sDir) const -> Song*;

	void SortSongs(); // sort m_pSongs by CompareSongPointersByTitle

	// Lua
	void PushSelf(lua_State* L);

	std::string activeplaylist = "";
	std::string playlistcourse = "";
	void ReconcileChartKeysForReloadedSong(
	  Song* reloadedSong,
	  const std::vector<std::string>& oldChartkeys);
	void MakeSongGroupsFromPlaylists(
	  std::map<std::string, Playlist>& playlists = GetPlaylists());
	void DeletePlaylist(
	  const std::string& pl,
	  std::map<std::string, Playlist>& playlists = GetPlaylists());
	static void MakePlaylistFromFavorites(
	  std::set<std::string>& favs,
	  std::map<std::string, Playlist>& playlists = GetPlaylists());

	std::map<std::string, std::vector<Song*>> groupderps;
	std::vector<std::string> playlistGroups; // To delete from groupderps when
											 // rebuilding
											 // playlist groups
	void EnsureGroupsSorted();
	void InvalidateGroupSort();

	static void FinalizeSong(Song* pNewSong, const std::string& dir);
	bool OpenSongFolder(const Song* pSong);

	// calc test stuff
	auto SaveCalcTestCreateNode() const -> XNode*;
	static void LoadCalcTestNode();
	void SaveCalcTestXmlToDir() const;
	std::map<Skillset, CalcTestList> testChartList;
	std::unique_ptr<Calc> calc;

	// Indexed by chartkeys
	void AddKeyedPointers(Song* new_song);
	std::unordered_map<std::string, Song*> SongsByKey;
	std::unordered_map<std::string, Steps*> StepsByKey;

	/* Private songs are playable but never listed: they are in no song list,
	 * group, pack or wheel, and are found by chartkey only. SongManager owns
	 * and frees them. A chartkey held by an ordinary song stays pointed at the
	 * ordinary song in SongsByKey and StepsByKey. Callers that play a private
	 * chart use the Private lookups, never the public ones, which may return
	 * another song's copy of the chart. */
	static auto IsPrivateSongDir(const std::string& dir) -> bool;
	// Takes ownership of song on true. On false the caller still owns it:
	// song is null, has no steps, or one of its chartkeys is already held by
	// another private song.
	auto AddPrivateSong(Song* song) -> bool;
	[[nodiscard]] auto IsPrivateSong(const Song* song) const -> bool;
	[[nodiscard]] auto GetPrivateSongByChartkey(const std::string& ck) const
	  -> Song*;
	[[nodiscard]] auto GetPrivateStepsByChartkey(const std::string& ck) const
	  -> Steps*;
	// Puts every private chartkey that no ordinary song holds into SongsByKey
	// and StepsByKey.
	void OfferPrivateChartsToPublicKeys();

	/////
	// External static util
	static bool InstallSmzip(const std::string& zipFile);

  protected:
	bool m_bGroupsSorted = false;
	auto DifferentialReloadInternal() -> int;
	void UnlistSongInternal(Song* song);
	void RepointChartKeys(const std::unordered_set<std::string>& keys);
	void RemoveEmptyGroups();
	void SyncProfileAfterSongChange(bool applyFlags);
	void LoadStepManiaSongDir(std::string sDir, LoadingWindow* ld);
	static auto IsSongDir(const std::string& sDir) -> bool;
	auto AddGroup(const std::string& sDir, const std::string& sGroupDirName)
	  -> bool;

	void AddSongToList(Song* new_song);
	/** @brief All of the songs that can be played. */
	std::vector<Song*> m_pSongs;
	std::map<std::string, Song*> m_SongsByDir;

	std::vector<std::pair<std::pair<std::string, unsigned int>, Song*>*> cache;

	std::set<std::string> m_GroupsToNeverCache;
	/** @brief The most popular songs ranked by number of plays. */

	std::vector<Song*> m_pDeletedSongs;

	std::vector<Song*> m_pPrivateSongs;
	std::unordered_map<std::string, Song*> m_PrivateSongsByKey;
	std::unordered_map<std::string, Steps*> m_PrivateStepsByKey;
	[[nodiscard]] auto HoldsPrivateKey(const std::string& ck) const -> bool;
	// Rebuilds the private maps of a reloaded private song and re-offers its
	// keys. The public maps are never assigned directly.
	void RefreshPrivateSong(Song* song,
							const std::vector<std::string>& oldChartkeys);

	std::vector<Song*> m_pPopularSongs;

	std::vector<std::string> m_sSongGroupNames;
	std::vector<std::string>
	  m_sSongGroupBannerPaths; // each song group may have a
							   // banner associated with it
	// std::vector<std::string>		m_sSongGroupBackgroundPaths; // each song
	// group may have a background associated with it (very rarely)

	struct Comp
	{
		auto operator()(const std::string& s, const std::string& t) const
		  -> bool
		{
			return CompareStringsAsc(s, t);
		}
	};
	using SongPointerVector = std::vector<Song*>;
	std::map<std::string, SongPointerVector, Comp> m_mapSongGroupIndex;

	ThemeMetric<int> NUM_SONG_GROUP_COLORS;
	ThemeMetric1D<RageColor> SONG_GROUP_COLOR;

	struct ModRatingWorkerState;
	static void RunModRatingWorker(ModRatingWorkerState* w);
	std::unique_ptr<ModRatingWorkerState> m_ModRatingWorker;
};

extern SongManager*
  SONGMAN; // global and accessible from anywhere in our program

#endif
