#ifndef TRAINING_MANAGER_H
#define TRAINING_MANAGER_H

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/TrainingRoutine.h"
#include "Etterna/Models/Training/TrainingScoring.h"
#include "Etterna/Singletons/TrainingProgress.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct HighScore;
struct lua_State;

/** @brief The built-in benchmark practice charts: installs them, starts them
 * and puts song select back as it was afterwards, and keeps the player's
 * benchmark progress.
 *
 * The charts are private songs (see SongManager::AddPrivateSong): they are in
 * no song list, pack, search or wheel, and the only way to play one is
 * StartChart. Everything here runs on the main thread.
 *
 * The progress is measured from the current profile's saved scores. Update
 * starts a rebuild when the profile changes and steps it between plays, never
 * while a song is being played. The message TrainingProgressChanged is
 * broadcast once per change of the published result. */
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

	/** Starts the chart's gameplay without the music wheel, at rate 1.0, with
	 * note-changing and disqualifying player modifiers (transforms, turns,
	 * invert and practice) stripped across all four ModsLevels while visual
	 * comfort settings (scroll speed, reverse, mini, noteskin) stay intact.
	 * Allowed only while ScreenSelectMusic is the top screen and waiting for a
	 * song. Returns false, with the game state unchanged, otherwise. The play
	 * is judged, shown and saved with the chart family's scoring at the active
	 * track's judge (Training::trainingPlayScoring(chart.scoring, judge)).
	 *
	 * A registered chart whose chart file or music file is missing or empty is
	 * refused (ERR_TRAINING_START_FILES): a private song cannot be unregistered
	 * or repaired within one run, so it stays refused until the next start. */
	auto StartChart(const std::string& chartKey) -> bool;

	/** Puts back what StartChart replaced: the current song and steps, the
	 * rate levels and the stripped player modifiers across all four
	 * ModsLevels, only while the private chart is still the current song.
	 * Does nothing when StartChart did not start a play. Called when song
	 * select is entered. The profile's last song and the preferred song are
	 * never set to a private chart, so they need no restoring. */
	void RestoreAfterPlay();

	/** The scoring the running training play is judged, shown and saved with,
	 * whatever ruleset and judge the player has selected; empty when no scoring
	 * is in force. A scoring is in force from StartChart until EndScoring or
	 * RestoreAfterPlay, and only while the current song is the play's private
	 * song, so a reset of the game state ends it at once. Never changes the
	 * player's own selection or any preference. Safe to call before the game
	 * state exists. */
	[[nodiscard]] auto GetScoringInForce() const
	  -> std::optional<RulesetEngine::RulesetSpec>;

	/** Ends the scoring in force, keeping the play session for
	 * RestoreAfterPlay. Called first when song select is built: the screen's
	 * actors read the scoring while they are built, before RestoreAfterPlay
	 * runs. Does nothing without a play session. */
	void EndScoring();

	/** Adds a play that the score manager has just stored to the progress.
	 * Called after the score is stored and its input data file is written, so
	 * the measurement equals the one a restart makes. Ignores a chart that is
	 * not a benchmark chart. When the current profile is not the one the
	 * progress is bound to, nothing is added: the rebuild that Update starts
	 * for the profile reads the stored score. */
	void OnScoreFinalized(const HighScore& finished);

	[[nodiscard]] auto GetProgress() const -> const TrainingProgress&
	{
		return m_Progress;
	}
	/** Rebuild steps run in total, and those that ended while a gameplay
	 * screen was on top. The second is expected to be 0. */
	[[nodiscard]] auto GetProgressSteps() const -> std::uint32_t
	{
		return m_uProgressSteps;
	}
	[[nodiscard]] auto GetStepsDuringGameplay() const -> std::uint32_t
	{
		return m_uStepsDuringGameplay;
	}

	/** The active judge track id ("wife3:j4".."wife3:j9"): the loaded
	 * profile's setting when a profile is loaded, else the local selection. */
	[[nodiscard]] auto GetActiveTrack() const -> std::string;

	/** Selects one shipped judge track and stores it on the active profile.
	 * Returns false without changes for an unknown id or while a training
	 * play's forced scoring is in force. Broadcasts TrainingProgressChanged
	 * and invalidates daily step caches when the track changes. */
	auto SetActiveTrack(std::string_view trackId) -> bool;

	/** The steps of the full routine of a key mode and set for the current
	 * play day and active judge track, built from the published result (the
	 * starting state before one exists). */
	auto GetDailySteps(std::string_view keyMode = Benchmark::fourKeyModeId,
					   std::string_view set = Training::tapRoutineSetId)
	  -> const std::vector<Training::RoutineStep>&;

	// Lua
	void PushSelf(lua_State* L);

  private:
	struct PlaySession;

	/** Starts a rebuild when the current profile differs from the one the
	 * progress was bound to, and resets the progress when no profile is
	 * loaded. */
	void UpdateProgressBinding();
	void BroadcastProgressIfChanged();
	/** Once per second outside gameplay, starts a full rebuild when the
	 * current profile's center-key hand differs from the one the progress
	 * measures with, evaluates the progress again when the profile's day start
	 * hour differs from the one the progress uses, drops the cached steps, and
	 * broadcasts TrainingProgressChanged once when the play day or that hour
	 * differs from the previous check. */
	void CheckDayChange(float deltaSeconds);

	auto FindChart(const std::string& chartKey) -> const Benchmark::Chart*;
	/** Loads a chart folder and registers it as a private song when the folder
	 * holds the catalog chart with this key. A chart without long notes is held
	 * when a loaded steps object's own key equals the catalog key. A chart with
	 * long notes is held when the key of the loaded notes, which also counts
	 * the length of every long note (Benchmark::computeChartKeyFromRows),
	 * equals the catalog key; the engine's own key cannot tell two such charts
	 * apart. That steps object then takes the catalog key
	 * (Steps::AssignChartKey), so the key it is registered and played under is
	 * the catalog's. */
	auto LoadChartFolder(const std::string& folder, const std::string& chartKey)
	  -> bool;
	auto GenerateChartFolder(const Benchmark::Chart& chart,
							 const std::string& folder) -> bool;

	Benchmark::CatalogIndex m_Catalog;
	bool m_bCatalogBuilt = false;
	std::unique_ptr<PlaySession> m_pSession;

	TrainingProgress m_Progress;
	/** The profile id of the last bind attempt; empty when no profile is
	 * loaded. A failed attempt is not repeated every frame. */
	std::string m_sProgressProfileId;
	std::uint32_t m_uBroadcastRevision = 0;
	std::uint32_t m_uProgressSteps = 0;
	std::uint32_t m_uStepsDuringGameplay = 0;

	/** The cached full routine of one key mode, and what it was built from. */
	struct DailyStepsCache
	{
		std::vector<Training::RoutineStep> steps;
		bool built = false;
		std::uint32_t revision = 0;
		/** The play day of the steps, "YYYY-MM-DD". */
		std::string date;
		/** The day start hour the steps were built with. */
		int dayStartHour = Training::defaultDayStartHour;
		/** The center-key hand the steps were built with; read in seven keys
		 * only. */
		std::string centerKeyHand;
		/** The judge track id the steps were built for. */
		std::string trackId;
	};
	/** Returns the cache of the steps, rebuilding it when it is stale. */
	auto GetDailyStepsCache(DailyStepsCache& cache,
							std::string_view keyMode,
							std::string_view set)
	  -> const std::vector<Training::RoutineStep>&;
	void InvalidateDailyStepsCaches();
	DailyStepsCache m_DailySteps4k;
	DailyStepsCache m_DailySteps7k;
	DailyStepsCache m_DailySteps4kLongNote;
	DailyStepsCache m_DailySteps7kLongNote;
	std::string m_sActiveTrackId{ Training::defaultTrackId };
	/** Time since the last check of the play day. */
	float m_fSecondsSinceDayCheck = 0.F;
	/** The play day seen at the last check; empty before the first one. */
	std::string m_sDayCheckDate;
};

extern TrainingManager* TRAININGMAN;

#endif
