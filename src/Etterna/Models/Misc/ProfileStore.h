#ifndef PROFILE_STORE_H
#define PROFILE_STORE_H

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace SQLite {
class Database;
}

struct PlayEvaluationRecord
{
	std::string rulesetId;
	int rulesetVersion = 1;
	std::string source;
	double accuracy = 0.0;
	double ssrNormPercent = 0.0;
	std::string grade;
	int gradeRank = 99;
	std::string lamp = "none";
	bool isRatePb = false;
	int maxCombo = 0;
	int comboBreaks = 0;
	int tW1 = 0;
	int tW2 = 0;
	int tW3 = 0;
	int tW4 = 0;
	int tW5 = 0;
	int tMiss = 0;
	int hHeld = 0;
	int hLetGo = 0;
	int hMissed = 0;
	int minesHit = 0;
	std::optional<double> meanMs;
	std::optional<double> sdMs;
};

struct PlayRatingRecord
{
	std::string calcFamily;
	int calcVersion = 0;
	std::string rulesetId = "wife3:j4";
	double overall = 0.0;
	std::array<double, 8> skillsets{};
};

struct PlayUpsertRecord
{
	std::string scoreKey;
	std::string chartKey;
	std::string stepsType = "unknown";
	int ratePermille = 1000;
	std::string playedAt;
	std::string playedDate;
	int64_t playedEpoch = 0;
	double playedSeconds = 0.0;
	int totalNotes = 0;
	int64_t songOffsetUs = 0;
	int64_t globalOffsetUs = 0;
	int chartOdCenti = -100;
	std::string originRulesetId = "wife3:j4";
	double judgeScale = 1.0;
	std::string mods;
	int stageSeed = 0;
	bool noChordCohesion = false;
	bool etternaValid = true;
	bool usedDs = false;
	bool hasInputData = false;
	int wifeVersion = 3;
	std::string machineGuid;
	std::vector<PlayEvaluationRecord> evaluations;
	std::vector<PlayRatingRecord> ratings;
};

struct RatingByScoreKeyRecord
{
	std::string scoreKey;
	PlayRatingRecord rating;
};

struct ChartFlagRecord
{
	std::string chartKey;
	std::optional<bool> isFavorite;
	std::optional<bool> isPermaMirror;
	int64_t updatedEpoch = 0;
};

struct DailyActivityDay
{
	std::string date;
	int playCount = 0;
	double activeSeconds = 0.0;
	int64_t totalNotes = 0;
	int pbCount = 0;
};

struct DailyActivityReport
{
	int weeks = 26;
	std::string startDate;
	std::string endDate;
	int totalPlays = 0;
	int activeDays = 0;
	double activeSeconds = 0.0;
	int64_t totalNotes = 0;
	int currentStreak = 0;
	int longestStreak = 0;
	int maxDailyPlays = 0;
	std::vector<DailyActivityDay> days;
};

struct RecentPBEntry
{
	int64_t playId = 0;
	std::string scoreKey;
	std::string chartKey;
	std::string stepsType;
	int ratePermille = 1000;
	std::string playedAt;
	int64_t playedEpoch = 0;
	bool hasInputData = false;
	std::string rulesetId;
	double wifeScore = 0.0;
	double rulesetScore = 0.0;
	double ssrNormPercent = 0.0;
	std::string grade;
	std::string lamp;
	double overallSsr = 0.0;
	std::string calcFamily;
	int maxCombo = 0;
	int comboBreaks = 0;
};

struct JumpBackInCandidate
{
	std::string chartKey;
	std::string stepsType;
	int playCount = 0;
	std::string lastPlayedAt;
	int64_t lastPlayedEpoch = 0;
	double bestScore = 0.0;
	std::string bestGrade;
	std::string lamp;
	bool isFavorite = false;
};

struct ProfileStoreOpImportBatch
{
	std::vector<PlayUpsertRecord> records;
	std::vector<ChartFlagRecord> flags;
	bool markXmlImportCompleted = true;
};

struct ProfileStoreOpUpsertPlay
{
	PlayUpsertRecord record;
};

struct ProfileStoreOpMarkInputData
{
	std::string scoreKey;
	bool hasInputData = true;
};

struct ProfileStoreOpUpsertRatingsBatch
{
	std::vector<RatingByScoreKeyRecord> ratings;
};

struct ProfileStoreOpUpsertEvaluation
{
	std::string scoreKey;
	PlayEvaluationRecord evaluation;
};

struct ProfileStoreOpSetChartFlag
{
	ChartFlagRecord flag;
};

struct ProfileStoreOpBackfillStepsTypes
{
	std::vector<std::pair<std::string, std::string>> updates;
};

using ProfileStoreWriteOp = std::variant<ProfileStoreOpImportBatch,
										 ProfileStoreOpUpsertPlay,
										 ProfileStoreOpMarkInputData,
										 ProfileStoreOpUpsertRatingsBatch,
										 ProfileStoreOpUpsertEvaluation,
										 ProfileStoreOpSetChartFlag,
										 ProfileStoreOpBackfillStepsTypes>;

class ProfileStore
{
  public:
	using LogCallback = std::function<void(const std::string&)>;

	static constexpr int kSchemaVersion = 1;
	static constexpr int kDefaultRulesetVersion = 1;

	ProfileStore() = default;
	~ProfileStore();

	ProfileStore(const ProfileStore&) = delete;
	auto operator=(const ProfileStore&) -> ProfileStore& = delete;
	ProfileStore(ProfileStore&&) = delete;
	auto operator=(ProfileStore&&) -> ProfileStore& = delete;

	auto Open(const std::string& resolvedDbPath, LogCallback warnLog = nullptr)
	  -> bool;
	void Close();

	[[nodiscard]] auto IsOpen() const -> bool
	{
		return m_isOpen.load(std::memory_order_acquire);
	}
	[[nodiscard]] auto WasQuarantined() const -> bool
	{
		return m_wasQuarantined;
	}
	[[nodiscard]] auto GetDbPath() const -> const std::string&
	{
		return m_dbPath;
	}

	auto IsXmlImportCompleted() -> bool;
	auto GetSchemaMeta(const std::string& key) -> std::optional<std::string>;

	auto ImportBatchSync(std::vector<PlayUpsertRecord> records,
						 std::vector<ChartFlagRecord> flags,
						 bool markXmlImportCompleted = true) -> bool;

	auto EnqueueUpsertPlay(PlayUpsertRecord record) -> uint64_t;
	auto EnqueueMarkInputData(std::string scoreKey, bool hasInputData = true)
	  -> uint64_t;
	auto EnqueueUpsertRatingsBatch(std::vector<RatingByScoreKeyRecord> ratings)
	  -> uint64_t;
	auto EnqueueUpsertEvaluation(std::string scoreKey,
								 PlayEvaluationRecord evaluation) -> uint64_t;
	auto EnqueueSetChartFlag(ChartFlagRecord flag) -> uint64_t;
	auto EnqueueBackfillStepsTypes(
	  std::vector<std::pair<std::string, std::string>> updates) -> uint64_t;

	void Flush(uint64_t minSeq = UINT64_MAX);
	auto NextPlayId(int64_t playedEpochSec) -> int64_t;

	auto QueryDailyActivity(int weeks = 26,
							const std::string& stepsType = "",
							const std::string& todayOverride = "")
	  -> DailyActivityReport;
	auto QueryRecentPBs(int limit = 12,
						const std::string& stepsType = "",
						const std::string& rulesetId = "wife3:j4")
	  -> std::vector<RecentPBEntry>;
	auto QueryJumpBackInCandidates(int limit = 6,
								   const std::string& stepsType = "")
	  -> std::vector<JumpBackInCandidate>;
	auto QueryUnknownStepsTypeChartKeys() -> std::vector<std::string>;
	auto QueryCachedEvaluation(const std::string& scoreKey,
							   const std::string& rulesetId,
							   int rulesetVersion = kDefaultRulesetVersion)
	  -> std::optional<PlayEvaluationRecord>;

	static auto NormalizeStepsTypeFilter(const std::string& raw) -> std::string;
	static auto ParseLocalDateTime(const std::string& playedAt,
								   std::string& outDate,
								   int64_t& outEpoch) -> bool;
	static auto ComputeLamp(const std::string& grade,
							int w1,
							int w2,
							int w3,
							int w4,
							int w5,
							int miss,
							int comboBreaks) -> std::string;
	static auto IsSqliteCorruptError(int errCode) -> bool;

  private:
	struct QueuedOp
	{
		uint64_t seq = 0;
		ProfileStoreWriteOp op;
	};

	auto OpenConnectionsAndSchema(const std::string& resolvedDbPath) -> bool;
	auto QuarantineCorruptFile(const std::string& resolvedDbPath) -> bool;
	void ConfigureWriterPragmas();
	void ConfigureReaderPragmas();
	void EnsureSchema();
	void LogWarn(const std::string& message) const;

	auto EnqueueInternal(ProfileStoreWriteOp op) -> uint64_t;
	void WorkerLoop();
	void ExecuteOp(const ProfileStoreWriteOp& op);
	void ApplyUpsertPlay(const PlayUpsertRecord& record, bool recomputePb);
	void ApplyUpsertEvaluation(int64_t playId,
							   const PlayEvaluationRecord& eval);
	void ApplyUpsertRating(int64_t playId, const PlayRatingRecord& rating);
	void RecomputeRatePb(const std::string& chartKey,
						 int ratePermille,
						 const std::string& rulesetId);
	void ApplyChartFlag(const ChartFlagRecord& flag);
	void FlushIfDirty();

	std::string m_dbPath;
	LogCallback m_warnLog;
	std::atomic<bool> m_isOpen{ false };
	bool m_wasQuarantined = false;

	std::unique_ptr<SQLite::Database> m_writerDb;
	std::unique_ptr<SQLite::Database> m_readerDb;
	mutable std::mutex m_readerMutex;

	std::mutex m_idMutex;
	int64_t m_lastPlayId = 0;

	std::mutex m_queueMutex;
	std::condition_variable m_queueCv;
	std::condition_variable m_commitCv;
	std::deque<QueuedOp> m_queue;
	std::atomic<uint64_t> m_enqueuedSeq{ 0 };
	std::atomic<uint64_t> m_committedSeq{ 0 };
	bool m_stopping = false;
	bool m_workerRunning = false;
	std::thread m_worker;
};

#endif
