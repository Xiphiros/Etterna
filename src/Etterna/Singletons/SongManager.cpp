#include "Etterna/Globals/global.h"
#include "Etterna/Actor/Base/ActorUtil.h"
#include "AnnouncerManager.h"
#include "Etterna/Models/Misc/ImageCache.h"
#include "Etterna/Models/Misc/CommonMetrics.h"
#include "Etterna/Models/Misc/Foreach.h"
#include "GameState.h"
#include "GameSoundManager.h"
#include "Etterna/Models/Misc/LocalizedString.h"
#include "NoteSkinManager.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderDWI.h"
#include "Etterna/Models/NoteWriters/NotesWriterSSC.h"
#include "PrefsManager.h"
#include "Etterna/Models/Misc/Profile.h"
#include "ProfileManager.h"
#include "RageUtil/File/RageFile.h"
#include "RageUtil/File/RageFileManager.h"
#include "Core/Services/Locator.hpp"
#include "Etterna/Screen/Others/ScreenTextEntry.h"
#include "Etterna/Models/Songs/Song.h"
#include "Etterna/Models/Songs/OsuCacheRefresh.h"
#include "Etterna/Models/Songs/SongCacheIndex.h"
#include "Etterna/Models/Songs/SongCacheRepair.h"
#include "SongManager.h"
#include "Etterna/Models/Songs/SongUtil.h"
#include "Etterna/Models/Training/BenchmarkKeySet.h"
#include "Etterna/Models/Training/PrivateChartRoot.h"
#include "Etterna/Globals/SpecialFiles.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/NoteData/NoteDataUtil.h"
#include "Etterna/Singletons/GameManager.h"
#include "Etterna/Singletons/MessageManager.h"
#include "Etterna/Models/Misc/TitleSubstitution.h"
#include "arch/LoadingWindow/LoadingWindow.h"
#include "ScreenManager.h"
#include "NetworkSyncManager.h"
#include "Etterna/MinaCalc/MinaCalc.h"
#include "Etterna/FileTypes/XmlFileUtil.h"
#include "DownloadManager.h"
#include "ScoreManager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <mutex>
#include <numeric>
#include <thread>
#include <unordered_set>
#include <utility>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "Core/Platform/Platform.hpp"
#include "miniz/zip_file.hpp"

using std::map;
using std::string;
using std::vector;

typedef std::string SongDir;
struct Group
{
	std::string name;
	std::vector<SongDir> songs;
	Group(std::string name)
	  : name(std::move(std::move(name)))
	{
	}
};

SongManager* SONGMAN =
  nullptr; // global and accessible from anywhere in our program

const std::string ADDITIONAL_SONGS_DIR = "/AdditionalSongs/";
const std::string EDIT_SUBDIR = "Edits/";

static const ThemeMetric<RageColor> EXTRA_COLOR("SongManager", "ExtraColor");
static const ThemeMetric<int> EXTRA_COLOR_METER("SongManager",
												"ExtraColorMeter");
static const ThemeMetric<bool> USE_PREFERRED_SORT_COLOR(
  "SongManager",
  "UsePreferredSortColor");
static const ThemeMetric<int> EXTRA_STAGE2_DIFFICULTY_MAX(
  "SongManager",
  "ExtraStage2DifficultyMax");

static Preference<std::string> g_sDisabledSongs("DisabledSongs", "");
static Preference<bool> PlaylistsAreSongGroups("PlaylistsAreSongGroups", false);
static Preference<bool> CacheZipsContainAllAssets("CacheZipsContainAllAssets",
												  true);
static Preference<unsigned int> downloadPacksToAdditionalSongs(
  "downloadPacksToAdditionalSongs",
  0);
static const std::string TEMP_ZIP_MOUNT_POINT = "/@temp-zip/";

auto
SONG_GROUP_COLOR_NAME(size_t i) -> std::string
{
	return ssprintf("SongGroupColor%i", static_cast<int>(i) + 1);
}

AutoScreenMessage(SM_BackFromNamePlaylist);

struct SongManager::ModRatingWorkerState
{
	struct Job
	{
		std::string chartkey;
		uint32_t modMask = 0;
		int keyCount = 4;
		float osuOd = -1.0f;
		bool isMultiKey = false;
		NoteData noteData;
		TimingData timingData;
	};
	struct Completed
	{
		std::string chartkey;
		uint32_t modMask = 0;
		std::shared_ptr<const StepsModRatingCache> cache;
	};

	std::mutex stageMutex;
	std::deque<std::pair<std::string, uint32_t>> pendingKeys;
	std::unordered_set<std::string> knownJobKeys;

	std::mutex workerMutex;
	std::condition_variable workerCv;
	std::deque<Job> jobs;
	bool stopRequested = false;
	bool started = false;
	std::thread workerThread;

	mutable std::mutex completedMutex;
	std::vector<Completed> completedQueue;
	std::unordered_map<std::string, std::shared_ptr<const StepsModRatingCache>>
	  readyByKey;
	std::atomic<bool> hasCompleted{ false };

	std::atomic<uint64_t> modRatingsGeneration{ 0 };
	std::atomic<uint64_t> songListGeneration{ 0 };
	std::chrono::steady_clock::time_point lastBroadcast{};
	bool pendingBroadcast = false;
};

namespace {

auto
MakeModJobKey(const std::string& chartkey, uint32_t modMask) -> std::string
{
	return chartkey + "#" + std::to_string(modMask);
}

auto
ExtractSnapshotMultiKeyNotes(const NoteData& nd, const TimingData& td)
  -> std::vector<MultiKeyCalc::NoteEvent>
{
	std::vector<MultiKeyCalc::NoteEvent> notes;
	const int tracks = nd.GetNumTracks();
	for (int t = 0; t < tracks; ++t) {
		for (auto it = nd.begin(t); it != nd.end(t); ++it) {
			const int row = it->first;
			const TapNote& tn = it->second;
			if (tn.type != TapNoteType_Tap && tn.type != TapNoteType_HoldHead) {
				continue;
			}
			if (!td.IsJudgableAtRow(row)) {
				continue;
			}
			const double headMs =
			  static_cast<double>(td.GetTimeFromRowFastNoOffset(row)) * 1000.0;
			if (tn.type == TapNoteType_HoldHead && tn.iDuration > 0) {
				const double tailMs =
				  static_cast<double>(
					td.GetTimeFromRowFastNoOffset(row + tn.iDuration)) *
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

} // namespace

SongManager::SongManager()
  : m_ModRatingWorker(std::make_unique<ModRatingWorkerState>())
{
	// Register with Lua.
	{
		auto L = LUA->Get();
		lua_pushstring(L, "SONGMAN");
		this->PushSelf(L);
		lua_settable(L, LUA_GLOBALSINDEX);
		LUA->Release(L);
	}

	NUM_SONG_GROUP_COLORS.Load("SongManager", "NumSongGroupColors");
	SONG_GROUP_COLOR.Load(
	  "SongManager", SONG_GROUP_COLOR_NAME, NUM_SONG_GROUP_COLORS);

	// calc for debug/session scores
	calc = std::make_unique<Calc>();
	calc->loadparams = PREFSMAN->m_bAlwaysLoadCalcParams;
}

SongManager::~SongManager()
{
	StopModRatingWorker();

	// Unregister with Lua.
	LUA->UnsetGlobal("SONGMAN");

	// Courses depend on Songs and Songs don't depend on Courses.
	// So, delete the Courses first.
	FreeSongs();
}

namespace {

constexpr size_t kModRatingsDbFlushBatchSize = 64;
constexpr size_t kMaxWorkerQueuedJobs = 16;
constexpr size_t kMaxSnapshotsPerPump = 4;

} // namespace

void
SongManager::RunModRatingWorker(ModRatingWorkerState* w)
{
	auto workerCalc = std::make_unique<Calc>();
	std::vector<SongCacheIndex::ModRatingRow> dbBatch;
	dbBatch.reserve(kModRatingsDbFlushBatchSize);

	auto flushDbBatch = [&dbBatch]() {
		if (SONGINDEX == nullptr) {
			dbBatch.clear();
			return;
		}
		if (!dbBatch.empty()) {
			SONGINDEX->SaveModRatingsBatch(dbBatch);
			dbBatch.clear();
		}
		if (SONGINDEX->PendingDanWriteCount() > 0) {
			SONGINDEX->FlushDanCacheBatch();
		}
	};

	for (;;) {
		SongManager::ModRatingWorkerState::Job job;
		{
			std::unique_lock<std::mutex> lk(w->workerMutex);
			if (w->jobs.empty() && !w->stopRequested && !dbBatch.empty()) {
				lk.unlock();
				flushDbBatch();
				lk.lock();
			}
			w->workerCv.wait(
			  lk, [w]() { return w->stopRequested || !w->jobs.empty(); });
			if (w->stopRequested) {
				break;
			}
			job = std::move(w->jobs.front());
			w->jobs.pop_front();
		}

		if (job.modMask == kModMaskInverse) {
			NoteDataUtil::Inverse(job.noteData, job.timingData);
		}
		StepsModRatingCache mrc{};
		mrc.populated = true;
		mrc.isMultiKey = job.isMultiKey;
		bool persistRow = true;
		if (job.isMultiKey) {
			const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
			mrc.calcVer = calcVer;
			mrc.osuOdCenti = static_cast<int32_t>(std::llround(
			  MultiKeyCalc::NormalizeOd(static_cast<double>(job.osuOd)) *
			  100.0));
			const auto notes =
			  ExtractSnapshotMultiKeyNotes(job.noteData, job.timingData);
			if (!notes.empty()) {
				const auto sweep = MultiKeyCalc::SweepMultiKey14Rates(
				  job.keyCount, notes, static_cast<double>(job.osuOd));
				if (sweep.valid) {
					mrc.valid = true;
					mrc.multiKey.valid = true;
					mrc.multiKey.populated = true;
					mrc.multiKey.calcVer = calcVer;
					mrc.multiKey.osuOd = job.osuOd;
					mrc.multiKey.lnRatio = sweep.ln_ratio;
					mrc.multiKey.rates = sweep.rates;
				} else if (sweep.status !=
						   MultiKeyCalc::CalcStatus::Unsupported) {
					mrc.populated = false;
					persistRow = false;
				}
			}
		} else {
			mrc.calcVer = GetCalcVersion();
			mrc.osuOdCenti = 0;
			const auto cereal =
			  job.noteData.SerializeNoteData2(&job.timingData, true, true);
			if (!cereal.empty()) {
				const auto table = MinaSDCalc(cereal,
											  static_cast<unsigned>(job.keyCount),
											  workerCalc.get());
				mrc.valid = !table.empty();
				const size_t rows = std::min(
				  table.size(), static_cast<size_t>(MultiKeyCalc::kRateCount));
				for (size_t r = 0; r < rows; ++r) {
					const size_t cols = std::min(
					  table[r].size(), static_cast<size_t>(NUM_Skillset));
					for (size_t s = 0; s < cols; ++s) {
						mrc.minaRates[r][s] =
						  std::isfinite(table[r][s]) ? table[r][s] : 0.0f;
					}
				}
			}
		}

		if (persistRow) {
			auto shared = std::make_shared<const StepsModRatingCache>(mrc);
			{
				std::lock_guard<std::mutex> clk(w->completedMutex);
				w->readyByKey.insert_or_assign(
				  MakeModJobKey(job.chartkey, job.modMask), shared);
				w->completedQueue.push_back(
				  SongManager::ModRatingWorkerState::Completed{
					job.chartkey, job.modMask, shared });
				w->hasCompleted.store(true, std::memory_order_release);
			}
			dbBatch.push_back(
			  SongCacheIndex::ModRatingRow{ job.chartkey, job.modMask, mrc });
			if (dbBatch.size() >= kModRatingsDbFlushBatchSize) {
				flushDbBatch();
			}
		}
	}
	flushDbBatch();
}

void
SongManager::StopModRatingWorker()
{
	if (m_ModRatingWorker == nullptr) {
		return;
	}
	auto* w = m_ModRatingWorker.get();
	{
		std::lock_guard<std::mutex> lk(w->workerMutex);
		w->stopRequested = true;
		w->jobs.clear();
	}
	w->workerCv.notify_all();
	if (w->workerThread.joinable()) {
		w->workerThread.join();
	}
	{
		std::lock_guard<std::mutex> lk(w->workerMutex);
		w->started = false;
		w->stopRequested = false;
	}
	{
		std::lock_guard<std::mutex> slk(w->stageMutex);
		w->pendingKeys.clear();
		w->knownJobKeys.clear();
	}
	{
		std::lock_guard<std::mutex> clk(w->completedMutex);
		w->completedQueue.clear();
		w->readyByKey.clear();
		w->hasCompleted.store(false, std::memory_order_release);
	}
	w->pendingBroadcast = false;
}

void
SongManager::EnqueueModRatingCompute(const Steps* steps,
									 uint32_t modMask,
									 bool highPriority)
{
	if (m_ModRatingWorker == nullptr || steps == nullptr ||
		modMask != kModMaskInverse) {
		return;
	}
	const std::string& ck = steps->GetChartKey();
	if (ck.empty()) {
		return;
	}
	auto* w = m_ModRatingWorker.get();
	const std::string jobKey = MakeModJobKey(ck, modMask);
	{
		std::lock_guard<std::mutex> clk(w->completedMutex);
		if (const auto it = w->readyByKey.find(jobKey);
			it != w->readyByKey.end()) {
			steps->SetInverseModCache(it->second);
			return;
		}
	}
	std::lock_guard<std::mutex> slk(w->stageMutex);
	if (!w->knownJobKeys.insert(jobKey).second) {
		return;
	}
	if (highPriority) {
		w->pendingKeys.emplace_front(ck, modMask);
	} else {
		w->pendingKeys.emplace_back(ck, modMask);
	}
}

auto
SongManager::TryGetCompletedModRating(const std::string& chartkey,
									  uint32_t modMask) const
  -> std::shared_ptr<const StepsModRatingCache>
{
	if (m_ModRatingWorker == nullptr || chartkey.empty() || modMask == 0u) {
		return nullptr;
	}
	const auto* w = m_ModRatingWorker.get();
	std::lock_guard<std::mutex> clk(w->completedMutex);
	const auto it = w->readyByKey.find(MakeModJobKey(chartkey, modMask));
	return it != w->readyByKey.end() ? it->second : nullptr;
}

void
SongManager::StoreCompletedModRating(
  const std::string& chartkey,
  uint32_t modMask,
  std::shared_ptr<const StepsModRatingCache> cache)
{
	if (m_ModRatingWorker == nullptr || chartkey.empty() || modMask == 0u ||
		cache == nullptr) {
		return;
	}
	auto* w = m_ModRatingWorker.get();
	const std::string jobKey = MakeModJobKey(chartkey, modMask);
	{
		std::lock_guard<std::mutex> clk(w->completedMutex);
		w->readyByKey.insert_or_assign(jobKey, std::move(cache));
	}
	std::lock_guard<std::mutex> slk(w->stageMutex);
	w->knownJobKeys.insert(jobKey);
}

void
SongManager::PumpModRatings()
{
	if (m_ModRatingWorker == nullptr) {
		return;
	}
	auto* w = m_ModRatingWorker.get();

	if (w->hasCompleted.exchange(false, std::memory_order_acq_rel)) {
		std::vector<ModRatingWorkerState::Completed> finished;
		{
			std::lock_guard<std::mutex> clk(w->completedMutex);
			finished.swap(w->completedQueue);
		}
		for (const auto& item : finished) {
			if (const auto it = StepsByKey.find(item.chartkey);
				it != StepsByKey.end() && it->second != nullptr) {
				it->second->SetInverseModCache(item.cache);
			}
			if (const auto pit = m_PrivateStepsByKey.find(item.chartkey);
				pit != m_PrivateStepsByKey.end() && pit->second != nullptr) {
				pit->second->SetInverseModCache(item.cache);
			}
			w->modRatingsGeneration.fetch_add(1, std::memory_order_relaxed);
			w->pendingBroadcast = true;
		}
	}

	// Stage a bounded batch of NoteData/TimingData snapshots on the main thread
	// so the worker thread never dereferences Steps* or Song* pointers.
	size_t queuedJobs = 0;
	{
		std::lock_guard<std::mutex> wlk(w->workerMutex);
		queuedJobs = w->jobs.size();
	}
	bool hasMorePending = false;
	if (queuedJobs < kMaxWorkerQueuedJobs) {
		std::vector<std::pair<std::string, uint32_t>> batchKeys;
		{
			std::lock_guard<std::mutex> slk(w->stageMutex);
			const size_t take = std::min(
			  kMaxSnapshotsPerPump, kMaxWorkerQueuedJobs - queuedJobs);
			while (batchKeys.size() < take && !w->pendingKeys.empty()) {
				batchKeys.push_back(std::move(w->pendingKeys.front()));
				w->pendingKeys.pop_front();
			}
			hasMorePending = !w->pendingKeys.empty();
		}
		std::vector<ModRatingWorkerState::Job> newJobs;
		newJobs.reserve(batchKeys.size());
		for (const auto& [ck, modMask] : batchKeys) {
			Steps* steps = GetStepsByChartkey(ck);
			if (steps == nullptr) {
				steps = GetPrivateStepsByChartkey(ck);
			}
			if (steps == nullptr || steps->GetInverseModCache() != nullptr) {
				continue;
			}
			steps->EnsureOsuODFromFile();
			const TimingData* td = steps->GetTimingData();
			if (td == nullptr) {
				continue;
			}
			ModRatingWorkerState::Job job;
			job.chartkey = ck;
			job.modMask = modMask;
			job.keyCount =
			  GAMEMAN->GetStepsTypeInfo(steps->m_StepsType).iNumTracks;
			job.osuOd = steps->GetOsuOD();
			job.isMultiKey = steps->IsMultiKeyRatedStepsType();
			job.timingData = *td;
			steps->CopyNoteDataSnapshot(job.noteData);
			newJobs.push_back(std::move(job));
		}
		if (!newJobs.empty()) {
			std::lock_guard<std::mutex> wlk(w->workerMutex);
			for (auto& j : newJobs) {
				w->jobs.push_back(std::move(j));
			}
			queuedJobs = w->jobs.size();
			if (!w->started && !w->stopRequested) {
				w->started = true;
				w->workerThread = std::thread(RunModRatingWorker, w);
			}
			w->workerCv.notify_one();
		}
	} else {
		std::lock_guard<std::mutex> slk(w->stageMutex);
		hasMorePending = !w->pendingKeys.empty();
	}

	if (w->pendingBroadcast && MESSAGEMAN != nullptr) {
		const auto now = std::chrono::steady_clock::now();
		const bool idle = !hasMorePending && queuedJobs == 0;
		const bool throttleElapsed =
		  w->lastBroadcast == std::chrono::steady_clock::time_point{} ||
		  (now - w->lastBroadcast) >= std::chrono::milliseconds(150);
		if (idle || throttleElapsed) {
			w->pendingBroadcast = false;
			w->lastBroadcast = now;
			MESSAGEMAN->Broadcast("ModRatingsUpdated");
		}
	}
}

auto
SongManager::GetModRatingsGeneration() const -> uint64_t
{
	return m_ModRatingWorker != nullptr
			 ? m_ModRatingWorker->modRatingsGeneration.load(
				 std::memory_order_relaxed)
			 : 0u;
}

auto
SongManager::GetSongListGeneration() const -> uint64_t
{
	return m_ModRatingWorker != nullptr
			 ? m_ModRatingWorker->songListGeneration.load(
				 std::memory_order_relaxed)
			 : 0u;
}

void
SongManager::InitAll(LoadingWindow* ld)
{
	std::vector<std::string> never_cache;
	split(PREFSMAN->m_NeverCacheList, ",", never_cache);
	for (auto& group : never_cache) {
		m_GroupsToNeverCache.insert(group);
	}
	InitSongsFromDisk(ld);
	LoadCalcTestNode();
}

bool
SongManager::InstallSmzip(const std::string& sZipFile)
{
	miniz_cpp::zip_file fi;
	try {
		fi.load(sZipFile);
	} catch (std::exception& e) {
		Locator::getLogger()->error("Exception when trying to extract {} - Zip "
									"may not exist or is bad : {}",
									sZipFile,
									e.what());
		return false;
	}
	// no ext
	auto zipfilename =
	  sZipFile.substr(sZipFile.find_last_of('/') + 1, sZipFile.length() - 4);
	// path being extracted
	std::string doot;

	auto isUnsafePackName = [](const std::string& name) {
		return name.empty() || name == "." || name == ".." ||
			   name.find('/') != std::string::npos ||
			   name.find('\\') != std::string::npos ||
			   name.find(':') != std::string::npos ||
			   name.find('\0') != std::string::npos;
	};

	auto names = fi.namelist();
	std::set<std::string> folders{};
	for (auto& name : names) {
		if (name.find_first_of('/') == std::string::npos) {
			// this is probably a random file in the root
			continue;
		}
		auto realname = name.substr(0, name.find_first_of('/'));
		if (isUnsafePackName(realname)) {
			Locator::getLogger()->warn(
			  "Skipping unsafe root folder '{}' in zip {}", realname, sZipFile);
			continue;
		}
		folders.emplace(realname);
	}
	if (folders.size() > 0) {
		auto foundCandidate = false;
		if (folders.size() == 1) {
			doot = *folders.begin();
			foundCandidate = true;
		} else {
			for (auto& fn : folders) {
				if (make_lower(zipfilename) == make_lower(fn)) {
					doot = fn;
					foundCandidate = true;
					break;
				}
			}
			if (!foundCandidate) {
				doot = *folders.begin();
			}
		}
		if (!foundCandidate) {
			Locator::getLogger()->error(
			  "Couldn't find good enough folder to "
			  "extract in {}. Picked a random one ({})",
			  sZipFile,
			  doot);
		}
	} else {
		Locator::getLogger()->error("Found no folders in zip {}...", sZipFile);
		return false;
	}

	if (isUnsafePackName(doot)) {
		Locator::getLogger()->warn(
		  "Rejected unsafe pack folder '{}' in zip {}", doot, sZipFile);
		return false;
	}

	std::string extractTo =
	  downloadPacksToAdditionalSongs ? "/AdditionalSongs/" : "/Songs/";
	const std::string destRoot =
	  FILEMAN->ResolveSongFolder(extractTo, downloadPacksToAdditionalSongs);
	if (destRoot.empty()) {
		Locator::getLogger()->error(
		  "Failed to resolve destination song folder for {}", sZipFile);
		return false;
	}
	const auto destRootNorm =
	  ghc::filesystem::path(destRoot).lexically_normal();

	auto isUnsafeMemberPath = [&destRoot,
							   &destRootNorm](const std::string& entry) {
		if (entry.empty() || entry.front() == '/' ||
			entry.find('\\') != std::string::npos ||
			entry.find(':') != std::string::npos ||
			entry.find('\0') != std::string::npos) {
			return true;
		}
		for (size_t pos = 0; pos <= entry.size();) {
			const auto slash = entry.find('/', pos);
			const auto seg = slash == std::string::npos
							   ? entry.substr(pos)
							   : entry.substr(pos, slash - pos);
			if (seg == "." || seg == "..") {
				return true;
			}
			if (slash == std::string::npos) {
				break;
			}
			pos = slash + 1;
		}
		const ghc::filesystem::path entryPath(entry);
		if (entryPath.is_absolute() || entryPath.has_root_path()) {
			return true;
		}
		const auto targetNorm =
		  (ghc::filesystem::path(destRoot) / entryPath).lexically_normal();
		const auto rel = targetNorm.lexically_relative(destRootNorm);
		if (rel.empty() || rel == "." || rel.is_absolute() ||
			rel.has_root_path()) {
			return true;
		}
		const auto firstPart = *rel.begin();
		if (firstPart.empty() || firstPart == "." || firstPart == "..") {
			return true;
		}
		std::error_code ec;
		ghc::filesystem::path cur = destRootNorm;
		for (const auto& part : rel) {
			if (part.empty() || part == ".") {
				continue;
			}
			cur /= part;
			if (ghc::filesystem::is_symlink(cur, ec)) {
				return true;
			}
		}
		return false;
	};

	auto filecnt = 0;
	const std::string packPrefix = doot + "/";
	for (auto& member : names) {
		if (member.starts_with(packPrefix)) {
			if (member.back() == '/') {
				const std::string dirEntry =
				  member == packPrefix ? doot
									   : member.substr(0, member.size() - 1);
				if (isUnsafeMemberPath(dirEntry)) {
					Locator::getLogger()->warn(
					  "Skipping unsafe zip directory '{}' in {}",
					  member,
					  sZipFile);
					continue;
				}
				std::error_code ec;
				ghc::filesystem::create_directories(
				  (ghc::filesystem::path(destRoot) / dirEntry)
					.lexically_normal(),
				  ec);
				continue;
			}
			if (isUnsafeMemberPath(member)) {
				Locator::getLogger()->warn(
				  "Skipping unsafe zip entry '{}' in {}", member, sZipFile);
				continue;
			}
			try {
				fi.extract(member, destRoot);
				filecnt++;
			} catch (std::exception& ex) {
				Locator::getLogger()->error(
				  "Failed to extract file {} : {}", member, ex.what());
			}
		}
	}

	auto msg =
	  fmt::format("Finished extracting {} files for pack {}", filecnt, doot);
	SCREENMAN->SystemMessage(msg);
	return true;
}

static LocalizedString RELOADING("SongManager", "Reloading...");
static LocalizedString UNLOADING_SONGS("SongManager", "Unloading songs...");
static LocalizedString SANITY_CHECKING_GROUPS("SongManager",
											  "Sanity checking groups...");

auto
SongManager::DifferentialReloadInternal() -> int
{
	FILEMAN->FlushDirCache(SpecialFiles::SONGS_DIR);
	FILEMAN->FlushDirCache(ADDITIONAL_SONGS_DIR);
	FILEMAN->FlushDirCache(EDIT_SUBDIR);
	auto newsongs = 0;
	newsongs += DifferentialReloadDir(SpecialFiles::SONGS_DIR);
	newsongs += DifferentialReloadDir(ADDITIONAL_SONGS_DIR);
	LoadEnabledSongsFromPref();
	if (newsongs > 0) {
		BackfillMultiKeyRatings(nullptr);
		SortSongs();
		SyncProfileAfterSongChange(true);
	}
	OfferPrivateChartsToPublicKeys();
	return newsongs;
}

// See InitSongsFromDisk for any comment clarification -mina
auto
SongManager::DifferentialReload() -> int
{
	MESSAGEMAN->Broadcast("DFRStarted");
	const auto newsongs = DifferentialReloadInternal();

	Message msg("DFRFinished");
	msg.SetParam("newsongs", newsongs);
	MESSAGEMAN->Broadcast(msg);
	return newsongs;
}

// See LoadStepManiaSongDir for any comment clarification -mina
auto
SongManager::DifferentialReloadDir(string dir) -> int
{
	if (dir.back() != '/') {
		dir += "/";
	}

	auto newsongs = 0;

	std::vector<std::string> folders;
	FILEMAN->GetDirListing(dir + "*", folders, ONLY_DIR);

	std::vector<Group> groups;
	Group unknownGroup("Unknown Group");
	int songCount;
	int songIndex;

	songCount = 0;
	for (const auto& folder : folders) {
		if (IsSongDir(dir + folder)) {
			songCount++;
			unknownGroup.songs.emplace_back(SongDir(folder));
		} else {
			std::vector<std::string> songdirs;
			FILEMAN->GetDirListing(
			  dir + folder + "/*", songdirs, ONLY_DIR, true);
			Group group(folder);
			for (auto& song : songdirs) {
				group.songs.emplace_back(SongDir(song));
			}

			groups.emplace_back(group);
			songCount += group.songs.size();
		}
	}
	if (!unknownGroup.songs.empty()) {
		groups.emplace_back(unknownGroup);
		songCount += unknownGroup.songs.size();
	}

	if (songCount == 0) {
		return 0;
	}

	songIndex = 0;

	for (auto& group : groups) {
		auto& songDirs = group.songs;
		auto loaded = 0;

		const std::string targetGroupName =
		  (group.name == "Unknown Group") ? "Ungrouped Songs" : group.name;
		for (auto& songDir : songDirs) {
			// skip any dir we've already loaded -mina
			std::string hur = make_lower(songDir + "/");
			if (m_SongsByDir.count(hur) != 0u) {
				continue;
			}

			auto pNewSong = new Song;
			if (!pNewSong->LoadFromSongDir(songDir)) {
				delete pNewSong;
				continue;
			}
			if (group.name == "Unknown Group") {
				pNewSong->m_sGroupName = "Ungrouped Songs";
				pNewSong->UpdateSearchStrings();
			}
			SONGMAN->AddSongToList(pNewSong);
			SONGMAN->AddKeyedPointers(pNewSong);
			m_mapSongGroupIndex[targetGroupName].emplace_back(pNewSong);

			// Update nsman to keep us from getting disconnected
			NSMAN->Update(0.0F);

			Message msg("DFRUpdate");
			msg.SetParam("txt",
						 "Loading:\n" + targetGroupName + "\n" +
						   pNewSong->GetDisplayMainTitle());
			MESSAGEMAN->Broadcast(msg);
			SCREENMAN->Draw(); // not sure if this needs to be handled better
							   // (more safely?) or if its fine-mina

			loaded++;
			songIndex++;
			newsongs++;
		}

		if (loaded == 0) {
			continue;
		}
		Locator::getLogger()->info("Differential load of {} songs from \"{}\"",
								   loaded,
								   (dir + targetGroupName).c_str());

		if (AddGroup(dir, targetGroupName)) {
			IMAGECACHE->CacheImage("Banner",
								   GetSongGroupBannerPath(targetGroupName));
		}
	}
	return newsongs;
}

template<typename T>
using it = typename std::vector<T>::iterator;
template<typename T>
using p = std::pair<it<T>, it<T>>;
template<typename T>
auto
split(std::vector<T>& v, size_t elementsPerThread) -> std::vector<p<T>>
{
	std::vector<p<T>> ranges;
	if (elementsPerThread <= 0 || elementsPerThread >= v.size()) {
		ranges.emplace_back(std::make_pair(v.begin(), v.end()));
		return ranges;
	}

	size_t range_count = (v.size() + 1) / elementsPerThread + 1;
	size_t ePT = v.size() / range_count;
	if (ePT == 0) {
		ranges.emplace_back(std::make_pair(v.begin(), v.end()));
		return ranges;
	}
	size_t i;

	it<T> b = v.begin();

	for (i = 0; i < v.size() - ePT; i += ePT)
		ranges.emplace_back(std::make_pair(b + i, b + i + ePT));

	ranges.emplace_back(std::make_pair(b + i, v.end()));
	return ranges;
}

void
SongManager::FinalizeSong(Song* pNewSong, const std::string& dir)
{
	// never load stray songs from the cache -mina
	if (pNewSong->m_sGroupName == "Songs" ||
		pNewSong->m_sGroupName == "AdditionalSongs") {
		return;
	}
	SONGMAN->AddSongToList(pNewSong);
	SONGMAN->AddKeyedPointers(pNewSong);
	SONGMAN->m_mapSongGroupIndex[pNewSong->m_sGroupName].emplace_back(pNewSong);
	if (SONGMAN->AddGroup(dir.substr(0, dir.find('/', 1) + 1),
						  pNewSong->m_sGroupName)) {
		IMAGECACHE->CacheImage(
		  "Banner", SONGMAN->GetSongGroupBannerPath(pNewSong->m_sGroupName));
	}
}

static auto
AllChartsAreBenchmark(const Song* song) -> bool
{
	if (song->GetAllSteps().empty()) {
		return false;
	}
	for (const auto* steps : song->GetAllSteps()) {
		if (steps == nullptr ||
			!Benchmark::IsBenchmarkChart(steps->GetChartKey())) {
			return false;
		}
	}
	return true;
}

std::mutex songLoadingSONGMANMutex;
void
SongManager::InitSongsFromDisk(LoadingWindow* ld)
{
	Locator::getLogger()->info("Beginning InitSongsFromDisk");
	RageTimer tm;
	// Tell SONGINDEX to not write the cache index file every time a song adds
	// an entry. -Kyz
	SONGINDEX->delay_save_cache = true;
	// Read before any row is loaded: it tells which cached osu! rows were
	// written by an older loader.
	const auto storedOsuLoaderVersion = SONGINDEX->GetOsuLoaderVersion();
	std::atomic<int> refreshedOsuSongs{ 0 };
	std::atomic<int> droppedOsuRows{ 0 };
	std::atomic<int> repairedSongs{ 0 };
	std::atomic<int> droppedRepairRows{ 0 };
	// Chart rows filed under the wrong song are removed before any song row is
	// loaded or written: a new song row takes the next free id, which can be
	// the id a stray chart row still points at, and that song would then show
	// the stray chart. The songs that own or held a stray chart, and every
	// song left without a chart, are read again from their folders. Only the
	// main thread writes the set; the loader threads read it.
	const auto runsChartRowCheck = SONGINDEX->GetChartRowCheckVersion() <
								   SongCacheRepair::checkVersion;
	auto removedChartRows = 0;
	auto chartRowCheckCompleted = false;
	std::unordered_set<std::string> repairDirs;
	if (runsChartRowCheck) {
		const auto misfiled = SONGINDEX->RemoveMisfiledCharts();
		removedChartRows = misfiled.removedCharts;
		chartRowCheckCompleted = misfiled.completed;
		repairDirs.insert(misfiled.songDirs.begin(), misfiled.songDirs.end());
	}
	if (PREFSMAN->m_bFastLoad) {
		SONGINDEX->LoadCache(ld, cache);
	}
	if (ld != nullptr) {
		ld->SetProgress(0);
		ld->SetIndeterminate(false);
		ld->SetTotalWork(cache.size());
		ld->SetText("Loading songs from cache");
	}
	auto onePercent = std::max(static_cast<int>(cache.size() / 100), 1);

	// Why a cached song is read from its folder again, decided in one place
	// for the loader threads and for the ordering below. A song both stale and
	// flagged by the chart row check counts as stale.
	enum class RereadReason
	{
		None,
		OsuLoader,
		ChartRows
	};
	const auto rereadReason =
	  [storedOsuLoaderVersion, &repairDirs](const Song* song) -> RereadReason {
		std::vector<std::string> chartFiles;
		if (storedOsuLoaderVersion < OsuCacheRefresh::loaderVersion) {
			for (const auto* steps : song->GetAllSteps()) {
				if (steps != nullptr) {
					chartFiles.emplace_back(steps->GetFilename());
				}
			}
		}
		if (OsuCacheRefresh::needsRefresh(storedOsuLoaderVersion,
										  OsuCacheRefresh::loaderVersion,
										  song->m_sSongFileName,
										  chartFiles)) {
			return RereadReason::OsuLoader;
		}
		if (repairDirs.count(song->GetSongDir()) != 0) {
			return RereadReason::ChartRows;
		}
		return RereadReason::None;
	};

	// The loader threads take one contiguous range of the list each, and a
	// song that is read again takes far longer than one that is only checked.
	// Spreading those songs over the list gives every thread its share.
	{
		std::vector<bool> readsAgain;
		readsAgain.reserve(cache.size());
		auto readAgainCount = 0;
		for (const auto* entry : cache) {
			const auto again =
			  rereadReason(entry->second) != RereadReason::None;
			readsAgain.push_back(again);
			readAgainCount += again ? 1 : 0;
		}
		if (readAgainCount > 0) {
			const auto order = SongCacheRepair::spreadOrder(readsAgain);
			decltype(cache) spread;
			spread.reserve(cache.size());
			for (const auto index : order) {
				spread.push_back(cache[index]);
			}
			cache = std::move(spread);
		}
	}

	std::function<void(
	  std::pair<
		vectorIt<std::pair<std::pair<std::string, unsigned int>, Song*>*>,
		vectorIt<std::pair<std::pair<std::string, unsigned int>, Song*>*>>,
	  ThreadData*)>
	  callback =
		[rereadReason,
		 &refreshedOsuSongs,
		 &droppedOsuRows,
		 &repairedSongs,
		 &droppedRepairRows](
		  std::pair<
			vectorIt<std::pair<std::pair<std::string, unsigned int>, Song*>*>,
			vectorIt<std::pair<std::pair<std::string, unsigned int>, Song*>*>>
			workload,
		  ThreadData* data) {
			auto pair =
			  static_cast<std::pair<int, LoadingWindow*>*>(data->data);
			auto onePercent = pair->first;
			auto cacheIndex = 0;
			auto lastUpdate = 0;
			// Song::LoadFromSongDir without a calculator would share the
			// song manager's, which one thread at a time may use.
			std::unique_ptr<Calc> refreshCalc;
			for (auto it = workload.first; it != workload.second; it++) {
				auto pair = *it;
				cacheIndex++;
				if (cacheIndex % onePercent == 0) {
					data->_progress += cacheIndex - lastUpdate;
					lastUpdate = cacheIndex;
					data->setUpdated(true);
				}
				auto& pNewSong = pair->second;
				// A copy: the song that owns the name can be replaced below.
				const std::string dir = pNewSong->GetSongDir();
				// A private chart is played and scored under its key without
				// the wheel's checks, so its folder is always compared with
				// the cache row, trusted cache or not.
				const auto verifyHash = !PREFSMAN->m_bBlindlyTrustCache.Get() ||
										SongManager::IsPrivateSongDir(dir);
				const auto reason = rereadReason(pNewSong);
				const auto readsAgain = reason != RereadReason::None;
				const auto folderMissing =
				  !FILEMAN->IsADirectory(dir.substr(0, dir.length() - 1));
				if (folderMissing ||
					(verifyHash &&
					 pair->first.second != GetHashForDirectory(dir))) {
					// The loader and check versions are stored once for the
					// whole cache, so a row that has to be read again and is
					// skipped now would keep its old data on every later
					// start, whenever its folder comes back. Deleting the row
					// makes that song load fresh then.
					const auto dropsStaleRow = folderMissing && readsAgain;
					if (PREFSMAN->m_bShrinkSongCache || dropsStaleRow) {
						SONGINDEX->DeleteSongFromDBByDir(dir);
					}
					if (dropsStaleRow) {
						if (reason == RereadReason::OsuLoader) {
							++droppedOsuRows;
						} else {
							++droppedRepairRows;
						}
					}
					delete pair->second;
					continue;
				}
				// A row written by an older osu! loader holds data the current
				// loader stores differently, and a song the chart row check
				// flagged can lack charts of its own. The folder is read again
				// and its row rewritten with the date the old row held; every
				// other row is kept.
				auto freshlyLoaded = false;
				if (readsAgain) {
					if (!refreshCalc) {
						refreshCalc = std::make_unique<Calc>();
					}
					auto* freshSong = new Song;
					// LoadFromSongDir writes the cache row, so the date has to
					// be in place before the call.
					freshSong->dateAdded = pNewSong->dateAdded;
					if (freshSong->LoadFromSongDir(dir, refreshCalc.get())) {
						delete pNewSong;
						pNewSong = freshSong;
						freshlyLoaded = true;
						if (reason == RereadReason::OsuLoader) {
							++refreshedOsuSongs;
						} else {
							++repairedSongs;
						}
					} else {
						// The cached song stays in the list: a failed read
						// must not remove a song the player had.
						delete freshSong;
					}
				}
				if (!freshlyLoaded) {
					pNewSong->FinalizeLoading();
				}
				{
					std::lock_guard<std::mutex> lock(songLoadingSONGMANMutex);
					if (SongManager::IsPrivateSongDir(dir)) {
						// A folder left by an older catalog holds charts the
						// current catalog does not know; it is not registered.
						if (!AllChartsAreBenchmark(pNewSong) ||
							!SONGMAN->AddPrivateSong(pNewSong)) {
							delete pNewSong;
						}
						continue;
					}
					SONGMAN->FinalizeSong(pNewSong, dir);
				}
			}
		};
	auto onUpdate = [ld](int progress) {
		if (ld != nullptr) {
			ld->SetProgress(progress);
		}
	};
	const int THREADS =
	  PREFSMAN->ThreadsToUse <= 0 ? std::thread::hardware_concurrency()
	  : PREFSMAN->ThreadsToUse <
		  static_cast<int>(std::thread::hardware_concurrency())
		? PREFSMAN->ThreadsToUse
		: static_cast<int>(std::thread::hardware_concurrency());
	Locator::getLogger()->info("InitSongsFromDisk Starting {} Threads",
							   THREADS);
	parallelExecution<std::pair<std::pair<std::string, unsigned int>, Song*>*>(
	  cache,
	  onUpdate,
	  callback,
	  static_cast<void*>(new std::pair<int, LoadingWindow*>(onePercent, ld)));
	Locator::getLogger()->info("InitSongsFromDisk Threads Finished");
	LoadStepManiaSongDir(SpecialFiles::SONGS_DIR, ld);
	LoadStepManiaSongDir(ADDITIONAL_SONGS_DIR, ld);
	LoadEnabledSongsFromPref();
	// Every cached osu! song is now read by the current loader, except one
	// whose folder is missing (its row is deleted) or fails to load (the song
	// read from its cached row stays in the list for this start). The marker
	// advances anyway: it is one value for the whole cache, and holding it
	// back for one unreadable folder would read every osu! song again on every
	// start. It is written inside the start-up transaction that holds the
	// rewritten rows, so a start that ends early leaves the old marker and the
	// old rows together.
	if (storedOsuLoaderVersion < OsuCacheRefresh::loaderVersion) {
		SONGINDEX->SetOsuLoaderVersion(OsuCacheRefresh::loaderVersion);
		Locator::getLogger()->info(
		  "Read {} cached osu! songs again for osu! loader version {} (cache "
		  "held version {}); deleted {} osu! cache rows whose song folder is "
		  "missing",
		  refreshedOsuSongs.load(),
		  OsuCacheRefresh::loaderVersion,
		  storedOsuLoaderVersion,
		  droppedOsuRows.load());
	}
	// The check version is one value for the whole cache as well: a song whose
	// folder is missing loses its row, and one that fails to load keeps the
	// song its cached row gave it for this start. The marker is written inside
	// the start-up transaction that holds the removed rows and the rewritten
	// ones, so a start that ends early leaves the old marker and the old rows
	// together. A check that stopped on an error leaves the marker alone and
	// runs again on the next start.
	if (runsChartRowCheck && chartRowCheckCompleted) {
		SONGINDEX->SetChartRowCheckVersion(SongCacheRepair::checkVersion);
		Locator::getLogger()->info(
		  "Removed {} chart rows filed under the wrong song and read {} songs "
		  "again; deleted {} cache rows whose song folder is missing",
		  removedChartRows,
		  repairedSongs.load(),
		  droppedRepairRows.load());
	}
	SONGINDEX->delay_save_cache = false;
	BackfillMultiKeyRatings(ld);

	Locator::getLogger()->info("InitSongsFromDisk Found {} songs in {} seconds",
							   static_cast<unsigned int>(m_pSongs.size()),
							   tm.GetDeltaTime());
	for (auto& pair : cache) {
		delete pair;
	}

	cache.clear();
}

void
SongManager::BackfillMultiKeyRatings(LoadingWindow* ld)
{
	if (SONGINDEX == nullptr) {
		return;
	}
	RageTimer tm;
	std::unordered_map<std::string, StepsMultiKeyCache> cachedRows;
	SONGINDEX->LoadAllMultiKeyRatings(cachedRows);

	auto sameStoredOd = [](float a, float b) -> bool {
		if (a < 0.0f && b < 0.0f) {
			return true;
		}
		if (a < 0.0f || b < 0.0f) {
			return false;
		}
		return std::llround(static_cast<double>(a) * 100.0) ==
			   std::llround(static_cast<double>(b) * 100.0);
	};
	auto stepsOdMatchesCached = [](float stepsOd, float cachedOd) -> bool {
		if (stepsOd < 0.0f) {
			return true;
		}
		return cachedOd >= 0.0f &&
			   std::llround(static_cast<double>(stepsOd) * 100.0) ==
				 std::llround(static_cast<double>(cachedOd) * 100.0);
	};

	struct MissingGroup
	{
		std::string chartKey;
		std::vector<Steps*> stepsList;
	};
	std::unordered_map<std::string, MissingGroup> missingByWorkKey;
	std::unordered_map<std::string, StepsMultiKeyCache> pendingSaveByKey;
	std::unordered_map<std::string, float> updatedOsuOdByKey;
	size_t attachedCount = 0;

	for (auto* song : m_pSongs) {
		if (song == nullptr) {
			continue;
		}
		for (auto* steps : song->GetAllSteps()) {
			if (steps == nullptr || !steps->IsMultiKeyRatedStepsType()) {
				continue;
			}
			const auto& ck = steps->GetChartKey();
			if (ck.empty()) {
				continue;
			}
			auto it = cachedRows.find(ck);
			if (steps->HasMultiKeyCacheEntry()) {
				const auto& cur = steps->GetMultiKeyCache();
				if (it == cachedRows.end() || it->second.valid != cur.valid ||
					!sameStoredOd(cur.osuOd, it->second.osuOd)) {
					pendingSaveByKey.insert_or_assign(ck, cur);
				}
				continue;
			}
			if (it != cachedRows.end() &&
				stepsOdMatchesCached(steps->GetOsuOD(), it->second.osuOd)) {
				steps->SetMultiKeyCache(it->second);
				if (steps->GetOsuOD() < 0.0f && it->second.osuOd >= 0.0f) {
					steps->SetOsuOD(it->second.osuOd);
				}
				++attachedCount;
			} else {
				// Pre-populate .osu OD on the main thread before grouping and
				// parallel worker dispatch so workers never touch FILEMAN here.
				const float prevOd = steps->GetOsuOD();
				steps->EnsureOsuODFromFile();
				if (prevOd > -1.5f && prevOd < 0.0f &&
					steps->GetOsuOD() != prevOd) {
					updatedOsuOdByKey.insert_or_assign(ck, steps->GetOsuOD());
				}
				const int odBucket =
				  steps->GetOsuOD() >= 0.0f
					? static_cast<int>(std::llround(
						static_cast<double>(steps->GetOsuOD()) * 100.0))
					: -1;
				const std::string workKey = ck + "#" + std::to_string(odBucket);
				auto& grp = missingByWorkKey[workKey];
				if (grp.chartKey.empty()) {
					grp.chartKey = ck;
				}
				grp.stepsList.push_back(steps);
			}
		}
	}

	size_t computedCount = 0;
	if (!missingByWorkKey.empty()) {
		struct BackfillChartItem
		{
			std::string workKey;
			std::string chartKey;
			Steps* primary = nullptr;
			std::vector<Steps*> allSteps;
		};
		std::unordered_map<Song*, std::vector<BackfillChartItem>> bySong;
		for (auto& [wk, grp] : missingByWorkKey) {
			if (grp.stepsList.empty()) {
				continue;
			}
			auto* first = grp.stepsList.front();
			bySong[first->m_pSong].push_back(BackfillChartItem{
			  wk, grp.chartKey, first, std::move(grp.stepsList) });
		}
		std::vector<std::vector<BackfillChartItem>> songBatches;
		songBatches.reserve(bySong.size());
		for (auto& [songPtr, items] : bySong) {
			songBatches.push_back(std::move(items));
		}

		const size_t totalMissing = missingByWorkKey.size();
		if (ld != nullptr) {
			ld->SetProgress(0);
			ld->SetIndeterminate(false);
			ld->SetTotalWork(static_cast<int>(totalMissing));
			ld->SetText("Calculating multi-key ratings");
		}
		const int onePercent =
		  std::max(static_cast<int>(totalMissing / 100), 1);

		struct ComputedRow
		{
			std::string workKey;
			std::string chartKey;
			StepsMultiKeyCache cache;
		};
		std::mutex resultsMutex;
		std::vector<ComputedRow> computedRows;
		computedRows.reserve(totalMissing);

		auto worker =
		  [onePercent, &resultsMutex, &computedRows](
			std::pair<vectorIt<std::vector<BackfillChartItem>>,
					  vectorIt<std::vector<BackfillChartItem>>> workload,
			ThreadData* data) {
			  int done = 0;
			  int lastReported = 0;
			  for (auto it = workload.first; it != workload.second; ++it) {
				  for (auto& item : *it) {
					  item.primary->ComputeMultiKeyCache(false);
					  if (item.primary->HasMultiKeyCacheEntry()) {
						  const auto& cache = item.primary->GetMultiKeyCache();
						  std::lock_guard<std::mutex> lk(resultsMutex);
						  computedRows.push_back(
							ComputedRow{ item.workKey, item.chartKey, cache });
					  }
					  ++done;
					  if (done % onePercent == 0) {
						  data->_progress += done - lastReported;
						  lastReported = done;
						  data->setUpdated(true);
					  }
				  }
			  }
			  if (done > lastReported) {
				  data->_progress += done - lastReported;
				  data->setUpdated(true);
			  }
		  };
		auto onUpdate = [ld](int progress) {
			if (ld != nullptr) {
				ld->SetProgress(progress);
			}
		};
		parallelExecution<std::vector<BackfillChartItem>>(
		  songBatches, onUpdate, worker, nullptr);

		std::unordered_map<std::string, StepsMultiKeyCache> computedMap;
		computedMap.reserve(computedRows.size());
		for (const auto& row : computedRows) {
			computedMap.emplace(row.workKey, row.cache);
			pendingSaveByKey.insert_or_assign(row.chartKey, row.cache);
		}
		computedCount = computedMap.size();

		for (const auto& batch : songBatches) {
			for (const auto& item : batch) {
				auto it = computedMap.find(item.workKey);
				if (it == computedMap.end()) {
					continue;
				}
				for (size_t i = 1; i < item.allSteps.size(); ++i) {
					item.allSteps[i]->SetMultiKeyCache(it->second);
					if (item.allSteps[i]->GetOsuOD() < 0.0f &&
						it->second.osuOd >= 0.0f) {
						item.allSteps[i]->SetOsuOD(it->second.osuOd);
					}
				}
			}
		}
	}

	if (!pendingSaveByKey.empty()) {
		std::vector<std::pair<std::string, StepsMultiKeyCache>> toSave;
		toSave.reserve(pendingSaveByKey.size());
		for (auto& [ck, mk] : pendingSaveByKey) {
			toSave.emplace_back(ck, mk);
		}
		SONGINDEX->SaveMultiKeyRatingsBatch(toSave);
	}

	if (!updatedOsuOdByKey.empty()) {
		std::vector<std::pair<std::string, float>> odBatch;
		odBatch.reserve(updatedOsuOdByKey.size());
		for (const auto& [ck, od] : updatedOsuOdByKey) {
			odBatch.emplace_back(ck, od);
		}
		SONGINDEX->UpdateStepsOsuODBatch(odBatch);
	}

	// Sequentially bulk-load persisted Inverse mod ratings onto Steps so UI
	// queries and wheel filtering hit RAM in O(1) without blocking.
	std::unordered_map<std::string, StepsModRatingCache> cachedModRows;
	SONGINDEX->LoadAllModRatings(kModMaskInverse, cachedModRows);
	size_t attachedModCount = 0;
	if (!cachedModRows.empty()) {
		const int32_t mkCalcVer = MultiKeyCalc::GetCalcVersion();
		const int32_t minaCalcVer = GetCalcVersion();
		std::unordered_map<std::string,
						   std::shared_ptr<const StepsModRatingCache>>
		  sharedByCk;
		sharedByCk.reserve(cachedModRows.size());
		for (auto& [ck, mrc] : cachedModRows) {
			auto sp = std::make_shared<const StepsModRatingCache>(std::move(mrc));
			sharedByCk.emplace(ck, sp);
			StoreCompletedModRating(ck, kModMaskInverse, sp);
		}
		auto attachList = [&](const std::vector<Song*>& songs) {
			for (auto* song : songs) {
				if (song == nullptr) {
					continue;
				}
				for (auto* steps : song->GetAllSteps()) {
					if (steps == nullptr || steps->GetChartKey().empty()) {
						continue;
					}
					const auto it = sharedByCk.find(steps->GetChartKey());
					if (it == sharedByCk.end()) {
						continue;
					}
					const auto& cache = *it->second;
					if (steps->IsMultiKeyRatedStepsType()) {
						if ((cache.valid && !cache.isMultiKey) ||
							cache.calcVer != mkCalcVer) {
							continue;
						}
						const float od = steps->GetOsuOD();
						if (od >= 0.0f &&
							cache.osuOdCenti !=
							  static_cast<int32_t>(
								std::llround(static_cast<double>(od) * 100.0))) {
							continue;
						}
					} else {
						if ((cache.valid && cache.isMultiKey) ||
							cache.calcVer != minaCalcVer) {
							continue;
						}
					}
					steps->SetInverseModCache(it->second);
					++attachedModCount;
				}
			}
		};
		attachList(m_pSongs);
		attachList(m_pPrivateSongs);
	}

	if (attachedCount > 0 || computedCount > 0 || attachedModCount > 0) {
		Locator::getLogger()->info(
		  "BackfillMultiKeyRatings: attached {} cached, computed {} new, "
		  "attached {} mod ratings in {:.2f}s",
		  attachedCount,
		  computedCount,
		  attachedModCount,
		  tm.GetDeltaTime());
	}
}

void
SongManager::CalcTestStuff()
{
	std::vector<float> test_vals[NUM_Skillset];

	// output calc differences for chartkeys and targets and stuff
	for (const auto& p : testChartList) {
		auto ss = p.first;
		Locator::getLogger()->info("\nStarting calc test group {}\n",
								   SkillsetToString(ss).c_str());
		for (const auto& chart : p.second.filemapping) {

			if (StepsByKey.count(chart.first) != 0u) {
				test_vals[ss].emplace_back(
				  StepsByKey[chart.first]->DoATestThing(
					chart.second.ev, ss, chart.second.rate, calc.get()));
			}
		}
	}

	FOREACH_ENUM(Skillset, ss)
	{
		if (!test_vals[ss].empty()) {
			Locator::getLogger()->info(
			  "{:+0.2f} avg delta for test group {}",
			  std::accumulate(begin(test_vals[ss]), end(test_vals[ss]), 0.F) /
				test_vals[ss].size(),
			  SkillsetToString(ss).c_str());
		}
	}

	// bzzzzzzzzzzzz this won't work for what i want unless we also make dummy
	// entries in testlist for stuff and don't set an ev
	// int counter = 0;
	// for (auto& ohno : StepsByKey){
	//	ohno.second->DoATestThing(40.f, Skill_Overall, 1.f);
	//	++counter;
	//	if (counter > 500)
	//		break;
	//}

	SaveCalcTestXmlToDir();
}

void
Chart::FromKey(const string& ck)
{
	auto song = SONGMAN->GetSongByChartkey(ck);
	key = ck;

	// A private song is not on the wheel, so a playlist cannot start it.
	if (song != nullptr && !SONGMAN->IsPrivateSong(song)) {
		auto steps = SONGMAN->GetStepsByChartkey(ck);
		if (steps !=
			nullptr) { // happens when you edit a file for playtesting -mina
			lastpack = song->m_sGroupName;
			lastsong = song->GetDisplayMainTitle();
			lastdiff = steps->GetDifficulty();
			loaded = true;
			songptr = song;
			stepsptr = steps;
			return;
		}
	}
	loaded = false;
	songptr = nullptr;
	stepsptr = nullptr;
}

auto
Chart::CreateNode(bool includerate) const -> XNode*
{
	auto ch = new XNode("Chart");
	ch->AppendAttr("Key", key);
	ch->AppendAttr("Pack", lastpack);
	ch->AppendAttr("Song", lastsong);
	ch->AppendAttr("Steps", DifficultyToString(lastdiff));

	if (includerate) {
		ch->AppendAttr("Rate", ssprintf("%.3f", rate));
	}
	return ch;
}

void
Chart::LoadFromNode(const XNode* node)
{
	ASSERT(node->GetName() == "Chart");

	std::string s;
	node->GetAttrValue("Pack", lastpack);
	node->GetAttrValue("Song", lastsong);
	node->GetAttrValue("Steps", s);
	lastdiff = StringToDifficulty(s);
	node->GetAttrValue("Rate", s);
	rate = StringToFloat(s);
	node->GetAttrValue("Key", s);
	key = s;

	// check if this chart is loaded and overwrite any last-seen values
	// with updated ones
	FromKey(key);
}

void
Playlist::AddChart(const string& ck)
{
	auto rate = GAMESTATE->m_SongOptions.GetCurrent().m_fMusicRate;
	Chart ch;
	ch.FromKey(ck);
	ch.rate = rate;
	chartlist.emplace_back(ch);
}

void
Playlist::DeleteChart(int i)
{
	if (chartlist.empty() || i < 0 || i > static_cast<int>(chartlist.size())) {
		return;
	}

	chartlist.erase(chartlist.begin() + i);
}

void
Playlist::UploadOnline()
{
	Locator::getLogger()->info(
	  "Syncing playlist '{}' (onlineId {}) with online (uploading)...",
	  name,
	  onlineId);
	if (onlineId == 0) {
		DLMAN->AddPlaylist(name);
	} else {
		DLMAN->UpdatePlaylist(name);
	}
}

void
Playlist::DownloadOnline()
{
	Locator::getLogger()->info(
	  "Syncing playlist '{}' (onlineId {}) with online (downloading)...",
	  name,
	  onlineId);
	if (onlineId != 0)
		DLMAN->DownloadPlaylist(name);
	else
		Locator::getLogger()->warn(
		  "The onlineId of playlist '{}' is 0, so it can't be downloaded",
		  name);
}

auto
Playlist::CreateNode() const -> XNode*
{
	auto pl = new XNode("Playlist");
	pl->AppendAttr("Name", name);

	auto cl = new XNode("Chartlist");
	FOREACH_CONST(Chart, chartlist, ch)
	cl->AppendChild(ch->CreateNode(true));

	auto cr = new XNode("CourseRuns");
	FOREACH_CONST(std::vector<string>, courseruns, run)
	{
		auto r = new XNode("Run");
		FOREACH_CONST(string, *run, sk)
		r->AppendChild(*sk);
		cr->AppendChild(r);
	}

	if (!cl->ChildrenEmpty()) {
		pl->AppendChild(cl);
	} else {
		delete cl;
	}
	if (!cr->ChildrenEmpty()) {
		pl->AppendChild(cr);
	} else {
		delete cr;
	}

	return pl;
}

void
Playlist::LoadFromNode(const XNode* node)
{
	ASSERT(node->GetName() == "Playlist");

	node->GetAttrValue("Name", name);
	if (!node->ChildrenEmpty()) {
		auto cl = node->GetChild("Chartlist");
		if (cl != nullptr) {
			FOREACH_CONST_Child(cl, chart)
			{
				Chart ch;
				ch.LoadFromNode(chart);
				chartlist.emplace_back(ch);
			}
		}

		auto cr = node->GetChild("CourseRuns");
		if (cr != nullptr) {
			FOREACH_CONST_Child(cr, run)
			{
				std::vector<string> tmp;
				FOREACH_CONST_Child(run, sk) tmp.emplace_back(sk->GetName());
				courseruns.emplace_back(tmp);
			}
		}
	}
}

void
SongManager::MakeSongGroupsFromPlaylists(map<string, Playlist>& playlists)
{
	if (!PlaylistsAreSongGroups) {
		return;
	}

	m_bGroupsSorted = false;
	for (auto& plName : playlistGroups) {
		groupderps.erase(plName);
	}
	playlistGroups.clear();
	for (auto& p : playlists) {
		std::vector<Song*> playlistgroup;
		for (auto& n : p.second.chartlist) {
			if (n.loaded) {
				if (auto* s = SONGMAN->GetSongByChartkey(n.key); s != nullptr) {
					playlistgroup.emplace_back(s);
				}
			}
		}

		groupderps.erase(p.first);
		groupderps[p.first] = playlistgroup;
		SongUtil::SortSongPointerArrayByTitle(groupderps[p.first]);
		playlistGroups.emplace_back(p.first);
	}
}

auto
Playlist::GetAverageRating() -> float
{
	if (chartlist.empty()) {
		return 0;
	}
	auto o = 0.F;
	auto numloaded = 0;
	for (auto& n : chartlist) {
		if (n.loaded) {
			auto rate = n.rate;
			o += n.stepsptr->GetMSD(rate, 0);
			++numloaded;
		}
	}
	if (numloaded == 0) {
		return 0.F;
	}
	return o / static_cast<float>(numloaded);
}

auto
Playlist::GetKeys() -> std::vector<string>
{
	std::vector<string> o;
	for (auto& i : chartlist) {
		o.emplace_back(i.key);
	}
	return o;
}

void
SongManager::DeletePlaylist(const string& pl, map<string, Playlist>& playlists)
{
	playlists.erase(pl);

	// stuff gets weird if all playlists have been deleted and a chart
	// is added
	// - mina
	if (!playlists.empty()) {
		activeplaylist = playlists.begin()->first;
	}

	// clear out the entry for the music wheel as well or it'll crash
	// -mina
	groupderps.erase(pl);
}

void
SongManager::MakePlaylistFromFavorites(
  std::set<string>& favs,
  std::map<std::string, Playlist>& playlists)
{
	Playlist pl;
	pl.name = "Favorites";
	for (auto& n : favs) {
		pl.AddChart(n);
	}

	// kinda messy but, trim unloaded charts from the favorites playlist
	// -mina
	for (size_t i = 0; i < pl.chartlist.size(); ++i) {
		if (!pl.chartlist[i].loaded) {
			pl.DeleteChart(i);
		}
	}

	if (!pl.chartlist.empty()) {
		playlists.emplace("Favorites", pl);
	}
}

void
SongManager::ReconcileChartKeysForReloadedSong(
  Song* reloadedSong,
  const std::vector<std::string>& oldChartkeys)
{
	if (m_ModRatingWorker != nullptr) {
		m_ModRatingWorker->songListGeneration.fetch_add(
		  1, std::memory_order_relaxed);
	}
	if (IsPrivateSong(reloadedSong)) {
		RefreshPrivateSong(reloadedSong, oldChartkeys);
		return;
	}

	m_bGroupsSorted = false;
	std::set<std::string> ckToRepoint{};
	for (const auto& ck : oldChartkeys) {
		SONGMAN->StepsByKey.erase(ck);
		ckToRepoint.insert(ck);
	}
	auto stepses = reloadedSong->GetAllSteps();
	for (auto steps : stepses) {
		const auto& ck = steps->GetChartKey();
		SONGMAN->StepsByKey[ck] = steps;
		SONGMAN->SongsByKey[ck] = reloadedSong;
		ckToRepoint.erase(ck);
	}

	// reconcile the SongsByKey as well
	// simply, we can remove/replace the entry
	// but multiple songs may possess the same chartkeys
	// so if the chartkey we removed is present somewhere else,
	// change the pointer to that one instead of deleting it
	for (auto& song : SONGMAN->m_pSongs) {
		if (ckToRepoint.empty()) {
			break;
		}

		// multiple songs can still contain the same stepses
		// so sometimes this can end up repointing when they both
		// still exist in a valid situation.
		// that shouldnt cause any problems ... maybe
		for (auto& steps : song->GetAllSteps()) {
			if (ckToRepoint.contains(steps->GetChartKey())) {
				ckToRepoint.erase(steps->GetChartKey());
				SONGMAN->SongsByKey[steps->GetChartKey()] = song;
			}
		}
	}

	// remaining chartkeys are orphaned
	// meaning SongsByKey keys for them should be deleted
	for (auto& ck : ckToRepoint) {
		SONGMAN->SongsByKey.erase(ck);
	}

	// A key the reload dropped may still be held by a private chart.
	SONGMAN->OfferPrivateChartsToPublicKeys();
}

// Only store 1 steps/song pointer per key -Mina
void
SongManager::AddKeyedPointers(Song* new_song)
{
	const auto steps = new_song->GetAllSteps();
	for (auto step : steps) {
		const auto& ck = step->GetChartKey();
		// An ordinary song always takes a key over from a private one, so
		// the public lookups do not depend on the order songs were loaded.
		if (HoldsPrivateKey(ck)) {
			StepsByKey[ck] = step;
			SongsByKey[ck] = new_song;
			continue;
		}
		if (StepsByKey.count(ck) == 0u) {
			StepsByKey.emplace(ck, step);
			if (SongsByKey.count(ck) == 0u) {
				SongsByKey.emplace(ck, new_song);
			}
		}
	}

	groupderps[new_song->m_sGroupName].emplace_back(new_song);
	m_bGroupsSorted = false;
}

auto
SongManager::IsPrivateSongDir(const std::string& dir) -> bool
{
	return starts_with(dir, Benchmark::kPrivateChartRoot);
}

auto
SongManager::HoldsPrivateKey(const std::string& ck) const -> bool
{
	const auto privateIt = m_PrivateStepsByKey.find(ck);
	const auto publicIt = StepsByKey.find(ck);
	return privateIt != m_PrivateStepsByKey.end() &&
		   publicIt != StepsByKey.end() &&
		   publicIt->second == privateIt->second;
}

auto
SongManager::AddPrivateSong(Song* song) -> bool
{
	if (song == nullptr || song->GetAllSteps().empty()) {
		return false;
	}
	for (const auto* step : song->GetAllSteps()) {
		if (step == nullptr ||
			m_PrivateStepsByKey.count(step->GetChartKey()) != 0u) {
			return false;
		}
	}

	m_pPrivateSongs.emplace_back(song);
	for (auto* step : song->GetAllSteps()) {
		const auto& ck = step->GetChartKey();
		m_PrivateStepsByKey.emplace(ck, step);
		m_PrivateSongsByKey.emplace(ck, song);
	}
	OfferPrivateChartsToPublicKeys();
	return true;
}

auto
SongManager::IsPrivateSong(const Song* song) const -> bool
{
	return std::find(m_pPrivateSongs.begin(), m_pPrivateSongs.end(), song) !=
		   m_pPrivateSongs.end();
}

auto
SongManager::GetPrivateSongByChartkey(const std::string& ck) const -> Song*
{
	const auto it = m_PrivateSongsByKey.find(ck);
	return it != m_PrivateSongsByKey.end() ? it->second : nullptr;
}

auto
SongManager::GetPrivateStepsByChartkey(const std::string& ck) const -> Steps*
{
	const auto it = m_PrivateStepsByKey.find(ck);
	return it != m_PrivateStepsByKey.end() ? it->second : nullptr;
}

void
SongManager::RefreshPrivateSong(Song* song,
								const std::vector<std::string>& oldChartkeys)
{
	// The old Steps may be freed by now, so they are compared by address only.
	std::unordered_set<std::string> freedKeys;
	for (const auto& ck : oldChartkeys) {
		const auto songIt = m_PrivateSongsByKey.find(ck);
		const auto stepsIt = m_PrivateStepsByKey.find(ck);
		if (songIt == m_PrivateSongsByKey.end() || songIt->second != song ||
			stepsIt == m_PrivateStepsByKey.end()) {
			continue;
		}
		const auto publicSteps = StepsByKey.find(ck);
		if (publicSteps != StepsByKey.end() &&
			publicSteps->second == stepsIt->second) {
			StepsByKey.erase(publicSteps);
			const auto publicSong = SongsByKey.find(ck);
			if (publicSong != SongsByKey.end() && publicSong->second == song) {
				SongsByKey.erase(publicSong);
			}
			freedKeys.insert(ck);
		}
		m_PrivateSongsByKey.erase(songIt);
		m_PrivateStepsByKey.erase(stepsIt);
	}
	for (auto* step : song->GetAllSteps()) {
		const auto& ck = step->GetChartKey();
		// Same rule as the cache pass: only benchmark charts stay private.
		if (!Benchmark::IsBenchmarkChart(ck)) {
			continue;
		}
		if (m_PrivateStepsByKey.count(ck) == 0u) {
			m_PrivateStepsByKey.emplace(ck, step);
			m_PrivateSongsByKey.emplace(ck, song);
		}
	}
	// An ordinary song that holds a freed key takes it; the private pair is
	// offered only into what is left.
	RepointChartKeys(freedKeys);
	OfferPrivateChartsToPublicKeys();
}

void
SongManager::OfferPrivateChartsToPublicKeys()
{
	for (const auto& entry : m_PrivateStepsByKey) {
		const auto& ck = entry.first;
		// Offer the private pair only into a key that is free in both maps,
		// so SongsByKey and StepsByKey never name different songs for one
		// key.
		if (StepsByKey.count(ck) != 0u || SongsByKey.count(ck) != 0u) {
			continue;
		}
		StepsByKey.emplace(ck, entry.second);
		SongsByKey.emplace(ck, m_PrivateSongsByKey.at(ck));
	}
}

// Get a steps pointer given a chartkey, the assumption here is we want
// _a_ matching steps, not the original steps - mina
auto
SongManager::GetStepsByChartkey(const std::string& ck) -> Steps*
{
	if (StepsByKey.count(ck) != 0u) {
		return StepsByKey[ck];
	}
	return nullptr;
}

auto
SongManager::GetSongByChartkey(const std::string& ck) -> Song*
{
	if (SongsByKey.count(ck) != 0u) {
		return SongsByKey[ck];
	}
	return nullptr;
}

void
SongManager::UnloadAllCalcDebugOutput()
{
	for (auto s : m_pSongs) {
		s->UnloadAllCalcDebugOutput();
	}
}

static LocalizedString FOLDER_CONTAINS_MUSIC_FILES(
  "SongManager",
  "The folder \"%s\" appears to be a song folder.  All song folders "
  "must "
  "reside in a group folder.  For example, \"Songs/Originals/My "
  "Song\".");
auto
SongManager::IsSongDir(const std::string& sDir) -> bool
{
	// Check to see if they put a song directly inside the group folder.
	std::vector<std::string> arrayFiles;
	FILEMAN->GetDirListing(sDir + "/*", arrayFiles, ONLY_FILE);
	const auto& audio_exts = ActorUtil::GetTypeExtensionList(FT_Sound);
	for (auto& fname : arrayFiles) {
		const std::string ext = GetExtension(fname);
		for (auto& aud : audio_exts) {
			if (ext == aud) {
				return true;
			}
		}
	}
	return false;
}

auto
SongManager::AddGroup(const std::string& sDir, const std::string& sGroupDirName)
  -> bool
{
	unsigned j;
	for (j = 0; j < m_sSongGroupNames.size(); ++j) {
		if (sGroupDirName == m_sSongGroupNames[j]) {
			break;
		}
	}

	if (j != m_sSongGroupNames.size()) {
		return false; // the group is already added
	}

	// Look for a group banner in this group folder
	std::vector<std::string> arrayGroupBanners;
	std::vector<std::string> exts;
	ActorUtil::AddTypeExtensionsToList(FT_Bitmap, exts);
	ActorUtil::AddTypeExtensionsToList(FT_Movie, exts);

	FILEMAN->GetDirListingWithMultipleExtensions(
	  sDir + sGroupDirName + "/", exts, arrayGroupBanners, ONLY_FILE);

	std::string sBannerPath;
	if (!arrayGroupBanners.empty()) {
		sBannerPath = sDir + sGroupDirName + "/" + arrayGroupBanners[0];
	} else {
		// Look for a group banner in the parent folder
		FILEMAN->GetDirListingWithMultipleExtensions(
		  sDir + sGroupDirName, exts, arrayGroupBanners, ONLY_FILE);
		if (!arrayGroupBanners.empty()) {
			sBannerPath = sDir + arrayGroupBanners[0];
		}
	}

	m_sSongGroupNames.emplace_back(sGroupDirName);
	m_sSongGroupBannerPaths.emplace_back(sBannerPath);
	return true;
}

std::mutex diskLoadSongMutex;
std::mutex diskLoadGroupMutex;
static LocalizedString LOADING_SONGS("SongManager", "Loading songs...");
void
SongManager::LoadStepManiaSongDir(std::string sDir, LoadingWindow* ld)
{
	Locator::getLogger()->info("LoadStepmaniaSongDir Starting: {}", sDir);
	std::vector<std::string> songFolders;
	FILEMAN->GetDirListing(sDir + "*", songFolders, ONLY_DIR);
	if (ld != nullptr) {
		ld->SetProgress(0);
		ld->SetIndeterminate(false);
		ld->SetTotalWork(songFolders.size());
		ld->SetText("Checking song folders...");
	}
	std::vector<Group> groups;
	auto unknownGroup = Group(std::string("Unknown Group"));
	auto onePercent = std::max(static_cast<int>(songFolders.size() / 100), 1);
	for (const auto& folder : songFolders) {
		auto burp = sDir + folder;
		if (IsSongDir(burp)) {
			unknownGroup.songs.emplace_back("/" + burp);
		} else {
			auto group = Group(folder);
			FILEMAN->GetDirListing(
			  sDir + folder + "/*", group.songs, ONLY_DIR, true);
			groups.emplace_back(group);
		}
	}
	if (!unknownGroup.songs.empty()) {
		Locator::getLogger()->warn("Creating Ungrouped Songs group with {} "
								   "songs... This means you may have a Song "
								   "folder that isn't inside a pack.",
								   unknownGroup.songs.size());
		groups.emplace_back(unknownGroup);
	}

	if (ld != nullptr) {
		ld->SetProgress(0);
		ld->SetIndeterminate(false);
		ld->SetTotalWork(groups.size());
		ld->SetText("Loading Songs From Disk\n");
	}
	onePercent = std::max(static_cast<int>(groups.size() / 100), 1);

	auto callback = [&sDir](
					  std::pair<vectorIt<Group>, vectorIt<Group>> workload,
					  ThreadData* data) {
		auto per_thread_calc = std::make_unique<Calc>();

		auto pair = static_cast<std::pair<int, LoadingWindow*>*>(data->data);
		auto onePercent = pair->first;
		auto counter = 0;
		auto lastUpdate = 0;
		for (auto it = workload.first; it != workload.second; it++) {
			auto pair = *it;
			auto& sGroupName = it->name;
			counter++;
			auto& arraySongDirs = it->songs;
			if (counter % onePercent == 0) {
				data->_progress += counter - lastUpdate;
				lastUpdate = counter;
				data->setUpdated(true);
			}
			auto loaded = 0;
			SongPointerVector& index_entry =
			  SONGMAN->m_mapSongGroupIndex[sGroupName];
			for (auto& sSongDirName : arraySongDirs) {
				auto hur = make_lower(sSongDirName + "/");
				if (SONGMAN->m_SongsByDir.count(hur) != 0u) {
					continue;
				}
				auto pNewSong = new Song;
				if (!pNewSong->LoadFromSongDir(sSongDirName,
											   per_thread_calc.get())) {
					delete pNewSong;
					continue;
				}
				if (sGroupName == "Unknown Group") {
					pNewSong->m_sGroupName = "Ungrouped Songs";
					pNewSong->UpdateSearchStrings();
				}
				{
					std::lock_guard<std::mutex> lk(diskLoadSongMutex);
					SONGMAN->AddSongToList(pNewSong);
					SONGMAN->AddKeyedPointers(pNewSong);
				}
				index_entry.emplace_back(pNewSong);
				loaded++;
			}
			if (loaded == 0) {
				continue;
			}
			Locator::getLogger()->info("Loaded {} songs from \"{}\"",
									   loaded,
									   (sDir + sGroupName).c_str());
			{
				std::lock_guard<std::mutex> lk(diskLoadGroupMutex);
				SONGMAN->AddGroup(sDir, sGroupName);
				IMAGECACHE->CacheImage(
				  "Banner", SONGMAN->GetSongGroupBannerPath(sDir + sGroupName));
			}
		}
	};
	auto onUpdate = [ld](int progress) {
		if (ld != nullptr) {
			ld->SetProgress(progress);
		}
	};
	std::vector<Group> workload;
	workload.reserve(groups.size());
	for (auto& group : groups) {
		workload.emplace_back(group);
	}

	if (!workload.empty()) {
		const int THREADS =
		  PREFSMAN->ThreadsToUse <= 0 ? std::thread::hardware_concurrency()
		  : PREFSMAN->ThreadsToUse <
			  static_cast<int>(std::thread::hardware_concurrency())
			? PREFSMAN->ThreadsToUse
			: static_cast<int>(std::thread::hardware_concurrency());
		Locator::getLogger()->info(
		  "LoadStepmaniaSongDir Starting {} Threads for Dir {}", THREADS, sDir);
		parallelExecution<Group>(
		  workload,
		  onUpdate,
		  callback,
		  static_cast<void*>(
			new std::pair<int, LoadingWindow*>(onePercent, ld)));
	}

	if (ld != nullptr) {
		ld->SetIndeterminate(true);
	}
	Locator::getLogger()->info("LoadStepmaniaSongDir Finished: {}", sDir);
}

void
SongManager::FreeSongs()
{
	if (m_ModRatingWorker != nullptr) {
		m_ModRatingWorker->songListGeneration.fetch_add(
		  1, std::memory_order_relaxed);
	}
	StopModRatingWorker();
	m_sSongGroupNames.clear();
	m_sSongGroupBannerPaths.clear();
	// m_sSongGroupBackgroundPaths.clear();

	for (unsigned i = 0; i < m_pSongs.size(); ++i) {
		SAFE_DELETE(m_pSongs[i]);
	}

	m_pSongs.clear();
	m_SongsByDir.clear();

	// also free the songs that have been deleted from disk
	for (unsigned i = 0; i < m_pDeletedSongs.size(); ++i)
		SAFE_DELETE(m_pDeletedSongs[i]);
	m_pDeletedSongs.clear();

	for (auto*& song : m_pPrivateSongs) {
		SAFE_DELETE(song);
	}
	m_pPrivateSongs.clear();
	m_PrivateSongsByKey.clear();
	m_PrivateStepsByKey.clear();

	m_mapSongGroupIndex.clear();
	m_sSongGroupBannerPaths.clear();

	SongsByKey.clear();
	StepsByKey.clear();
	groupderps.clear();
	m_bGroupsSorted = false;

	m_pPopularSongs.clear();
}

void
SongManager::RemoveEmptyGroups()
{
	std::unordered_set<std::string> playlistGroupSet(playlistGroups.begin(),
													 playlistGroups.end());

	for (auto it = m_mapSongGroupIndex.begin();
		 it != m_mapSongGroupIndex.end();) {
		if (it->second.empty()) {
			it = m_mapSongGroupIndex.erase(it);
		} else {
			++it;
		}
	}

	for (auto it = groupderps.begin(); it != groupderps.end();) {
		if (it->second.empty() && playlistGroupSet.count(it->first) == 0u) {
			it = groupderps.erase(it);
		} else {
			++it;
		}
	}

	for (size_t i = m_sSongGroupNames.size(); i > 0; --i) {
		const size_t idx = i - 1;
		const std::string removedGroup = m_sSongGroupNames[idx];
		const auto mapIt = m_mapSongGroupIndex.find(removedGroup);
		if (mapIt == m_mapSongGroupIndex.end() || mapIt->second.empty()) {
			m_sSongGroupNames.erase(m_sSongGroupNames.begin() +
									static_cast<std::ptrdiff_t>(idx));
			if (idx < m_sSongGroupBannerPaths.size()) {
				m_sSongGroupBannerPaths.erase(m_sSongGroupBannerPaths.begin() +
											  static_cast<std::ptrdiff_t>(idx));
			}
			if (GAMESTATE != nullptr &&
				playlistGroupSet.count(removedGroup) == 0u) {
				if (GAMESTATE->m_sPreferredSongGroup.Get() == removedGroup) {
					GAMESTATE->m_sPreferredSongGroup.Set(GROUP_ALL);
				}
				if (GAMESTATE->m_sLastSongGroup == removedGroup) {
					GAMESTATE->m_sLastSongGroup.clear();
				}
			}
		}
	}
}

void
SongManager::SyncProfileAfterSongChange(bool applyFlags)
{
	if (PROFILEMAN == nullptr) {
		return;
	}
	auto* prof = PROFILEMAN->GetProfile(PLAYER_1);
	if (prof == nullptr) {
		return;
	}
	for (auto& entry : prof->allplaylists) {
		for (auto& ch : entry.second.chartlist) {
			ch.FromKey(ch.key);
		}
	}
	MakeSongGroupsFromPlaylists(prof->allplaylists);
	if (applyFlags) {
		SetFavoritedStatus(prof->FavoritedCharts);
		SetPermaMirroredStatus(prof->PermaMirrorCharts);
		SetHasGoal(prof->goalmap);
		if (SCOREMAN != nullptr) {
			SCOREMAN->RefreshMultiKeySSRs(prof->m_sProfileID);
			SCOREMAN->SetAllTopScores(prof->m_sProfileID);
		}
	}
}

void
SongManager::RepointChartKeys(const std::unordered_set<std::string>& keys)
{
	if (keys.empty()) {
		return;
	}
	for (auto* song : m_pSongs) {
		if (song == nullptr) {
			continue;
		}
		for (auto* step : song->GetAllSteps()) {
			if (step == nullptr) {
				continue;
			}
			const auto& ck = step->GetChartKey();
			if (keys.count(ck) != 0u) {
				if (StepsByKey.count(ck) == 0u) {
					StepsByKey.emplace(ck, step);
				}
				if (SongsByKey.count(ck) == 0u) {
					SongsByKey.emplace(ck, song);
				}
			}
		}
	}
}

void
SongManager::UnlistSongInternal(Song* song)
{
	if (song == nullptr) {
		return;
	}
	if (m_ModRatingWorker != nullptr) {
		m_ModRatingWorker->songListGeneration.fetch_add(
		  1, std::memory_order_relaxed);
	}

	// Cannot immediately free song data, as it is needed temporarily for smooth
	// audio transitions and in-flight wheel references. Keep it in
	// m_pDeletedSongs until FreeSongs().
	if (std::find(m_pDeletedSongs.begin(), m_pDeletedSongs.end(), song) ==
		m_pDeletedSongs.end()) {
		m_pDeletedSongs.emplace_back(song);
	}

	for (auto* step : song->GetAllSteps()) {
		if (step == nullptr) {
			continue;
		}
		const auto& ck = step->GetChartKey();
		const auto stepsIt = StepsByKey.find(ck);
		if (stepsIt != StepsByKey.end() &&
			(stepsIt->second == step || (stepsIt->second != nullptr &&
										 stepsIt->second->m_pSong == song))) {
			StepsByKey.erase(stepsIt);
		}
		const auto songIt = SongsByKey.find(ck);
		if (songIt != SongsByKey.end() && songIt->second == song) {
			SongsByKey.erase(songIt);
		}
	}

	const std::string lowerDir = make_lower(song->GetSongDir());
	const auto dirIt = m_SongsByDir.find(lowerDir);
	if (dirIt != m_SongsByDir.end() && dirIt->second == song) {
		m_SongsByDir.erase(dirIt);
	}

	const auto groupIt = m_mapSongGroupIndex.find(song->m_sGroupName);
	if (groupIt != m_mapSongGroupIndex.end()) {
		auto& v = groupIt->second;
		v.erase(std::remove(v.begin(), v.end(), song), v.end());
	}

	m_pSongs.erase(std::remove(m_pSongs.begin(), m_pSongs.end(), song),
				   m_pSongs.end());
	m_pPopularSongs.erase(
	  std::remove(m_pPopularSongs.begin(), m_pPopularSongs.end(), song),
	  m_pPopularSongs.end());

	for (auto& group : groupderps) {
		auto& v = group.second;
		v.erase(std::remove(v.begin(), v.end(), song), v.end());
	}

	if (GAMESTATE != nullptr) {
		if (GAMESTATE->m_pCurSteps != nullptr &&
			GAMESTATE->m_pCurSteps->m_pSong == song) {
			GAMESTATE->m_pCurSteps.Set(nullptr);
		}
		if (GAMESTATE->m_pCurSong == song) {
			GAMESTATE->m_pCurSong.Set(nullptr);
		}
		if (GAMESTATE->m_pPreferredSong == song) {
			GAMESTATE->m_pPreferredSong = nullptr;
		}
	}

	m_bGroupsSorted = false;
}

void
SongManager::UnlistSong(Song* song)
{
	if (song == nullptr) {
		return;
	}
	std::unordered_set<std::string> unlistedKeys;
	for (auto* step : song->GetAllSteps()) {
		if (step != nullptr) {
			unlistedKeys.insert(step->GetChartKey());
		}
	}
	UnlistSongInternal(song);
	RepointChartKeys(unlistedKeys);
	OfferPrivateChartsToPublicKeys();
	RemoveEmptyGroups();
	SyncProfileAfterSongChange(false);
}

static auto
IsLoadedSongValidOnVfs(Song* song) -> bool
{
	const std::string& songDir = song->GetSongDir();
	if (songDir.empty()) {
		return false;
	}
	std::string dirNoSlash = songDir;
	while (dirNoSlash.size() > 1 && dirNoSlash.back() == '/') {
		dirNoSlash.pop_back();
	}
	if (!FILEMAN->IsADirectory(dirNoSlash)) {
		return false;
	}
	static const std::vector<std::string> kExts = { "ssc", "sma", "sm",	 "dwi",
													"bms", "bme", "bml", "pms",
													"ksf", "osu" };
	std::vector<std::string> chartFiles;
	FILEMAN->GetDirListingWithMultipleExtensions(
	  songDir, kExts, chartFiles, ONLY_FILE);
	if (chartFiles.empty()) {
		return false;
	}
	for (const auto* step : song->GetAllSteps()) {
		if (step != nullptr && !step->GetFilename().empty() &&
			!FILEMAN->IsAFile(step->GetFilename())) {
			return false;
		}
	}
	return true;
}

auto
SongManager::PruneDeletedSongs() -> int
{
	FILEMAN->FlushDirCache(SpecialFiles::SONGS_DIR);
	FILEMAN->FlushDirCache(ADDITIONAL_SONGS_DIR);

	std::vector<Song*> toPrune;
	for (auto* song : m_pSongs) {
		if (song == nullptr) {
			continue;
		}
		if (!IsLoadedSongValidOnVfs(song)) {
			toPrune.emplace_back(song);
		}
	}

	if (toPrune.empty()) {
		return 0;
	}

	std::unordered_set<std::string> prunedKeys;
	for (auto* song : toPrune) {
		for (auto* step : song->GetAllSteps()) {
			if (step != nullptr) {
				prunedKeys.insert(step->GetChartKey());
			}
		}
		if (SONGINDEX != nullptr) {
			SONGINDEX->DeleteSongFromDBByDir(song->GetSongDir());
		}
		UnlistSongInternal(song);
	}

	RepointChartKeys(prunedKeys);
	OfferPrivateChartsToPublicKeys();
	RemoveEmptyGroups();
	SyncProfileAfterSongChange(false);
	m_bGroupsSorted = false;
	return static_cast<int>(toPrune.size());
}

auto
SongManager::IsGroupNeverCached(const std::string& group) const -> bool
{
	return m_GroupsToNeverCache.find(group) != m_GroupsToNeverCache.end();
}

void
SongManager::SetFavoritedStatus(std::set<string>& favs)
{
	for (auto song : m_pSongs) {
		auto fav = false;
		for (auto steps : song->GetAllSteps()) {
			if (favs.count(steps->GetChartKey()) != 0u) {
				fav = true;
				steps->SetFavorited(true);
			} else {
				steps->SetFavorited(false);
			}
		}

		song->SetHasFavoritedChart(fav);
	}
	if (m_ModRatingWorker != nullptr) {
		m_ModRatingWorker->songListGeneration.fetch_add(
		  1, std::memory_order_relaxed);
	}
}

void
SongManager::SetPermaMirroredStatus(std::set<string>& pmir)
{
	for (auto song : m_pSongs) {
		for (auto steps : song->GetAllSteps()) {
			if (pmir.count(steps->GetChartKey()) != 0u) {
				song->SetHasPermaMirrorChart(true);
				steps->SetPermaMirror(true);
			} else {
				steps->SetPermaMirror(false);
			}
		}
	}
}

// hurr should probably redo both (all three) of these -mina
void
SongManager::SetHasGoal(std::unordered_map<string, GoalsForChart>& goalmap)
{
	for (auto song : m_pSongs) {
		auto hasGoal = false;
		for (auto steps : song->GetAllSteps()) {
			if (goalmap.contains(steps->GetChartKey()) &&
				goalmap.at(steps->GetChartKey()).Get().size() > 0) {
				hasGoal = true;
				steps->SetHasGoal(true);
			} else {
				steps->SetHasGoal(false);
			}
			song->SetHasGoal(hasGoal);
		}
	}
}

auto
SongManager::GetSongGroupBannerPath(const std::string& sSongGroup) const
  -> std::string
{
	for (unsigned i = 0; i < m_sSongGroupNames.size(); ++i) {
		if (sSongGroup == m_sSongGroupNames[i]) {
			return m_sSongGroupBannerPaths[i];
		}
	}

	return std::string();
}
/*
std::string SongManager::GetSongGroupBackgroundPath( std::string sSongGroup )
const
{
	for( unsigned i = 0; i < m_sSongGroupNames.size(); ++i )
	{
		if( sSongGroup == m_sSongGroupNames[i] )
			return m_sSongGroupBackgroundPaths[i];
	}

	return std::string();
}
*/
void
SongManager::GetSongGroupNames(std::vector<std::string>& AddTo) const
{
	AddTo.insert(
	  AddTo.end(), m_sSongGroupNames.begin(), m_sSongGroupNames.end());
}

auto
SongManager::GetSongGroupNames() const -> const std::vector<std::string>&
{
	return m_sSongGroupNames;
}

auto
SongManager::DoesSongGroupExist(const std::string& sSongGroup) const -> bool
{
	return find(m_sSongGroupNames.begin(),
				m_sSongGroupNames.end(),
				sSongGroup) != m_sSongGroupNames.end();
}

auto
SongManager::GetSongGroupColor(const std::string& sSongGroup,
							   map<string, Playlist>& playlists) const
  -> RageColor
{
	for (unsigned i = 0; i < m_sSongGroupNames.size(); i++) {
		if (m_sSongGroupNames[i] == sSongGroup ||
			(playlists.count(sSongGroup) != 0u)) {
			return SONG_GROUP_COLOR.GetValue(i % NUM_SONG_GROUP_COLORS);
		}
	}

	return RageColor(1, 1, 1, 1);
}

auto
SongManager::GetSongColor(const Song* pSong) const -> RageColor
{
	assert(pSong != nullptr);

	const auto& vpSteps = pSong->GetAllSteps();
	for (auto pSteps : vpSteps) {
		switch (pSteps->GetDifficulty()) {
			case Difficulty_Challenge:
			case Difficulty_Edit:
				continue;
			default:
				break;
		}

		if (pSteps->GetMeter() >= EXTRA_COLOR_METER) {
			return static_cast<RageColor>(EXTRA_COLOR);
		}
	}

	return GetSongGroupColor(pSong->m_sGroupName);
}

void
SongManager::ResetGroupColors()
{
	// Reload song/course group colors to prevent a crash when switching
	// themes in-game. (apparently not, though.) -aj
	SONG_GROUP_COLOR.Clear();

	NUM_SONG_GROUP_COLORS.Load("SongManager", "NumSongGroupColors");
	SONG_GROUP_COLOR.Load(
	  "SongManager", SONG_GROUP_COLOR_NAME, NUM_SONG_GROUP_COLORS);
}

auto
SongManager::GetSongs(const std::string& sGroupName) const
  -> const std::vector<Song*>&
{
	static const std::vector<Song*> vEmpty;

	if (sGroupName == GROUP_ALL) {
		return m_pSongs;
	}
	auto iter = m_mapSongGroupIndex.find(sGroupName);
	if (iter != m_mapSongGroupIndex.end()) {
		return iter->second;
	}
	return vEmpty;
}
void
SongManager::ForceReloadSongGroup(const std::string& sGroupName) const
{
	auto songs = GetSongs(sGroupName);
	for (auto s : songs) {
		auto stepses = s->GetAllSteps();
		const auto hadGoal = s->HasGoal();
		const auto hadFavorite = s->HasFavoritedChart();
		const auto hadPermamirror = s->HasPermaMirrorChart();

		std::vector<string> oldChartkeys;
		oldChartkeys.reserve(stepses.size());
		for (auto steps : stepses) {
			oldChartkeys.emplace_back(steps->GetChartKey());
		}

		s->ReloadFromSongDir();
		SONGMAN->ReconcileChartKeysForReloadedSong(s, oldChartkeys);
		SONGMAN->m_bGroupsSorted = false;

		s->SetHasGoal(hadGoal);
		s->SetHasFavoritedChart(hadFavorite);
		s->SetHasPermaMirrorChart(hadPermamirror);

		auto* prof = PROFILEMAN->GetProfile(PLAYER_1);
		if (prof) {
			auto& goals = prof->goalmap;
			auto& favs = prof->FavoritedCharts;
			auto& permamirror = prof->PermaMirrorCharts;

			// this should be the new list of steps after reload
			for (auto* steps : s->GetAllSteps()) {
				const auto& ck = steps->GetChartKey();
				if (goals.contains(ck) && goals.at(ck).Get().size() > 0) {
					steps->SetHasGoal(true);
				} else {
					steps->SetHasGoal(false);
				}

				steps->SetFavorited(favs.count(ck) > 0u);
				steps->SetPermaMirror(permamirror.count(ck) > 0u);
			}
		}
	}
}

void
SongManager::GenerateCachefilesForGroup(const std::string& sGroupName) const
{
	SCREENMAN->SystemMessage(
	  ssprintf("Generating cache files for %s", sGroupName.c_str()));
	auto& songs = GetSongs(sGroupName);
	const auto additionalSongs =
	  songs.size() > 0 && SONGMAN->WasLoadedFromAdditionalSongs(songs.at(0));
	const auto songsPrefix = additionalSongs ? "AdditionalSongs/" : "Songs/";
	const auto songsPack = songsPrefix + sGroupName + "/";
	for (auto s : songs) {
		// absolute, real filesystem path
		auto sdir =
		  FILEMAN->ResolveSongFolder(s->GetSongDir(), additionalSongs);

		// Save ssc/sm5 cache file
		{
			auto tmpOutPutPath = fmt::format("Cache/tmp_{}.ssc", sGroupName);
			const auto sscCacheFilePath = sdir + "songdata.cache";

			if (!std::isfinite(s->GetLastSecond())) {
				Locator::getLogger()->warn("Skipped due to bad bpm {}", sdir);
				continue;
			}

			NotesWriterSSC::Write(tmpOutPutPath, *s, s->GetAllSteps(), true);

			RageFile f;
			if (!f.Open(tmpOutPutPath)) {
				RageException::Throw("SongManager failed to open \"%s\": %s",
									 tmpOutPutPath.c_str(),
									 f.GetError().c_str());
			}
			auto p = f.GetPath();
			f.Close();
			std::ofstream dst(sscCacheFilePath, std::ios::binary);
			std::ifstream src(p, std::ios::binary);
			dst << src.rdbuf();
			dst.close();
			src.close();
			FILEMAN->Remove(tmpOutPutPath);
		}

		FOREACH_CONST(Steps*, s->GetAllSteps(), is)
		{
			Steps* steps = (*is);
			TimingData* td = steps->GetTimingData();
			NoteData nd;
			steps->GetNoteData(nd);
			Locator::getLogger()->info("Writing cache file for chart {} ({})",
									   s->GetDisplayMainTitle().c_str(),
									   steps->GetChartKey().c_str());

			nd.LogNonEmptyRows(td);
			auto& nerv = nd.GetNonEmptyRowVector();
			auto& etaner = td->BuildAndGetEtaner(nerv);
			auto& serializednd = nd.SerializeNoteData(etaner);

			string path = sdir + steps->GetChartKey() + ".cache";
			std::ofstream FILE(path, std::ios::binary);
			if (!FILE) {
				Locator::getLogger()->warn(
				  "Failed to cache song {} ({}) to path {}",
				  s->GetDisplayMainTitle().c_str(),
				  steps->GetChartKey().c_str(),
				  path);
				continue;
			}

			FILE.write((char*)&serializednd[0],
					   serializednd.size() * sizeof(NoteInfo));
			FILE.close();

			td->UnsetEtaner();
			nd.UnsetNerv();
			nd.UnsetSerializedNoteData();
			steps->Compress();
		}
	}
	Locator::getLogger()->info("Finished generating cache files for {}",
							   sGroupName.c_str());

	SCREENMAN->SystemMessage("Zipping song directory...");
	miniz_cpp::zip_file fi;
	std::vector<std::string> flist{};
	std::vector<std::string> cachefilelist{};
	FILEMAN->FlushDirCache(songsPack);
	if (CacheZipsContainAllAssets) {
		GetDirListingRecursive(songsPack, "*", flist);
	} else {
		GetDirListingRecursive(songsPack, "*.cache", flist);
	}
	for (auto thing : flist) {
		if (thing.ends_with(".cache")) {
			cachefilelist.push_back(thing);
		}

		if (additionalSongs) {
			// additionalsongs makes our life harder
			thing = FILEMAN->ResolveSongFolder(thing, true);
		}
		if (thing.starts_with("/")) {
			thing.erase(0, 1);
		}

		try {
			if (additionalSongs) {
				// have to rewrite the big long path to be
				// Pack/song/stuff.sm
				const auto internal_path =
				  thing.substr(thing.find("/" + sGroupName + "/") + 1);
				fi.write(thing, internal_path);
			} else {
				// path given as /pack/song/stuff.sm works fine as is
				fi.write(thing);
			}
		} catch (std::runtime_error& ex) {
			Locator::getLogger()->error(
			  "Had runtime exception while writing file, skipping... Excp: "
			  "{} ; Pack {} ; Song {}",
			  ex.what(),
			  sGroupName,
			  thing);
		}
	}
	fi.save("Cache/" + sGroupName + ".zip");
	SCREENMAN->SystemMessage("Finished zipping to Cache.");

	Locator::getLogger()->info("Removing cache files that were generated...");
	FILEMAN->FlushDirCache(songsPack);
	for (auto& x : cachefilelist) {
		Locator::getLogger()->info(" Removing {}", x);
		FILEMAN->Remove(x);
	}
	Locator::getLogger()->info("Done removing cache files.");
}

void
SongManager::GetFavoriteSongs(std::vector<Song*>& songs) const
{
	for (const auto& song : m_pSongs) {
		if (song->HasFavoritedChart()) {
			songs.emplace_back(song);
		}
	}
}

auto
SongManager::GetNumSongs() const -> int
{
	return m_pSongs.size();
}

auto
SongManager::GetNumAdditionalSongs() const -> int
{
	auto iNum = 0;
	for (auto song : m_pSongs) {
		if (WasLoadedFromAdditionalSongs(song)) {
			++iNum;
		}
	}
	return iNum;
}

auto
SongManager::GetNumSongGroups() const -> int
{
	return m_sSongGroupNames.size();
}

auto
SongManager::ShortenGroupName(const std::string& sLongGroupName) -> std::string
{
	static TitleSubst tsub("Groups");

	TitleFields title;
	title.Title = sLongGroupName;
	tsub.Subst(title);
	return title.Title;
}

/* Called periodically to wipe out cached NoteData. This is called when
 * we change screens. */
void
SongManager::Cleanup()
{
	for (auto pSong : m_pSongs) {
		if (pSong != nullptr) {
			const auto& vpSteps = pSong->GetAllSteps();
			for (auto pSteps : vpSteps) {
				pSteps->Compress();
			}
		}
	}
}

/* Flush all Song*, Steps* and Course* caches. This is when a Song or
 * its Steps are removed or changed. This doesn't touch GAMESTATE and
 * StageStats pointers. Currently, the only time Steps are altered
 * independently of the Courses and Songs is in Edit Mode, which updates
 * the other pointers it needs.
 */
void
SongManager::Invalidate(const Song* pStaleSong)
{
}

auto
SongManager::GetPlaylists() -> map<string, Playlist>&
{
	return PROFILEMAN->GetProfile(PLAYER_1)->allplaylists;
}

void
SongManager::SaveEnabledSongsToPref()
{
	std::vector<std::string> vsDisabledSongs;

	// Intentionally drop disabled song entries for songs that aren't
	// currently loaded.

	for (auto& s : SONGMAN->GetAllSongs()) {
		SongID sid;
		sid.FromSong(s);
		if (!s->GetEnabled()) {
			vsDisabledSongs.emplace_back(sid.ToString());
		}
	}
	g_sDisabledSongs.Set(join(";", vsDisabledSongs));
}

void
SongManager::LoadEnabledSongsFromPref()
{
	std::vector<std::string> asDisabledSongs;
	split(g_sDisabledSongs, ";", asDisabledSongs, true);

	for (auto& s : asDisabledSongs) {
		SongID sid;
		sid.FromString(s);
		auto pSong = sid.ToSong();
		if (pSong != nullptr) {
			pSong->SetEnabled(false);
		}
	}
}

void
SongManager::DeleteSteps(Steps* pSteps)
{
	pSteps->m_pSong->DeleteSteps(pSteps);
}

auto
SongManager::WasLoadedFromAdditionalSongs(const Song* pSong) -> bool
{
	const auto& sDir = pSong->GetSongDir();
	return BeginsWith(sDir, ADDITIONAL_SONGS_DIR);
}

auto
SongManager::GetSongFromDir(std::string dir) const -> Song*
{
	ensure_slash_at_end(dir);

	s_replace(dir, "\\", "/");
	dir = make_lower(dir);
	auto entry = m_SongsByDir.find(dir);
	if (entry != m_SongsByDir.end()) {
		return entry->second;
	}
	return nullptr;
}

auto
SongManager::OpenSongFolder(const Song* pSong) -> bool
{
	if (pSong == nullptr) {
		return false;
	}
	auto d = pSong->GetSongDir();
	auto b = SONGMAN->WasLoadedFromAdditionalSongs(pSong);
	auto sf = FILEMAN->ResolveSongFolder(d, b);

	return Core::Platform::openFolder(sf);
}

void
SongManager::SortSongs()
{
	SongUtil::SortSongPointerArrayByTitle(m_pSongs);
}

void
SongManager::EnsureGroupsSorted()
{
	if (m_bGroupsSorted) {
		return;
	}
	for (auto& group : groupderps) {
		SongUtil::SortSongPointerArrayByTitle(group.second);
	}
	m_bGroupsSorted = true;
}

void
SongManager::InvalidateGroupSort()
{
	m_bGroupsSorted = false;
}

void
SongManager::AddSongToList(Song* new_song)
{
	new_song->SetEnabled(true);
	m_pSongs.emplace_back(new_song);
	std::string dir = make_lower(new_song->GetSongDir());
	m_SongsByDir.insert(make_pair(dir, new_song));
	if (m_ModRatingWorker != nullptr) {
		m_ModRatingWorker->songListGeneration.fetch_add(
		  1, std::memory_order_relaxed);
	}
}

void
makePlaylist(const std::string& answer)
{
	Playlist pl;
	pl.name = answer;
	auto& pls = SONGMAN->GetPlaylists();
	// require name not empty and name not a duplicate
	if (!pl.name.empty() && pls.count(pl.name) == 0) {
		SONGMAN->GetPlaylists().emplace(pl.name, pl);
		SONGMAN->activeplaylist = pl.name;
		MESSAGEMAN->Broadcast("DisplayAllPlaylists");
		PROFILEMAN->SaveProfile(PLAYER_1);
	}
}

bool
renamePlaylist(const std::string& old, const std::string& answer)
{
	Playlist pl;
	pl.name = answer;
	auto& pls = SONGMAN->GetPlaylists();
	// cant rename nonexistent
	// cant duplicate playlist
	if (pls.count(old) == 0 || pls.count(answer) == 1)
		return false;

	if (!pl.name.empty() && pls.count(pl.name) == 0) {
		auto& oldpl = pls.at(old);
		pl.chartlist = oldpl.chartlist;
		pl.courseruns = oldpl.courseruns;

		SONGMAN->GetPlaylists().emplace(pl.name, pl);
		SONGMAN->activeplaylist = pl.name;
		SONGMAN->DeletePlaylist(old);

		MESSAGEMAN->Broadcast("DisplayAllPlaylists");
		PROFILEMAN->SaveProfile(PLAYER_1);

		return true;
	} else {
		return false;
	}
}

static const string calctest_XML = "CalcTestList.xml";

auto
CalcTestList::CreateNode() const -> XNode*
{
	auto pl = new XNode("CalcTestList");
	pl->AppendAttr("Skillset", skillset);

	auto cl = new XNode("Chartlist");
	for (const auto& p : filemapping) {
		auto chart = new XNode("Chart");
		Chart loot;
		loot.FromKey(p.first);
		chart->AppendAttr("aKey", p.first);
		chart->AppendAttr("zSong", loot.lastsong);
		chart->AppendAttr("cTarget", ssprintf("%.2f", p.second.ev));
		chart->AppendAttr("bRate", ssprintf("%.2f", p.second.rate));
		auto vers_hist = chart->AppendChild("VersionHistory");
		for (const auto& vh : p.second.version_history) {
			vers_hist->AppendChild(std::to_string(vh.first), vh.second);
		}
		cl->AppendChild(chart);
	}

	if (!cl->ChildrenEmpty()) {
		pl->AppendChild(cl);
	} else {
		delete cl;
	}

	return pl;
}

void
SongManager::LoadCalcTestNode()
{
	auto fn = "Save/" + calctest_XML;
	int iError;
	std::unique_ptr<RageFileBasic> pFile(
	  FILEMAN->Open(fn, RageFile::READ, iError));
	if (pFile == nullptr) {
		Locator::getLogger()->warn(
		  "Error opening {}: {}", fn.c_str(), strerror(iError));
		return;
	}

	XNode xml;
	if (!XmlFileUtil::LoadFromFileShowErrors(xml, *pFile)) {
		return;
	}

	Locator::getLogger()->info("Loading the Calc Test node.");

	FOREACH_CONST_Child(&xml, chartlist) // "For Each Skillset
	{
		int ssI;
		chartlist->GetAttrValue("Skillset", ssI);
		auto ss = static_cast<Skillset>(ssI);
		CalcTestList tl;
		tl.skillset = ss;
		FOREACH_CONST_Child(chartlist, uhh) // For Each Chartlist (oops)
		{
			FOREACH_CONST_Child(uhh, entry) // For Each Chart
			{
				std::string key;
				float target;
				float rate;
				entry->GetAttrValue("aKey", key);
				entry->GetAttrValue("bRate", rate);
				entry->GetAttrValue("cTarget", target);
				CalcTest ct;
				ct.ck = key;
				ct.ev = target;
				ct.rate = rate;

				auto vers_hist = entry->GetChild("VersionHistory");
				if (vers_hist != nullptr) {
					FOREACH_CONST_Child(vers_hist, thing)
					{
						// don't load any values for the current version, it's
						// in flux
						if (stoi(thing->GetName()) != GetCalcVersion()) {
							auto mumbo = 0.F;
							thing->GetTextValue(mumbo);
							ct.version_history.emplace(std::pair<int, float>(
							  stoi(thing->GetName()), mumbo));
						}
					}
				}

				tl.filemapping[key] = ct;
			}
		}
		SONGMAN->testChartList[ss] = tl;
	}
}

auto
SongManager::SaveCalcTestCreateNode() const -> XNode*
{
	Locator::getLogger()->debug("Saving the Calc Test node.");

	auto* calctestlists = new XNode("CalcTest");
	for (const auto& i : testChartList) {
		calctestlists->AppendChild(i.second.CreateNode());
	}

	return calctestlists;
}

void
SongManager::SaveCalcTestXmlToDir() const
{
	auto fn = "Save/" + calctest_XML;
	// calc test hardcode stuff cuz ASDKLFJASKDJLFHASHDFJ
	const std::unique_ptr<XNode> xml(SaveCalcTestCreateNode());
	string err;
	RageFile f;
	if (!f.Open(fn, RageFile::WRITE)) {
		LuaHelpers::ReportScriptErrorFmt(
		  "Couldn't open %s for writing: %s", fn.c_str(), f.GetError().c_str());
		return;
	}
	XmlFileUtil::SaveToFile(xml.get(), f, "", false);
}

static auto
TrimWhitespace(std::string s) -> std::string
{
	const auto isSpace = [](unsigned char c) {
		return c == ' ' || c == '\t' || c == '\r' || c == '\n';
	};
	while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) {
		s.erase(s.begin());
	}
	while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) {
		s.pop_back();
	}
	if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
						  (s.front() == '\'' && s.back() == '\''))) {
		s = s.substr(1, s.size() - 2);
		while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) {
			s.erase(s.begin());
		}
		while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) {
			s.pop_back();
		}
	}
	return s;
}

static auto
GetEnvString(const char* name) -> std::string
{
	const char* val = std::getenv(name);
	return (val != nullptr && *val != '\0') ? std::string(val) : std::string();
}

static auto
GetEtternaRootDir() -> ghc::filesystem::path
{
#ifdef _WIN32
	const auto appDir = Core::Platform::getAppDirectory();
	if (!appDir.empty()) {
		return appDir;
	}
	if (!RageFileManagerUtil::sDirOfExecutable.empty()) {
		return ghc::filesystem::u8path(RageFileManagerUtil::sDirOfExecutable)
		  .parent_path();
	}
	return {};
#else
	if (!RageFileManagerUtil::sDirOfExecutable.empty()) {
		return ghc::filesystem::u8path(RageFileManagerUtil::sDirOfExecutable);
	}
	return Core::Platform::getAppDirectory();
#endif
}

static auto
IsExecutableFile(const ghc::filesystem::path& p) -> bool
{
	std::error_code ec;
	if (!ghc::filesystem::exists(p, ec) || ec ||
		!ghc::filesystem::is_regular_file(p, ec) || ec) {
		return false;
	}
#ifndef _WIN32
	return access(p.c_str(), X_OK) == 0;
#else
	return true;
#endif
}

static auto
ResolveExecutableOnPath(const std::string& name) -> ghc::filesystem::path
{
	const std::string pathEnv = GetEnvString("PATH");
	if (pathEnv.empty() || name.empty()) {
		return {};
	}
#ifdef _WIN32
	constexpr char kPathSep = ';';
#else
	constexpr char kPathSep = ':';
#endif
	size_t start = 0;
	while (start <= pathEnv.size()) {
		const size_t sep = pathEnv.find(kPathSep, start);
		const std::string dir = (sep == std::string::npos)
								  ? pathEnv.substr(start)
								  : pathEnv.substr(start, sep - start);
		if (!dir.empty()) {
			const auto candidate = ghc::filesystem::u8path(dir) / name;
			if (IsExecutableFile(candidate)) {
				return candidate;
			}
		}
		if (sep == std::string::npos) {
			break;
		}
		start = sep + 1;
	}
	return {};
}

static auto
ResolveOsuLazerMountExecutable() -> ghc::filesystem::path
{
	if (PREFSMAN != nullptr) {
		const std::string configured =
		  TrimWhitespace(PREFSMAN->m_sOsuLazerMountExecutable.Get());
		if (!configured.empty()) {
			const auto configuredPath = ghc::filesystem::u8path(configured);
			if (configuredPath.has_parent_path()) {
				return IsExecutableFile(configuredPath)
						 ? configuredPath
						 : ghc::filesystem::path{};
			}
			return ResolveExecutableOnPath(configured);
		}
	}

#ifdef _WIN32
	const std::vector<std::string> names = { "OsuLazerMount.exe",
											 "osu-lazer-mount.exe" };
#else
	const std::vector<std::string> names = { "OsuLazerMount",
											 "osu-lazer-mount" };
#endif

	std::vector<ghc::filesystem::path> searchRoots;
	const auto etternaRoot = GetEtternaRootDir();
	if (!etternaRoot.empty()) {
		searchRoots.push_back(etternaRoot);
	}
	if (!RageFileManagerUtil::sDirOfExecutable.empty()) {
		const auto exeDir =
		  ghc::filesystem::u8path(RageFileManagerUtil::sDirOfExecutable);
		if (searchRoots.empty() || searchRoots.front() != exeDir) {
			searchRoots.push_back(exeDir);
		}
	}

	for (const auto& root : searchRoots) {
		for (const auto& name : names) {
			const auto candidate = root / "Tools" / "osu-lazer-mount" / name;
			if (IsExecutableFile(candidate)) {
				return candidate;
			}
		}
	}

	for (const auto& name : names) {
		const auto found = ResolveExecutableOnPath(name);
		if (!found.empty()) {
			return found;
		}
	}
	return {};
}

auto
SongManager::IsOsuLazerSyncAvailable() const -> bool
{
	return !ResolveOsuLazerMountExecutable().empty();
}

auto
SongManager::GetOsuLazerPath() const -> std::string
{
	if (PREFSMAN == nullptr) {
		return "";
	}
	return PREFSMAN->m_sOsuLazerDataPath.Get();
}

auto
SongManager::ValidateOsuLazerPath(const std::string& rawPath,
								  std::string& outNormalizedOrReason) const
  -> bool
{
	std::string trimmed = TrimWhitespace(rawPath);
	if (trimmed.empty()) {
		outNormalizedOrReason = "Path is empty.";
		return false;
	}

#ifndef _WIN32
	if (trimmed == "~" || trimmed.starts_with("~/")) {
		const std::string home = GetEnvString("HOME");
		if (!home.empty()) {
			trimmed = home + trimmed.substr(1);
		}
	}
#endif

	std::error_code ec;
	const ghc::filesystem::path rawFsPath = ghc::filesystem::u8path(trimmed);
	const ghc::filesystem::path absPath =
	  ghc::filesystem::absolute(rawFsPath, ec);
	ghc::filesystem::path dirPath = (!ec && !absPath.empty())
									  ? absPath.lexically_normal()
									  : rawFsPath.lexically_normal();
	if (dirPath.filename() == "." && dirPath.has_parent_path()) {
		dirPath = dirPath.parent_path();
	}
	if (make_lower(dirPath.filename().u8string()) == "client.realm") {
		dirPath = dirPath.parent_path();
	}

	if (dirPath.empty() || !ghc::filesystem::exists(dirPath, ec) || ec ||
		!ghc::filesystem::is_directory(dirPath, ec) || ec) {
		outNormalizedOrReason = "Folder does not exist.";
		return false;
	}

	const auto canonical = ghc::filesystem::weakly_canonical(dirPath, ec);
	if (!ec && !canonical.empty()) {
		dirPath = canonical;
	}

	const auto realmPath = dirPath / "client.realm";
	if (!ghc::filesystem::exists(realmPath, ec) || ec ||
		!ghc::filesystem::is_regular_file(realmPath, ec) || ec) {
		outNormalizedOrReason = "Folder does not contain client.realm.";
		return false;
	}

	const auto filesDir = dirPath / "files";
	if (!ghc::filesystem::exists(filesDir, ec) || ec ||
		!ghc::filesystem::is_directory(filesDir, ec) || ec) {
		outNormalizedOrReason = "Folder does not contain a files directory.";
		return false;
	}

	std::string normalized = dirPath.u8string();
	while (normalized.size() > 1 &&
		   !(normalized.size() == 3 && normalized[1] == ':') &&
		   (normalized.back() == '/' || normalized.back() == '\\')) {
		normalized.pop_back();
	}
	outNormalizedOrReason = std::move(normalized);
	return true;
}

auto
SongManager::SetOsuLazerPath(const std::string& rawPath,
							 std::string& outNormalizedOrReason) -> bool
{
	if (PREFSMAN == nullptr) {
		outNormalizedOrReason = "Preferences manager is not available.";
		return false;
	}

	const std::string trimmed = TrimWhitespace(rawPath);
	if (trimmed.empty()) {
		PREFSMAN->m_sOsuLazerDataPath.Set("");
		PREFSMAN->SavePrefsToDisk();
		outNormalizedOrReason.clear();
		return true;
	}

	if (!ValidateOsuLazerPath(trimmed, outNormalizedOrReason)) {
		return false;
	}
	PREFSMAN->m_sOsuLazerDataPath.Set(outNormalizedOrReason);
	PREFSMAN->SavePrefsToDisk();
	return true;
}

auto
SongManager::DetectOsuLazerPath() const -> std::string
{
	std::vector<std::string> candidates;
	const std::string envRoot = GetEnvString("OSU_LAZER_ROOT");
	if (!envRoot.empty()) {
		candidates.push_back(envRoot);
	}

#ifdef _WIN32
	const std::string appData = GetEnvString("APPDATA");
	if (!appData.empty()) {
		candidates.push_back(
		  (ghc::filesystem::u8path(appData) / "osu").u8string());
	}
#elif defined(__APPLE__)
	const std::string home = GetEnvString("HOME");
	if (!home.empty()) {
		candidates.push_back((ghc::filesystem::u8path(home) / "Library" /
							  "Application Support" / "osu")
							   .u8string());
	}
#else
	const std::string xdgData = GetEnvString("XDG_DATA_HOME");
	if (!xdgData.empty()) {
		candidates.push_back(
		  (ghc::filesystem::u8path(xdgData) / "osu").u8string());
	}
	const std::string home = GetEnvString("HOME");
	if (!home.empty()) {
		candidates.push_back(
		  (ghc::filesystem::u8path(home) / ".local" / "share" / "osu")
			.u8string());
	}
#endif

	std::string normalized;
	for (const auto& candidate : candidates) {
		if (ValidateOsuLazerPath(candidate, normalized)) {
			return normalized;
		}
	}
	return "";
}

auto
SongManager::BrowseOsuLazerPath() const -> std::string
{
	std::string initial = GetOsuLazerPath();
	if (initial.empty()) {
		initial = DetectOsuLazerPath();
	}
	return Core::Platform::browseForFolder("Select osu!lazer data folder",
										   initial);
}

auto
SongManager::RefreshOsuLazerLibrary() -> OsuLazerRefreshResult
{
	OsuLazerRefreshResult result;

	const auto exe = ResolveOsuLazerMountExecutable();
	if (exe.empty()) {
		Locator::getLogger()->warn("ERR_OSU_LAZER_MOUNTER_NOT_FOUND: "
								   "osu-lazer-mount executable not found");
		result.error = "osu!lazer library sync tool was not found.";
		return result;
	}

	std::string lazerDir;
	const std::string configured = TrimWhitespace(GetOsuLazerPath());
	if (!configured.empty()) {
		std::string normalizedOrReason;
		if (!ValidateOsuLazerPath(configured, normalizedOrReason)) {
			Locator::getLogger()->warn(
			  "ERR_OSU_LAZER_PATH_INVALID: configured path invalid: {}",
			  normalizedOrReason);
			result.error = "Configured osu!lazer data folder is invalid: " +
						   normalizedOrReason;
			return result;
		}
		lazerDir = normalizedOrReason;
	} else {
		lazerDir = DetectOsuLazerPath();
		if (lazerDir.empty()) {
			result.error = "Set your osu!lazer data folder in Settings first.";
			return result;
		}
	}

	const auto etternaRoot = GetEtternaRootDir();
	if (etternaRoot.empty()) {
		Locator::getLogger()->error(
		  "ERR_ETTERNA_ROOT_UNRESOLVED: failed to resolve Etterna root dir");
		result.error = "Could not resolve Etterna installation directory.";
		return result;
	}

	if (SOUND != nullptr) {
		SOUND->StopMusic();
		SOUND->Flush();
	}

	const auto isOsuManiaSong = [](Song* song) {
		if (song == nullptr) {
			return false;
		}
		const std::string& songDir = song->GetSongDir();
		return BeginsWith(songDir, "/Songs/osu!mania/") ||
			   BeginsWith(songDir, "Songs/osu!mania/");
	};
	FILEMAN->FlushDirCache("/Songs/osu!mania/");
	std::unordered_map<std::string, unsigned int> preSyncHashes;
	for (auto* song : m_pSongs) {
		if (isOsuManiaSong(song)) {
			preSyncHashes.emplace(song->GetSongDir(),
								  GetHashForDirectory(song->GetSongDir()));
		}
	}

	MESSAGEMAN->Broadcast("DFRStarted");

	const std::vector<std::string> args = {
		"sync",			  "--lazer-root",		  lazerDir,
		"--etterna-root", etternaRoot.u8string(), "--allow-etterna-running",
	};
	constexpr int kSyncTimeoutMs = 120000;
	const int exitCode = Core::Platform::runProcess(exe, args, kSyncTimeoutMs);
	if (exitCode != 0) {
		Locator::getLogger()->error(
		  "ERR_OSU_LAZER_SYNC_FAILED: mounter exited with code {}", exitCode);
		Message doneMsg("DFRFinished");
		doneMsg.SetParam("newsongs", 0);
		doneMsg.SetParam("removedsongs", 0);
		MESSAGEMAN->Broadcast(doneMsg);
		if (exitCode == -2) {
			result.error = "osu!lazer library sync timed out.";
		} else if (exitCode < 0) {
			result.error = "Failed to launch osu!lazer library sync tool.";
		} else {
			result.error = fmt::format(
			  "osu!lazer library sync failed (exit code {}).", exitCode);
		}
		return result;
	}

	const int removed = PruneDeletedSongs();

	// Unlist any osu!mania song folder whose directory hash changed in place
	// so DifferentialReloadInternal() reloads added or modified difficulties.
	std::vector<Song*> modifiedSongs;
	for (auto* song : m_pSongs) {
		if (!isOsuManiaSong(song)) {
			continue;
		}
		const auto it = preSyncHashes.find(song->GetSongDir());
		if (it != preSyncHashes.end() &&
			GetHashForDirectory(song->GetSongDir()) != it->second) {
			modifiedSongs.emplace_back(song);
		}
	}
	if (!modifiedSongs.empty()) {
		std::unordered_set<std::string> modifiedKeys;
		for (auto* song : modifiedSongs) {
			for (auto* step : song->GetAllSteps()) {
				if (step != nullptr) {
					modifiedKeys.insert(step->GetChartKey());
				}
			}
			if (SONGINDEX != nullptr) {
				SONGINDEX->DeleteSongFromDBByDir(song->GetSongDir());
			}
			UnlistSongInternal(song);
		}
		RepointChartKeys(modifiedKeys);
		RemoveEmptyGroups();
		SyncProfileAfterSongChange(false);
	}

	const int added = DifferentialReloadInternal();

	Message doneMsg("DFRFinished");
	doneMsg.SetParam("newsongs", added);
	doneMsg.SetParam("removedsongs", removed);
	MESSAGEMAN->Broadcast(doneMsg);

	result.ok = true;
	result.added = added;
	result.removed = removed;
	return result;
}

void
SongManager::PushOsuLazerRefreshResult(lua_State* L,
									   const OsuLazerRefreshResult& res)
{
	lua_newtable(L);
	lua_pushboolean(L, res.ok);
	lua_setfield(L, -2, "ok");
	lua_pushinteger(L, res.added);
	lua_setfield(L, -2, "added");
	lua_pushinteger(L, res.removed);
	lua_setfield(L, -2, "removed");
	lua_pushstring(L, res.error.c_str());
	lua_setfield(L, -2, "error");
}

// lua start
#include "Etterna/Models/Lua/LuaBinding.h"

/** @brief Allow Lua to have access to the SongManager. */
class LunaSongManager : public Luna<SongManager>
{
  public:
	static auto GetAllSongs(T* p, lua_State* L) -> int
	{
		const auto& v = p->GetAllSongs();
		LuaHelpers::CreateTableFromArray<Song*>(v, L);
		return 1;
	}

	static auto DifferentialReload(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->DifferentialReload());
		return 1;
	}

	static auto GetNumSongs(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNumSongs());
		return 1;
	}

	static auto GetNumAdditionalSongs(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNumAdditionalSongs());
		return 1;
	}

	static auto GetNumSongGroups(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNumSongGroups());
		return 1;
	}

	/* Note: this could now be implemented as Luna<Steps>::GetSong */
	static auto GetSongFromSteps(T* /*p*/, lua_State* L) -> int
	{
		Song* pSong = nullptr;
		if (lua_isnil(L, 1)) {
			pSong = nullptr;
		} else {
			auto pSteps = Luna<Steps>::check(L, 1);
			pSong = pSteps->m_pSong;
		}
		if (pSong != nullptr) {
			pSong->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	DEFINE_METHOD(GetSongColor, GetSongColor(Luna<Song>::check(L, 1)))
	DEFINE_METHOD(GetSongGroupColor, GetSongGroupColor(SArg(1)))

	static auto GetSongGroupNames(T* p, lua_State* L) -> int
	{
		std::vector<std::string> v;
		p->GetSongGroupNames(v);
		LuaHelpers::CreateTableFromArray<std::string>(v, L);
		return 1;
	}

	static auto GetSongsInGroup(T* p, lua_State* L) -> int
	{
		std::vector<Song*> v = p->GetSongs(SArg(1));
		LuaHelpers::CreateTableFromArray<Song*>(v, L);
		return 1;
	}

	DEFINE_METHOD(ShortenGroupName, ShortenGroupName(SArg(1)))
	DEFINE_METHOD(GetSongGroupBannerPath, GetSongGroupBannerPath(SArg(1)));
	DEFINE_METHOD(DoesSongGroupExist, DoesSongGroupExist(SArg(1)));
	DEFINE_METHOD(IsChartLoaded, IsChartLoaded(SArg(1)));

	static auto GetPopularSongs(T* p, lua_State* L) -> int
	{
		const auto& v = p->GetPopularSongs();
		LuaHelpers::CreateTableFromArray<Song*>(v, L);
		return 1;
	}

	static auto WasLoadedFromAdditionalSongs(T* p, lua_State* L) -> int
	{
		const Song* pSong = Luna<Song>::check(L, 1);
		lua_pushboolean(
		  L, static_cast<int>(p->WasLoadedFromAdditionalSongs(pSong)));
		return 1;
	}

	static auto GetSongByChartKey(T* p, lua_State* L) -> int
	{
		std::string ck = SArg(1);
		Song* pSong = p->GetSongByChartkey(ck);
		if (pSong != nullptr) {
			pSong->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto GetStepsByChartKey(T* p, lua_State* L) -> int
	{
		std::string ck = SArg(1);
		Steps* pSteps = p->GetStepsByChartkey(ck);
		if (pSteps != nullptr) {
			pSteps->PushSelf(L);
		} else {
			lua_pushnil(L);
		}
		return 1;
	}

	static auto GetActivePlaylist(T* p, lua_State* L) -> int
	{
		p->GetPlaylists()[p->activeplaylist].PushSelf(L);
		return 1;
	}

	static auto SetActivePlaylist(T* p, lua_State* L) -> int
	{
		p->activeplaylist = SArg(1);
		return 0;
	}

	static auto NewPlaylist(T* /*p*/, lua_State* /*L*/) -> int
	{
		ScreenTextEntry::TextEntry(
		  SM_None, "Name Playlist", "", 128, nullptr, makePlaylist);
		return 0;
	}

	static auto NewPlaylistNoDialog(T* p, lua_State* L) -> int
	{
		// a version of NewPlaylist but does not require text input
		// returns a boolean of success
		auto name = SArg(1);
		Playlist pl;
		pl.name = name;
		auto& pls = p->GetPlaylists();
		if (pl.name != "" && pls.count(pl.name) == 0) {
			pls.emplace(pl.name, pl);
			p->activeplaylist = pl.name;

			// message for behavior consistency, not necessary
			MESSAGEMAN->Broadcast("DisplayAllPlaylists");

			lua_pushboolean(L, true);
		} else {
			lua_pushboolean(L, false);
		}

		return 1;
	}

	static auto RenamePlaylistNoDialog(T* p, lua_State* L) -> int
	{
		auto old = SArg(1);
		auto newname = SArg(2);

		lua_pushboolean(L, renamePlaylist(old, newname));

		return 1;
	}

	static auto GetPlaylists(T* p, lua_State* L) -> int
	{
		auto idx = 1;
		lua_newtable(L);
		for (auto& pl : p->GetPlaylists()) {
			if (pl.second.name == "") {
				// the default "tmp" playlist has an empty name
				// so ignore it. it should be empty
				// if someone figures out how to add to it, that sucks
				continue;
			}
			pl.second.PushSelf(L);
			lua_rawseti(L, -2, idx);
			++idx;
		}

		return 1;
	}

	static auto DeletePlaylist(T* p, lua_State* L) -> int
	{
		p->DeletePlaylist(SArg(1));
		PROFILEMAN->SaveProfile(PLAYER_1);
		return 0;
	}

	static auto IsOsuLazerSyncAvailable(T* p, lua_State* L) -> int
	{
		lua_pushboolean(L, static_cast<int>(p->IsOsuLazerSyncAvailable()));
		return 1;
	}

	static auto GetOsuLazerPath(T* p, lua_State* L) -> int
	{
		const std::string path = p->GetOsuLazerPath();
		lua_pushstring(L, path.c_str());
		return 1;
	}

	static auto ValidateOsuLazerPath(T* p, lua_State* L) -> int
	{
		const std::string raw = lua_isnoneornil(L, 1) ? std::string() : SArg(1);
		std::string out;
		const bool ok = p->ValidateOsuLazerPath(raw, out);
		lua_pushboolean(L, static_cast<int>(ok));
		lua_pushstring(L, out.c_str());
		return 2;
	}

	static auto SetOsuLazerPath(T* p, lua_State* L) -> int
	{
		const std::string raw = lua_isnoneornil(L, 1) ? std::string() : SArg(1);
		std::string out;
		const bool ok = p->SetOsuLazerPath(raw, out);
		lua_pushboolean(L, static_cast<int>(ok));
		lua_pushstring(L, out.c_str());
		return 2;
	}

	static auto DetectOsuLazerPath(T* p, lua_State* L) -> int
	{
		const std::string path = p->DetectOsuLazerPath();
		lua_pushstring(L, path.c_str());
		return 1;
	}

	static auto BrowseOsuLazerPath(T* p, lua_State* L) -> int
	{
		const std::string path = p->BrowseOsuLazerPath();
		lua_pushstring(L, path.c_str());
		return 1;
	}

	static auto RefreshOsuLazerLibrary(T* p, lua_State* L) -> int
	{
		const auto res = p->RefreshOsuLazerLibrary();
		SongManager::PushOsuLazerRefreshResult(L, res);
		return 1;
	}

	static auto GetMultiKeyCalcInfo(T* p, lua_State* L) -> int
	{
		lua_createtable(L, 0, 4);
		lua_pushinteger(L, MultiKeyCalc::GetCalcVersion());
		lua_setfield(L, -2, "version");
		lua_pushstring(L, "prism");
		lua_setfield(L, -2, "kb7");
		lua_pushstring(L, "prism");
		lua_setfield(L, -2, "prism");
		lua_pushstring(L, "mania-hub+polaris");
		lua_setfield(L, -2, "dan");
		return 1;
	}

	LunaSongManager()
	{
		ADD_METHOD(GetAllSongs);
		ADD_METHOD(DifferentialReload);
		ADD_METHOD(GetNumSongs);
		ADD_METHOD(GetNumAdditionalSongs);
		ADD_METHOD(GetNumSongGroups);
		ADD_METHOD(GetSongFromSteps);
		ADD_METHOD(GetSongColor);
		ADD_METHOD(GetSongGroupColor);
		ADD_METHOD(GetSongGroupNames);
		ADD_METHOD(GetSongsInGroup);
		ADD_METHOD(ShortenGroupName);
		ADD_METHOD(GetSongGroupBannerPath);
		ADD_METHOD(DoesSongGroupExist);
		ADD_METHOD(GetPopularSongs);
		ADD_METHOD(WasLoadedFromAdditionalSongs);
		ADD_METHOD(GetSongByChartKey);
		ADD_METHOD(GetStepsByChartKey);
		ADD_METHOD(GetActivePlaylist);
		ADD_METHOD(SetActivePlaylist);
		ADD_METHOD(NewPlaylist);
		ADD_METHOD(NewPlaylistNoDialog);
		ADD_METHOD(RenamePlaylistNoDialog);
		ADD_METHOD(GetPlaylists);
		ADD_METHOD(DeletePlaylist);
		ADD_METHOD(IsOsuLazerSyncAvailable);
		ADD_METHOD(GetOsuLazerPath);
		ADD_METHOD(ValidateOsuLazerPath);
		ADD_METHOD(SetOsuLazerPath);
		ADD_METHOD(DetectOsuLazerPath);
		ADD_METHOD(BrowseOsuLazerPath);
		ADD_METHOD(RefreshOsuLazerLibrary);
		ADD_METHOD(GetMultiKeyCalcInfo);
	}
};

LUA_REGISTER_CLASS(SongManager)

class LunaPlaylist : public Luna<Playlist>
{
  public:
	static auto GetChartkeys(T* p, lua_State* L) -> int
	{
		auto keys = p->GetKeys();
		LuaHelpers::CreateTableFromArray(keys, L);
		return 1;
	}

	static auto GetAllSteps(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		for (size_t i = 0; i < p->chartlist.size(); ++i) {
			p->chartlist[i].PushSelf(L);
			lua_rawseti(L, -2, i + 1);
		}
		return 1;
	}

	static auto GetSonglist(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		for (size_t i = 0; i < p->chartlist.size(); ++i) {
			p->chartlist[i].songptr->PushSelf(L);
			lua_rawseti(L, -2, i + 1);
		}
		return 1;
	}

	static auto GetStepslist(T* p, lua_State* L) -> int
	{
		lua_newtable(L);
		for (size_t i = 0; i < p->chartlist.size(); ++i) {
			p->chartlist[i].stepsptr->PushSelf(L);
			lua_rawseti(L, -2, i + 1);
		}
		return 1;
	}

	static auto AddChart(T* p, lua_State* L) -> int
	{
		p->AddChart(SArg(1));
		PROFILEMAN->SaveProfile(PLAYER_1);
		return 0;
	}

	static auto DeleteChart(T* p, lua_State* L) -> int
	{
		p->DeleteChart(IArg(1) - 1);
		PROFILEMAN->SaveProfile(PLAYER_1);
		return 0;
	}

	static auto GetNumCharts(T* p, lua_State* L) -> int
	{
		lua_pushnumber(L, p->GetNumCharts());
		return 1;
	}

	static auto UploadOnline(T* p, lua_State* L) -> int
	{
		p->UploadOnline();
		return 0;
	}

	static auto DownloadOnline(T* p, lua_State* L) -> int
	{
		p->DownloadOnline();
		return 0;
	}

	DEFINE_METHOD(GetAverageRating, GetAverageRating());
	DEFINE_METHOD(GetName, GetName());
	LunaPlaylist()
	{
		ADD_METHOD(AddChart);
		ADD_METHOD(GetChartkeys);
		ADD_METHOD(GetAllSteps);
		ADD_METHOD(GetNumCharts);
		ADD_METHOD(GetName);
		ADD_METHOD(GetSonglist);
		ADD_METHOD(GetStepslist);
		ADD_METHOD(GetAverageRating);
		ADD_METHOD(DeleteChart);
		ADD_METHOD(UploadOnline);
		ADD_METHOD(DownloadOnline);
	}
};

LUA_REGISTER_CLASS(Playlist)

class LunaChart : public Luna<Chart>
{
  public:
	DEFINE_METHOD(GetRate, rate);
	DEFINE_METHOD(IsLoaded, IsLoaded());
	DEFINE_METHOD(GetDifficulty, lastdiff);
	DEFINE_METHOD(GetSongTitle, lastsong);
	DEFINE_METHOD(GetPackName, lastpack);

	static auto ChangeRate(T* p, lua_State* L) -> int
	{
		p->rate += FArg(1);
		p->rate = std::clamp(p->rate, MIN_MUSIC_RATE, MAX_MUSIC_RATE);
		return 1;
	}

	LunaChart()
	{
		ADD_METHOD(GetRate);
		ADD_METHOD(ChangeRate);
		ADD_METHOD(GetDifficulty);
		ADD_METHOD(GetSongTitle);
		ADD_METHOD(GetPackName);
		ADD_METHOD(IsLoaded);
	}
};

LUA_REGISTER_CLASS(Chart)
// lua end
