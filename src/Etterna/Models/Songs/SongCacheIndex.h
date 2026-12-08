#ifndef SONG_CACHE_INDEX_H
#define SONG_CACHE_INDEX_H

#include "Etterna/FileTypes/IniFile.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/MultiKeyCalc/MultiKeyCalc.h"
#include "arch/LoadingWindow/LoadingWindow.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <SQLiteCpp/VariadicBind.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct StepsMultiKeyCache;

class SongDBCacheItem
{
};
class SongCacheIndex
{
	IniFile CacheIndex;
	static std::string MangleName(const std::string& Name);

	bool OpenDB();
	void ConfigureDBPragmas() const;
	void ResetDB();
	void DeleteDB();
	void CreateDBTables() const;
	void EnsureMultiKeyTables() const;
	void EnsureLoaderVersionTable() const;
	int ReadLoaderVersion(const char* name) const;
	void WriteLoaderVersionUnlocked(const char* name, int version) const;
	void DeleteSongFromDBByDirUnlocked(const std::string& dir) const;
	bool DBEmpty{ true };
	SQLite::Transaction* curTransaction{ nullptr };
	mutable std::mutex m_CacheWriteMutex;
	mutable std::mutex m_MultiKeyDbMutex;

	struct DanCacheKey
	{
		std::string chartkey;
		uint32_t modMask = 0;
		int ratePermille = 1000;
		int odCenti = 800;
		bool operator==(const DanCacheKey& other) const = default;
	};
	struct DanCacheKeyHash
	{
		size_t operator()(const DanCacheKey& k) const noexcept
		{
			size_t h = std::hash<std::string>{}(k.chartkey);
			h ^= std::hash<uint32_t>{}(k.modMask) + 0x9e3779b9u + (h << 6) +
				 (h >> 2);
			h ^= std::hash<int>{}(k.ratePermille) + 0x9e3779b9u + (h << 6) +
				 (h >> 2);
			h ^= std::hash<int>{}(k.odCenti) + 0x9e3779b9u + (h << 6) +
				 (h >> 2);
			return h;
		}
	};
	mutable std::mutex m_PendingDanMutex;
	mutable std::unordered_map<DanCacheKey,
							   MultiKeyCalc::DanEstimate,
							   DanCacheKeyHash>
	  m_PendingDanWrites;
	mutable std::unordered_map<std::string, float> m_PendingOsuOdUpdates;

  public:
	static constexpr int kMultiKeyCalcVersion = 2;
	SQLite::Database* db{ nullptr };
	SongCacheIndex();
	~SongCacheIndex();
	inline std::pair<std::string, int> SongFromStatement(
	  Song* song,
	  SQLite::Statement& query) const;
	void LoadHyperCache(LoadingWindow* ld,
						std::map<std::string, Song*>& hyperCache);
	void LoadCache(
	  LoadingWindow* ld,
	  std::vector<std::pair<std::pair<std::string, unsigned int>, Song*>*>&
		cache) const;
	void DeleteSongFromDBByCondition(const std::string& condition) const;
	void DeleteSongFromDB(Song* songPtr) const;
	void DeleteSongFromDBByDir(const std::string& dir) const;
	void DeleteSongFromDBByDirHash(unsigned int hash) const;
	static std::string GetCacheFilePath(const std::string& sGroup,
										const std::string& sPath);
	unsigned GetCacheHash(const std::string& path) const;
	bool delay_save_cache;

	int64_t InsertStepsTimingData(const TimingData& timing) const;
	int64_t InsertSteps(Steps* pSteps, int64_t songID) const;
	bool LoadSongFromCache(Song* song, const std::string& dir);
	bool CacheSong(Song& song, const std::string& dir) const;
	void StartTransaction();
	void FinishTransaction();

	/* The version of the osu! loader that wrote the osu! rows of the cache.
	 * A database without a stored version reports 0. A database created by
	 * this build has no rows to refresh and stores the current version. */
	int GetOsuLoaderVersion() const;
	void SetOsuLoaderVersion(int version) const;

	/* The version of the chart row check that last ran on this cache. A
	 * database without a stored version reports 0. A database created by this
	 * build holds no bad rows and stores the current version. */
	int GetChartRowCheckVersion() const;
	void SetChartRowCheckVersion(int version) const;

	/* What RemoveMisfiledCharts did: how many chart rows it deleted, and the
	 * folders of the songs that have to be read again: the songs that own or
	 * held a deleted row, and every song left without a chart row. */
	struct MisfiledCharts
	{
		int removedCharts{ 0 };
		std::vector<std::string> songDirs;
		// False when the check stopped on an error: rows may be left, so the
		// check has to run again on the next start.
		bool completed{ false };
	};

	/* Deletes every chart row that belongs to no song or whose file lies
	 * outside the folder of the song that holds it. Must run before any song
	 * row is added in the same start: a new song row can take the id that a
	 * stray chart row still points at. A failure is logged and the result
	 * holds what was found until then. */
	auto RemoveMisfiledCharts() const -> MisfiledCharts;

	struct ModRatingRow
	{
		std::string chartkey;
		uint32_t modMask = 0;
		StepsModRatingCache cache;
	};

	void QueueStepsOsuODUpdate(const std::string& chartkey, float osuOd) const;
	void UpdateStepsOsuODBatch(
	  const std::vector<std::pair<std::string, float>>& rows) const;

	bool LoadMultiKeyRating(const std::string& chartkey,
							StepsMultiKeyCache& out) const;
	void LoadAllMultiKeyRatings(
	  std::unordered_map<std::string, StepsMultiKeyCache>& out) const;
	bool SaveMultiKeyRating(const std::string& chartkey,
							const StepsMultiKeyCache& cache) const;
	void SaveMultiKeyRatingsBatch(
	  const std::vector<std::pair<std::string, StepsMultiKeyCache>>& rows)
	  const;

	bool LoadModRating(const std::string& chartkey,
					   uint32_t modMask,
					   StepsModRatingCache& out) const;
	void LoadAllModRatings(
	  uint32_t modMask,
	  std::unordered_map<std::string, StepsModRatingCache>& out) const;
	bool SaveModRating(const std::string& chartkey,
					   uint32_t modMask,
					   const StepsModRatingCache& cache) const;
	void SaveModRatingsBatch(const std::vector<ModRatingRow>& rows) const;

	bool LoadDanCache(const std::string& chartkey,
					  int ratePermille,
					  int odCenti,
					  MultiKeyCalc::DanEstimate& out) const;
	bool SaveDanCache(const std::string& chartkey,
					  int ratePermille,
					  int odCenti,
					  const MultiKeyCalc::DanEstimate& est) const;
	bool LoadDanCacheV2(const std::string& chartkey,
						uint32_t modMask,
						int ratePermille,
						int odCenti,
						MultiKeyCalc::DanEstimate& out) const;
	bool SaveDanCacheV2(const std::string& chartkey,
						uint32_t modMask,
						int ratePermille,
						int odCenti,
						const MultiKeyCalc::DanEstimate& est) const;
	void FlushDanCacheBatch() const;
	size_t PendingDanWriteCount() const;
};

extern SongCacheIndex*
  SONGINDEX; // global and accessible from anywhere in our program

#endif
