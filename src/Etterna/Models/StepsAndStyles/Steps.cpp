/* This stores a single note pattern for a song.
 *
 * We can have too much data to keep everything decompressed as NoteData, so
 * most songs are kept in memory compressed as SMData until requested.  NoteData
 * is normally not requested casually during gameplay; we can move through
 * screens, the music wheel, etc. without touching any NoteData.
 *
 * To save more memory, if data is cached on disk, read it from disk on demand.
 * Not all Steps will have an associated file for this purpose.  (Profile edits
 * don't do this yet.)
 *
 * Data can be on disk (always compressed), compressed in memory, and
 * uncompressed in memory. */

#include "Etterna/Globals/global.h"
#include "Etterna/Singletons/GameManager.h"
#include "Etterna/Singletons/GameState.h"
#include "Etterna/MinaCalc/MinaCalc.h"
#include "Etterna/Models/NoteData/NoteData.h"
#include "Etterna/Models/NoteData/NoteDataUtil.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderBMS.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderDWI.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderKSF.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderOSU.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderSM.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderSMA.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderSSC.h"
#include "Core/Services/Locator.hpp"
#include "RageUtil/Utils/RageUtil.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/Models/Songs/SongCacheIndex.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/Misc/PlayerOptions.h"
#include "Etterna/Singletons/NoteSkinManager.h"
#include "Etterna/Singletons/SongManager.h"
#include "Etterna/Singletons/FilterManager.h"
#include "RageUtil/File/RageFile.h"

#include "Etterna/Models/NoteData/NoteDataStructures.h"

/* register DisplayBPM with StringConversion */
#include "Etterna/Models/Misc/EnumHelper.h"

// For hashing wife chart keys - Mina
#include "Etterna/Singletons/CryptManager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string_view>
#include <thread>

static const char* DisplayBPMNames[] = {
	"Actual",
	"Specified",
	"Random",
};
XToString(DisplayBPM);
LuaXType(DisplayBPM);

namespace {

auto
ExtractNotesFromNoteData(const NoteData& nd, const TimingData* td)
  -> std::vector<MultiKeyCalc::NoteEvent>
{
	std::vector<MultiKeyCalc::NoteEvent> notes;
	if (td == nullptr) {
		return notes;
	}
	const int tracks = nd.GetNumTracks();
	if (tracks <= 0) {
		return notes;
	}
	for (int t = 0; t < tracks; ++t) {
		for (auto it = nd.begin(t); it != nd.end(t); ++it) {
			const int row = it->first;
			const TapNote& tn = it->second;
			if (tn.type != TapNoteType_Tap && tn.type != TapNoteType_HoldHead) {
				continue;
			}
			if (!td->IsJudgableAtRow(row)) {
				continue;
			}
			const double headMs =
			  static_cast<double>(td->GetTimeFromRowFastNoOffset(row)) * 1000.0;
			if (tn.type == TapNoteType_HoldHead && tn.iDuration > 0) {
				const double tailMs =
				  static_cast<double>(
					td->GetTimeFromRowFastNoOffset(row + tn.iDuration)) *
				  1000.0;
				if (tailMs > headMs) {
					notes.push_back(
					  MultiKeyCalc::NoteEvent{ t, headMs, tailMs, true });
					continue;
				}
			}
			notes.push_back(
			  MultiKeyCalc::NoteEvent{ t, headMs, headMs, false });
		}
	}
	return notes;
}

auto
ReadOsuOdFromFile(const std::string& path) -> float
{
	if (path.empty() || make_lower(GetExtension(path)) != "osu") {
		return -1.0f;
	}
	RageFile f;
	if (!f.Open(path)) {
		return -1.0f;
	}
	std::string line;
	bool inDifficulty = false;
	while (f.GetLine(line) > 0) {
		Trim(line);
		if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
			static_cast<unsigned char>(line[1]) == 0xBB &&
			static_cast<unsigned char>(line[2]) == 0xBF) {
			line.erase(0, 3);
			Trim(line);
		}
		if (line.empty() ||
			(line.size() >= 2 && line[0] == '/' && line[1] == '/')) {
			continue;
		}
		if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
			std::string sec = line.substr(1, line.size() - 2);
			Trim(sec);
			if (sec == "HitObjects" || sec == "TimingPoints") {
				break;
			}
			inDifficulty = (sec == "Difficulty");
			continue;
		}
		if (!inDifficulty) {
			continue;
		}
		const auto colon = line.find(':');
		if (colon == std::string::npos) {
			continue;
		}
		std::string key = line.substr(0, colon);
		std::string val = line.substr(colon + 1);
		Trim(key);
		Trim(val);
		if (key == "OverallDifficulty") {
			errno = 0;
			char* end = nullptr;
			const double od = std::strtod(val.c_str(), &end);
			if (end != val.c_str() && *end == '\0' && errno != ERANGE &&
				std::isfinite(od) && od >= 0.0 && od <= 20.0) {
				return static_cast<float>(od);
			}
			return -1.0f;
		}
	}
	return -1.0f;
}

auto
MapMultiKeySkillset(StepsType st,
					const MultiKeyCalc::RateRatings& r,
					Skillset ss) -> float
{
	if (st == StepsType_kb7_single || st == StepsType_dance_solo ||
		st == StepsType_dance_double) {
		using A = MultiKeyCalc::AxisPrism;
		switch (ss) {
			case Skill_Overall:
				return r.overall;
			case Skill_Stream:
				return r.axes[static_cast<int>(A::Chordstream)];
			case Skill_Jumpstream:
				return r.axes[static_cast<int>(A::Bracket)];
			case Skill_Handstream:
				return r.axes[static_cast<int>(A::Jack)];
			case Skill_Stamina:
				return r.axes[static_cast<int>(A::Tech)];
			case Skill_JackSpeed:
				return r.axes[static_cast<int>(A::Delay)];
			case Skill_Chordjack:
				return r.axes[static_cast<int>(A::Ln)];
			case Skill_Technical:
				return r.axes[static_cast<int>(A::Stream)];
			default:
				return 0.0f;
		}
	}
	return 0.0f;
}

constexpr size_t kMaxModRatingsCacheEntries = 4096;

struct ModRatingsCacheEntry
{
	bool hasMultiKey = false;
	StepsMultiKeyCache multiKey;
	bool hasMina = false;
	std::vector<std::vector<float>> diffByRate;
	std::map<std::pair<int, int>, std::optional<MultiKeyCalc::DanEstimate>>
	  danByRateOd;
};

using ModRatingsCacheKey = std::pair<std::string, std::string>;
std::mutex g_modRatingsMutex;
std::map<ModRatingsCacheKey, ModRatingsCacheEntry> g_modRatingsCache;

auto
ParseNoteAffectingMods(const std::string& modStr,
					   PlayerOptions& poOut,
					   std::string& modKeyOut) -> bool
{
	modKeyOut.clear();
	std::string trimmed = modStr;
	Trim(trimmed);
	if (trimmed.empty() || PREFSMAN == nullptr || NOTESKIN == nullptr) {
		return false;
	}
	poOut.Init();
	poOut.SetForReplay(true);
	poOut.FromString(trimmed);
	// Clear random shuffles so cached ratings remain deterministic.
	poOut.m_bTurns[PlayerOptions::TURN_SHUFFLE] = false;
	poOut.m_bTurns[PlayerOptions::TURN_SOFT_SHUFFLE] = false;
	poOut.m_bTurns[PlayerOptions::TURN_SUPER_SHUFFLE] = false;
	poOut.m_bTurns[PlayerOptions::TURN_HRAN_SHUFFLE] = false;

	for (int i = 0; i < PlayerOptions::NUM_TRANSFORMS; ++i) {
		if (poOut.m_bTransforms[i]) {
			modKeyOut += "T" + std::to_string(i) + ";";
		}
	}
	static constexpr PlayerOptions::Turn kDeterministicTurns[] = {
		PlayerOptions::TURN_MIRROR,
		PlayerOptions::TURN_BACKWARDS,
		PlayerOptions::TURN_LEFT,
		PlayerOptions::TURN_RIGHT,
	};
	for (const auto turn : kDeterministicTurns) {
		if (poOut.m_bTurns[turn]) {
			modKeyOut += "R" + std::to_string(static_cast<int>(turn)) + ";";
		}
	}
	return !modKeyOut.empty();
}

auto
InterpolateMultiKeyCache(const StepsMultiKeyCache& cache, float rate)
  -> MultiKeyCalc::RateRatings
{
	MultiKeyCalc::RateRatings out{};
	if (!cache.valid) {
		return out;
	}
	if (!std::isfinite(rate) || rate <= 0.0f) {
		rate = 1.0f;
	}
	if (rate >= 2.0f) {
		const float scale = 1.0f + (rate - 2.0f) * 0.5f;
		const auto& hi = cache.rates[MultiKeyCalc::kRateCount - 1];
		out.overall = hi.overall * scale;
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			out.axes[a] = hi.axes[a] * scale;
		}
		return out;
	}
	if (rate <= 0.7f) {
		const float scale = std::max(1.0f - (0.7f - rate), 0.0f);
		const auto& lo = cache.rates[0];
		out.overall = lo.overall * scale;
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			out.axes[a] = lo.axes[a] * scale;
		}
		return out;
	}
	const float pos = (rate - MultiKeyCalc::kMinRate) / MultiKeyCalc::kRateStep;
	const int idx = std::clamp(
	  static_cast<int>(std::floor(pos)), 0, MultiKeyCalc::kRateCount - 2);
	const float frac = std::clamp(pos - static_cast<float>(idx), 0.0f, 1.0f);
	const auto& rLo = cache.rates[idx];
	const auto& rHi = cache.rates[idx + 1];
	out.overall = lerp(frac, rLo.overall, rHi.overall);
	for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
		out.axes[a] = lerp(frac, rLo.axes[a], rHi.axes[a]);
	}
	return out;
}

auto
InterpolateDiffByRate(const std::vector<std::vector<float>>& table,
					  float rate,
					  Skillset ss) -> float
{
	const auto inTable = [&table, ss](int row) -> bool {
		return row >= 0 && static_cast<size_t>(row) < table.size() &&
			   static_cast<size_t>(ss) < table[row].size();
	};
	if (rate > 2.F) {
		if (!inTable(13)) {
			return 0.0f;
		}
		const auto pDiff = table[13][ss];
		return pDiff + pDiff * ((rate - 2.F) * .5F);
	}
	if (rate < .7F) {
		if (!inTable(0)) {
			return 0.0f;
		}
		const auto pDiff = table[0][ss];
		return std::max(pDiff - pDiff * ((.7F - rate)), 0.F);
	}
	const auto idx = static_cast<int>(rate * 10) - 7;
	const auto prop = fmod(rate * 10.F, 1.F);
	if (prop == 0 && rate <= 2.F) {
		if (!inTable(idx)) {
			return 0.0f;
		}
		return table[idx][ss];
	}
	if (!inTable(idx) || !inTable(idx + 1)) {
		return 0.0f;
	}
	return lerp(prop, table[idx][ss], table[idx + 1][ss]);
}

constexpr uint32_t kModMaskCustom = 0xFFFFFFFFu;
constexpr size_t kStepsModLockStripes = 64;
std::array<std::mutex, kStepsModLockStripes> g_stepsModLocks;

auto
LockStepsMod(const Steps* s) -> std::unique_lock<std::mutex>
{
	const size_t stripe = std::hash<const Steps*>{}(s) % kStepsModLockStripes;
	return std::unique_lock<std::mutex>(g_stepsModLocks[stripe]);
}

auto
IsInverseOnlyModString(std::string_view sv) -> bool
{
	while (!sv.empty() &&
		   std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
		sv.remove_prefix(1);
	}
	while (!sv.empty() &&
		   std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
		sv.remove_suffix(1);
	}
	if (sv.size() != 7) {
		return false;
	}
	static constexpr char kInverse[] = "inverse";
	for (size_t i = 0; i < 7; ++i) {
		if (std::tolower(static_cast<unsigned char>(sv[i])) != kInverse[i]) {
			return false;
		}
	}
	return true;
}

auto
ClassifyModMask(const std::string& modStr,
				PlayerOptions* poOut,
				std::string& modKeyOut) -> uint32_t
{
	if (IsInverseOnlyModString(modStr)) {
		modKeyOut = "T" + std::to_string(static_cast<int>(
							PlayerOptions::TRANSFORM_INVERSE)) +
					";";
		if (poOut != nullptr) {
			poOut->Init();
			poOut->m_bTransforms[PlayerOptions::TRANSFORM_INVERSE] = true;
		}
		return kModMaskInverse;
	}
	PlayerOptions localPo;
	PlayerOptions& po = poOut != nullptr ? *poOut : localPo;
	if (!ParseNoteAffectingMods(modStr, po, modKeyOut)) {
		return kModMaskNone;
	}
	const std::string inverseOnlyKey =
	  "T" + std::to_string(static_cast<int>(PlayerOptions::TRANSFORM_INVERSE)) +
	  ";";
	if (modKeyOut == inverseOnlyKey) {
		return kModMaskInverse;
	}
	return kModMaskCustom;
}

auto
InterpolateMinaModRates(
  const std::array<std::array<float, NUM_Skillset>, MultiKeyCalc::kRateCount>&
	rates,
  float rate,
  Skillset ss) -> float
{
	if (rate > 2.F) {
		const float pDiff = rates[13][ss];
		return pDiff + pDiff * ((rate - 2.F) * .5F);
	}
	if (rate < .7F) {
		const float pDiff = rates[0][ss];
		return std::max(pDiff - pDiff * (.7F - rate), 0.F);
	}
	const int idx = std::clamp(static_cast<int>(rate * 10.F) - 7, 0, 13);
	const float prop = std::fmod(rate * 10.F, 1.F);
	if (prop == 0.F || idx >= 13) {
		return rates[idx][ss];
	}
	return lerp(prop, rates[idx][ss], rates[idx + 1][ss]);
}

auto
ModCacheMatchesSteps(const Steps& steps, const StepsModRatingCache& cache)
  -> bool
{
	if (!cache.populated) {
		return false;
	}
	if (steps.IsMultiKeyRatedStepsType()) {
		if (cache.valid && !cache.isMultiKey) {
			return false;
		}
		if (cache.calcVer != MultiKeyCalc::GetCalcVersion()) {
			return false;
		}
		const float od = steps.GetOsuOD();
		if (od >= 0.0f) {
			const int32_t expected =
			  static_cast<int32_t>(std::llround(static_cast<double>(od) * 100.0));
			return cache.osuOdCenti == expected;
		}
		if (od <= -1.5f) {
			return cache.osuOdCenti == 800 || cache.osuOdCenti < 0;
		}
		return true;
	}
	if (cache.valid && cache.isMultiKey) {
		return false;
	}
	return cache.calcVer == GetCalcVersion();
}

} // namespace

Steps::Steps(Song* song)
  : m_StepsType(StepsType_Invalid)
  , m_pSong(song)
  , m_pNoteData()
  , m_bNoteDataIsFilled(false)
  , m_sNoteDataCompressed("")
  , m_sFilename("")
  , m_bSavedToDisk(false)
  , m_LoadedFromProfile(ProfileSlot_Invalid)
  , m_iHash(0)
  , m_sDescription("")
  , m_sChartStyle("")
  , m_Difficulty(Difficulty_Invalid)
  , m_iMeter(0)
  , m_bAreCachedRadarValuesJustLoaded(false)
  , m_sCredit("")
  , displayBPMType(DISPLAY_BPM_ACTUAL)
  , specifiedBPMMin(0)
  , specifiedBPMMax(0)
{
}

Steps::~Steps() = default;
auto
Steps::operator=(const Steps&) -> Steps& = default;

void
Steps::GetDisplayBpms(DisplayBpms& AddTo, bool bIgnoreCurrentRate) const
{
	const auto demratesboiz =
	  bIgnoreCurrentRate ? 1.F
						 : GAMESTATE->m_SongOptions.GetCurrent().m_fMusicRate;
	if (this->GetDisplayBPM() == DISPLAY_BPM_SPECIFIED) {
		AddTo.Add(this->GetMinBPM() * demratesboiz);
		AddTo.Add(this->GetMaxBPM() * demratesboiz);
	} else {
		float fMinBPM;
		float fMaxBPM;
		this->GetTimingData()->GetActualBPM(fMinBPM, fMaxBPM);
		AddTo.Add(fMinBPM * demratesboiz);
		AddTo.Add(fMaxBPM * demratesboiz);
	}
}

auto
Steps::GetHash() const -> unsigned
{
	if (m_iHash != 0U) {
		return m_iHash;
	}
	if (m_sNoteDataCompressed.empty()) {
		if (!m_bNoteDataIsFilled) {
			return 0; // No data, no hash.
		}
		NoteDataUtil::GetSMNoteDataString(*m_pNoteData, m_sNoteDataCompressed);
	}
	m_iHash = GetHashForString(m_sNoteDataCompressed);
	return m_iHash;
}

auto
Steps::IsNoteDataEmpty() const -> bool
{
	return this->m_sNoteDataCompressed.empty() && !m_bNoteDataIsFilled;
}

auto
Steps::GetNoteDataFromSimfile() -> bool
{
	// Replace the line below with the Steps' cache file.
	auto stepFile = this->GetFilename();
	auto extension = make_lower(GetExtension(stepFile));

	if (extension.empty() || extension == "ssc" ||
		extension == "ats") // remember cache files.
	{
		SSCLoader loader;
		if (!loader.LoadNoteDataFromSimfile(stepFile, *this)) {
			/*
			HACK: 7/20/12 -- see bugzilla #740
			users who edit songs using the ever popular .sm file
			that remove or tamper with the .ssc file later on
			complain of blank steps in the editor after reloading.
			Despite the blank steps being well justified since
			the cache files contain only the SSC step file,
			give the user some leeway and search for a .sm replacement
			*/
			SMLoader backup_loader;
			auto transformedStepFile = stepFile;
			s_replace(transformedStepFile, ".ssc", ".sm");

			return backup_loader.LoadNoteDataFromSimfile(transformedStepFile,
														 *this);
		}
		return true;
	}
	if (extension == "sm") {
		SMLoader loader;
		return loader.LoadNoteDataFromSimfile(stepFile, *this);
	}
	if (extension == "sma") {
		SMALoader loader;
		return loader.LoadNoteDataFromSimfile(stepFile, *this);
	} else if (extension == "dwi") {
		return DWILoader::LoadNoteDataFromSimfile(stepFile, *this);
	} else if (extension == "ksf") {
		return KSFLoader::LoadNoteDataFromSimfile(stepFile, *this);
	} else if (extension == "bms" || extension == "bml" || extension == "bme" ||
			   extension == "pms") {
		return BMSLoader::LoadNoteDataFromSimfile(stepFile, *this);
	} else if (extension == "osu") {
		return OsuLoader::LoadNoteDataFromSimfile(stepFile, *this);
	} else if (extension == "edit") {
		// Try SSC, then fallback to SM.
		SSCLoader ldSSC;
		if (!ldSSC.LoadNoteDataFromSimfile(stepFile, *this)) {
			SMLoader ldSM;
			return ldSM.LoadNoteDataFromSimfile(stepFile, *this);
		}
		{
			return true;
		}
	}
	return false;
}

void
Steps::SetNoteData(const NoteData& noteDataNew) const
{
	ASSERT(noteDataNew.GetNumTracks() ==
		   GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks);

	*m_pNoteData = noteDataNew;
	m_bNoteDataIsFilled = true;

	m_sNoteDataCompressed = std::string();
	m_iHash = 0;
}

void
Steps::GetNoteData(NoteData& noteDataOut) const
{
	Decompress();

	if (m_bNoteDataIsFilled) {
		noteDataOut = *m_pNoteData;
	} else {
		noteDataOut.ClearAll();
		noteDataOut.SetNumTracks(
		  GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks);
	}
}

auto
Steps::GetNoteData() const -> NoteData
{
	NoteData tmp;
	this->GetNoteData(tmp);
	return tmp;
}

void
Steps::CopyNoteDataSnapshot(NoteData& noteDataOut) const
{
	const bool wasFilled = m_bNoteDataIsFilled;
	this->GetNoteData(noteDataOut);
	if (!wasFilled) {
		this->Compress();
	}
}

void
Steps::SetSMNoteData(const std::string& notes_comp_)
{
	m_pNoteData->Init();
	m_bNoteDataIsFilled = false;

	m_sNoteDataCompressed = notes_comp_;
	m_iHash = 0;
}

/* XXX: this function should pull data from m_sFilename, like Decompress() */
void
Steps::GetSMNoteData(std::string& notes_comp_out) const
{
	if (m_sNoteDataCompressed.empty()) {
		if (!m_bNoteDataIsFilled) {
			/* no data is no data */
			notes_comp_out = "";
			return;
		}

		NoteDataUtil::GetSMNoteDataString(*m_pNoteData, m_sNoteDataCompressed);
	}

	notes_comp_out = m_sNoteDataCompressed;
}

/* XXX: this function should pull data from m_sFilename, like Decompress() */
void
Steps::GetETTNoteData(std::string& notes_comp_out) const
{
	if (m_sNoteDataCompressed.empty()) {
		if (!m_bNoteDataIsFilled) {
			/* no data is no data */
			notes_comp_out = "";
			return;
		}

		NoteDataUtil::GetETTNoteDataString(*m_pNoteData, m_sNoteDataCompressed);
	}
	notes_comp_out = m_sNoteDataCompressed;
}

void
Steps::TidyUpData()
{
	// Don't set the StepsType to dance single if it's invalid.  That just
	// causes unrecognized charts to end up where they don't belong.
	// Leave it as StepsType_Invalid so the Song can handle it specially.  This
	// is a forwards compatibility feature, so that if a future version adds a
	// new style, editing a simfile with unrecognized Steps won't silently
	// delete them. -Kyz
	if (m_StepsType == StepsType_Invalid) {
		Locator::getLogger()->debug(
		  "Detected steps with unknown style '{}' in '{}'",
		  m_StepsTypeStr.c_str(),
		  m_pSong->m_sSongFileName.c_str());
	} else if (m_StepsTypeStr.empty()) {
		m_StepsTypeStr = GAMEMAN->GetStepsTypeInfo(m_StepsType).szName;
	}

	if (GetDifficulty() == Difficulty_Invalid) {
		SetDifficulty(StringToDifficulty(GetDescription()));
	}

	if (GetDifficulty() == Difficulty_Invalid) {
		if (GetMeter() == 1) {
			SetDifficulty(Difficulty_Beginner);
		} else if (GetMeter() <= 3) {
			SetDifficulty(Difficulty_Easy);
		} else if (GetMeter() <= 6) {
			SetDifficulty(Difficulty_Medium);
		} else {
			SetDifficulty(Difficulty_Hard);
		}
	}

	if (GetMeter() < 1) { // meter is invalid
		SetMeter(static_cast<int>(1));
	}
}

void
Steps::CalculateRadarValues()
{
	if (m_bAreCachedRadarValuesJustLoaded) {
		m_bAreCachedRadarValuesJustLoaded = false;
		return;
	}

	m_CachedRadarValues.Zero();

	// skip anything that uhh, doesn't have any notes to calculate radar values
	// from?
	if (m_pNoteData->GetNumTracks() == 0) {
		return;
	}

	// this is only ever called from copyfrom and recalculateradarvalues
	// the former is obsolete and in the case of the latter we know
	// the note data is decompressed already, so, we don't need to copy(?)
	// the decompressed note data, again, a decompress call can be placed here
	// instead of getnotedata if it turns out we need it -mina
	const auto td = this->GetTimingData();
	GAMESTATE->SetProcessedTimingData(td);
	NoteDataUtil::CalculateRadarValues(*m_pNoteData, m_CachedRadarValues, td);

	GAMESTATE->SetProcessedTimingData(nullptr);
}

void
Steps::Decompress() const
{
	const_cast<Steps*>(this)->Decompress();
}

void
Steps::Decompress()
{
	if (m_bNoteDataIsFilled) {
		return; // already decompressed
	}

	if (!m_sFilename.empty() && m_sNoteDataCompressed.empty()) {
		// We have NoteData on disk and not in memory. Load it.
		if (!this->GetNoteDataFromSimfile()) {
			Locator::getLogger()->warn(
			  "Couldn't load the {} chart's NoteData from \"{}\"",
			  DifficultyToString(m_Difficulty).c_str(),
			  m_sFilename.c_str());
			return;
		}

		this->GetSMNoteData(m_sNoteDataCompressed);
	}

	if (m_sNoteDataCompressed.empty()) {
		/* there is no data, do nothing */
		return;
	}
	// load from compressed
	m_bNoteDataIsFilled = true;
	m_pNoteData->SetNumTracks(
	  GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks);
	NoteDataUtil::LoadFromSMNoteDataString(*m_pNoteData, m_sNoteDataCompressed);
}

auto
Steps::IsRecalcValid() -> bool
{
	if (m_CachedRadarValues[RadarCategory_Notes] < 200 &&
		m_CachedRadarValues[RadarCategory_Notes] != 4) {
		return false;
	}

	return true;
}

auto
Steps::IsSkillsetHighestOfChart(Skillset skill, float rate) -> bool
{
	auto sorted_skills = SortSkillsetsAtRate(rate, false);
	return (sorted_skills[0].first == skill);
}

auto
Steps::IsMultiKeyRatedStepsType() const -> bool
{
	return m_StepsType == StepsType_kb7_single ||
		   m_StepsType == StepsType_dance_solo ||
		   m_StepsType == StepsType_dance_double;
}

auto
Steps::InterpolateMultiKeyRatings(float rate) const -> MultiKeyCalc::RateRatings
{
	MultiKeyCalc::RateRatings out{};
	if (!m_MultiKeyCache.valid) {
		return out;
	}
	if (!std::isfinite(rate) || rate <= 0.0f) {
		rate = 1.0f;
	}
	if (rate >= 2.0f) {
		const float scale = 1.0f + (rate - 2.0f) * 0.5f;
		const auto& hi = m_MultiKeyCache.rates[MultiKeyCalc::kRateCount - 1];
		out.overall = hi.overall * scale;
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			out.axes[a] = hi.axes[a] * scale;
		}
		return out;
	}
	if (rate <= 0.7f) {
		const float scale = std::max(1.0f - (0.7f - rate), 0.0f);
		const auto& lo = m_MultiKeyCache.rates[0];
		out.overall = lo.overall * scale;
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			out.axes[a] = lo.axes[a] * scale;
		}
		return out;
	}
	const float pos = (rate - MultiKeyCalc::kMinRate) / MultiKeyCalc::kRateStep;
	const int idx = std::clamp(
	  static_cast<int>(std::floor(pos)), 0, MultiKeyCalc::kRateCount - 2);
	const float frac = std::clamp(pos - static_cast<float>(idx), 0.0f, 1.0f);
	const auto& rLo = m_MultiKeyCache.rates[idx];
	const auto& rHi = m_MultiKeyCache.rates[idx + 1];
	out.overall = lerp(frac, rLo.overall, rHi.overall);
	for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
		out.axes[a] = lerp(frac, rLo.axes[a], rHi.axes[a]);
	}
	return out;
}

auto
Steps::GetMSD(float rate, Skillset ss) const -> float
{
	// The skillset and rate can come from Lua scripts. A skillset outside the
	// enumeration or a rate that is not finite answers 0; a finite rate outside
	// 0.7..2.0 extrapolates from the end rows below.
	if (static_cast<int>(ss) < 0 || static_cast<int>(ss) >= NUM_Skillset ||
		!std::isfinite(rate)) {
		return 0.0f;
	}
	if (IsMultiKeyRatedStepsType()) {
		if (!m_MultiKeyCache.valid) {
			return 0.0f;
		}
		return MapMultiKeySkillset(
		  m_StepsType, InterpolateMultiKeyRatings(rate), ss);
	}
	// A table loaded from a cache file can be shorter than expected.
	const auto inTable = [this, ss](int row) -> bool {
		return row >= 0 && static_cast<size_t>(row) < diffByRate.size() &&
			   static_cast<size_t>(ss) < diffByRate[row].size();
	};

	if (rate > 2.F) // extrapolate from 2x+
	{
		if (!inTable(13)) {
			return 0.0f;
		}
		const auto pDiff = diffByRate[13][ss];
		return pDiff + pDiff * ((rate - 2.F) * .5F);
	}
	if (rate < .7F) { // extrapolate from .7x- steeper
		if (!inTable(0)) {
			return 0.0f;
		}
		const auto pDiff = diffByRate[0][ss];
		return std::max(pDiff - pDiff * ((.7F - rate)), 0.F);
	}

	// return whole rates by the cached value
	const auto idx = static_cast<int>(rate * 10) - 7;
	const auto prop = fmod(rate * 10.F, 1.F);
	if (prop == 0 && rate <= 2.F) {
		if (!inTable(idx)) {
			return 0.0f;
		}
		return diffByRate[idx][ss];
	}

	// linear interpolate half rates using surrounding cached values
	if (!inTable(idx) || !inTable(idx + 1)) {
		return 0.0f;
	}
	const auto pDiffL = diffByRate[idx][ss];
	const auto pDiffH = diffByRate[idx + 1][ss];
	return lerp(prop, pDiffL, pDiffH);
}

auto
Steps::GetTransformedNoteDataCopy(const PlayerOptions& po,
								  const TimingData& td) const -> NoteData
{
	const bool wasFilled = m_bNoteDataIsFilled;
	NoteData nd = GetNoteData();
	if (!wasFilled) {
		Compress();
	}
	NoteDataUtil::TransformNoteData(nd, td, po, m_StepsType);
	return nd;
}

auto
Steps::GetInverseModCache() const -> std::shared_ptr<const StepsModRatingCache>
{
	const auto lock = LockStepsMod(this);
	return m_InverseModCache;
}

void
Steps::SetInverseModCache(
  std::shared_ptr<const StepsModRatingCache> cache) const
{
	const auto lock = LockStepsMod(this);
	m_InverseModCache = std::move(cache);
}

auto
Steps::HasModRatingsReady(const std::string& modStr) const -> bool
{
	std::string modKey;
	const uint32_t modMask = ClassifyModMask(modStr, nullptr, modKey);
	if (modMask == kModMaskNone) {
		return IsMultiKeyRatedStepsType() ? m_MultiKeyCache.populated
										  : !diffByRate.empty();
	}
	if (modMask == kModMaskInverse) {
		auto cached = GetInverseModCache();
		if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
			return true;
		}
		if (SONGMAN != nullptr && !ChartKey.empty()) {
			auto completed =
			  SONGMAN->TryGetCompletedModRating(ChartKey, kModMaskInverse);
			if (completed != nullptr &&
				ModCacheMatchesSteps(*this, *completed)) {
				SetInverseModCache(completed);
				return true;
			}
		}
		return false;
	}
	if (ChartKey.empty()) {
		return false;
	}
	const ModRatingsCacheKey cacheKey{ ChartKey, modKey };
	std::lock_guard<std::mutex> lock(g_modRatingsMutex);
	const auto it = g_modRatingsCache.find(cacheKey);
	if (it == g_modRatingsCache.end()) {
		return false;
	}
	if (IsMultiKeyRatedStepsType()) {
		return it->second.hasMultiKey &&
			   it->second.multiKey.calcVer == MultiKeyCalc::GetCalcVersion();
	}
	return it->second.hasMina;
}

auto
Steps::GetInverseMSDNonBlocking(float rate, Skillset ss) const -> float
{
	if (static_cast<int>(ss) < 0 || static_cast<int>(ss) >= NUM_Skillset ||
		!std::isfinite(rate)) {
		return 0.0f;
	}
	auto cached = GetInverseModCache();
	if (cached == nullptr && SONGMAN != nullptr && !ChartKey.empty()) {
		cached = SONGMAN->TryGetCompletedModRating(ChartKey, kModMaskInverse);
		if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
			SetInverseModCache(cached);
		}
	}
	if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
		if (!cached->valid) {
			return 0.0f;
		}
		if (IsMultiKeyRatedStepsType()) {
			return MapMultiKeySkillset(
			  m_StepsType, InterpolateMultiKeyCache(cached->multiKey, rate), ss);
		}
		return InterpolateMinaModRates(cached->minaRates, rate, ss);
	}
	if (SONGMAN != nullptr && !ChartKey.empty()) {
		SONGMAN->EnqueueModRatingCompute(this, kModMaskInverse, false);
	}
	return GetMSD(rate, ss);
}

auto
Steps::GetMSDForMods(float rate,
					 Skillset ss,
					 const std::string& modStr,
					 bool allowSyncCompute) -> float
{
	if (static_cast<int>(ss) < 0 || static_cast<int>(ss) >= NUM_Skillset ||
		!std::isfinite(rate)) {
		return 0.0f;
	}
	PlayerOptions po;
	std::string modKey;
	const uint32_t modMask = ClassifyModMask(modStr, &po, modKey);
	if (modMask == kModMaskNone) {
		return GetMSD(rate, ss);
	}
	if (modMask == kModMaskInverse) {
		auto cached = GetInverseModCache();
		if (cached == nullptr && SONGMAN != nullptr && !ChartKey.empty()) {
			cached =
			  SONGMAN->TryGetCompletedModRating(ChartKey, kModMaskInverse);
			if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
				SetInverseModCache(cached);
			}
		}
		if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
			if (!cached->valid) {
				return 0.0f;
			}
			return IsMultiKeyRatedStepsType()
					 ? MapMultiKeySkillset(
						 m_StepsType,
						 InterpolateMultiKeyCache(cached->multiKey, rate),
						 ss)
					 : InterpolateMinaModRates(cached->minaRates, rate, ss);
		}
		if (!allowSyncCompute) {
			if (SONGMAN != nullptr && !ChartKey.empty()) {
				SONGMAN->EnqueueModRatingCompute(this, kModMaskInverse, true);
			}
			return GetMSD(rate, ss);
		}
		if (!ChartKey.empty() && SONGINDEX != nullptr) {
			StepsModRatingCache loaded;
			if (SONGINDEX->LoadModRating(ChartKey, kModMaskInverse, loaded) &&
				ModCacheMatchesSteps(*this, loaded)) {
				auto sp = std::make_shared<const StepsModRatingCache>(loaded);
				SetInverseModCache(sp);
				if (SONGMAN != nullptr) {
					SONGMAN->StoreCompletedModRating(
					  ChartKey, kModMaskInverse, sp);
				}
				if (!sp->valid) {
					return 0.0f;
				}
				return IsMultiKeyRatedStepsType()
						 ? MapMultiKeySkillset(
							 m_StepsType,
							 InterpolateMultiKeyCache(sp->multiKey, rate),
							 ss)
						 : InterpolateMinaModRates(sp->minaRates, rate, ss);
			}
		}
	}
	const ModRatingsCacheKey cacheKey{ ChartKey, modKey };

	if (IsMultiKeyRatedStepsType()) {
		EnsureOsuODFromFile();
		const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
		if (!ChartKey.empty()) {
			std::lock_guard<std::mutex> lock(g_modRatingsMutex);
			if (const auto it = g_modRatingsCache.find(cacheKey);
				it != g_modRatingsCache.end() && it->second.hasMultiKey &&
				it->second.multiKey.calcVer == calcVer) {
				const auto& cached = it->second.multiKey;
				const bool odMatches =
				  m_fOsuOD < 0.0f ||
				  (cached.osuOd >= 0.0f &&
				   std::llround(static_cast<double>(m_fOsuOD) * 100.0) ==
					 std::llround(static_cast<double>(cached.osuOd) * 100.0));
				if (odMatches) {
					return cached.valid
							 ? MapMultiKeySkillset(
								 m_StepsType,
								 InterpolateMultiKeyCache(cached, rate),
								 ss)
							 : 0.0f;
				}
			}
		}
		if (!allowSyncCompute) {
			return GetMSD(rate, ss);
		}
		const TimingData* td = GetTimingData();
		if (td == nullptr) {
			return 0.0f;
		}
		const NoteData nd = GetTransformedNoteDataCopy(po, *td);
		const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
		const auto notes = ExtractNotesFromNoteData(nd, td);
		StepsMultiKeyCache mk{};
		mk.calcVer = calcVer;
		mk.osuOd = m_fOsuOD;
		if (notes.empty()) {
			mk.populated = true;
		} else {
			const auto sweep = MultiKeyCalc::SweepMultiKey14Rates(
			  keyCount, notes, static_cast<double>(m_fOsuOD));
			if (sweep.valid) {
				mk.valid = true;
				mk.populated = true;
				mk.lnRatio = sweep.ln_ratio;
				mk.rates = sweep.rates;
			} else if (sweep.status == MultiKeyCalc::CalcStatus::Unsupported) {
				mk.populated = true;
			}
		}
		if (mk.populated && !ChartKey.empty()) {
			if (modMask == kModMaskInverse) {
				StepsModRatingCache mrc{};
				mrc.populated = true;
				mrc.valid = mk.valid;
				mrc.isMultiKey = true;
				mrc.calcVer = calcVer;
				mrc.osuOdCenti = static_cast<int32_t>(std::llround(
				  MultiKeyCalc::NormalizeOd(static_cast<double>(m_fOsuOD)) *
				  100.0));
				mrc.multiKey = mk;
				auto sp = std::make_shared<const StepsModRatingCache>(mrc);
				SetInverseModCache(sp);
				if (SONGMAN != nullptr) {
					SONGMAN->StoreCompletedModRating(
					  ChartKey, kModMaskInverse, sp);
				}
				if (SONGINDEX != nullptr) {
					SONGINDEX->SaveModRating(ChartKey, kModMaskInverse, mrc);
				}
			} else {
				std::lock_guard<std::mutex> lock(g_modRatingsMutex);
				if (g_modRatingsCache.size() >= kMaxModRatingsCacheEntries &&
					g_modRatingsCache.find(cacheKey) ==
					  g_modRatingsCache.end()) {
					g_modRatingsCache.clear();
				}
				auto& entry = g_modRatingsCache[cacheKey];
				entry.hasMultiKey = true;
				entry.multiKey = mk;
			}
		}
		return mk.valid
				 ? MapMultiKeySkillset(
					 m_StepsType, InterpolateMultiKeyCache(mk, rate), ss)
				 : 0.0f;
	}

	if (!ChartKey.empty()) {
		std::lock_guard<std::mutex> lock(g_modRatingsMutex);
		if (const auto it = g_modRatingsCache.find(cacheKey);
			it != g_modRatingsCache.end() && it->second.hasMina) {
			return InterpolateDiffByRate(it->second.diffByRate, rate, ss);
		}
	}
	if (!allowSyncCompute) {
		return GetMSD(rate, ss);
	}
	TimingData* td = GetTimingData();
	if (td == nullptr) {
		return 0.0f;
	}
	NoteData nd = GetTransformedNoteDataCopy(po, *td);
	const auto& cereal = nd.SerializeNoteData2(td, true, true);
	std::vector<std::vector<float>> table;
	if (!cereal.empty()) {
		const unsigned columnCount =
		  GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
		if (SONGMAN != nullptr && SONGMAN->calc != nullptr) {
			table = MinaSDCalc(cereal, columnCount, SONGMAN->calc.get());
		} else {
			Calc localCalc;
			table = MinaSDCalc(cereal, columnCount, &localCalc);
		}
	}
	if (!ChartKey.empty()) {
		if (modMask == kModMaskInverse) {
			StepsModRatingCache mrc{};
			mrc.populated = true;
			mrc.valid = !table.empty();
			mrc.isMultiKey = false;
			mrc.calcVer = GetCalcVersion();
			mrc.osuOdCenti = 0;
			const size_t rows =
			  std::min(table.size(), static_cast<size_t>(MultiKeyCalc::kRateCount));
			for (size_t r = 0; r < rows; ++r) {
				const size_t cols =
				  std::min(table[r].size(), static_cast<size_t>(NUM_Skillset));
				for (size_t s = 0; s < cols; ++s) {
					mrc.minaRates[r][s] =
					  std::isfinite(table[r][s]) ? table[r][s] : 0.0f;
				}
			}
			auto sp = std::make_shared<const StepsModRatingCache>(mrc);
			SetInverseModCache(sp);
			if (SONGMAN != nullptr) {
				SONGMAN->StoreCompletedModRating(ChartKey, kModMaskInverse, sp);
			}
			if (SONGINDEX != nullptr) {
				SONGINDEX->SaveModRating(ChartKey, kModMaskInverse, mrc);
			}
		} else {
			std::lock_guard<std::mutex> lock(g_modRatingsMutex);
			if (g_modRatingsCache.size() >= kMaxModRatingsCacheEntries &&
				g_modRatingsCache.find(cacheKey) == g_modRatingsCache.end()) {
				g_modRatingsCache.clear();
			}
			auto& entry = g_modRatingsCache[cacheKey];
			entry.hasMina = true;
			entry.diffByRate = table;
		}
	}
	return InterpolateDiffByRate(table, rate, ss);
}

auto
Steps::GetMultiKeyAxesForMods(float rate,
							  const std::string& modStr,
							  bool allowSyncCompute)
  -> std::optional<MultiKeyCalc::RateRatings>
{
	if (!IsMultiKeyRatedStepsType() || !std::isfinite(rate)) {
		return std::nullopt;
	}
	std::string modKey;
	const uint32_t modMask = ClassifyModMask(modStr, nullptr, modKey);
	if (modMask == kModMaskNone) {
		if (!HasMultiKeyCache()) {
			if (!allowSyncCompute || !ComputeMultiKeyCache()) {
				return std::nullopt;
			}
		}
		return InterpolateMultiKeyRatings(rate);
	}
	if (modMask == kModMaskInverse) {
		auto cached = GetInverseModCache();
		if (cached == nullptr && SONGMAN != nullptr && !ChartKey.empty()) {
			cached =
			  SONGMAN->TryGetCompletedModRating(ChartKey, kModMaskInverse);
			if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
				SetInverseModCache(cached);
			}
		}
		if (cached != nullptr && ModCacheMatchesSteps(*this, *cached)) {
			if (!cached->valid) {
				return std::nullopt;
			}
			return InterpolateMultiKeyCache(cached->multiKey, rate);
		}
		if (!allowSyncCompute) {
			if (SONGMAN != nullptr && !ChartKey.empty()) {
				SONGMAN->EnqueueModRatingCompute(this, kModMaskInverse, true);
			}
			return HasMultiKeyCache()
					 ? std::optional<MultiKeyCalc::RateRatings>(
						 InterpolateMultiKeyRatings(rate))
					 : std::nullopt;
		}
		(void)GetMSDForMods(rate, Skill_Overall, modStr, true);
		cached = GetInverseModCache();
		if (cached != nullptr && cached->valid) {
			return InterpolateMultiKeyCache(cached->multiKey, rate);
		}
		return std::nullopt;
	}
	if (!allowSyncCompute) {
		if (!ChartKey.empty()) {
			const ModRatingsCacheKey cacheKey{ ChartKey, modKey };
			std::lock_guard<std::mutex> lock(g_modRatingsMutex);
			if (const auto it = g_modRatingsCache.find(cacheKey);
				it != g_modRatingsCache.end() && it->second.hasMultiKey &&
				it->second.multiKey.calcVer == MultiKeyCalc::GetCalcVersion()) {
				return it->second.multiKey.valid
						 ? std::optional<MultiKeyCalc::RateRatings>(
							 InterpolateMultiKeyCache(it->second.multiKey, rate))
						 : std::nullopt;
			}
		}
		return HasMultiKeyCache()
				 ? std::optional<MultiKeyCalc::RateRatings>(
					 InterpolateMultiKeyRatings(rate))
				 : std::nullopt;
	}
	(void)GetMSDForMods(rate, Skill_Overall, modStr, true);
	if (!ChartKey.empty()) {
		const ModRatingsCacheKey cacheKey{ ChartKey, modKey };
		std::lock_guard<std::mutex> lock(g_modRatingsMutex);
		if (const auto it = g_modRatingsCache.find(cacheKey);
			it != g_modRatingsCache.end() && it->second.hasMultiKey &&
			it->second.multiKey.valid) {
			return InterpolateMultiKeyCache(it->second.multiKey, rate);
		}
	}
	return std::nullopt;
}

auto
Steps::SortSkillsetsAtRate(float rate, bool includeoverall)
  -> std::vector<std::pair<Skillset, float>>
{
	// NaN passes CLAMP unchanged and has no row to read, so a rate that is not
	// finite reads the 1.0 row.
	if (!std::isfinite(rate)) {
		rate = 1.F;
	}
	CLAMP(rate, .7F, 2.F);

	std::vector<std::pair<Skillset, float>> mort;
	if (IsMultiKeyRatedStepsType()) {
		const auto ratings = InterpolateMultiKeyRatings(rate);
		FOREACH_ENUM(Skillset, ss)
		if (ss != Skill_Overall || includeoverall) {
			mort.emplace_back(ss,
							  MapMultiKeySkillset(m_StepsType, ratings, ss));
		}
	} else {
		const auto idx = static_cast<int>(rate * 10) - 7;
		// A table loaded from a cache file can be shorter than expected; a
		// missing row or cell reads as 0.
		std::vector<float> tmp(NUM_Skillset, 0.F);
		if (idx >= 0 && static_cast<size_t>(idx) < diffByRate.size()) {
			const auto& row = diffByRate[idx];
			std::copy_n(row.begin(),
						std::min(row.size(), static_cast<size_t>(NUM_Skillset)),
						tmp.begin());
		}
		FOREACH_ENUM(Skillset, ss)
		if (ss != Skill_Overall || includeoverall) {
			mort.emplace_back(ss, tmp[ss]);
		}
	}
	std::sort(mort.begin(), mort.end(), [](auto& a, auto& b) -> bool {
		return a.second > b.second;
	});
	return mort;
}

void
Steps::CalcEtternaMetadata(Calc* calc)
{
	// keep nerv, it's needed for chartkey generation, etaner isn't
	const auto& cereal =
	  m_pNoteData->SerializeNoteData2(GetTimingData(), false);

	const unsigned columnCount =
	  GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	if (calc == nullptr) {
		// reloading at music select
		diffByRate = MinaSDCalc(cereal, columnCount, SONGMAN->calc.get());
	} else {
		diffByRate = MinaSDCalc(cereal, columnCount, calc);
	}

	EnsureOsuODFromFile();
	if (IsMultiKeyRatedStepsType()) {
		ComputeMultiKeyCacheFromNoteData(*m_pNoteData, GetTimingData());
	}

	if (!m_bChartKeyAssigned) {
		ChartKey = GenerateChartKey(*m_pNoteData, GetTimingData());
	}

	// set first and last second for this steps object
	if (!cereal.empty() || !m_pNoteData->IsEmpty()) {
		firstsecond =
		  GetTimingData()->GetTimeFromBeatFast(m_pNoteData->GetFirstBeat());
		lastsecond =
		  GetTimingData()->GetTimeFromBeatFast(m_pNoteData->GetLastBeat());
	}

	m_pNoteData->UnsetNerv();
	m_pNoteData->UnsetSerializedNoteData();
}

auto
Steps::ExtractMultiKeyNotes() const -> std::vector<MultiKeyCalc::NoteEvent>
{
	const bool wasFilled = m_bNoteDataIsFilled;
	if (!wasFilled) {
		Decompress();
	}
	std::vector<MultiKeyCalc::NoteEvent> notes;
	if (m_bNoteDataIsFilled && m_pNoteData.p != nullptr) {
		notes = ExtractNotesFromNoteData(*m_pNoteData, GetTimingData());
	}
	if (!wasFilled) {
		Compress();
	}
	return notes;
}

auto
Steps::ComputeMultiKeyCacheFromNoteData(const NoteData& nd,
										const TimingData* td) -> bool
{
	m_MultiKeyCache = StepsMultiKeyCache{};
	if (!IsMultiKeyRatedStepsType() || td == nullptr) {
		return false;
	}
	const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	const auto notes = ExtractNotesFromNoteData(nd, td);
	if (notes.empty()) {
		m_MultiKeyCache.valid = false;
		m_MultiKeyCache.populated = true;
		m_MultiKeyCache.calcVer = calcVer;
		m_MultiKeyCache.osuOd = m_fOsuOD;
		return false;
	}
	const auto sweep = MultiKeyCalc::SweepMultiKey14Rates(
	  keyCount, notes, static_cast<double>(m_fOsuOD));
	if (!sweep.valid) {
		if (sweep.status == MultiKeyCalc::CalcStatus::Unsupported) {
			m_MultiKeyCache.valid = false;
			m_MultiKeyCache.populated = true;
			m_MultiKeyCache.calcVer = calcVer;
			m_MultiKeyCache.osuOd = m_fOsuOD;
		}
		return false;
	}
	m_MultiKeyCache.valid = true;
	m_MultiKeyCache.populated = true;
	m_MultiKeyCache.calcVer = calcVer;
	m_MultiKeyCache.osuOd = m_fOsuOD;
	m_MultiKeyCache.lnRatio = sweep.ln_ratio;
	m_MultiKeyCache.rates = sweep.rates;
	return true;
}

void
Steps::EnsureOsuODFromFile()
{
	// -2.0f means the file was already inspected and has no OD header;
	// values >= 0.0f hold a parsed OD.
	if (m_fOsuOD >= 0.0f || m_fOsuOD <= -1.5f) {
		return;
	}
	if (m_sFilename.empty()) {
		m_fOsuOD = -2.0f;
	} else {
		const float fileOd = ReadOsuOdFromFile(m_sFilename);
		m_fOsuOD = (fileOd >= 0.0f) ? fileOd : -2.0f;
	}
	if (!ChartKey.empty() && SONGINDEX != nullptr) {
		SONGINDEX->QueueStepsOsuODUpdate(ChartKey, m_fOsuOD);
	}
}

auto
Steps::ComputeMultiKeyCache(bool allowFileOdRead) -> bool
{
	if (!IsMultiKeyRatedStepsType()) {
		m_MultiKeyCache = StepsMultiKeyCache{};
		return false;
	}
	const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
	if (m_MultiKeyCache.populated && m_MultiKeyCache.calcVer == calcVer) {
		return m_MultiKeyCache.valid;
	}
	if (allowFileOdRead) {
		EnsureOsuODFromFile();
		if (!ChartKey.empty() && SONGINDEX != nullptr) {
			StepsMultiKeyCache cached;
			if (SONGINDEX->LoadMultiKeyRating(ChartKey, cached)) {
				const bool odMatches =
				  m_fOsuOD < 0.0f ||
				  (cached.osuOd >= 0.0f &&
				   std::llround(static_cast<double>(m_fOsuOD) * 100.0) ==
					 std::llround(static_cast<double>(cached.osuOd) * 100.0));
				if (odMatches) {
					m_MultiKeyCache = cached;
					if (m_fOsuOD < 0.0f && cached.osuOd >= 0.0f) {
						m_fOsuOD = cached.osuOd;
					}
					return m_MultiKeyCache.valid;
				}
			}
		}
	}
	m_MultiKeyCache = StepsMultiKeyCache{};
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	const auto notes = ExtractMultiKeyNotes();
	if (notes.empty()) {
		m_MultiKeyCache.valid = false;
		m_MultiKeyCache.populated = true;
		m_MultiKeyCache.calcVer = calcVer;
		m_MultiKeyCache.osuOd = m_fOsuOD;
		if (allowFileOdRead && !ChartKey.empty() && SONGINDEX != nullptr) {
			SONGINDEX->SaveMultiKeyRating(ChartKey, m_MultiKeyCache);
		}
		return false;
	}
	const auto sweep = MultiKeyCalc::SweepMultiKey14Rates(
	  keyCount, notes, static_cast<double>(m_fOsuOD));
	if (!sweep.valid) {
		if (sweep.status == MultiKeyCalc::CalcStatus::Unsupported) {
			m_MultiKeyCache.valid = false;
			m_MultiKeyCache.populated = true;
			m_MultiKeyCache.calcVer = calcVer;
			m_MultiKeyCache.osuOd = m_fOsuOD;
			if (allowFileOdRead && !ChartKey.empty() && SONGINDEX != nullptr) {
				SONGINDEX->SaveMultiKeyRating(ChartKey, m_MultiKeyCache);
			}
		}
		return false;
	}
	m_MultiKeyCache.valid = true;
	m_MultiKeyCache.populated = true;
	m_MultiKeyCache.calcVer = calcVer;
	m_MultiKeyCache.osuOd = m_fOsuOD;
	m_MultiKeyCache.lnRatio = sweep.ln_ratio;
	m_MultiKeyCache.rates = sweep.rates;
	if (allowFileOdRead && !ChartKey.empty() && SONGINDEX != nullptr) {
		SONGINDEX->SaveMultiKeyRating(ChartKey, m_MultiKeyCache);
	}
	return true;
}

auto
Steps::ComputeMultiKeySSRs(float rate, float ssrpercent) const
  -> std::vector<float>
{
	std::vector<float> out(NUM_Skillset, 0.0f);
	if (!IsMultiKeyRatedStepsType() || !std::isfinite(rate) || rate <= 0.0f ||
		!std::isfinite(ssrpercent) || ssrpercent <= 0.80f) {
		return out;
	}
	const auto notes = ExtractMultiKeyNotes();
	if (notes.empty()) {
		return out;
	}
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	float effOd = m_fOsuOD;
	if (effOd > -1.5f && effOd < 0.0f && !m_sFilename.empty()) {
		const float fileOd = ReadOsuOdFromFile(m_sFilename);
		if (fileOd >= 0.0f) {
			effOd = fileOd;
		}
	}
	const auto row = MultiKeyCalc::EvalMultiKeySSR(
	  keyCount,
	  notes,
	  static_cast<double>(rate),
	  static_cast<double>(effOd),
	  static_cast<double>(ssrpercent));
	if (!row.has_value()) {
		return out;
	}
	FOREACH_ENUM(Skillset, ss)
	{
		const float val = MapMultiKeySkillset(m_StepsType, *row, ss);
		out[ss] = (std::isfinite(val) && val > 0.0f) ? val : 0.0f;
	}
	return out;
}

auto
Steps::ComputeMultiKeySSRsForMods(float rate,
								  float ssrpercent,
								  const std::string& modStr) const
  -> std::vector<float>
{
	PlayerOptions po;
	std::string modKey;
	const uint32_t modMask = ClassifyModMask(modStr, &po, modKey);
	if (modMask == kModMaskNone) {
		return ComputeMultiKeySSRs(rate, ssrpercent);
	}
	std::vector<float> out(NUM_Skillset, 0.0f);
	if (!IsMultiKeyRatedStepsType() || !std::isfinite(rate) || rate <= 0.0f ||
		!std::isfinite(ssrpercent) || ssrpercent <= 0.80f) {
		return out;
	}
	const TimingData* td = GetTimingData();
	if (td == nullptr) {
		return out;
	}
	const NoteData nd = GetTransformedNoteDataCopy(po, *td);
	const auto notes = ExtractNotesFromNoteData(nd, td);
	if (notes.empty()) {
		return out;
	}
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	float effOd = m_fOsuOD;
	if (effOd > -1.5f && effOd < 0.0f && !m_sFilename.empty()) {
		const float fileOd = ReadOsuOdFromFile(m_sFilename);
		if (fileOd >= 0.0f) {
			effOd = fileOd;
		}
	}
	const auto row = MultiKeyCalc::EvalMultiKeySSR(
	  keyCount,
	  notes,
	  static_cast<double>(rate),
	  static_cast<double>(effOd),
	  static_cast<double>(ssrpercent));
	if (!row.has_value()) {
		return out;
	}
	FOREACH_ENUM(Skillset, ss)
	{
		const float val = MapMultiKeySkillset(m_StepsType, *row, ss);
		out[ss] = (std::isfinite(val) && val > 0.0f) ? val : 0.0f;
	}
	return out;
}

auto
Steps::GetDanEstimate(float rate) -> std::optional<MultiKeyCalc::DanEstimate>
{
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	if (keyCount != 4 && keyCount != 6 && keyCount != 7 && keyCount != 10) {
		return std::nullopt;
	}
	const double effRate = (std::isfinite(rate) && rate > 0.0f)
							 ? std::clamp(static_cast<double>(rate), 0.05, 10.0)
							 : 1.0;

	EnsureOsuODFromFile();
	const double normOd =
	  MultiKeyCalc::NormalizeOd(static_cast<double>(m_fOsuOD));
	const int ratePermille = static_cast<int>(std::llround(effRate * 1000.0));
	const int odCenti = static_cast<int>(std::llround(normOd * 100.0));

	MultiKeyCalc::DanEstimate est;
	if (!ChartKey.empty() && SONGINDEX != nullptr &&
		SONGINDEX->LoadDanCache(ChartKey, ratePermille, odCenti, est)) {
		if (est.valid) {
			return est;
		}
		return std::nullopt;
	}

	const auto notes = ExtractMultiKeyNotes();
	if (notes.size() < 2) {
		MultiKeyCalc::DanEstimate unsupported;
		unsupported.valid = false;
		unsupported.status = MultiKeyCalc::CalcStatus::Unsupported;
		if (!ChartKey.empty() && SONGINDEX != nullptr) {
			SONGINDEX->SaveDanCache(
			  ChartKey, ratePermille, odCenti, unsupported);
		}
		return std::nullopt;
	}
	const double finalOd =
	  MultiKeyCalc::NormalizeOd(static_cast<double>(m_fOsuOD));
	const int finalOdCenti = static_cast<int>(std::llround(finalOd * 100.0));
	est = MultiKeyCalc::EstimateDan(keyCount, notes, effRate, finalOd);
	if (!est.valid) {
		if (est.status == MultiKeyCalc::CalcStatus::Unsupported &&
			!ChartKey.empty() && SONGINDEX != nullptr) {
			SONGINDEX->SaveDanCache(ChartKey, ratePermille, finalOdCenti, est);
		}
		return std::nullopt;
	}
	if (!ChartKey.empty() && SONGINDEX != nullptr) {
		SONGINDEX->SaveDanCache(ChartKey, ratePermille, finalOdCenti, est);
	}
	return est;
}

auto
Steps::GetDanEstimateForMods(float rate, const std::string& modStr)
  -> std::optional<MultiKeyCalc::DanEstimate>
{
	PlayerOptions po;
	std::string modKey;
	const uint32_t modMask = ClassifyModMask(modStr, &po, modKey);
	if (modMask == kModMaskNone) {
		return GetDanEstimate(rate);
	}
	const int keyCount = GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;
	if (keyCount != 4 && keyCount != 6 && keyCount != 7 && keyCount != 10) {
		return std::nullopt;
	}
	const double effRate = (std::isfinite(rate) && rate > 0.0f)
							 ? std::clamp(static_cast<double>(rate), 0.05, 10.0)
							 : 1.0;
	EnsureOsuODFromFile();
	const double normOd =
	  MultiKeyCalc::NormalizeOd(static_cast<double>(m_fOsuOD));
	const int ratePermille = static_cast<int>(std::llround(effRate * 1000.0));
	const int odCenti = static_cast<int>(std::llround(normOd * 100.0));
	const ModRatingsCacheKey cacheKey{ ChartKey, modKey };
	const std::pair<int, int> rateOdKey{ ratePermille, odCenti };

	if (!ChartKey.empty()) {
		{
			std::lock_guard<std::mutex> lock(g_modRatingsMutex);
			if (const auto it = g_modRatingsCache.find(cacheKey);
				it != g_modRatingsCache.end()) {
				if (const auto dit = it->second.danByRateOd.find(rateOdKey);
					dit != it->second.danByRateOd.end()) {
					return dit->second;
				}
			}
		}
		if (modMask == kModMaskInverse && SONGINDEX != nullptr) {
			MultiKeyCalc::DanEstimate persisted;
			if (SONGINDEX->LoadDanCacheV2(
				  ChartKey, kModMaskInverse, ratePermille, odCenti, persisted)) {
				std::optional<MultiKeyCalc::DanEstimate> res;
				if (persisted.valid) {
					res = persisted;
				}
				std::lock_guard<std::mutex> lock(g_modRatingsMutex);
				if (g_modRatingsCache.size() >= kMaxModRatingsCacheEntries &&
					g_modRatingsCache.find(cacheKey) ==
					  g_modRatingsCache.end()) {
					g_modRatingsCache.clear();
				}
				g_modRatingsCache[cacheKey].danByRateOd[rateOdKey] = res;
				return res;
			}
		}
	}

	const TimingData* td = GetTimingData();
	if (td == nullptr) {
		return std::nullopt;
	}
	const NoteData nd = GetTransformedNoteDataCopy(po, *td);
	const auto notes = ExtractNotesFromNoteData(nd, td);
	std::optional<MultiKeyCalc::DanEstimate> out;
	bool shouldCache = false;
	if (notes.size() < 2) {
		shouldCache = true;
	} else {
		const auto est =
		  MultiKeyCalc::EstimateDan(keyCount, notes, effRate, normOd);
		if (est.valid) {
			out = est;
			shouldCache = true;
		} else if (est.status == MultiKeyCalc::CalcStatus::Unsupported) {
			shouldCache = true;
		}
	}
	if (shouldCache && !ChartKey.empty()) {
		if (modMask == kModMaskInverse && SONGINDEX != nullptr) {
			MultiKeyCalc::DanEstimate toSave;
			if (out.has_value()) {
				toSave = *out;
			} else {
				toSave.valid = false;
				toSave.status = MultiKeyCalc::CalcStatus::Unsupported;
			}
			SONGINDEX->SaveDanCacheV2(
			  ChartKey, kModMaskInverse, ratePermille, odCenti, toSave);
		}
		std::lock_guard<std::mutex> lock(g_modRatingsMutex);
		if (g_modRatingsCache.size() >= kMaxModRatingsCacheEntries &&
			g_modRatingsCache.find(cacheKey) == g_modRatingsCache.end()) {
			g_modRatingsCache.clear();
		}
		g_modRatingsCache[cacheKey].danByRateOd[rateOdKey] = out;
	}
	return out;
}

auto
Steps::DoATestThing(float ev, Skillset ss, float rate, Calc* calc) -> float
{
	// This is 4k only
	if (m_StepsType != StepsType_dance_single) {
		return 0.F;
	}
	auto& vh =
	  SONGMAN->testChartList[ss].filemapping.at(ChartKey).version_history;

	Decompress();
	const auto& nerv = m_pNoteData->BuildAndGetNerv(GetTimingData());
	const auto& etaner = GetTimingData()->BuildAndGetEtaner(nerv);
	const auto& cereal = m_pNoteData->SerializeNoteData(etaner);

	auto newcalc = MinaSDCalc(cereal, rate, 0.93F, 4, calc);
	auto last_msd = newcalc[ss];
	const auto prev_vers = GetCalcVersion() - 1;
	if (vh.count(prev_vers) != 0U) {
		last_msd = vh.at(prev_vers);
	}
	Locator::getLogger()->info(
	  "{:+.2f} : {:+.2f} : {:+.2f} : ({:+06.2f}%) : {:+.2f} : {}",
	  newcalc[ss],
	  rate,
	  newcalc[ss] - ev,
	  (newcalc[ss] - ev) / ev * 100.F,
	  newcalc[ss] - last_msd,
	  m_pSong->GetMainTitle().c_str());

	vh.emplace(std::pair<int, float>(GetCalcVersion(), newcalc[ss]));
	m_pNoteData->UnsetNerv();
	m_pNoteData->UnsetSerializedNoteData();
	GetTimingData()->UnsetEtaner();
	Compress();
	return newcalc[ss] - ev;
}

void
Steps::GetCalcDebugOutput()
{
	// makes calc display not update with rate changes
	// don't feel like making this fancy and it's fast
	// enough now i guess
	// if (!calcdebugoutput.empty())
	//	return;
	calcdebugoutput.clear();
	// function is responsible for producing debug output

	Decompress();
	const auto& cereal = m_pNoteData->SerializeNoteData2(GetTimingData());
	const unsigned columnCount =
	  GAMEMAN->GetStepsTypeInfo(m_StepsType).iNumTracks;

	MinaSDCalcDebug(cereal,
					GAMESTATE->m_SongOptions.GetSong().m_fMusicRate,
					0.93F,
					columnCount,
					calcdebugoutput,
					debugstrings,
					*SONGMAN->calc);

	m_pNoteData->UnsetNerv();
	m_pNoteData->UnsetSerializedNoteData();
	GetTimingData()->UnsetEtaner();
	Compress();
}

void
Steps::UnloadCalcDebugOutput()
{
	calcdebugoutput.clear();
	calcdebugoutput.shrink_to_fit();
	debugstrings.clear();
	debugstrings.shrink_to_fit();
}

void
FillStringWithBPMs(const int startRow,
				   const int endRow,
				   const std::vector<int>& nerv,
				   const NoteData& nd,
				   TimingData* td,
				   std::string& inOut)
{
	for (auto r = startRow; r < endRow; r++) {
		auto row = nerv[r];
		for (auto t = 0; t < nd.GetNumTracks(); ++t) {
			const auto& tn = nd.GetTapNote(t, row);
			inOut.append(std::to_string(tn.type));
		}
		const auto bpm = td->GetBPMAtRow(row);
		inOut.append(std::to_string(static_cast<int>(bpm + 0.374643F)));
	}
}

auto
Steps::GenerateChartKey(NoteData& nd, TimingData* td) -> std::string
{
	std::string k;
	auto& nerv = nd.GetNonEmptyRowVector();

	FillStringWithBPMs(0, nerv.size(), nerv, nd, td, k);

	return "X" + BinaryToHex(CryptManager::GetSHA1ForString(k));
}

void
Steps::Compress() const
{
	if (!m_sFilename.empty()) {
		/* We have a file on disk; clear all data in memory.
		 * Data on profiles can't be accessed normally (need to mount and
		 * time-out the device), and when we start a game and load edits, we
		 * want to be sure that it'll be available if the user picks it and
		 * pulls the device. Also, Decompress() doesn't know how to load .edits.
		 */
		m_pNoteData->Init();
		m_bNoteDataIsFilled = false;

		m_sNoteDataCompressed = "";
		m_sNoteDataCompressed.shrink_to_fit();
		return;
	}

	// We have no file on disk. Compress the data, if necessary.
	if (m_sNoteDataCompressed.empty()) {
		if (!m_bNoteDataIsFilled) {
			return; /* no data is no data */
		}
		NoteDataUtil::GetSMNoteDataString(*m_pNoteData, m_sNoteDataCompressed);
	}

	m_pNoteData->Init();
	m_bNoteDataIsFilled = false;
}

void
Steps::CopyFrom(Steps* pSource,
				StepsType ntTo) // pSource does not have to be of the
								// same StepsType
{
	m_StepsType = ntTo;
	m_StepsTypeStr = GAMEMAN->GetStepsTypeInfo(ntTo).szName;
	NoteData noteData;
	pSource->GetNoteData(noteData);
	noteData.SetNumTracks(GAMEMAN->GetStepsTypeInfo(ntTo).iNumTracks);
	m_Timing = pSource->m_Timing;
	this->m_pSong = pSource->m_pSong;
	this->m_fOsuOD = pSource->m_fOsuOD;
	this->SetNoteData(noteData);
	this->SetDescription(pSource->GetDescription());
	this->SetDifficulty(pSource->GetDifficulty());
	this->SetMeter(pSource->GetMeter());
	this->CalculateRadarValues();
}

void
Steps::CreateBlank(StepsType ntTo)
{
	m_StepsType = ntTo;
	m_StepsTypeStr = GAMEMAN->GetStepsTypeInfo(ntTo).szName;
	NoteData noteData;
	noteData.SetNumTracks(GAMEMAN->GetStepsTypeInfo(ntTo).iNumTracks);
	this->SetNoteData(noteData);
}

void
Steps::SetDifficultyAndDescription(Difficulty dc,
								   const std::string& sDescription)
{
	m_Difficulty = dc;
	m_sDescription = sDescription;
	if (GetDifficulty() == Difficulty_Edit) {
		MakeValidEditDescription(m_sDescription);
	}
}

void
Steps::SetCredit(const std::string& sCredit)
{
	m_sCredit = sCredit;
}

void
Steps::SetChartStyle(const std::string& sChartStyle)
{
	m_sChartStyle = sChartStyle;
}

auto
Steps::MakeValidEditDescription(std::string& sPreferredDescription) -> bool
{
	if (static_cast<int>(sPreferredDescription.size()) >
		MAX_STEPS_DESCRIPTION_LENGTH) {
		sPreferredDescription =
		  sPreferredDescription.substr(0, MAX_STEPS_DESCRIPTION_LENGTH);
		return true;
	}
	return false;
}

void
Steps::SetMeter(int meter)
{
	m_iMeter = meter;
}

auto
Steps::GetTimingData() const -> const TimingData*
{
	return m_Timing.empty() ? &m_pSong->m_SongTiming : &m_Timing;
}

auto
Steps::HasSignificantTimingChanges() const -> bool
{
	const auto timing = GetTimingData();
	if (timing->HasStops() || timing->HasDelays() || timing->HasWarps() ||
		timing->HasSpeedChanges() || timing->HasScrollChanges()) {
		return true;
	}

	if (timing->HasBpmChanges()) {
		// check to see if these changes are significant.
		if ((GetMaxBPM() - GetMinBPM()) > 3.000F) {
			return true;
		}
	}

	return false;
}

auto
Steps::IsPlayableForCurrentGame() const -> bool
{
	if (FILTERMAN != nullptr && FILTERMAN->KeyModeFilter != StepsType_Invalid &&
		m_StepsType != FILTERMAN->KeyModeFilter) {
		return false;
	}
	std::vector<StepsType> types;
	GAMEMAN->GetStepsTypesForGame(GAMESTATE->m_pCurGame, types);
	return find(types.begin(), types.end(), m_StepsType) != types.end();
}

auto
Steps::GetMusicPath() const -> const std::string
{
	return Song::GetSongAssetPath(m_MusicFile.empty() ? m_pSong->m_sMusicFile
													  : m_MusicFile,
								  m_pSong->GetSongDir());
}

auto
Steps::GetMusicFile() const -> const std::string&
{
	return m_MusicFile;
}

auto
Steps::GetPreviewMusicPath() const -> const std::string
{
	if (m_MusicFile.empty()) {
		return m_pSong->GetPreviewMusicPath();
	}
	return GetMusicPath();
}

void
Steps::SetMusicFile(const std::string& file)
{
	m_MusicFile = file;
}

void
Steps::SetCachedRadarValues(const RadarValues& rv)
{
	m_CachedRadarValues = rv;
	m_bAreCachedRadarValuesJustLoaded = true;
}

auto
Steps::GetNPSVector(const NoteData& nd,
					const std::vector<float>& etaner,
					const std::vector<int>& nerv,
					const float rate) -> std::vector<int>
{
	std::map<int, int> intervals_to_counts{};
	for (auto i = 0; i < static_cast<int>(nerv.size()); i++) {
		const auto curinterval = static_cast<int>(etaner[i] / rate);
		for (auto t = 0; t < nd.GetNumTracks(); ++t) {
			const auto& tn = nd.GetTapNote(t, nerv[i]);
			if (tn.type == TapNoteType_Tap || tn.type == TapNoteType_HoldHead) {
				intervals_to_counts[curinterval]++;
			}
		}
	}

	auto sz = 0;
	if (intervals_to_counts.size() > 0) {
		sz = std::max(static_cast<int>(etaner.back() / rate),
					  intervals_to_counts.rbegin()->first);
	} else {
		sz = static_cast<int>(etaner.back() / rate);
	}
	std::vector<int> doot(sz + 1);
	for (const auto& p : intervals_to_counts) {
		if (p.first < 0) {
			Locator::getLogger()->error(
			  "BAD FILE PRODUCED NEGATIVE ETANER itv {}", p.first);
			continue;
		}
		doot[p.first] = p.second;
	}

	return doot;
}

auto
Steps::GetNPSVectorForType(const NoteData& nd,
						   const std::vector<float>& etaner,
						   const std::vector<int>& nerv,
						   const float rate,
						   const TapNoteType tnt) -> std::vector<int>
{
	std::map<int, int> intervals_to_counts{};
	for (auto i = 0; i < static_cast<int>(nerv.size()); i++) {
		const auto curinterval = static_cast<int>(etaner[i] / rate);
		for (auto t = 0; t < nd.GetNumTracks(); ++t) {
			const auto& tn = nd.GetTapNote(t, nerv[i]);
			if (tn.type == tnt) {
				intervals_to_counts[curinterval]++;
			}
		}
	}

	auto sz = 0;
	if (intervals_to_counts.size() > 0) {
		sz = std::max(static_cast<int>(etaner.back() / rate),
					  intervals_to_counts.rbegin()->first);
	} else {
		sz = static_cast<int>(etaner.back() / rate);
	}
	std::vector<int> doot(sz + 1);
	for (const auto& p : intervals_to_counts) {
		if (p.first < 0) {
			Locator::getLogger()->error(
			  "BAD FILE PRODUCED NEGATIVE ETANER itv {}", p.first);
			continue;
		}
		doot[p.first] = p.second;
	}

	return doot;
}

// YEAH THIS IS LIKE, REALLY INEFFICIENT
auto
Steps::GetNPSPerMeasure(const NoteData& nd,
						const std::vector<float>& etaner,
						const std::vector<int>& nerv,
						const float rate) -> std::vector<float>
{
	std::vector<float> doot;

	auto* td = GetTimingData();
	const auto lastbeat = td->GetBeatFromElapsedTime(lastsecond);
	const auto lastmeasure = std::ceil(lastbeat / 4.F);

	for (auto i = 0; i < lastmeasure; ++i) {
		const auto m_start = td->GetTimeFromBeatFast(i * 4.F);
		const auto m_end =
		  td->GetTimeFromBeatFast(static_cast<float>(i + 1) * 4.F);
		const auto m_time = m_end - m_start;

		auto m_counter = 0;
		for (auto j = 0; j < static_cast<int>(nerv.size()); ++j) {
			if (etaner[j] > m_end) {
				continue;
			}

			if (etaner[j] > m_start) {
				for (auto t = 0; t < nd.GetNumTracks(); ++t) {
					const auto& tn = nd.GetTapNote(t, nerv[j]);
					if (tn.type == TapNoteType_Tap ||
						tn.type == TapNoteType_HoldHead) {
						++m_counter;
					}
				}
			}
		}

		doot.emplace_back(static_cast<float>(m_counter) / m_time);
	}

	return doot;
}

auto
Steps::GetCNPSVector(const NoteData& nd,
					 const std::vector<int>& nerv,
					 const std::vector<float>& etaner,
					 const int chordsize,
					 const float rate) -> std::vector<int>
{
	std::map<int, int> intervals_to_counts{};
	for (auto i = 0; i < static_cast<int>(nerv.size()); i++) {
		const auto curinterval = static_cast<int>(etaner[i] / rate);
		auto notesinchord = 0;
		for (auto t = 0; t < nd.GetNumTracks(); ++t) {
			const auto& tn = nd.GetTapNote(t, nerv[i]);
			if (tn.type == TapNoteType_Tap || tn.type == TapNoteType_HoldHead) {
				++notesinchord;
			}
		}
		if (notesinchord == chordsize) {
			intervals_to_counts[curinterval] += notesinchord;
		}
	}

	auto sz = 0;
	if (intervals_to_counts.size() > 0) {
		sz = std::max(static_cast<int>(etaner.back() / rate),
					  intervals_to_counts.rbegin()->first);
	} else {
		sz = static_cast<int>(etaner.back() / rate);
	}

	std::vector<int> doot(sz + 1);
	for (const auto& p : intervals_to_counts) {
		if (p.first < 0) {
			Locator::getLogger()->error(
			  "BAD FILE PRODUCED NEGATIVE ETANER itv {}", p.first);
			continue;
		}
		doot[p.first] = p.second;
	}

	return doot;
}

// lua start
#include "Etterna/Models/Lua/LuaBinding.h"

namespace {

struct FormattedDanTierLua
{
	std::string symbolKey;
	std::string badgeText;
	bool isGreek = false;
	std::string shortLabel;
	std::string fullLabel;
	std::string tooltipTitle;
};

auto
CapitalizeAsciiWords(const std::string& input) -> std::string
{
	std::string out = input;
	bool newWord = true;
	for (char& ch : out) {
		const auto uch = static_cast<unsigned char>(ch);
		if (std::isspace(uch) != 0) {
			newWord = true;
		} else if (newWord) {
			ch = static_cast<char>(std::toupper(uch));
			newWord = false;
		}
	}
	return out;
}

auto
FormatOrdinal(int n) -> std::string
{
	const int mod100 = n % 100;
	if (mod100 >= 11 && mod100 <= 13) {
		return std::to_string(n) + "th";
	}
	switch (n % 10) {
		case 1:
			return std::to_string(n) + "st";
		case 2:
			return std::to_string(n) + "nd";
		case 3:
			return std::to_string(n) + "rd";
		default:
			return std::to_string(n) + "th";
	}
}

auto
FormatDanTier(int keyCount, bool isLn, const MultiKeyCalc::DanBadge& badge)
  -> FormattedDanTierLua
{
	FormattedDanTierLua out;
	std::string rawSym = make_lower(badge.symbol_key);
	Trim(rawSym);
	const std::string& mod = badge.modifier;
	const std::string lnPrefix = isLn ? "LN " : "";
	std::string boundary;
	if (badge.full_title.find("\xC2\xB7 <") != std::string::npos) {
		boundary = "<";
	} else if (badge.full_title.find("\xC2\xB7 >") != std::string::npos) {
		boundary = ">";
	}

	struct GreekSpec
	{
		const char* key;
		const char* badge;
		const char* title;
	};
	static constexpr GreekSpec kGreeks[] = {
		{ "alpha", "a", "Alpha" },	   { "beta", "b", "Beta" },
		{ "gamma", "g", "Gamma" },	   { "delta", "d", "Delta" },
		{ "epsilon", "e", "Epsilon" }, { "zeta", "z", "Zeta" },
		{ "eta", "h", "Eta" },		   { "theta", "th", "Theta" },
		{ "iota", "i", "Iota" },	   { "kappa", "k", "Kappa" },
	};
	const auto lastSpace = rawSym.rfind(' ');
	const std::string lastWord =
	  (lastSpace == std::string::npos) ? rawSym : rawSym.substr(lastSpace + 1);
	for (const auto& g : kGreeks) {
		if (rawSym == g.key || lastWord == g.key) {
			out.symbolKey = g.key;
			out.badgeText = (boundary + g.badge).substr(0, 3);
			out.isGreek = boundary.empty();
			out.shortLabel = lnPrefix + boundary + std::string(g.title) + mod;
			out.fullLabel = boundary + std::string(g.title) + mod + " Dan";
			out.tooltipTitle = ssprintf("%dK %s \xC2\xB7 %s",
										keyCount,
										isLn ? "LN" : "Regular",
										out.fullLabel.c_str());
			return out;
		}
	}

	const bool lastAllDigits =
	  !lastWord.empty() &&
	  std::all_of(lastWord.begin(), lastWord.end(), [](unsigned char c) {
		  return std::isdigit(c) != 0;
	  });
	if (rawSym.rfind("wild ", 0) == 0 && lastAllDigits) {
		out.symbolKey = rawSym;
		out.badgeText = (boundary + "W" + lastWord).substr(0, 3);
		out.shortLabel = lnPrefix + boundary + "Wild " + lastWord + mod;
		out.fullLabel = boundary + "Wild " + lastWord + mod + " Dan";
	} else if (lastAllDigits) {
		const int num = std::atoi(lastWord.c_str());
		out.symbolKey = lastWord;
		out.badgeText = (boundary + lastWord).substr(0, 3);
		out.shortLabel = lnPrefix + boundary + lastWord + mod;
		out.fullLabel = boundary + FormatOrdinal(num) + " Dan" + mod;
	} else {
		struct NamedBadge
		{
			const char* key;
			const char* badge;
		};
		static constexpr NamedBadge kNamed[] = {
			{ "celestial", "CEL" }, { "infinity", "INF" }, { "zenith", "ZEN" },
			{ "azimuth", "AZI" },	{ "stellium", "STL" }, { "terra", "TER" },
			{ "nihility", "NIH" },	{ "mystery", "MYS" },  { "finish", "FIN" },
			{ "lambda", "LAM" },	{ "mu", "MU" },		   { "nu", "NU" },
			{ "xi", "XI" },			{ "omicron", "OMI" },  { "pi", "PI" },
			{ "rho", "RHO" },		{ "v", "V" },
		};
		out.symbolKey = rawSym;
		std::string baseBadge;
		for (const auto& nb : kNamed) {
			if (rawSym == nb.key) {
				baseBadge = nb.badge;
				break;
			}
		}
		if (baseBadge.empty()) {
			for (char ch : rawSym) {
				const auto uch = static_cast<unsigned char>(ch);
				if (std::isalnum(uch) != 0) {
					baseBadge.push_back(static_cast<char>(std::toupper(uch)));
					if (baseBadge.size() == 3) {
						break;
					}
				}
			}
		}
		out.badgeText = (boundary + baseBadge).substr(0, 3);
		const std::string cap = CapitalizeAsciiWords(rawSym);
		out.shortLabel = lnPrefix + boundary + cap + mod;
		out.fullLabel = boundary + cap + mod + " Dan";
	}
	out.tooltipTitle = ssprintf("%dK %s \xC2\xB7 %s",
								keyCount,
								isLn ? "LN" : "Regular",
								out.fullLabel.c_str());
	return out;
}

void
PushDanTierTable(lua_State* L,
				 int keyCount,
				 bool isLn,
				 const MultiKeyCalc::DanBadge& badge)
{
	const auto fmt = FormatDanTier(keyCount, isLn, badge);
	lua_createtable(L, 0, 9);
	lua_pushnumber(L, badge.raw_level);
	lua_setfield(L, -2, "raw");
	lua_pushstring(L, fmt.symbolKey.c_str());
	lua_setfield(L, -2, "symbolKey");
	lua_pushstring(L, fmt.badgeText.c_str());
	lua_setfield(L, -2, "badgeText");
	lua_pushboolean(L, static_cast<int>(fmt.isGreek));
	lua_setfield(L, -2, "isGreek");
	lua_pushstring(L, badge.modifier.c_str());
	lua_setfield(L, -2, "modifier");
	lua_pushstring(L, fmt.shortLabel.c_str());
	lua_setfield(L, -2, "shortLabel");
	lua_pushstring(L, fmt.fullLabel.c_str());
	lua_setfield(L, -2, "fullLabel");
	lua_pushstring(L, fmt.tooltipTitle.c_str());
	lua_setfield(L, -2, "tooltipTitle");
	lua_pushnumber(
	  L, isLn ? 95.0 : (badge.clear_floor > 0.0 ? badge.clear_floor : 96.0));
	lua_setfield(L, -2, "clearFloor");
}

} // namespace

/** @brief Allow Lua to have access to the Steps. */
class LunaSteps : public Luna<Steps>
{
  public:
	DEFINE_METHOD(GetStepsType, m_StepsType)
	DEFINE_METHOD(GetDifficulty, GetDifficulty())
	DEFINE_METHOD(GetDescription, GetDescription())
	DEFINE_METHOD(GetChartStyle, GetChartStyle())
	DEFINE_METHOD(GetAuthorCredit, GetCredit())
	DEFINE_METHOD(GetMeter, GetMeter())
	DEFINE_METHOD(GetFilename, GetFilename())
	DEFINE_METHOD(HasGoal, HasGoal())
	DEFINE_METHOD(IsPermaMirror, IsPermaMirror())
	DEFINE_METHOD(IsFavorited, IsFavorited())

	static auto HasSignificantTimingChanges(T* p, lua_State* L) -> int
	{
		lua_pushboolean(L, static_cast<int>(p->HasSignificantTimingChanges()));
		return 1;
	}
	static auto GetRadarValues(T* p, lua_State* L) -> int
	{
		auto& rv = const_cast<RadarValues&>(p->GetRadarValues());
		rv.PushSelf(L);
		return 1;
	}

	// Convenience reorder so lua can use a simple loop
	static auto GetRelevantRadars(T* p, lua_State* L) -> int
	{
		std::vector<int> relevants;
		const auto& rv = p->GetRadarValues();
		relevants.emplace_back(rv[0]); // notes
		relevants.emplace_back(rv[2]); // jumps
		relevants.emplace_back(rv[5]); // hands
		relevants.emplace_back(rv[3]); // holds
		relevants.emplace_back(rv[4]); // mines
		relevants.emplace_back(rv[6]); // rolls
		relevants.emplace_back(rv[7]); // lifts
		relevants.emplace_back(rv[8]); // fakes

		LuaHelpers::CreateTableFromArray(relevants, L);
		return 1;
	}
	static auto GetTimingData(T* p, lua_State* L) -> int
	{
		p->GetTimingData()->PushSelf(L);
		return 1;
	}
	static auto GetHash(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetHash());
		return 1;
	}
	static auto GetChartName(T* p, lua_State* L) -> int
	{
		lua_pushstring(L, p->GetChartName().c_str());
		return 1;
	}
	static auto GetDisplayBpms(T* p, lua_State* L) -> int
	{
		DisplayBpms temp;
		bool bIgnore = false;
		if (!lua_isnoneornil(L, 1)) {
			bIgnore = BArg(1);
		}
		p->GetDisplayBpms(temp, bIgnore);
		const auto fMin = temp.GetMin();
		const auto fMax = temp.GetMax();
		std::vector<float> fBPMs;
		fBPMs.push_back(fMin);
		fBPMs.push_back(fMax);
		LuaHelpers::CreateTableFromArray(fBPMs, L);
		return 1;
	}
	static auto IsDisplayBpmSecret(T* p, lua_State* L) -> int
	{
		DisplayBpms temp;
		p->GetDisplayBpms(temp);
		lua_pushboolean(L, static_cast<int>(temp.IsSecret()));
		return 1;
	}
	static auto IsDisplayBpmConstant(T* p, lua_State* L) -> int
	{
		DisplayBpms temp;
		p->GetDisplayBpms(temp);
		lua_pushboolean(L, static_cast<int>(temp.BpmIsConstant()));
		return 1;
	}
	static auto IsDisplayBpmRandom(T* p, lua_State* L) -> int
	{
		lua_pushboolean(
		  L, static_cast<int>(p->GetDisplayBPM() == DISPLAY_BPM_RANDOM));
		return 1;
	}

	static auto GetDisplayBPMType(T* p, lua_State* L) -> int
	{
		LuaHelpers::Push(L, p->GetDisplayBPM());
		return 1;
	}

	static auto GetChartKey(T* p, lua_State* L) -> int
	{
		lua_pushstring(L, p->GetChartKey().c_str());
		return 1;
	}

	static auto GetMSD(T* p, lua_State* L) -> int
	{
		// Scripts pass a 1-based skillset (1 = Overall). A missing or
		// out-of-range argument answers 0 instead of raising a Lua error that
		// would abort the calling screen, and the range is checked before the
		// value becomes a Skillset.
		if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
			lua_pushnumber(L, 0.0);
			return 1;
		}
		const auto rate = static_cast<float>(lua_tonumber(L, 1));
		const auto skillset = lua_tonumber(L, 2);
		if (!(skillset >= 1.0 &&
			  skillset < static_cast<double>(NUM_Skillset) + 1.0)) {
			lua_pushnumber(L, 0.0);
			return 1;
		}
		const auto index =
		  static_cast<Skillset>(static_cast<int>(skillset) - 1);
		lua_pushnumber(L, p->GetMSD(rate, index));
		return 1;
	}

	static auto HasModRatingsReady(T* p, lua_State* L) -> int
	{
		std::string modStr;
		if (lua_type(L, 1) == LUA_TSTRING) {
			const char* raw = lua_tostring(L, 1);
			if (raw != nullptr) {
				modStr = raw;
			}
		}
		lua_pushboolean(L, static_cast<int>(p->HasModRatingsReady(modStr)));
		return 1;
	}

	static auto GetMSDForMods(T* p, lua_State* L) -> int
	{
		if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
			lua_pushnumber(L, 0.0);
			return 1;
		}
		const auto rate = static_cast<float>(lua_tonumber(L, 1));
		const auto skillset = lua_tonumber(L, 2);
		if (!(skillset >= 1.0 &&
			  skillset < static_cast<double>(NUM_Skillset) + 1.0)) {
			lua_pushnumber(L, 0.0);
			return 1;
		}
		const auto index =
		  static_cast<Skillset>(static_cast<int>(skillset) - 1);
		std::string modStr;
		if (lua_type(L, 3) == LUA_TSTRING) {
			const char* raw = lua_tostring(L, 3);
			if (raw != nullptr) {
				modStr = raw;
			}
		}
		const bool allowSync =
		  lua_isnoneornil(L, 4) ? true : (lua_toboolean(L, 4) != 0);
		lua_pushnumber(L, p->GetMSDForMods(rate, index, modStr, allowSync));
		return 1;
	}

	static auto GetSSRs(T* p, lua_State* L) -> int
	{
		// NaN passes std::clamp and the calculator's upper goal cap unchanged,
		// so a rate or goal that is not finite takes a defined value. The goal
		// default is the one the standard per-rate ratings use and lies below
		// the cap.
		constexpr auto kDefaultGoal = 0.93F;
		auto rate = FArg(1);
		if (!std::isfinite(rate)) {
			rate = 1.F;
		}
		rate = std::clamp(rate, MIN_MUSIC_RATE, MAX_MUSIC_RATE);
		auto goal = FArg(2);
		if (!std::isfinite(goal)) {
			goal = kDefaultGoal;
		}
		if (p->IsMultiKeyRatedStepsType()) {
			p->EnsureOsuODFromFile();
			const auto ssrs = p->ComputeMultiKeySSRs(rate, goal);
			LuaHelpers::CreateTableFromArray(ssrs, L);
			return 1;
		}
		auto nd = p->GetNoteData();
		const auto loot = nd.BuildAndGetNerv(p->GetTimingData());
		const auto& etaner = p->GetTimingData()->BuildAndGetEtaner(loot);
		const auto& ni = nd.SerializeNoteData(etaner);
		if (ni.empty()) {
			return 0;
		}
		std::vector<float> d;

		const unsigned columnCount =
		  GAMEMAN->GetStepsTypeInfo(p->m_StepsType).iNumTracks;
		d = MinaSDCalc(ni, rate, goal, columnCount, SONGMAN->calc.get());

		const auto ssrs = d;
		LuaHelpers::CreateTableFromArray(ssrs, L);
		return 1;
	}
	static void PushPrismAxesTable(lua_State* L,
								   const MultiKeyCalc::RateRatings& ratings)
	{
		struct AxisSpec
		{
			const char* key;
			const char* label;
			bool isLn;
			int idx;
		};
		static constexpr AxisSpec kAxesPrism[] = {
			{ "chordstream", "Chordstream", false, 0 },
			{ "bracket", "Bracket", false, 1 },
			{ "jack", "Jack", false, 2 },
			{ "tech", "Tech", false, 3 },
			{ "delay", "Delay", false, 4 },
			{ "ln", "LN", true, 5 },
			{ "stream", "Stream", false, 6 },
		};
		constexpr int count = static_cast<int>(std::size(kAxesPrism));

		lua_createtable(L, 0, 3);
		lua_pushstring(L, "prism");
		lua_setfield(L, -2, "kind");
		lua_pushnumber(L, ratings.overall);
		lua_setfield(L, -2, "overall");

		lua_createtable(L, count, 0);
		for (int i = 0; i < count; ++i) {
			lua_createtable(L, 0, 4);
			lua_pushstring(L, kAxesPrism[i].key);
			lua_setfield(L, -2, "key");
			lua_pushstring(L, kAxesPrism[i].label);
			lua_setfield(L, -2, "label");
			lua_pushboolean(L, static_cast<int>(kAxesPrism[i].isLn));
			lua_setfield(L, -2, "isLn");
			lua_pushnumber(L, ratings.axes[kAxesPrism[i].idx]);
			lua_setfield(L, -2, "value");
			lua_rawseti(L, -2, i + 1);
		}
		lua_setfield(L, -2, "axes");
	}
	static auto GetMultiKeyAxes(T* p, lua_State* L) -> int
	{
		if (!p->IsMultiKeyRatedStepsType() ||
			(!p->HasMultiKeyCache() && !p->ComputeMultiKeyCache())) {
			lua_pushnil(L);
			return 1;
		}
		const float rate = lua_isnoneornil(L, 1) ? 1.0f : FArg(1);
		PushPrismAxesTable(L, p->InterpolateMultiKeyRatings(rate));
		return 1;
	}
	static auto GetMultiKeyAxesForMods(T* p, lua_State* L) -> int
	{
		if (!p->IsMultiKeyRatedStepsType()) {
			lua_pushnil(L);
			return 1;
		}
		const float rate = lua_isnoneornil(L, 1) ? 1.0f : FArg(1);
		std::string modStr;
		if (lua_type(L, 2) == LUA_TSTRING) {
			const char* raw = lua_tostring(L, 2);
			if (raw != nullptr) {
				modStr = raw;
			}
		}
		const bool allowSync =
		  lua_isnoneornil(L, 3) ? true : (lua_toboolean(L, 3) != 0);
		const auto ratings = p->GetMultiKeyAxesForMods(rate, modStr, allowSync);
		if (!ratings.has_value()) {
			lua_pushnil(L);
			return 1;
		}
		PushPrismAxesTable(L, *ratings);
		return 1;
	}
	static auto GetDanEstimate(T* p, lua_State* L) -> int
	{
		const float rate = lua_isnoneornil(L, 1) ? 1.0f : FArg(1);
		const auto est = p->GetDanEstimate(rate);
		if (!est.has_value() || !est->valid) {
			lua_pushnil(L);
			return 1;
		}
		const int keyCount =
		  GAMEMAN->GetStepsTypeInfo(p->m_StepsType).iNumTracks;
		const double normOd =
		  MultiKeyCalc::NormalizeOd(static_cast<double>(p->GetOsuOD()));

		lua_createtable(L, 0, 7);
		lua_pushinteger(L, keyCount);
		lua_setfield(L, -2, "keyCount");
		lua_pushstring(L, est->category.c_str());
		lua_setfield(L, -2, "category");
		lua_pushnumber(L, est->ln_ratio);
		lua_setfield(L, -2, "lnRatio");
		lua_pushnumber(L, normOd);
		lua_setfield(L, -2, "od");
		lua_pushboolean(L, static_cast<int>(est->show_ln));
		lua_setfield(L, -2, "showLn");
		if (est->regular_dan.has_value) {
			PushDanTierTable(L, keyCount, false, est->regular_dan);
			lua_setfield(L, -2, "regular");
		}
		if (est->ln_dan.has_value() && est->ln_dan->has_value) {
			PushDanTierTable(L, keyCount, true, *est->ln_dan);
			lua_setfield(L, -2, "ln");
		}
		return 1;
	}
	static auto GetDanEstimateForMods(T* p, lua_State* L) -> int
	{
		const float rate = lua_isnumber(L, 1)
							 ? static_cast<float>(lua_tonumber(L, 1))
							 : 1.0f;
		std::optional<bool> isLnOverride;
		std::string modStr;
		if (lua_type(L, 2) == LUA_TSTRING && lua_isnoneornil(L, 3)) {
			const char* raw = lua_tostring(L, 2);
			if (raw != nullptr) {
				modStr = raw;
			}
		} else {
			if (lua_isboolean(L, 2)) {
				isLnOverride = (lua_toboolean(L, 2) != 0);
			}
			if (lua_type(L, 3) == LUA_TSTRING) {
				const char* raw = lua_tostring(L, 3);
				if (raw != nullptr) {
					modStr = raw;
				}
			}
		}
		const auto est = p->GetDanEstimateForMods(rate, modStr);
		if (!est.has_value() || !est->valid) {
			lua_pushnil(L);
			return 1;
		}
		const int keyCount =
		  GAMEMAN->GetStepsTypeInfo(p->m_StepsType).iNumTracks;
		const double normOd =
		  MultiKeyCalc::NormalizeOd(static_cast<double>(p->GetOsuOD()));
		bool showLn = est->show_ln;
		if (isLnOverride.has_value()) {
			showLn = *isLnOverride
					   ? (est->ln_dan.has_value() && est->ln_dan->has_value)
					   : false;
		}
		lua_createtable(L, 0, 7);
		lua_pushinteger(L, keyCount);
		lua_setfield(L, -2, "keyCount");
		lua_pushstring(L, est->category.c_str());
		lua_setfield(L, -2, "category");
		lua_pushnumber(L, est->ln_ratio);
		lua_setfield(L, -2, "lnRatio");
		lua_pushnumber(L, normOd);
		lua_setfield(L, -2, "od");
		lua_pushboolean(L, static_cast<int>(showLn));
		lua_setfield(L, -2, "showLn");
		if (est->regular_dan.has_value) {
			PushDanTierTable(L, keyCount, false, est->regular_dan);
			lua_setfield(L, -2, "regular");
		}
		if (est->ln_dan.has_value() && est->ln_dan->has_value) {
			PushDanTierTable(L, keyCount, true, *est->ln_dan);
			lua_setfield(L, -2, "ln");
		}
		return 1;
	}
	static auto GetRelevantSkillsetsByMSDRank(T* p, lua_State* L) -> int
	{
		// A non-numeric argument or a rank outside the list answers "" (not
		// relevant) instead of raising a Lua error or indexing past the end.
		if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
			lua_pushstring(L, "");
			return 1;
		}
		const auto rate = static_cast<float>(lua_tonumber(L, 1));
		const auto rankArg = lua_tonumber(L, 2); // 1-based
		auto sortedskillsets = p->SortSkillsetsAtRate(rate, false);
		if (!(rankArg >= 1.0 &&
			  rankArg < static_cast<double>(sortedskillsets.size()) + 1.0)) {
			lua_pushstring(L, "");
			return 1;
		}
		const auto rank = static_cast<int>(rankArg) - 1; // indexing
		const auto relevance_cutoff = 0.9F;
		const auto rval = sortedskillsets[rank].second;
		const auto highval = sortedskillsets[0].second;
		if (rank == 0) {
			lua_pushstring(L,
						   SkillsetToString(sortedskillsets[0].first).c_str());
		} else if (rval > highval * relevance_cutoff) {
			lua_pushstring(
			  L, SkillsetToString(sortedskillsets[rank].first).c_str());
		} else {
			lua_pushstring(L, "");
		}
		return 1;
	}
	static auto GetNonEmptyNoteData(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		auto nd = p->GetNoteData();
		auto loot = nd.BuildAndGetNerv(p->GetTimingData());

		// row (we need timestamps technically)
		LuaHelpers::CreateTableFromArray(loot, L);
		lua_rawseti(L, -2, 1);

		// output:
		// { [column] = { [rownum] = tap, ... }, [column2] = { ... }, ... }
		// in other words, t[col][row] = tap type
		for (auto i = 0; i < nd.GetNumTracks(); ++i) {
			std::vector<int> doot;
			for (auto& r : loot) {
				const auto& tn = nd.GetTapNote(i, r);
				if (tn.type == TapNoteType_Empty) {
					doot.push_back(0);
				} else if (tn.type == TapNoteType_Tap) {
					doot.push_back(1);
				} else if (tn.type == TapNoteType_HoldHead) {
					doot.push_back(2);
				} else if (tn.type == TapNoteType_Mine) {
					doot.push_back(4);
				} else if (tn.type == TapNoteType_Fake) {
					doot.push_back(5);
				} else {
					// ????
					// just to make sure the output is square
					doot.push_back(-1);
				}
			}
			LuaHelpers::CreateTableFromArray(doot, L);
			lua_rawseti(L, -2, i + 2);
		}

		nd.UnsetNerv();
		return 1;
	}
	static auto GetETANER(T* p, lua_State* L) -> int
	{
		auto nd = p->GetNoteData();
		auto& nerv = nd.BuildAndGetNerv(p->GetTimingData());
		auto etaner = p->GetTimingData()->BuildAndGetEtaner(nerv);

		lua_newtable(L);

		// nerv and etaner should be the same size
		// if not, just give up but basically
		// it isnt important, no bpm or 1 bpm or no notedata
		if (nerv.size() != etaner.size()) {
			return 1;
		}

		// output: [n] = {row = r, time = t}
		// in other words, array of rows and timestamps
		for (size_t i = 0; i < nerv.size(); i++) {
			lua_createtable(L, 0, 2);

			lua_pushnumber(L, nerv.at(i));
			lua_setfield(L, -2, "row");

			lua_pushnumber(L, etaner.at(i));
			lua_setfield(L, -2, "time");

			lua_rawseti(L, -2, i + 1);
		}

		return 1;
	}
	static auto GetCDGraphVectors(T* p, lua_State* L) -> int
	{
		// The rate divides event times before an integer conversion that sizes
		// a vector, so NaN must not reach it; the clamp keeps it above zero.
		auto rate = FArg(1);
		if (!std::isfinite(rate)) {
			rate = 1.F;
		}
		rate = std::clamp(rate, MIN_MUSIC_RATE, MAX_MUSIC_RATE);
		auto nd = p->GetNoteData();
		if (nd.IsEmpty()) {
			return 0;
		}
		auto nerv = nd.BuildAndGetNerv(p->GetTimingData());
		if (nerv.back() != nd.GetLastRow()) {
			nerv.emplace_back(nd.GetLastRow());
		}
		const auto& etaner = p->GetTimingData()->BuildAndGetEtaner(nerv);

		// old functionality when passing no extra param
		if (lua_isnoneornil(L, 2)) {
			// directly using CreateTableFromArray(p->GetNPSVector(nd, nerv,
			// etaner), L) produced tables full of 0 values for ???? reason
			// -mina
			lua_newtable(L);
			LuaHelpers::CreateTableFromArray(
			  p->GetNPSVector(nd, etaner, nerv, rate), L);
			lua_rawseti(L, -2, 1);

			for (auto i = 1; i < nd.GetNumTracks(); ++i) {
				// sort of confusing: the luatable pos/chordsize are i + 1
				// but we're iterating over tracks which are 0 indexed
				// so jumps are position 2 and 2 notes each when i = 1 -mina
				LuaHelpers::CreateTableFromArray(
				  p->GetCNPSVector(nd, nerv, etaner, i + 1, rate), L);
				lua_rawseti(L, -2, i + 1);
			}
		} else {
			// just an array of the values
			TapNoteType tnt = Enum::Check<TapNoteType>(L, 2);
			auto arr = p->GetNPSVectorForType(nd, etaner, nerv, rate, tnt);
			LuaHelpers::CreateTableFromArray(arr, L);
		}
		nd.UnsetNerv();
		p->GetTimingData()->UnsetEtaner();
		return 1;
	}
	static auto GetNumColumns(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNoteData().GetNumTracks());
		return 1;
	}
	static auto GetCalcDebugJack(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		lua_pushstring(L, "JackHand");
		lua_createtable(L, 0, 2);
		if (p->calcdebugoutput.empty()) {
			for (auto hand = 0; hand < 2; hand++) {
				lua_pushstring(L, hand != 0 ? "Right" : "Left");
				std::vector<float> nothing;
				LuaHelpers::CreateTableFromArray(nothing, L);
				lua_rawset(L, -3);
			}
			return 1;
		}
		for (auto hand = 0; hand < 2; hand++) {
			lua_pushstring(L, hand != 0 ? "Right" : "Left");
			lua_createtable(L, 0, SONGMAN->calc->jack_diff.at(hand).size());
			auto vals = SONGMAN->calc->jack_diff.at(hand);
			auto stam_vals = SONGMAN->calc->jack_stam_stuff.at(hand);
			auto loss_vals = SONGMAN->calc->jack_loss.at(hand);
			for (size_t i = 0; i < vals.size() && i < stam_vals.size() &&
							   i < loss_vals.size();
				 i++) {
				auto v1 = vals[i].first;
				auto v2 = vals[i].second;
				auto v3 = 0.F;
				auto v4 = loss_vals[i];
				// this is required because stam_vals is not guaranteed the same
				// size also due to a calc bug
				if (i < stam_vals.size())
					v3 = stam_vals[i];
				std::vector<float> stuff{ v1, v2, v3, v4 };
				LuaHelpers::CreateTableFromArray(stuff, L);
				lua_rawseti(L, -2, i + 1);
			}
			lua_rawset(L, -3);
		}
		lua_rawset(L, -3);
		return 1;
	}
	static auto GetCalcDebugExt(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		lua_pushstring(L, "DebugValues");
		if (p->calcdebugoutput.empty()) {
			lua_pushnil(L);
			return 1;
		}

		auto ff = [&](std::array<std::array<std::vector<float>, NUM_Skillset>,
								 num_hands>& debugArr) {
			lua_createtable(L, 0, 2);
			for (auto hand = 0; hand < num_hands; hand++) {
				lua_pushstring(L, hand != 0 ? "Right" : "Left");
				lua_createtable(L, 0, NUM_Skillset);
				FOREACH_ENUM(Skillset, ss)
				{
					auto vals = debugArr.at(hand).at(ss);
					LuaHelpers::CreateTableFromArray(vals, L);
					lua_rawseti(L, -2, ss + 1);
				}
				lua_rawset(L, -3);
			}
			lua_rawset(L, -3);
		};

		auto ff2 =
		  [&](std::array<std::array<std::vector<std::pair<float, float>>, 2>,
						 num_hands>& debugArr) {
			  lua_createtable(L, 0, 2);
			  for (auto hand = 0; hand < num_hands; hand++) {
				  lua_pushstring(L, hand != 0 ? "Right" : "Left");
				  lua_createtable(L, 0, 2);
				  for (auto col = 0; col < 2; col++) {
					  lua_pushstring(L, col != 0 ? "Right" : "Left");
					  lua_createtable(L, 0, debugArr.at(hand).at(col).size());
					  int i = 1;
					  for (auto& x : debugArr.at(hand).at(col)) {
						  std::vector<float> stuff{ x.first, x.second };
						  LuaHelpers::CreateTableFromArray(stuff, L);
						  lua_rawseti(L, -2, i++);
					  }
					  lua_rawset(L, -3);
				  }
				  lua_rawset(L, -3);
			  }
			  lua_rawset(L, -3);
		  };

		auto ff3 = [&](std::array<std::vector<std::array<float, 4>>, num_hands>&
						 debugArr) {
			lua_createtable(L, 0, 2);
			for (auto hand = 0; hand < num_hands; hand++) {
				lua_pushstring(L, hand != 0 ? "Right" : "Left");
				lua_createtable(L, 0, 2);
				int i = 1;
				for (auto& x : debugArr.at(hand)) {
					std::vector<float> stuff{ x[0], x[1], x[2], x[3] };
					LuaHelpers::CreateTableFromArray(stuff, L);
					lua_rawseti(L, -2, i++);
				}
				lua_rawset(L, -3);
			}
			lua_rawset(L, -3);
		};

		// debugMSD, debugPtLoss, debugTotalPatternMod
		lua_createtable(L, 0, 4);
		lua_pushstring(L, "DebugMSD");
		ff(SONGMAN->calc->debugMSD);
		lua_pushstring(L, "DebugPtLoss");
		ff(SONGMAN->calc->debugPtLoss);
		lua_pushstring(L, "DebugTotalPatternMod");
		ff(SONGMAN->calc->debugTotalPatternMod);

		// debugMovingWindowCV
		lua_pushstring(L, "DebugMovingWindowCV");
		ff2(SONGMAN->calc->debugMovingWindowCV);

		// debugTechVals
		lua_pushstring(L, "DebugTechVals");
		ff3(SONGMAN->calc->debugTechVals);

		return 1;
	}
	static auto GetCalcDebugOutput(T* p, lua_State* L) -> int
	{
		p->GetCalcDebugOutput();
		lua_newtable(L);
		lua_pushstring(L, "CalcPatternMod");
		lua_createtable(L, 0, NUM_CalcPatternMod);
		for (auto i = 0; i < NUM_CalcPatternMod; ++i) {
			lua_pushstring(
			  L,
			  CalcPatternModToString(static_cast<CalcPatternMod>(i)).c_str());
			lua_createtable(L, 0, 2);
			for (auto j = 0; j < 2; ++j) {
				std::vector<float> poop;
				if (!p->calcdebugoutput.empty()) { // empty for non 4k
					if (!p->calcdebugoutput[j]
						   .empty()) { // empty for "garbage files"
						poop = p->calcdebugoutput[j][0][i];
					}
				}
				LuaHelpers::CreateTableFromArray(poop, L);
				lua_rawseti(L, -2, j + 1);
			}
			lua_rawset(L, -3);
		}
		lua_rawset(L, -3);

		lua_pushstring(L, "CalcDiffValue");
		lua_createtable(L, 0, NUM_CalcDiffValue);
		for (auto i = 0; i < NUM_CalcDiffValue; ++i) {
			lua_pushstring(
			  L, CalcDiffValueToString(static_cast<CalcDiffValue>(i)).c_str());
			lua_createtable(L, 0, 2);
			for (auto j = 0; j < 2; ++j) {
				std::vector<float> poop;
				if (!p->calcdebugoutput.empty()) { // empty for non 4k
					if (!p->calcdebugoutput[j]
						   .empty()) { // empty for "garbage files"
						poop = p->calcdebugoutput[j][1][i];
					}
				}
				LuaHelpers::CreateTableFromArray(poop, L);
				lua_rawseti(L, -2, j + 1);
			}
			lua_rawset(L, -3);
		}
		lua_rawset(L, -3);

		lua_pushstring(L, "CalcDebugMisc");
		lua_createtable(L, 0, NUM_CalcDebugMisc);
		for (auto i = 0; i < NUM_CalcDebugMisc; ++i) {
			lua_pushstring(
			  L, CalcDebugMiscToString(static_cast<CalcDebugMisc>(i)).c_str());
			lua_createtable(L, 0, 2);
			for (auto j = 0; j < 2; ++j) {
				std::vector<float> poop;
				if (!p->calcdebugoutput.empty()) { // empty for non 4k
					if (!p->calcdebugoutput[j]
						   .empty()) { // empty for "garbage files"
						poop = p->calcdebugoutput[j][2][i];
					}
				}
				LuaHelpers::CreateTableFromArray(poop, L);
				lua_rawseti(L, -2, j + 1);
			}
			lua_rawset(L, -3);
		}
		lua_rawset(L, -3);

		lua_pushstring(L, "Grindscaler");
		lua_pushnumber(L, SONGMAN->calc->grindscaler);
		lua_rawset(L, -3);

		return 1;
	}
	static auto GetDebugStrings(T* p, lua_State* L) -> int
	{
		LuaHelpers::CreateTableFromArray(p->Getdebugstrings(), L);
		return 1;
	}
	static auto GetLengthSeconds(T* p, lua_State* L) -> int
	{
		const auto curr_rate =
		  GAMESTATE->m_SongOptions.GetCurrent().m_fMusicRate;
		lua_pushnumber(L, p->GetLengthSeconds(curr_rate));
		return 1;
	}
	static auto GetFirstSecond(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->firstsecond);
		return 1;
	}
	static auto GetLastSecond(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->lastsecond);
		return 1;
	}
	static auto GetNPSPerMeasure(T* p, lua_State* L) -> int
	{
		const auto rate = std::clamp(FArg(1), MIN_MUSIC_RATE, MAX_MUSIC_RATE);

		auto nd = p->GetNoteData();
		if (nd.IsEmpty()) {
			return 0;
		}
		auto nerv = nd.BuildAndGetNerv(p->GetTimingData());
		if (nerv.back() != nd.GetLastRow()) {
			nerv.emplace_back(nd.GetLastRow());
		}
		const auto& etaner = p->GetTimingData()->BuildAndGetEtaner(nerv);

		auto ee = p->GetNPSPerMeasure(nd, etaner, nerv, rate);
		LuaHelpers::CreateTableFromArray(ee, L);
		return 1;
	}
	static auto GetPreviewMusicPath(T* p, lua_State* L) -> int
	{
		auto x = p->GetPreviewMusicPath();
		lua_pushstring(L, x.c_str());
		return 1;
	}
	LunaSteps()
	{
		ADD_METHOD(GetAuthorCredit);
		ADD_METHOD(GetChartStyle);
		ADD_METHOD(GetDescription);
		ADD_METHOD(GetDifficulty);
		ADD_METHOD(GetFilename);
		ADD_METHOD(GetHash);
		ADD_METHOD(GetMeter);
		ADD_METHOD(HasSignificantTimingChanges);
		ADD_METHOD(GetRadarValues);
		ADD_METHOD(GetRelevantRadars);
		ADD_METHOD(GetTimingData);
		ADD_METHOD(GetChartName);
		ADD_METHOD(GetStepsType);
		ADD_METHOD(GetChartKey);
		ADD_METHOD(GetMSD);
		ADD_METHOD(HasModRatingsReady);
		ADD_METHOD(GetMSDForMods);
		ADD_METHOD(GetSSRs);
		ADD_METHOD(GetMultiKeyAxes);
		ADD_METHOD(GetMultiKeyAxesForMods);
		ADD_METHOD(GetDanEstimate);
		ADD_METHOD(GetDanEstimateForMods);
		ADD_METHOD(GetDisplayBpms);
		ADD_METHOD(GetPreviewMusicPath);
		ADD_METHOD(IsDisplayBpmSecret);
		ADD_METHOD(IsDisplayBpmConstant);
		ADD_METHOD(IsDisplayBpmRandom);
		ADD_METHOD(GetDisplayBPMType);
		ADD_METHOD(GetRelevantSkillsetsByMSDRank);
		ADD_METHOD(GetCDGraphVectors);
		ADD_METHOD(GetNumColumns);
		ADD_METHOD(GetNonEmptyNoteData);
		ADD_METHOD(GetETANER);
		ADD_METHOD(GetCalcDebugJack);
		ADD_METHOD(GetCalcDebugExt);
		ADD_METHOD(GetCalcDebugOutput);
		ADD_METHOD(GetDebugStrings);
		ADD_METHOD(GetLengthSeconds);
		ADD_METHOD(GetFirstSecond);
		ADD_METHOD(GetLastSecond);
		ADD_METHOD(GetNPSPerMeasure);
		ADD_METHOD(IsFavorited);
		ADD_METHOD(HasGoal);
		ADD_METHOD(IsPermaMirror);
	}
};

LUA_REGISTER_CLASS(Steps)
// lua end
