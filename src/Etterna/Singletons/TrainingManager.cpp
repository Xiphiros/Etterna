#include "Etterna/Globals/global.h"
#include "TrainingManager.h"

#include "Core/Services/Locator.hpp"
#include "Etterna/Models/HighScore/HighScore.h"
#include "Etterna/Models/Misc/DateTime.h"
#include "Etterna/Models/Misc/PlayerOptions.h"
#include "Etterna/Models/Misc/PlayerState.h"
#include "Etterna/Models/Misc/Profile.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/Models/Songs/SongCacheIndex.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/Training/BenchmarkChartWriter.h"
#include "Etterna/Models/Training/BenchmarkKeySet.h"
#include "Etterna/Models/Training/ClickTrackOggEncoder.h"
#include "Etterna/Models/Training/ClickTrackSynth.h"
#include "Etterna/Models/Training/PrivateChartRoot.h"
#include "Etterna/Models/Training/TrainingIds.h"
#include "Etterna/Screen/Network/ScreenNetSelectMusic.h"
#include "Etterna/Screen/Others/ScreenSelectMusic.h"
#include "Etterna/Singletons/CryptManager.h"
#include "Etterna/Singletons/DownloadManager.h"
#include "Etterna/Singletons/GameState.h"
#include "Etterna/Singletons/MessageManager.h"
#include "Etterna/Singletons/ProfileManager.h"
#include "Etterna/Singletons/ScoreManager.h"
#include "Etterna/Singletons/ScreenManager.h"
#include "Etterna/Singletons/SongManager.h"
#include "RageUtil/File/RageFile.h"
#include "RageUtil/File/RageFileManager.h"
#include "RageUtil/Utils/RageUtil.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

TrainingManager* TRAININGMAN = nullptr;

namespace {

/** The time one frame may spend measuring saved scores. */
constexpr double kProgressStepBudgetSeconds = 0.004;

/** The id ScoreManager files the current player's scores under: the same
 * default its score functions use. Empty when no profile is loaded. */
auto
CurrentProfileId() -> std::string
{
	if (PROFILEMAN == nullptr ||
		PROFILEMAN->GetProfileDir(ProfileSlot_Player1).empty()) {
		return {};
	}
	const auto* profile = PROFILEMAN->GetProfile(PLAYER_1);
	return profile == nullptr ? std::string{} : profile->m_sProfileID;
}

/** The engine's own flag for a song being played; ScreenGameplay sets it on
 * entry and clears it on exit. */
auto
IsGameplayRunning() -> bool
{
	return DLMAN != nullptr && DLMAN->InGameplay();
}

/** The evaluation of no attempts: every pillar, layout entry and unrated entry
 * at the starting tempo. The "7k" paths of the Lua bindings read the entries
 * and the seven-key rating from it before the first result exists. */
auto
StartingResult() -> const Training::EvaluationResult&
{
	static const auto result = Training::evaluateAll({});
	return result;
}

/** The hour, 0 to 23, at which the current profile's play day starts: the
 * profile's own setting, or the default when no profile is loaded. */
auto
CurrentDayStartHour() -> int
{
	if (PROFILEMAN == nullptr ||
		PROFILEMAN->GetProfileDir(ProfileSlot_Player1).empty()) {
		return Training::defaultDayStartHour;
	}
	const auto* profile = PROFILEMAN->GetProfile(PLAYER_1);
	return profile == nullptr
			 ? Training::defaultDayStartHour
			 : Training::clampDayStartHour(profile->m_iDayStartHour);
}

/** The center-key hand, "left" or "right", of the current profile: the
 * profile's own setting, or the default when no profile is loaded. */
auto
CurrentCenterKeyHand() -> std::string
{
	if (PROFILEMAN == nullptr ||
		PROFILEMAN->GetProfileDir(ProfileSlot_Player1).empty()) {
		return std::string(Training::defaultCenterKeyHand);
	}
	const auto* profile = PROFILEMAN->GetProfile(PLAYER_1);
	return profile == nullptr
			 ? std::string(Training::defaultCenterKeyHand)
			 : Training::validCenterKeyHand(profile->m_sCenterKeyHand);
}

/** The current play day as "YYYY-MM-DD", from the clock and the formatter that
 * write the date-time of a finished score (DateTime::GetNowDateTime in
 * FillInHighScore, DateTime::GetString in the saved text), read through the
 * same playDayOf call as the rules read a score's day. */
auto
CurrentPlayDay(int dayStartHour) -> std::string
{
	return Training::playDayOf(DateTime::GetNowDateTime().GetString(),
							   dayStartHour);
}

/** Whether the top screen is a gameplay screen, by name as GameState does. */
auto
IsGameplayScreenOnTop() -> bool
{
	if (SCREENMAN == nullptr) {
		return false;
	}
	const auto* top = SCREENMAN->GetTopScreen();
	return top != nullptr &&
		   top->GetName().find("ScreenGameplay") != std::string::npos;
}

/** Names inside one chart folder. */
const std::string kChartFileName = "chart.sm";
const std::string kMusicFileName = "click.ogg";
/** Prefix of the staging folder next to the final one. */
const std::string kStagingPrefix = "tmp-";
/** The artist of a generated chart. The chart text names no author: its credit
 * and its description stay empty. */
const std::string kArtistText = "Benchmark";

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

/** SHA-1 of the bytes as lowercase hex: the hashing of
 * Steps::GenerateChartKey, which every key of the catalog is built with. */
auto
Sha1Hex(const std::string& bytes) -> std::string
{
	return BinaryToHex(CryptManager::GetSHA1ForString(bytes));
}

/** The rows of a loaded steps object as the catalog's key function reads them
 * (Benchmark::computeChartKeyFromRows): the rows Steps::CalcEtternaMetadata
 * hands to Steps::GenerateChartKey, each with the type number of every track,
 * the whole-number tempo computed as GenerateChartKey computes it, and the
 * length of every hold head in track order. Returns std::nullopt when the
 * steps cannot be a catalog chart: a roll has the type number of a hold, so
 * its length would read as a hold's.
 *
 * A loaded song keeps no note data in memory; it is read here and released
 * again. */
auto
ReadKeyRows(Steps& steps) -> std::optional<std::vector<Benchmark::KeyRow>>
{
	NoteData noteData;
	steps.GetNoteData(noteData);
	steps.Compress();
	auto* timing = steps.GetTimingData();
	if (timing == nullptr) {
		return std::nullopt;
	}
	// The call that fills the row list GenerateChartKey walks.
	noteData.SerializeNoteData2(timing, false);
	const auto& rowNumbers = noteData.GetNonEmptyRowVector();

	std::vector<Benchmark::KeyRow> rows;
	rows.reserve(rowNumbers.size());
	for (const auto row : rowNumbers) {
		Benchmark::KeyRow keyRow;
		for (auto track = 0; track < noteData.GetNumTracks(); ++track) {
			const auto& note = noteData.GetTapNote(track, row);
			keyRow.cells.append(std::to_string(note.type));
			if (note.type != TapNoteType_HoldHead) {
				continue;
			}
			if (note.subType != TapNoteSubType_Hold) {
				return std::nullopt;
			}
			keyRow.holdLengths.push_back(note.iDuration);
		}
		const auto bpm = timing->GetBPMAtRow(row);
		keyRow.tempo = static_cast<int>(bpm + 0.374643F);
		rows.push_back(std::move(keyRow));
	}
	return rows;
}

/** The catalog's key of a loaded steps object's notes, or an empty string when
 * they cannot be a catalog chart (see ReadKeyRows). */
auto
CatalogKeyOfNotes(Steps& steps) -> std::string
{
	const auto rows = ReadKeyRows(steps);
	return rows.has_value() ? Benchmark::computeChartKeyFromRows(*rows, Sha1Hex)
							: std::string{};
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

/** Note-changing and disqualifying PlayerOptions fields stripped for one
 * ModsLevel during a training play and restored afterwards. Visual comfort
 * settings (scroll speed, reverse, mini, noteskin, appearances) stay intact. */
struct SavedTrialPlayerMods
{
	std::array<bool, PlayerOptions::NUM_TRANSFORMS> transforms{};
	std::array<bool, PlayerOptions::NUM_TURNS> turns{};
	float effectInvert = 0.F;
	bool practice = false;
};

using SavedTrialPlayerModsGroup = std::array<SavedTrialPlayerMods, 4>;

auto
SnapshotAndStripTrialMods(PlayerOptions& options) -> SavedTrialPlayerMods
{
	SavedTrialPlayerMods saved;
	for (int i = 0; i < PlayerOptions::NUM_TRANSFORMS; ++i) {
		saved.transforms[static_cast<std::size_t>(i)] =
		  options.m_bTransforms[i];
		options.m_bTransforms[i] = false;
	}
	for (int i = 0; i < PlayerOptions::NUM_TURNS; ++i) {
		saved.turns[static_cast<std::size_t>(i)] = options.m_bTurns[i];
		options.m_bTurns[i] = false;
	}
	saved.effectInvert = options.m_fEffects[PlayerOptions::EFFECT_INVERT];
	options.m_fEffects[PlayerOptions::EFFECT_INVERT] = 0.F;
	saved.practice = options.m_bPractice;
	options.m_bPractice = false;
	return saved;
}

void
RestoreTrialMods(PlayerOptions& options, const SavedTrialPlayerMods& saved)
{
	for (int i = 0; i < PlayerOptions::NUM_TRANSFORMS; ++i) {
		options.m_bTransforms[i] =
		  saved.transforms[static_cast<std::size_t>(i)];
	}
	for (int i = 0; i < PlayerOptions::NUM_TURNS; ++i) {
		options.m_bTurns[i] = saved.turns[static_cast<std::size_t>(i)];
	}
	options.m_fEffects[PlayerOptions::EFFECT_INVERT] = saved.effectInvert;
	options.m_bPractice = saved.practice;
}

auto
SnapshotAndStripTrialModsGroup(ModsGroup<PlayerOptions>& group)
  -> SavedTrialPlayerModsGroup
{
	return {
		SnapshotAndStripTrialMods(group.GetPreferred()),
		SnapshotAndStripTrialMods(group.GetSong()),
		SnapshotAndStripTrialMods(group.GetCurrent()),
		SnapshotAndStripTrialMods(group.GetStage()),
	};
}

void
RestoreTrialModsGroup(ModsGroup<PlayerOptions>& group,
					  const SavedTrialPlayerModsGroup& saved)
{
	RestoreTrialMods(group.GetPreferred(), saved[0]);
	RestoreTrialMods(group.GetSong(), saved[1]);
	RestoreTrialMods(group.GetCurrent(), saved[2]);
	RestoreTrialMods(group.GetStage(), saved[3]);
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
	/** Preferred, Song, Current and Stage stripped player modifiers. */
	SavedTrialPlayerModsGroup previousPlayerMods{};
	bool hasPreviousPlayerMods = false;
	/** What the play is judged, shown and saved with. */
	RulesetEngine::RulesetSpec scoring;
	/** Cleared when song select is built; GetScoringInForce also requires
	 * the play's private song to be current. */
	bool scoringInForce = false;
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
TrainingManager::UpdateProgressBinding()
{
	// ProfileManager::LoadProfile names the profile slot before it loads the
	// scores, but both happen inside one call on the main thread, so between
	// frames a profile id seen here has final scores, rescored where needed.
	// Scripts can change the validity of saved scores while the game runs
	// (Profile:UnInvalidateAllScores and HighScore:ToggleEtternaValidation);
	// the progress then stays as measured until the profile changes, its
	// center-key hand changes (CheckDayChange) or the game restarts.
	const auto profileId = CurrentProfileId();
	if (profileId == m_sProgressProfileId) {
		return;
	}
	m_sProgressProfileId = profileId;
	m_sActiveTrackId = GetActiveTrack();
	InvalidateDailyStepsCaches();
	if (profileId.empty()) {
		m_Progress.Reset();
		return;
	}
	m_Progress.StartRebuild(
	  profileId, GetCatalog(), CurrentDayStartHour(), CurrentCenterKeyHand());
}

void
TrainingManager::BroadcastProgressIfChanged()
{
	const auto revision = m_Progress.GetRevision();
	if (revision == m_uBroadcastRevision) {
		return;
	}
	m_uBroadcastRevision = revision;
	if (MESSAGEMAN != nullptr) {
		MESSAGEMAN->Broadcast("TrainingProgressChanged");
	}
}

void
TrainingManager::CheckDayChange(float deltaSeconds)
{
	m_fSecondsSinceDayCheck += deltaSeconds;
	// Written so that a NaN time also runs the check and resets the sum.
	if (m_fSecondsSinceDayCheck < 1.F) {
		return;
	}
	// The message runs its listeners at once, so the check waits for gameplay
	// to end: the sum keeps its value and the check runs on the first frame
	// after it.
	if (IsGameplayRunning()) {
		return;
	}
	m_fSecondsSinceDayCheck = 0.F;
	// The center-key hand decides which hand plays the center column of a
	// both-hands seven-key chart, and every saved play was measured with the
	// old one, so a bound progress whose hand differs from the profile's
	// measures every saved score again. The rebuild changes the revision,
	// which Update announces, and it takes the hour too, so the hour check
	// below then finds nothing to do.
	if (!m_sProgressProfileId.empty()) {
		const auto centerKeyHand = CurrentCenterKeyHand();
		if (centerKeyHand != m_Progress.GetCenterKeyHand()) {
			m_Progress.StartRebuild(m_sProgressProfileId,
									GetCatalog(),
									CurrentDayStartHour(),
									centerKeyHand);
		}
	}
	// A profile whose hour differs from the one the progress is evaluated with
	// (its setting changed, or the profile did) has the progress evaluated
	// again from the attempts it holds. That changes the revision, which Update
	// announces, so the day change below must not announce it a second time.
	const auto hour = CurrentDayStartHour();
	const auto hourChanged = hour != m_Progress.GetDayStartHour();
	auto republished = false;
	if (hourChanged) {
		republished = m_Progress.SetDayStartHour(hour);
	}
	// The day is compared with the one seen at the last check, not with the
	// cache, because a read may already have rebuilt the steps for the new day.
	// Nothing is announced before the first read builds the steps.
	const auto activeTrack = GetActiveTrack();
	const auto trackChanged = activeTrack != m_sActiveTrackId;
	m_sActiveTrackId = activeTrack;
	const auto date = CurrentPlayDay(hour);
	const auto dayChanged = !m_sDayCheckDate.empty() && date != m_sDayCheckDate;
	const auto changed = dayChanged || hourChanged;
	m_sDayCheckDate = date;
	const bool anyBuilt = m_DailySteps4k.built || m_DailySteps7k.built ||
						  m_DailySteps4kLongNote.built ||
						  m_DailySteps7kLongNote.built;
	if (!trackChanged && (!changed || !anyBuilt)) {
		return;
	}
	InvalidateDailyStepsCaches();
	if (!republished && MESSAGEMAN != nullptr) {
		MESSAGEMAN->Broadcast("TrainingProgressChanged");
	}
}

void
TrainingManager::InvalidateDailyStepsCaches()
{
	m_DailySteps4k.built = false;
	m_DailySteps7k.built = false;
	m_DailySteps4kLongNote.built = false;
	m_DailySteps7kLongNote.built = false;
}

auto
TrainingManager::GetActiveTrack() const -> std::string
{
	if (PROFILEMAN != nullptr &&
		!PROFILEMAN->GetProfileDir(ProfileSlot_Player1).empty()) {
		if (const auto* profile = PROFILEMAN->GetProfile(PLAYER_1)) {
			return Training::validTrackId(profile->m_sTrainingTrack);
		}
	}
	return Training::validTrackId(m_sActiveTrackId);
}

auto
TrainingManager::SetActiveTrack(std::string_view trackId) -> bool
{
	if (GetScoringInForce().has_value()) {
		return false;
	}
	const auto* track = Training::findTrack(trackId);
	if (track == nullptr) {
		return false;
	}
	const auto previous = GetActiveTrack();
	m_sActiveTrackId = std::string(track->id);
	if (PROFILEMAN != nullptr &&
		!PROFILEMAN->GetProfileDir(ProfileSlot_Player1).empty()) {
		if (auto* profile = PROFILEMAN->GetProfile(PLAYER_1)) {
			profile->m_sTrainingTrack = m_sActiveTrackId;
		}
	}
	if (m_sActiveTrackId != previous) {
		InvalidateDailyStepsCaches();
		if (MESSAGEMAN != nullptr) {
			MESSAGEMAN->Broadcast("TrainingProgressChanged");
		}
	}
	return true;
}

auto
TrainingManager::GetDailySteps(std::string_view keyMode, std::string_view set)
  -> const std::vector<Training::RoutineStep>&
{
	const bool longNotes =
	  set == Training::longNoteRoutineSetId || set == "longnote";
	const bool taps = set == Training::tapRoutineSetId;
	if (keyMode == Benchmark::fourKeyModeId) {
		if (taps) {
			return GetDailyStepsCache(
			  m_DailySteps4k, keyMode, Training::tapRoutineSetId);
		}
		if (longNotes) {
			return GetDailyStepsCache(
			  m_DailySteps4kLongNote, keyMode, Training::longNoteRoutineSetId);
		}
	}
	if (keyMode == Benchmark::sevenKeyModeId) {
		if (taps) {
			return GetDailyStepsCache(
			  m_DailySteps7k, keyMode, Training::tapRoutineSetId);
		}
		if (longNotes) {
			return GetDailyStepsCache(
			  m_DailySteps7kLongNote, keyMode, Training::longNoteRoutineSetId);
		}
	}
	static const std::vector<Training::RoutineStep> noSteps;
	return noSteps;
}

auto
TrainingManager::GetDailyStepsCache(DailyStepsCache& cache,
									std::string_view keyMode,
									std::string_view set)
  -> const std::vector<Training::RoutineStep>&
{
	const auto revision = m_Progress.GetRevision();
	const auto hour = m_Progress.GetDayStartHour();
	const auto date = CurrentPlayDay(hour);
	const auto centerKeyHand = m_Progress.GetCenterKeyHand();
	const auto trackId = GetActiveTrack();
	if (cache.built && revision == cache.revision &&
		hour == cache.dayStartHour && date == cache.date &&
		centerKeyHand == cache.centerKeyHand && trackId == cache.trackId) {
		return cache.steps;
	}
	const auto& result =
	  m_Progress.HasResult() ? m_Progress.GetResult(trackId) : StartingResult();
	cache.steps = Training::buildDailySteps(
	  result, GetCatalog(), date, hour, keyMode, centerKeyHand, set);
	cache.revision = revision;
	cache.dayStartHour = hour;
	cache.date = date;
	cache.centerKeyHand = centerKeyHand;
	cache.trackId = trackId;
	cache.built = true;
	return cache.steps;
}

void
TrainingManager::Update(float fDeltaTime)
{
	UpdateProgressBinding();
	CheckDayChange(fDeltaTime);
	if (m_Progress.IsRebuilding() && !IsGameplayRunning()) {
		m_Progress.StepRebuild(kProgressStepBudgetSeconds);
		++m_uProgressSteps;
		// The counter checks the guard against a second fact, the top screen,
		// so a wrong guard shows up instead of hiding behind itself.
		if (IsGameplayScreenOnTop()) {
			++m_uStepsDuringGameplay;
		}
	}
	BroadcastProgressIfChanged();
}

void
TrainingManager::OnScoreFinalized(const HighScore& finished)
{
	const auto& chartKey = finished.GetChartKey();
	if (!Benchmark::IsBenchmarkChart(chartKey)) {
		return;
	}
	const auto profileId = CurrentProfileId();
	if (profileId.empty() || profileId != m_sProgressProfileId) {
		return;
	}
	const auto& scoreKey = finished.GetScoreKey();
	// lround of a non-finite rate has no defined result.
	if (SCOREMAN == nullptr || scoreKey.empty() ||
		!std::isfinite(finished.GetMusicRate()) ||
		!SCOREMAN->KeyHasScores(chartKey, profileId)) {
		LogError("ERR_TRAINING_SCORE_NOT_STORED", scoreKey);
		return;
	}
	// The object the score manager stores, never the stage's copy of the play.
	auto* group = SCOREMAN->GetScoresForChart(chartKey, profileId);
	auto* atRate = group == nullptr
					 ? nullptr
					 : group->GetScoresAtRate(
						 ScoresForChart::RateToKey(finished.GetMusicRate()));
	HighScore* stored = nullptr;
	if (atRate != nullptr) {
		const auto found = atRate->scores.find(scoreKey);
		if (found != atRate->scores.end()) {
			stored = &found->second;
		}
	}
	if (stored == nullptr) {
		LogError("ERR_TRAINING_SCORE_NOT_STORED", scoreKey);
		return;
	}
	m_Progress.AddFinalizedScore(*stored);
	BroadcastProgressIfChanged();
}

auto
TrainingManager::GetCatalog() -> const Benchmark::CatalogIndex&
{
	if (!m_bCatalogBuilt) {
		// Same hashing as Steps::GenerateChartKey. For a chart without long
		// notes the catalog's key equals the key of the loaded chart; a chart
		// with long notes also counts their lengths, so LoadChartFolder gives
		// its steps the catalog's key.
		m_Catalog = Benchmark::indexCatalog(Benchmark::buildCatalog(Sha1Hex));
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

	const auto* chart = FindChart(chartKey);
	if (chart == nullptr) {
		LogError("ERR_TRAINING_UNKNOWN_CHART", chartKey);
		return false;
	}
	// The engine's key of a chart ignores how long its long notes are held, so
	// a folder with the same presses and other lengths would pass for the
	// catalog's chart. A chart of taps keeps the cheap test: the loaded steps'
	// own key, with no note data read.
	const auto holdsLongNotes = Training::chartHoldsLongNotes(*chart);

	auto song = std::make_unique<Song>();
	if (!song->LoadFromSongDir(dir)) {
		LogError("ERR_TRAINING_LOAD_FAILED", dir);
		return false;
	}
	Steps* chartSteps = nullptr;
	for (auto* steps : song->GetAllSteps()) {
		if (steps == nullptr) {
			continue;
		}
		const auto isChart = holdsLongNotes
							   ? CatalogKeyOfNotes(*steps) == chartKey
							   : steps->GetChartKey() == chartKey;
		if (isChart) {
			chartSteps = steps;
		}
	}
	if (chartSteps == nullptr) {
		LogError("ERR_TRAINING_CHART_MISMATCH", dir);
		return false;
	}
	if (holdsLongNotes) {
		// SongManager indexes a private song by the key its steps hold when
		// it is added, and a later CalcEtternaMetadata leaves an assigned key
		// alone.
		chartSteps->AssignChartKey(chartKey);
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
	options.artist = kArtistText;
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
	// The family of the chart decides how its play is scored.
	const auto* chart = FindChart(chartKey);
	if (chart == nullptr) {
		LogError("ERR_TRAINING_UNKNOWN_CHART", chartKey);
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
	if (GAMESTATE->m_pPlayerState != nullptr) {
		session->previousPlayerMods = SnapshotAndStripTrialModsGroup(
		  GAMESTATE->m_pPlayerState->m_PlayerOptions);
		session->hasPreviousPlayerMods = true;
	}
	const auto& activeTrack = Training::trackOrDefault(GetActiveTrack());
	session->scoring =
	  Training::trainingPlayScoring(chart->scoring, activeTrack.judge);
	session->scoringInForce = true;
	if (!select->StartPrivateChart(song, steps)) {
		if (session->hasPreviousPlayerMods &&
			GAMESTATE->m_pPlayerState != nullptr) {
			RestoreTrialModsGroup(GAMESTATE->m_pPlayerState->m_PlayerOptions,
								  session->previousPlayerMods);
		}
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
		if (session->hasPreviousPlayerMods &&
			GAMESTATE->m_pPlayerState != nullptr) {
			RestoreTrialModsGroup(GAMESTATE->m_pPlayerState->m_PlayerOptions,
								  session->previousPlayerMods);
		}
		if (MESSAGEMAN != nullptr) {
			MESSAGEMAN->Broadcast("RateChanged");
			if (session->hasPreviousPlayerMods) {
				Message msg("PlayerOptionsChanged");
				msg.SetParam("PlayerNumber", PLAYER_1);
				MESSAGEMAN->Broadcast(msg);
			}
		}
	}
}

auto
TrainingManager::GetScoringInForce() const
  -> std::optional<RulesetEngine::RulesetSpec>
{
	// The song test is the one RestoreAfterPlay uses: once the game state has
	// been reset, the current song is no longer the play's private song, and
	// the player's own scoring applies at once.
	if (m_pSession == nullptr || !m_pSession->scoringInForce ||
		GAMESTATE == nullptr ||
		GAMESTATE->m_pCurSong != m_pSession->pPrivateSong) {
		return std::nullopt;
	}
	return m_pSession->scoring;
}

void
TrainingManager::EndScoring()
{
	if (m_pSession != nullptr) {
		m_pSession->scoringInForce = false;
	}
}

// lua start
#include "Etterna/Models/Lua/LuaBinding.h"

namespace {

void
SetString(lua_State* L, const char* key, std::string_view value)
{
	lua_pushlstring(L, value.data(), value.size());
	lua_setfield(L, -2, key);
}

void
SetNumber(lua_State* L, const char* key, double value)
{
	lua_pushnumber(L, value);
	lua_setfield(L, -2, key);
}

void
SetInteger(lua_State* L, const char* key, std::int64_t value)
{
	lua_pushinteger(L, static_cast<lua_Integer>(value));
	lua_setfield(L, -2, key);
}

void
SetBool(lua_State* L, const char* key, bool value)
{
	lua_pushboolean(L, value ? 1 : 0);
	lua_setfield(L, -2, key);
}

/** Sets key to an array of key numbers counted from 1, one per zero-based
 * column index in columns. */
void
SetKeyNumbers(lua_State* L, const char* key, const std::vector<int>& columns)
{
	lua_createtable(L, static_cast<int>(columns.size()), 0);
	int index = 1;
	for (const int column : columns) {
		lua_pushinteger(L, static_cast<lua_Integer>(column) + 1);
		lua_rawseti(L, -2, index);
		++index;
	}
	lua_setfield(L, -2, key);
}

/** The rank id at a zero-based index of the rank table. */
auto
RankIdAt(int index) -> std::string_view
{
	return index >= 0 &&
			   static_cast<std::size_t>(index) < Training::rankTiers.size()
			 ? Training::rankTiers[static_cast<std::size_t>(index)].name
			 : Training::unknownId;
}

/** closedToday is true when the hand's miss closed it for playDay. The caller
 * passes the current play day, which it takes from the clock, because the
 * published result does not know the time. The finger measure
 * latestSpreadGapMs is pushed only when the hand has finger measures, so a
 * script that tests it for a number finds none for a hand without. */
void
PushHand(lua_State* L,
		 const Training::HandProgress& hand,
		 const std::string& playDay,
		 bool hasFingerMeasures = true)
{
	lua_createtable(L, 0, 13);
	SetString(L, "hand", hand.hand);
	SetInteger(L, "workingBpm", hand.workingBpm);
	SetInteger(L, "peakBpm", hand.peakVerifiedBpm);
	SetBool(L, "capped", hand.cappedByOtherHand);
	SetInteger(L, "epoch", hand.currentEpoch);
	SetInteger(
	  L, "passDays", static_cast<std::int64_t>(hand.passDaysAtWorking.size()));
	SetInteger(L, "passDaysNeeded", Training::passDaysToAdvance);
	SetNumber(L, "progressToNext", hand.progressToNext);
	SetString(L, "nextGate", Training::nextGateId(hand.nextGate));
	SetNumber(L, "latestHalf1Wife", hand.latestHalf1Wife);
	SetNumber(L, "latestHalf2Wife", hand.latestHalf2Wife);
	if (hasFingerMeasures) {
		SetNumber(L, "latestSpreadGapMs", hand.latestSpreadGapMs);
	}
	SetBool(L, "closedToday", !playDay.empty() && hand.closedDay == playDay);
}

/** One summary table. A seven-key entry holds hands without finger measures,
 * so the caller passes false for hasFingerMeasures. When rated is false, the
 * fields rating, peakRating, rankIndex and rankId are omitted. */
void
PushPillar(lua_State* L,
		   const Training::PillarSummary& pillar,
		   const std::string& playDay,
		   bool hasFingerMeasures = true,
		   bool rated = true)
{
	lua_createtable(L, 0, rated ? 11 : 7);
	SetString(L, "id", pillar.id);
	SetInteger(L, "unlockedBpm", pillar.unlockedWorkingBpm);
	SetInteger(L, "peakBpm", pillar.peakVerifiedBpm);
	if (rated) {
		SetNumber(L, "rating", pillar.workingRating);
		SetNumber(L, "peakRating", pillar.peakRating);
		SetInteger(L, "rankIndex", pillar.rankIndex + 1);
		SetString(L, "rankId", RankIdAt(pillar.rankIndex));
	}
	SetString(L, "gating", Training::gatingId(pillar.gating));
	SetInteger(L, "attempts", pillar.totalAttempts);
	PushHand(L, pillar.left, playDay, hasFingerMeasures);
	lua_setfield(L, -2, "left");
	PushHand(L, pillar.right, playDay, hasFingerMeasures);
	lua_setfield(L, -2, "right");
}

void
PushHalf(lua_State* L, const char* key, const Training::HalfMetric& half)
{
	lua_createtable(L, 0, 4);
	SetInteger(L, "half", half.half);
	SetInteger(L, "totalNotes", half.totalNotes);
	SetInteger(L, "hits", half.hits);
	SetNumber(L, "wifePercent", half.wifePercent);
	lua_setfield(L, -2, key);
}

void
PushColumn(lua_State* L, const Training::ColumnMetric& column)
{
	lua_createtable(L, 0, 7);
	SetInteger(L, "col", column.col);
	SetInteger(L, "hits", column.hits);
	SetInteger(L, "misses", column.misses);
	SetNumber(L, "meanMs", column.meanMs);
	SetNumber(L, "sdMs", column.sdMs);
	SetInteger(L, "cbCount", column.cbCount);
	SetNumber(L, "cbShare", column.cbShare);
}

void
PushAttempt(lua_State* L, const Training::ScoreAttempt& attempt)
{
	lua_createtable(L, 0, 33);
	SetString(L, "scoreKey", attempt.scoreKey);
	SetString(L, "chartKey", attempt.chartKey);
	SetString(L, "pillarId", attempt.pillarId);
	SetString(L, "familyName", attempt.familyName);
	// The ruleset family id the percents below were measured under.
	SetString(L, "scoring", RulesetEngine::FamilyToString(attempt.scoring));
	SetString(L, "hand", attempt.hand);
	SetInteger(L, "bpm", attempt.bpm);
	SetString(L, "dateTime", attempt.dateTime);
	SetNumber(L, "overallWife", attempt.overallWife);
	SetNumber(L, "xmlWife", attempt.xmlWife);
	SetNumber(L, "rate", attempt.rate);
	SetNumber(L, "judgeScale", attempt.judgeScale);
	SetString(L, "trackId", attempt.trackId);
	SetBool(L, "etternaValid", attempt.etternaValid);
	SetString(L, "grade", attempt.grade);
	SetNumber(L, "completion", attempt.completion);
	SetBool(L, "hasReplay", attempt.hasReplay);
	PushHalf(L, "half1", attempt.half1);
	PushHalf(L, "half2", attempt.half2);
	lua_createtable(L, static_cast<int>(attempt.columns.size()), 0);
	int index = 1;
	for (const auto& column : attempt.columns) {
		PushColumn(L, column);
		lua_rawseti(L, -2, index);
		++index;
	}
	lua_setfield(L, -2, "columns");
	// The three finger measures exist only for an attempt whose hand has
	// finger measures; for any other they are left out, not pushed as 0.
	if (attempt.hasFingerMeasures) {
		SetNumber(L, "fingerSpreadGapMs", attempt.fingerSpreadGapMs);
		SetNumber(L, "maxFingerCbShare", attempt.maxFingerCbShare);
		SetInteger(L, "orderSwaps", attempt.orderSwaps);
	}
	SetBool(L, "tensionFlagged", attempt.tensionFlagged);
	SetBool(L, "qualifiesPass", attempt.qualifiesPass);
	SetBool(L, "triggersDemote", attempt.triggersDemote);
	SetString(L, "verdictId", Training::verdictKindId(attempt.verdict.kind));
	SetString(
	  L, "verdictCheck", Training::passCheckId(attempt.verdict.passCheck));
	SetString(L, "verdictCause", Training::epochCauseId(attempt.verdict.cause));
	SetInteger(L, "verdictBpm", attempt.verdict.workingBpm);
	SetInteger(L, "verdictPassDays", attempt.verdict.passDays);
	SetString(L, "verdictOtherHand", attempt.verdict.otherHand);
	SetInteger(L, "verdictOtherHandBpm", attempt.verdict.otherHandBpm);
}

/** The summary table of a rating: the numbers, the rank table and the tempo
 * bounds. Before a result is ready the ratings are 0, not the floor of the
 * tempo line. Pushes one table. */
void
PushRatingSummary(lua_State* L,
				  const Training::RatingSummary& rating,
				  bool ready)
{
	lua_createtable(L, 0, 14);
	SetNumber(L, "rating", ready ? rating.workingRating : 0.0);
	SetNumber(L, "peakRating", ready ? rating.peakRating : 0.0);
	SetNumber(L, "harmonicBpm", rating.workingHarmonicBpm);
	SetNumber(L, "peakHarmonicBpm", rating.peakHarmonicBpm);
	SetInteger(L, "rankIndex", rating.rankIndex + 1);
	SetString(L, "rankId", RankIdAt(rating.rankIndex));
	SetInteger(L, "nextRankIndex", rating.nextRankIndex + 1);
	SetString(L, "nextRankId", RankIdAt(rating.nextRankIndex));
	SetNumber(L, "nextRankRating", rating.nextRankRating);
	SetNumber(L, "progress", rating.progressToNextRank);
	lua_createtable(L, static_cast<int>(Training::rankTiers.size()), 0);
	int index = 1;
	for (const auto& tier : Training::rankTiers) {
		lua_createtable(L, 0, 3);
		SetInteger(L, "index", index);
		SetString(L, "id", tier.name);
		SetNumber(L, "minRating", tier.minRating);
		lua_rawseti(L, -2, index);
		++index;
	}
	lua_setfield(L, -2, "ranks");
	SetInteger(L, "minBpm", Training::minBpm);
	SetInteger(L, "maxBpm", Training::maxBpm);
	SetBool(L, "ready", ready);
}

/** The entry of defs with this id (Training::layoutPillarId), or null. */
template<std::size_t N>
auto
FindEntryDef(const std::array<Training::LayoutPillarDef, N>& defs,
			 const std::string& entryId) -> const Training::LayoutPillarDef*
{
	for (const auto& def : defs) {
		if (Training::layoutPillarId(def.pillarId, def.centerKeyHand) ==
			entryId) {
			return &def;
		}
	}
	return nullptr;
}

/** The layout entry with this id, or null. */
auto
FindLayoutDef(const std::string& entryId) -> const Training::LayoutPillarDef*
{
	return FindEntryDef(Training::layoutPillarDefs, entryId);
}

/** The unrated entry with this id, or null. */
auto
FindUnratedDef(const std::string& entryId) -> const Training::LayoutPillarDef*
{
	return FindEntryDef(Training::unratedPillarDefs, entryId);
}

/** The scoring family of the charts of a pillar, from the current version of
 * the catalog's families; the family of a pillar that has none is the default,
 * Wife3. */
auto
ScoringOfPillar(std::string_view pillarId) -> RulesetEngine::Family
{
	const auto& table = Benchmark::families();
	for (const auto& family : table) {
		if (family.pillarId == pillarId &&
			Benchmark::isCurrentVersion(table, family)) {
			return family.scoring;
		}
	}
	return RulesetEngine::Family::Wife3;
}

/** The scoring family whose numbers a rules table answers for, from the
 * optional family id at the Lua argument index: the Wife3 LN family when the
 * text names it, Wife3 for any other text and for no argument. */
auto
RulesFamilyFromArg(lua_State* L, int index) -> RulesetEngine::Family
{
	std::string text;
	if (Lua_StringArg(L, index, text) &&
		RulesetEngine::ParseFamily(text) == RulesetEngine::Family::Wife3Ln) {
		return RulesetEngine::Family::Wife3Ln;
	}
	return RulesetEngine::Family::Wife3;
}

/** The key mode of the optional Lua argument at index, for the routine
 * methods: four keys when the argument is absent or nil. Returns false, after
 * logging ERR_TRAINING_UNKNOWN_KEY_MODE, for an argument that is not the id of
 * a key mode with routines. */
auto
RoutineKeyModeArg(lua_State* L, int index, std::string& keyMode) -> bool
{
	keyMode = std::string(Benchmark::fourKeyModeId);
	if (lua_isnoneornil(L, index)) {
		return true;
	}
	if (Lua_StringArg(L, index, keyMode) &&
		!Training::routineIds(keyMode).empty()) {
		return true;
	}
	LogError("ERR_TRAINING_UNKNOWN_KEY_MODE",
			 keyMode == Benchmark::fourKeyModeId ? "argument is not a string"
												 : keyMode);
	return false;
}

/** The routine set of the optional Lua argument at index: "taps" when absent
 * or nil, accepting "taps", "longnotes" and the alias "longnote". */
auto
RoutineSetArg(lua_State* L, int index, std::string& set) -> bool
{
	set = std::string(Training::tapRoutineSetId);
	if (lua_isnoneornil(L, index)) {
		return true;
	}
	std::string raw;
	if (!Lua_StringArg(L, index, raw)) {
		LogError("ERR_TRAINING_UNKNOWN_ROUTINE_SET",
				 "argument is not a string");
		return false;
	}
	if (raw == Training::tapRoutineSetId) {
		set = std::string(Training::tapRoutineSetId);
		return true;
	}
	if (raw == Training::longNoteRoutineSetId || raw == "longnote") {
		set = std::string(Training::longNoteRoutineSetId);
		return true;
	}
	LogError("ERR_TRAINING_UNKNOWN_ROUTINE_SET", raw);
	return false;
}

} // namespace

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
			lua_createtable(L, 0, 13);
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
			// The same length a routine step of this chart reports.
			lua_pushnumber(L, Training::chartDurationSec(chart));
			lua_setfield(L, -2, "durationSec");
			lua_pushboolean(L, p->IsChartInstalled(chart.chartKey));
			lua_setfield(L, -2, "installed");
			SetString(L, "keyMode", chart.keyMode);
			SetString(L, "centerKeyHand", chart.centerKeyHand);
			// The id of the progress entry the chart's plays count in: the
			// pillar for a four-key chart, the layout entry for any other. For
			// a chart of a pillar without a rating it is the id of an entry of
			// GetUnratedPillars, which the same rule gives.
			SetString(L,
					  "progressId",
					  chart.keyMode == Benchmark::fourKeyModeId
						? chart.pillarId
						: Training::layoutPillarId(chart.pillarId,
												   chart.centerKeyHand));
			// The ruleset family id the chart's plays are judged and measured
			// under, as the ruleset tables of GAMESTATE spell it.
			SetString(
			  L, "scoring", RulesetEngine::FamilyToString(chart.scoring));
			// The family's version, and whether it is the highest of its
			// family: only a current chart is offered to play, while the
			// plays of an earlier one keep counting.
			SetInteger(L, "version", chart.version);
			SetBool(L, "current", chart.current);
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The family table in catalog order, so a script can show the pattern of a
	// pillar and hand without a chart: each section's loop is the notation of
	// Benchmark::parseLoop, one row per sixteenth note. keyMode is the id of an
	// entry of GetKeyModes, whose width the loop rows have; centerKeyHand is
	// "left", "right" or "" when the family does not depend on the owner of the
	// center key; scoring is the id of the ruleset family the family's plays
	// are judged and measured under ("wife3", or "wife3_ln" for a family that
	// holds long notes); version counts the designs of one pillar, hand, key
	// mode and center-key hand from 1, and current is true for the highest.
	static int GetFamilies(T* /* p */, lua_State* L)
	{
		const auto& families = Benchmark::families();
		lua_createtable(L, static_cast<int>(families.size()), 0);
		int index = 1;
		for (const auto& family : families) {
			lua_createtable(L, 0, 11);
			SetString(L, "pillarId", family.pillarId);
			SetString(L, "hand", family.hand);
			SetString(L, "title", family.titleStem);
			SetInteger(L, "leadInBars", family.leadInBars);
			SetInteger(L, "restBars", family.restBars);
			SetString(L, "keyMode", family.keyMode);
			SetString(L, "centerKeyHand", family.centerKeyHand);
			SetString(
			  L, "scoring", RulesetEngine::FamilyToString(family.scoring));
			SetInteger(L, "version", family.version);
			SetBool(
			  L, "current", Benchmark::isCurrentVersion(families, family));
			lua_createtable(L, static_cast<int>(family.sections.size()), 0);
			int sectionIndex = 1;
			for (const auto& section : family.sections) {
				lua_createtable(L, 0, 4);
				SetString(L, "name", section.name);
				SetInteger(L, "half", section.half);
				SetString(L, "loop", section.loop);
				SetInteger(L, "bars", section.bars);
				lua_rawseti(L, -2, sectionIndex);
				++sectionIndex;
			}
			lua_setfield(L, -2, "sections");
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The key modes in catalog order, four-key first. Keys are numbered from 1
	// from the left, unlike the zero-based column indexes of the catalog and of
	// the col field of GetAttempts (key k is col k - 1): leftKeys and rightKeys
	// list the keys each hand plays in ascending order, and centerKey is the
	// key that belongs to either hand, or 0 when the key mode has none.
	// stepsType is the engine's steps type name of the mode.
	static int GetKeyModes(T* /* p */, lua_State* L)
	{
		const auto& modes = Benchmark::keyModes();
		lua_createtable(L, static_cast<int>(modes.size()), 0);
		int index = 1;
		for (const auto& mode : modes) {
			lua_createtable(L, 0, 6);
			SetString(L, "id", mode.id);
			SetInteger(L, "columns", mode.columns);
			SetString(L, "stepsType", mode.stepsType);
			SetKeyNumbers(L, "leftKeys", mode.leftColumns);
			SetKeyNumbers(L, "rightKeys", mode.rightColumns);
			SetInteger(L,
					   "centerKey",
					   mode.centerColumn < 0 ? 0 : mode.centerColumn + 1);
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	static int GetProgressStatus(T* p, lua_State* L)
	{
		const auto& progress = p->GetProgress();
		lua_createtable(L, 0, 7);
		SetBool(L, "ready", progress.HasResult());
		SetBool(L, "rebuilding", progress.IsRebuilding());
		SetInteger(L, "done", progress.GetScoresDone());
		SetInteger(L, "total", progress.GetScoresTotal());
		SetInteger(L, "revision", progress.GetRevision());
		SetInteger(L, "steps", p->GetProgressSteps());
		SetInteger(L, "stepsDuringGameplay", p->GetStepsDuringGameplay());
		return 1;
	}

	// The numbers of the progression rules, read from the constants the rules
	// use, so a script quotes them without copying them. Scores are percents;
	// every Bpm field is in beats per minute. The optional argument is a
	// ruleset family id (the scoring field of a chart, family or attempt): the
	// five accuracy numbers cleanPassWife, fastTrackWife, hardFailOverallWife,
	// hardFailHalfWife and veryRoughWife are those of that family
	// (Training::passThresholdsFor), and scoring is the id the table answers
	// for. An id that names the Wife3 LN family answers for it; no argument,
	// and any other text, answers for "wife3". Fields:
	//   stepBpm, minBpm, maxBpm: the tempo step and the tempo range of counted
	//     progress.
	//   lowestBpm: the lowest tempo a chart exists at. Charts below minBpm are
	//     for practice: a play on one is never counted.
	//   cleanPassWife: the least overall and half score of a clean pass.
	//   cleanPassCbShare: the combo-break share of one finger, in percent, at
	//     which a play is no clean pass.
	//   cleanSpreadGapMs, cleanSpreadSdMs: a play is no clean pass when the
	//     two fingers' timing spreads differ by more than the first while one
	//     of them is above the second, both in milliseconds.
	//   fastTrackWife: the score that moves a hand up at once.
	//   passDaysToAdvance: the play days of clean passes that move a hand up.
	//   hardFailOverallWife, hardFailHalfWife: the overall and half scores
	//     below which a play fails hard.
	//   hardFailOrderSwaps: the order swaps at which a play fails hard.
	//   hardFailCbShare: the combo-break share above which a play fails hard.
	//   softFailStreak: the soft failures in a row that move a hand down.
	//   countedMissesPerDay: the misses of one hand that count in one play day;
	//     the first closes the hand for the rest of that day.
	//   minCompletion: the least share of a chart that must be played, 0 to 1.
	//   veryRoughWife: the overall score below which a hard failure is very
	//     rough.
	//   hardFailDownBpm, veryRoughDownBpm, softFailDownBpm: how far a hand
	//     moves down after a hard failure, a very rough one and a soft-fail
	//     streak.
	static int GetProgressionRules(T* /* p */, lua_State* L)
	{
		const auto scoring = RulesFamilyFromArg(L, 1);
		const auto thresholds = Training::passThresholdsFor(scoring);
		lua_createtable(L, 0, 22);
		SetString(L, "scoring", RulesetEngine::FamilyToString(scoring));
		SetInteger(L, "stepBpm", Training::bpmStep);
		SetInteger(L, "minBpm", Training::minBpm);
		SetInteger(L, "maxBpm", Training::maxBpm);
		SetInteger(L, "lowestBpm", Training::lowestChartBpm);
		SetNumber(L, "cleanPassWife", thresholds.cleanPass);
		SetNumber(L, "cleanPassCbShare", Training::maxCleanCbShare);
		SetNumber(L, "cleanSpreadGapMs", Training::maxCleanSpreadGapMs);
		SetNumber(L, "cleanSpreadSdMs", Training::cleanSpreadSdCeilingMs);
		SetNumber(L, "fastTrackWife", thresholds.fastTrack);
		SetInteger(L, "passDaysToAdvance", Training::passDaysToAdvance);
		SetNumber(L, "hardFailOverallWife", thresholds.demoteOverall);
		SetNumber(L, "hardFailHalfWife", thresholds.demoteHalf);
		SetInteger(L, "hardFailOrderSwaps", Training::demoteOrderSwapsMin);
		SetNumber(L, "hardFailCbShare", Training::demoteMaxCbShare);
		SetInteger(L, "softFailStreak", Training::softFailStreakLimit);
		SetInteger(L, "countedMissesPerDay", Training::countedMissesPerDay);
		SetNumber(L, "minCompletion", Training::minCompletionRatio);
		SetNumber(L, "veryRoughWife", thresholds.veryRough);
		SetInteger(
		  L, "hardFailDownBpm", Training::demoteStepsHard * Training::bpmStep);
		SetInteger(L,
				   "veryRoughDownBpm",
				   Training::demoteStepsVeryRough * Training::bpmStep);
		SetInteger(L,
				   "softFailDownBpm",
				   Training::demoteStepsSoftStreak * Training::bpmStep);
		return 1;
	}

	// The rated four-key pillars (Training::pillarIds), or with the argument
	// "7k" the seven-key layout entries in the order of
	// Training::layoutPillarDefs. A layout entry's table is a pillar table
	// whose id is the entry id, plus pillarId (the catalog pillar),
	// centerKeyHand ("left", "right" or "" for an entry of charts that name no
	// owner of the center key), keyMode and inUse, which is true when the entry
	// is played under the hand the progress measures with. Its hands have no
	// latestSpreadGapMs: a seven-key hand has no finger measures.
	static int GetPillars(T* p, lua_State* L)
	{
		const auto& progress = p->GetProgress();
		const auto trackId = p->GetActiveTrack();
		const auto& result =
		  progress.HasResult() ? progress.GetResult(trackId) : StartingResult();
		// The day start hour the result and the daily steps use, so a hand's
		// closedToday and its steps' today name the same play day.
		const auto playDay = CurrentPlayDay(progress.GetDayStartHour());
		std::string keyMode;
		if (Lua_StringArg(L, 1, keyMode) &&
			keyMode == Benchmark::sevenKeyModeId) {
			const auto& entries = result.layoutPillars;
			lua_createtable(L, static_cast<int>(entries.size()), 0);
			int entryIndex = 1;
			for (std::size_t i = 0;
				 i < entries.size() && i < Training::layoutPillarDefs.size();
				 ++i) {
				const auto& def = Training::layoutPillarDefs[i];
				PushPillar(L, entries[i], playDay, false);
				SetString(L, "pillarId", def.pillarId);
				SetString(L, "centerKeyHand", entries[i].centerKeyHand);
				SetString(L, "keyMode", def.keyMode);
				SetBool(L,
						"inUse",
						entries[i].centerKeyHand.empty() ||
						  entries[i].centerKeyHand ==
							progress.GetCenterKeyHand());
				lua_rawseti(L, -2, entryIndex);
				++entryIndex;
			}
			return 1;
		}
		lua_createtable(L, static_cast<int>(result.pillars.size()), 0);
		int index = 1;
		for (const auto& pillar : result.pillars) {
			PushPillar(L, pillar, playDay);
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The long note pillars (Training::unratedPillarDefs), in the order of that
	// list: the entries of four keys, or with the argument "7k" those of seven
	// keys. An entry is a pillar table as GetPillars gives it (including
	// rating, peakRating, rankIndex and rankId on the tempo line), plus
	// pillarId (the catalog pillar), keyMode, centerKeyHand ("" for a four-key
	// entry and for a seven-key entry whose charts name no owner of the center
	// key), inUse (true for an entry with no center-key hand; for any other,
	// true when played under the hand the progress measures with, as in
	// GetPillars("7k")) and scoring (the ruleset family id of the pillar's
	// charts). Its id is the progressId of the pillar's charts in GetCharts and
	// the argument of GetAttempts. GetPillars and tap GetRatingSummary calls
	// exclude these pillars; GetRatingSummary(keyMode, "longnotes") summarizes
	// them separately. Seven-key hands have no latestSpreadGapMs.
	static int GetUnratedPillars(T* p, lua_State* L)
	{
		const auto& progress = p->GetProgress();
		const auto trackId = p->GetActiveTrack();
		const auto& result =
		  progress.HasResult() ? progress.GetResult(trackId) : StartingResult();
		const auto playDay = CurrentPlayDay(progress.GetDayStartHour());
		std::string keyMode;
		const auto sevenKey =
		  Lua_StringArg(L, 1, keyMode) && keyMode == Benchmark::sevenKeyModeId;
		const auto& entries = result.unratedPillars;
		lua_createtable(L, 0, 0);
		int entryIndex = 1;
		for (std::size_t i = 0;
			 i < entries.size() && i < Training::unratedPillarDefs.size();
			 ++i) {
			const auto& def = Training::unratedPillarDefs[i];
			if ((def.keyMode == Benchmark::sevenKeyModeId) != sevenKey) {
				continue;
			}
			PushPillar(L, entries[i], playDay, !sevenKey, true);
			SetString(L, "pillarId", def.pillarId);
			SetString(L, "keyMode", def.keyMode);
			SetString(L, "centerKeyHand", def.centerKeyHand);
			SetBool(L,
					"inUse",
					def.centerKeyHand.empty() ||
					  def.centerKeyHand == progress.GetCenterKeyHand());
			const auto scoring = ScoringOfPillar(def.pillarId);
			SetString(L, "scoring", RulesetEngine::FamilyToString(scoring));
			lua_rawseti(L, -2, entryIndex);
			++entryIndex;
		}
		return 1;
	}

	static int GetLongNotePillars(T* p, lua_State* L)
	{
		return GetUnratedPillars(p, L);
	}

	// The four-key or seven-key rating for the active judge track. An optional
	// second argument selects "taps" (default) or "longnotes" ("longnote" also
	// accepted) for the separate long note rating summary.
	static int GetRatingSummary(T* p, lua_State* L)
	{
		const auto& progress = p->GetProgress();
		const auto ready = progress.HasResult();
		const auto trackId = p->GetActiveTrack();
		const auto& result =
		  ready ? progress.GetResult(trackId) : StartingResult();
		std::string keyMode;
		const auto sevenKey =
		  Lua_StringArg(L, 1, keyMode) && keyMode == Benchmark::sevenKeyModeId;
		const std::string_view resolvedKeyMode =
		  sevenKey ? Benchmark::sevenKeyModeId : Benchmark::fourKeyModeId;
		std::string set;
		if (Lua_StringArg(L, 2, set) &&
			(set == Training::longNoteRoutineSetId || set == "longnote")) {
			PushRatingSummary(
			  L,
			  Training::longNoteRatingSummary(
				result, resolvedKeyMode, progress.GetCenterKeyHand()),
			  ready);
			return 1;
		}
		if (sevenKey) {
			PushRatingSummary(L,
							  Training::layoutRatingSummary(
								result, progress.GetCenterKeyHand()),
							  ready);
			return 1;
		}
		PushRatingSummary(L, result.rating, ready);
		return 1;
	}

	// The attempts of a four-key pillar id, of a layout entry id (an id of
	// GetPillars("7k")) or of an unrated entry id (an id of GetUnratedPillars),
	// in evaluation order. An attempt of a seven-key layout or unrated entry
	// also has centerKeyHand, keyMode and hasFingerMeasures, and no finger
	// measure fields (fingerSpreadGapMs, maxFingerCbShare, orderSwaps) when its
	// hand has no finger measures; an attempt of a four-key unrated entry has
	// the fields of a four-key pillar's. Any other id gives an empty list.
	static int GetAttempts(T* p, lua_State* L)
	{
		std::string pillarId;
		const auto& progress = p->GetProgress();
		const std::vector<Training::ScoreAttempt>* attempts = nullptr;
		const Training::LayoutPillarDef* layout = nullptr;
		if (Lua_StringArg(L, 1, pillarId) && progress.HasResult()) {
			const auto& result = progress.GetResult(p->GetActiveTrack());
			const auto& byPillar = result.attemptsByPillar;
			const auto found = byPillar.find(pillarId);
			if (found != byPillar.end()) {
				attempts = &found->second;
			} else if (const auto* def = FindLayoutDef(pillarId)) {
				const auto& byLayout = result.attemptsByLayout;
				const auto entry = byLayout.find(pillarId);
				if (entry != byLayout.end()) {
					attempts = &entry->second;
					layout = def;
				}
			} else if (const auto* unrated = FindUnratedDef(pillarId)) {
				const auto& byUnrated = result.attemptsByUnrated;
				const auto entry = byUnrated.find(pillarId);
				if (entry != byUnrated.end()) {
					attempts = &entry->second;
					if (unrated->keyMode == Benchmark::sevenKeyModeId) {
						layout = unrated;
					}
				}
			}
		}
		lua_createtable(
		  L, attempts == nullptr ? 0 : static_cast<int>(attempts->size()), 0);
		if (attempts != nullptr) {
			int index = 1;
			for (const auto& attempt : *attempts) {
				PushAttempt(L, attempt);
				if (layout != nullptr) {
					SetString(L, "centerKeyHand", attempt.centerKeyHand);
					SetString(L, "keyMode", layout->keyMode);
					SetBool(L, "hasFingerMeasures", attempt.hasFingerMeasures);
				}
				lua_rawseti(L, -2, index);
				++index;
			}
		}
		return 1;
	}

	// The routines of a key mode: with no argument or "4k" the four-key
	// routines, with "7k" the seven-key ones under the center-key hand the
	// progress measures with (the hand of GetPillars("7k")'s inUse entries). A
	// seven-key id is "full" or the id of one of its groups. Any other key mode
	// gives an empty table.
	static int GetRoutines(T* p, lua_State* L)
	{
		std::string keyMode;
		std::string set;
		if (!RoutineKeyModeArg(L, 1, keyMode) || !RoutineSetArg(L, 2, set)) {
			lua_createtable(L, 0, 0);
			return 1;
		}
		const auto summaries = Training::summarizeRoutines(
		  p->GetDailySteps(keyMode, set), keyMode, set);
		lua_createtable(L, static_cast<int>(summaries.size()), 0);
		int index = 1;
		for (const auto& summary : summaries) {
			lua_createtable(L, 0, 7);
			SetString(L, "id", summary.id);
			SetInteger(L, "stepCount", summary.stepCount);
			SetInteger(L, "doneCount", summary.doneCount);
			SetInteger(L, "settledCount", summary.settledCount);
			SetNumber(L, "totalSeconds", summary.totalSeconds);
			SetNumber(L, "remainingSeconds", summary.remainingSeconds);
			if (summary.firstOpenIndex.has_value()) {
				SetInteger(L, "firstOpenIndex", *summary.firstOpenIndex + 1);
			}
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The steps of the routine with this id (the second argument is the key
	// mode as in GetRoutines). An id the key mode does not have, a missing id
	// and an unknown key mode give an empty table.
	static int GetRoutineSteps(T* p, lua_State* L)
	{
		std::string routineId;
		std::string keyMode;
		std::string set;
		std::vector<Training::RoutineStep> steps;
		if (RoutineKeyModeArg(L, 2, keyMode) && RoutineSetArg(L, 3, set) &&
			Lua_StringArg(L, 1, routineId)) {
			steps = Training::stepsOfRoutine(
			  routineId, p->GetDailySteps(keyMode, set), keyMode, set);
		}
		lua_createtable(L, static_cast<int>(steps.size()), 0);
		int index = 1;
		for (const auto& step : steps) {
			lua_createtable(L, 0, 18);
			SetInteger(L, "fullIndex", step.fullIndex + 1);
			SetString(L, "group", step.group);
			SetString(L, "pillarId", step.pillarId);
			SetString(L, "hand", step.hand);
			SetInteger(L, "bpm", step.bpm);
			SetInteger(L, "workingBpm", step.workingBpm);
			SetBool(L, "chartFound", step.chartFound);
			SetString(L, "chartKey", step.chartKey);
			SetString(L, "title", step.title);
			SetNumber(L, "durationSec", step.durationSec);
			SetNumber(L, "passGoalPercent", step.passGoalPercent);
			SetBool(L, "playedToday", step.playedToday);
			SetBool(L, "passedToday", step.passedToday);
			SetBool(L, "missedToday", step.missedToday);
			if (step.bestWifeLeftToday.has_value()) {
				SetNumber(L, "bestWifeLeftToday", *step.bestWifeLeftToday);
			}
			if (step.bestWifeRightToday.has_value()) {
				SetNumber(L, "bestWifeRightToday", *step.bestWifeRightToday);
			}
			SetString(L, "state", Training::stepStateId(step.state));
			SetBool(L,
					"installed",
					step.chartFound && p->IsChartInstalled(step.chartKey));
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	// The shipped judge tracks in table order, with id, judge, scale and
	// whether the track is the default.
	static int GetTracks(T* /* p */, lua_State* L)
	{
		lua_createtable(L, static_cast<int>(Training::tracks.size()), 0);
		int index = 1;
		for (const auto& track : Training::tracks) {
			lua_createtable(L, 0, 4);
			SetString(L, "id", track.id);
			SetInteger(L, "judge", track.judge);
			SetNumber(L, "judgeScale", track.judgeScale);
			SetBool(L, "isDefault", track.id == Training::defaultTrackId);
			lua_rawseti(L, -2, index);
			++index;
		}
		return 1;
	}

	static int GetActiveTrack(T* p, lua_State* L)
	{
		const auto active = p->GetActiveTrack();
		lua_pushlstring(L, active.data(), active.size());
		return 1;
	}

	static int SetActiveTrack(T* p, lua_State* L)
	{
		std::string trackId;
		lua_pushboolean(
		  L, Lua_StringArg(L, 1, trackId) && p->SetActiveTrack(trackId));
		return 1;
	}

	// Always a ruleset table, as GAMESTATE:GetActiveRuleset builds it, with the
	// boolean field inForce. During a play it describes the scoring in force.
	// Outside a play it describes the scoring a start on the active track would
	// use: that of the chart with the optional chart key argument, else Wife3
	// at the active track's judge (also for a key the catalog does not know).
	static int GetActiveScoring(T* p, lua_State* L)
	{
		const auto inForce = p->GetScoringInForce();
		const auto& activeTrack = Training::trackOrDefault(p->GetActiveTrack());
		auto spec = inForce.value_or(Training::trainingPlayScoring(
		  RulesetEngine::Family::Wife3, activeTrack.judge));
		std::string chartKey;
		if (!inForce.has_value() && Lua_StringArg(L, 1, chartKey)) {
			const auto* chart = Benchmark::findChart(p->GetCatalog(), chartKey);
			if (chart != nullptr) {
				spec = Training::trainingPlayScoring(chart->scoring,
													 activeTrack.judge);
			}
		}
		GameState::PushRulesetMetadataToLua(
		  L, RulesetEngine::DescribeRuleset(spec));
		SetBool(L, "inForce", inForce.has_value());
		return 1;
	}

	// Answers false for every argument: a routine is not started as a sequence
	// of charts. It is registered so that a caller never fails on a missing
	// method.
	static int StartRoutine(T* /* p */, lua_State* L)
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
		ADD_METHOD(GetFamilies);
		ADD_METHOD(GetKeyModes);
		ADD_METHOD(GetProgressStatus);
		ADD_METHOD(GetProgressionRules);
		ADD_METHOD(GetPillars);
		ADD_METHOD(GetUnratedPillars);
		ADD_METHOD(GetLongNotePillars);
		ADD_METHOD(GetRatingSummary);
		ADD_METHOD(GetAttempts);
		ADD_METHOD(GetRoutines);
		ADD_METHOD(GetRoutineSteps);
		ADD_METHOD(GetTracks);
		ADD_METHOD(GetActiveTrack);
		ADD_METHOD(SetActiveTrack);
		ADD_METHOD(GetActiveScoring);
		ADD_METHOD(StartRoutine);
	}
};

LUA_REGISTER_CLASS(TrainingManager)
// lua end
