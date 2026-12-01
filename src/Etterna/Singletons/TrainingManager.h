#ifndef TRAINING_MANAGER_H
#define TRAINING_MANAGER_H

#include "Etterna/Models/Training/BenchmarkCatalog.h"

#include <memory>
#include <string>

class Profile;
struct lua_State;

/** @brief The built-in benchmark practice charts: installs them, starts them
 * and puts song select back as it was afterwards.
 *
 * The charts are private songs (see SongManager::AddPrivateSong): they are in
 * no song list, pack, search or wheel, and the only way to play one is
 * StartChart. Everything here runs on the main thread. */
class TrainingManager
{
  public:
	TrainingManager();
	~TrainingManager();

	TrainingManager(const TrainingManager&) = delete;
	auto operator=(const TrainingManager&) -> TrainingManager& = delete;

	/** Called once per frame from the game loop. */
	void Update(float fDeltaTime);

	/** The built catalog. It is built on the first call. */
	auto GetCatalog() -> const Benchmark::CatalogIndex&;

	/** True when the chart is loaded as a private song. */
	[[nodiscard]] auto IsChartInstalled(const std::string& chartKey) const
	  -> bool;

	/** Makes the chart loaded and registered as a private song, generating its
	 * folder first when the folder is missing or does not hold the chart. It
	 * blocks for the time one chart takes to build. Returns false, after
	 * logging an ERR_TRAINING_* code, when the chart is not in the catalog or
	 * any step fails; no half-written folder remains. */
	auto EnsureChartInstalled(const std::string& chartKey) -> bool;

	/** Starts the chart's gameplay without the music wheel, at rate 1.0.
	 * Allowed only while ScreenSelectMusic is the top screen and waiting for a
	 * song. Returns false, with the game state unchanged, otherwise. */
	auto StartChart(const std::string& chartKey) -> bool;

	/** Puts back what StartChart replaced: the current song and steps (only
	 * while the private chart is still the current song), the rate levels
	 * (same condition) and the profile's last song. Does nothing when
	 * StartChart did not start a play. Called when song select is entered. */
	void RestoreAfterPlay();

	/** Puts the profile's last song back to what it was before StartChart, so
	 * the saved profile does not name a chart the wheel cannot show. Does
	 * nothing when StartChart did not start a play. Called by
	 * StageStats::FinalizeScores after it writes the last song. */
	void RestoreProfileLastSong(Profile& profile);

	// Lua
	void PushSelf(lua_State* L);

  private:
	struct PlaySession;

	auto FindChart(const std::string& chartKey) -> const Benchmark::Chart*;
	auto LoadChartFolder(const std::string& folder, const std::string& chartKey)
	  -> bool;
	auto GenerateChartFolder(const Benchmark::Chart& chart,
							 const std::string& folder) -> bool;

	Benchmark::CatalogIndex m_Catalog;
	bool m_bCatalogBuilt = false;
	std::unique_ptr<PlaySession> m_pSession;
};

extern TrainingManager* TRAININGMAN;

#endif
