#ifndef SONG_CACHE_INDEX_H
#define SONG_CACHE_INDEX_H

#include "Etterna/FileTypes/IniFile.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/MultiKeyCalc/MultiKeyCalc.h"
#include "arch/LoadingWindow/LoadingWindow.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <SQLiteCpp/VariadicBind.h>

#include <mutex>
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
	void WriteOsuLoaderVersionUnlocked(int version) const;
	void DeleteSongFromDBByDirUnlocked(const std::string& dir) const;
	bool DBEmpty{ true };
	SQLite::Transaction* curTransaction{ nullptr };
	mutable std::mutex m_CacheWriteMutex;
	mutable std::mutex m_MultiKeyDbMutex;

  public:
	static constexpr int kMultiKeyCalcVersion = 1;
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

	bool LoadMultiKeyRating(const std::string& chartkey,
							StepsMultiKeyCache& out) const;
	void LoadAllMultiKeyRatings(
	  std::unordered_map<std::string, StepsMultiKeyCache>& out) const;
	bool SaveMultiKeyRating(const std::string& chartkey,
							const StepsMultiKeyCache& cache) const;
	void SaveMultiKeyRatingsBatch(
	  const std::vector<std::pair<std::string, StepsMultiKeyCache>>& rows)
	  const;
	bool LoadDanCache(const std::string& chartkey,
					  int ratePermille,
					  int odCenti,
					  MultiKeyCalc::DanEstimate& out) const;
	bool SaveDanCache(const std::string& chartkey,
					  int ratePermille,
					  int odCenti,
					  const MultiKeyCalc::DanEstimate& est) const;
};

extern SongCacheIndex*
  SONGINDEX; // global and accessible from anywhere in our program

#endif
