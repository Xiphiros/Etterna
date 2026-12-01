#include "ProfileStore.h"

#include "Etterna/Models/Training/BenchmarkKeySet.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace {

constexpr int64_t kSnowflakeEpochMs = 1704067200000LL; // 2024-01-01T00:00:00Z
constexpr size_t kMaxBatchOps = 64;

auto
LocalTimeSafe(std::time_t rawTime, std::tm& outTm) -> bool
{
#if defined(_WIN32)
	return localtime_s(&outTm, &rawTime) == 0;
#else
	return localtime_r(&rawTime, &outTm) != nullptr;
#endif
}

auto
FormatYmd(std::chrono::sys_days dayPoint) -> std::string
{
	const std::chrono::year_month_day ymd{ dayPoint };
	char buf[32];
	std::snprintf(buf,
				  sizeof(buf),
				  "%04d-%02u-%02u",
				  static_cast<int>(ymd.year()),
				  static_cast<unsigned>(ymd.month()),
				  static_cast<unsigned>(ymd.day()));
	return std::string(buf);
}

auto
ParseYmd(const std::string& ymdStr, std::chrono::sys_days& outDay) -> bool
{
	int year = 0;
	int month = 0;
	int day = 0;
	if (std::sscanf(ymdStr.c_str(), "%d-%d-%d", &year, &month, &day) != 3) {
		return false;
	}
	if (year < 1900 || year > 9999 || month < 1 || month > 12 || day < 1 ||
		day > 31) {
		return false;
	}
	const std::chrono::year_month_day ymd{
		std::chrono::year{ year } /
		std::chrono::month{ static_cast<unsigned>(month) } /
		std::chrono::day{ static_cast<unsigned>(day) }
	};
	if (!ymd.ok()) {
		return false;
	}
	outDay = std::chrono::sys_days{ ymd };
	return true;
}

auto
LocalTodayDays() -> std::chrono::sys_days
{
	std::tm localTm{};
	if (!LocalTimeSafe(std::time(nullptr), localTm)) {
		return std::chrono::floor<std::chrono::days>(
		  std::chrono::system_clock::now());
	}
	const std::chrono::year_month_day ymd{
		std::chrono::year{ localTm.tm_year + 1900 } /
		std::chrono::month{ static_cast<unsigned>(localTm.tm_mon + 1) } /
		std::chrono::day{ static_cast<unsigned>(localTm.tm_mday) }
	};
	return std::chrono::sys_days{ ymd };
}

constexpr const char* kSchemaSql = R"SQL(
CREATE TABLE IF NOT EXISTS schema_meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
) STRICT, WITHOUT ROWID;

CREATE TABLE IF NOT EXISTS plays (
    play_id           INTEGER PRIMARY KEY,
    score_key         TEXT NOT NULL UNIQUE,
    chart_key         TEXT NOT NULL,
    steps_type        TEXT NOT NULL DEFAULT 'unknown',
    rate_permille     INTEGER NOT NULL,
    played_at         TEXT NOT NULL,
    played_date       TEXT NOT NULL,
    played_epoch      INTEGER NOT NULL,
    played_seconds    REAL NOT NULL DEFAULT 0.0,
    total_notes       INTEGER NOT NULL DEFAULT 0,
    song_offset_us    INTEGER NOT NULL DEFAULT 0,
    global_offset_us  INTEGER NOT NULL DEFAULT 0,
    chart_od_centi    INTEGER NOT NULL DEFAULT -100,
    origin_ruleset_id TEXT NOT NULL DEFAULT 'wife3:j4',
    judge_scale       REAL NOT NULL DEFAULT 1.0,
    mods              TEXT NOT NULL DEFAULT '',
    stage_seed        INTEGER NOT NULL DEFAULT 0,
    no_chord_cohesion INTEGER NOT NULL DEFAULT 0,
    etterna_valid     INTEGER NOT NULL DEFAULT 1,
    used_ds           INTEGER NOT NULL DEFAULT 0,
    has_input_data    INTEGER NOT NULL DEFAULT 0,
    wife_version      INTEGER NOT NULL DEFAULT 3,
    machine_guid      TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TABLE IF NOT EXISTS play_evaluations (
    play_id          INTEGER NOT NULL REFERENCES plays(play_id) ON DELETE CASCADE,
    ruleset_id       TEXT NOT NULL,
    ruleset_version  INTEGER NOT NULL,
    source           TEXT NOT NULL,
    accuracy         REAL NOT NULL,
    ssr_norm_percent REAL NOT NULL DEFAULT 0.0,
    grade            TEXT NOT NULL,
    grade_rank       INTEGER NOT NULL DEFAULT 99,
    lamp             TEXT NOT NULL DEFAULT 'none',
    is_rate_pb       INTEGER NOT NULL DEFAULT 0,
    max_combo        INTEGER NOT NULL DEFAULT 0,
    combo_breaks     INTEGER NOT NULL DEFAULT 0,
    t_w1             INTEGER NOT NULL DEFAULT 0,
    t_w2             INTEGER NOT NULL DEFAULT 0,
    t_w3             INTEGER NOT NULL DEFAULT 0,
    t_w4             INTEGER NOT NULL DEFAULT 0,
    t_w5             INTEGER NOT NULL DEFAULT 0,
    t_miss           INTEGER NOT NULL DEFAULT 0,
    h_held           INTEGER NOT NULL DEFAULT 0,
    h_let_go         INTEGER NOT NULL DEFAULT 0,
    h_missed         INTEGER NOT NULL DEFAULT 0,
    mines_hit        INTEGER NOT NULL DEFAULT 0,
    mean_ms          REAL,
    sd_ms            REAL,
    PRIMARY KEY (play_id, ruleset_id, ruleset_version)
) STRICT, WITHOUT ROWID;
)SQL";

constexpr const char* kSchemaPart2Sql = R"SQL(
CREATE TABLE IF NOT EXISTS play_ratings (
    play_id      INTEGER NOT NULL REFERENCES plays(play_id) ON DELETE CASCADE,
    calc_family  TEXT NOT NULL,
    calc_version INTEGER NOT NULL,
    ruleset_id   TEXT NOT NULL,
    overall      REAL NOT NULL DEFAULT 0.0,
    s1 REAL NOT NULL DEFAULT 0.0, s2 REAL NOT NULL DEFAULT 0.0,
    s3 REAL NOT NULL DEFAULT 0.0, s4 REAL NOT NULL DEFAULT 0.0,
    s5 REAL NOT NULL DEFAULT 0.0, s6 REAL NOT NULL DEFAULT 0.0,
    s7 REAL NOT NULL DEFAULT 0.0, s8 REAL NOT NULL DEFAULT 0.0,
    PRIMARY KEY (play_id, calc_family, calc_version, ruleset_id)
) STRICT, WITHOUT ROWID;

CREATE TABLE IF NOT EXISTS profile_chart_flags (
    chart_key      TEXT PRIMARY KEY,
    is_favorite    INTEGER NOT NULL DEFAULT 0,
    is_permamirror INTEGER NOT NULL DEFAULT 0,
    updated_epoch  INTEGER NOT NULL DEFAULT 0
) STRICT, WITHOUT ROWID;

CREATE INDEX IF NOT EXISTS idx_plays_st_date
    ON plays(steps_type, played_date DESC, played_epoch DESC);
CREATE INDEX IF NOT EXISTS idx_plays_date_epoch
    ON plays(played_date DESC, played_epoch DESC, steps_type);
CREATE INDEX IF NOT EXISTS idx_plays_chart_rate_epoch
    ON plays(chart_key, rate_permille, played_epoch DESC);
CREATE INDEX IF NOT EXISTS idx_evals_pb_recent
    ON play_evaluations(ruleset_id, play_id DESC) WHERE is_rate_pb = 1;
CREATE INDEX IF NOT EXISTS idx_evals_play_ruleset
    ON play_evaluations(play_id, ruleset_id);
CREATE INDEX IF NOT EXISTS idx_ratings_family_overall
    ON play_ratings(calc_family, calc_version, ruleset_id, overall DESC);
CREATE INDEX IF NOT EXISTS idx_flags_favorite
    ON profile_chart_flags(updated_epoch DESC) WHERE is_favorite = 1;
)SQL";

// Lists the benchmark chart keys in a table local to this connection, for the
// queries that leave benchmark charts out. A TEMP table lives outside the
// profile database file, so no stored row or schema changes. It must exist
// before query_only is switched on, because that pragma rejects every write
// transaction, the temp database included.
void
FillBenchmarkKeyTable(SQLite::Database& db)
{
	db.exec("CREATE TEMP TABLE IF NOT EXISTS benchmark_keys ("
			"chart_key TEXT PRIMARY KEY) STRICT, WITHOUT ROWID;");
	SQLite::Transaction tx(db);
	SQLite::Statement insertStmt(
	  db, "INSERT OR IGNORE INTO temp.benchmark_keys(chart_key) VALUES(?1);");
	for (const auto& key : Benchmark::BenchmarkKeys()) {
		insertStmt.bind(1, key);
		insertStmt.exec();
		insertStmt.reset();
	}
	tx.commit();
}

} // namespace

auto
ProfileStore::IsSqliteCorruptError(int errCode) -> bool
{
	if (errCode < 0) {
		return false;
	}
	const int baseCode = errCode & 0xFF;
	return baseCode == SQLITE_CORRUPT || baseCode == SQLITE_NOTADB;
}

auto
ProfileStore::NormalizeStepsTypeFilter(const std::string& raw) -> std::string
{
	size_t start = 0;
	while (start < raw.size() &&
		   std::isspace(static_cast<unsigned char>(raw[start])) != 0) {
		++start;
	}
	size_t end = raw.size();
	while (end > start &&
		   std::isspace(static_cast<unsigned char>(raw[end - 1])) != 0) {
		--end;
	}
	std::string lower;
	lower.reserve(end - start);
	for (size_t i = start; i < end; ++i) {
		lower.push_back(
		  static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i]))));
	}
	if (lower.rfind("stepstype_", 0) == 0) {
		lower.erase(0, 10);
	}
	for (char& ch : lower) {
		if (ch == '_') {
			ch = '-';
		}
	}
	if (lower.empty() || lower == "all" || lower == "invalid") {
		return "";
	}
	if (lower == "4k") {
		return "dance-single";
	}
	if (lower == "6k") {
		return "dance-solo";
	}
	if (lower == "7k") {
		return "kb7-single";
	}
	if (lower == "8k") {
		return "dance-double";
	}
	if (lower == "10k") {
		return "pump-double";
	}
	return lower;
}

auto
ProfileStore::ParseLocalDateTime(const std::string& playedAt,
								 std::string& outDate,
								 int64_t& outEpoch) -> bool
{
	int year = 0;
	int month = 0;
	int day = 0;
	int hour = 0;
	int minute = 0;
	int second = 0;
	int parsed = std::sscanf(playedAt.c_str(),
							 "%d-%d-%d %d:%d:%d",
							 &year,
							 &month,
							 &day,
							 &hour,
							 &minute,
							 &second);
	if (parsed < 3) {
		outDate = "1970-01-01";
		outEpoch = 0;
		return false;
	}
	if (parsed < 6) {
		hour = 0;
		minute = 0;
		second = 0;
	}
	char dateBuf[32];
	std::snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d", year, month, day);
	outDate = dateBuf;

	std::tm t{};
	t.tm_year = year - 1900;
	t.tm_mon = month - 1;
	t.tm_mday = day;
	t.tm_hour = hour;
	t.tm_min = minute;
	t.tm_sec = second;
	t.tm_isdst = -1;
	std::time_t epoch = static_cast<std::time_t>(-1);
	{
		static std::mutex s_mktimeMutex;
		std::lock_guard<std::mutex> lock(s_mktimeMutex);
		epoch = std::mktime(&t);
	}
	outEpoch =
	  (epoch == static_cast<std::time_t>(-1)) ? 0 : static_cast<int64_t>(epoch);
	return true;
}

auto
ProfileStore::ComputeLamp(const std::string& grade,
						  int w1,
						  int w2,
						  int w3,
						  int w4,
						  int w5,
						  int miss,
						  int comboBreaks) -> std::string
{
	if (grade == "Grade_Failed" || grade == "Failed" || grade == "F") {
		return "fail";
	}
	if (grade == "Grade_Invalid" || grade == "Grade_NoData" ||
		grade == "NoData" || grade.empty()) {
		return "none";
	}
	const int effectiveCb = comboBreaks >= 0 ? comboBreaks : (w4 + w5 + miss);
	const int hitCount = w1 + w2 + w3 + w4 + w5;
	if (effectiveCb == 0) {
		if (w3 == 0 && w4 == 0 && w5 == 0 && miss == 0 && (w1 + w2) > 0) {
			return "pfc";
		}
		if (hitCount > 0) {
			return "fc";
		}
		return "clear";
	}
	if (effectiveCb > 0 && effectiveCb <= 9) {
		return "sdcb";
	}
	return "clear";
}

ProfileStore::~ProfileStore()
{
	Close();
}

void
ProfileStore::LogWarn(const std::string& message) const
{
	if (m_warnLog) {
		m_warnLog(message);
	}
}

auto
ProfileStore::NextPlayId(int64_t playedEpochSec) -> int64_t
{
	std::lock_guard<std::mutex> lock(m_idMutex);
	constexpr int64_t kMaxEpochSec = INT64_MAX / 1000LL;
	constexpr int64_t kMaxRelMs = (INT64_MAX >> 22) - (1LL << 20);
	const int64_t clampedSec =
	  std::clamp<int64_t>(playedEpochSec, 0LL, kMaxEpochSec);
	const int64_t epochMs = clampedSec * 1000LL;
	const int64_t relMs = epochMs > kSnowflakeEpochMs
							? std::min(epochMs - kSnowflakeEpochMs, kMaxRelMs)
							: 0LL;
	const int64_t baseId = relMs << 22;
	int64_t id = baseId;
	if (id <= m_lastPlayId) {
		id = m_lastPlayId + 1;
	}
	if (id <= 0) {
		id = 1;
	}
	m_lastPlayId = id;
	return id;
}

void
ProfileStore::ConfigureWriterPragmas()
{
	m_writerDb->exec("PRAGMA busy_timeout=5000;");
	m_writerDb->exec("PRAGMA journal_mode=WAL;");
	m_writerDb->exec("PRAGMA synchronous=NORMAL;");
	m_writerDb->exec("PRAGMA foreign_keys=ON;");
	m_writerDb->exec("PRAGMA temp_store=MEMORY;");
	m_writerDb->exec("PRAGMA cache_size=-16384;");
	m_writerDb->exec("PRAGMA mmap_size=67108864;");
}

void
ProfileStore::ConfigureReaderPragmas()
{
	m_readerDb->exec("PRAGMA busy_timeout=5000;");
	// Changing temp_store drops existing temp tables, so it precedes the fill;
	// query_only follows it.
	m_readerDb->exec("PRAGMA temp_store=MEMORY;");
	m_readerDb->exec("PRAGMA cache_size=-8192;");
	try {
		FillBenchmarkKeyTable(*m_readerDb);
	} catch (const std::exception& e) {
		LogWarn("Failed to list benchmark charts for profile db queries: " +
				std::string(e.what()));
	}
	m_readerDb->exec("PRAGMA query_only=ON;");
}

void
ProfileStore::EnsureSchema()
{
	m_writerDb->exec(kSchemaSql);
	m_writerDb->exec(kSchemaPart2Sql);
	SQLite::Statement metaStmt(
	  *m_writerDb,
	  "INSERT OR IGNORE INTO schema_meta(key, value) VALUES('schema_version', "
	  "?1);");
	metaStmt.bind(1, std::to_string(kSchemaVersion));
	metaStmt.exec();

	SQLite::Statement maxIdStmt(*m_writerDb,
								"SELECT COALESCE(MAX(play_id), 0) FROM plays;");
	if (maxIdStmt.executeStep()) {
		std::lock_guard<std::mutex> lock(m_idMutex);
		m_lastPlayId = maxIdStmt.getColumn(0).getInt64();
	}
}

auto
ProfileStore::QuarantineCorruptFile(const std::string& resolvedDbPath) -> bool
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path dbPath(resolvedDbPath);
	if (fs::exists(dbPath, ec)) {
		const auto unixTs = static_cast<long long>(std::time(nullptr));
		std::string corruptStr =
		  resolvedDbPath + ".corrupt." + std::to_string(unixTs);
		for (int suffix = 1; fs::exists(fs::path(corruptStr), ec); ++suffix) {
			corruptStr = resolvedDbPath + ".corrupt." + std::to_string(unixTs) +
						 "." + std::to_string(suffix);
		}
		fs::rename(dbPath, fs::path(corruptStr), ec);
		if (ec) {
			LogWarn("Failed to quarantine corrupt profile db '" +
					resolvedDbPath + "' to '" + corruptStr +
					"': " + ec.message());
			return false;
		}
		LogWarn("Quarantined corrupt profile db '" + resolvedDbPath + "' to '" +
				corruptStr + "'");
	}
	fs::remove(fs::path(resolvedDbPath + "-wal"), ec);
	fs::remove(fs::path(resolvedDbPath + "-shm"), ec);
	return true;
}

auto
ProfileStore::OpenConnectionsAndSchema(const std::string& resolvedDbPath)
  -> bool
{
	namespace fs = std::filesystem;
	const fs::path dbPath(resolvedDbPath);
	if (dbPath.has_parent_path()) {
		std::error_code ec;
		fs::create_directories(dbPath.parent_path(), ec);
	}
	{
		std::error_code ec;
		if (fs::exists(dbPath, ec) && !ec) {
			const auto sz = fs::file_size(dbPath, ec);
			if (!ec && sz > 0 && sz < 100) {
				throw SQLite::Exception("Truncated SQLite header",
										SQLITE_NOTADB);
			}
		}
	}
	m_writerDb = std::make_unique<SQLite::Database>(
	  resolvedDbPath,
	  SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE | SQLITE_OPEN_FULLMUTEX);
	ConfigureWriterPragmas();
	EnsureSchema();

	{
		std::lock_guard<std::mutex> readerLock(m_readerMutex);
		m_readerDb = std::make_unique<SQLite::Database>(
		  resolvedDbPath, SQLite::OPEN_READONLY | SQLITE_OPEN_FULLMUTEX);
		ConfigureReaderPragmas();
	}
	return true;
}

auto
ProfileStore::Open(const std::string& resolvedDbPath, LogCallback warnLog)
  -> bool
{
	Close();
	m_warnLog = std::move(warnLog);
	m_dbPath = resolvedDbPath;
	m_wasQuarantined = false;

	bool opened = false;
	try {
		opened = OpenConnectionsAndSchema(resolvedDbPath);
	} catch (const SQLite::Exception& e) {
		{
			std::lock_guard<std::mutex> readerLock(m_readerMutex);
			m_readerDb.reset();
		}
		m_writerDb.reset();
		if (IsSqliteCorruptError(e.getErrorCode())) {
			LogWarn("Profile db '" + resolvedDbPath +
					"' reported corruption (" + std::string(e.what()) + ")");
			if (QuarantineCorruptFile(resolvedDbPath)) {
				m_wasQuarantined = true;
				try {
					opened = OpenConnectionsAndSchema(resolvedDbPath);
				} catch (const std::exception& retryErr) {
					std::lock_guard<std::mutex> readerLock(m_readerMutex);
					m_readerDb.reset();
					m_writerDb.reset();
					LogWarn("Failed to reopen profile db after quarantine: " +
							std::string(retryErr.what()));
					return false;
				}
			} else {
				return false;
			}
		} else {
			LogWarn("Failed to open profile db '" + resolvedDbPath +
					"': " + std::string(e.what()));
			return false;
		}
	} catch (const std::exception& e) {
		{
			std::lock_guard<std::mutex> readerLock(m_readerMutex);
			m_readerDb.reset();
		}
		m_writerDb.reset();
		LogWarn("Failed to open profile db '" + resolvedDbPath +
				"': " + std::string(e.what()));
		return false;
	}

	if (!opened) {
		return false;
	}

	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		m_stopping = false;
		m_workerRunning = true;
		m_enqueuedSeq.store(0, std::memory_order_release);
		m_committedSeq.store(0, std::memory_order_release);
		m_queue.clear();
	}
	m_isOpen.store(true, std::memory_order_release);
	m_worker = std::thread(&ProfileStore::WorkerLoop, this);
	return true;
}

void
ProfileStore::Close()
{
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		m_stopping = true;
	}
	m_queueCv.notify_all();
	if (m_worker.joinable()) {
		m_worker.join();
	}
	m_isOpen.store(false, std::memory_order_release);

	{
		std::lock_guard<std::mutex> readerLock(m_readerMutex);
		m_readerDb.reset();
	}
	if (m_writerDb) {
		try {
			m_writerDb->exec("PRAGMA wal_checkpoint(TRUNCATE);");
		} catch (const std::exception& e) {
			LogWarn("Failed to checkpoint profile db WAL on close: " +
					std::string(e.what()));
		}
		m_writerDb.reset();
	}
}

auto
ProfileStore::EnqueueInternal(ProfileStoreWriteOp op) -> uint64_t
{
	std::lock_guard<std::mutex> lock(m_queueMutex);
	if (m_stopping || !m_workerRunning ||
		!m_isOpen.load(std::memory_order_acquire)) {
		return 0;
	}
	const uint64_t seq =
	  m_enqueuedSeq.fetch_add(1, std::memory_order_acq_rel) + 1;
	m_queue.push_back(QueuedOp{ seq, std::move(op) });
	m_queueCv.notify_one();
	return seq;
}

auto
ProfileStore::EnqueueUpsertPlay(PlayUpsertRecord record) -> uint64_t
{
	return EnqueueInternal(ProfileStoreOpUpsertPlay{ std::move(record) });
}

auto
ProfileStore::EnqueueMarkInputData(std::string scoreKey, bool hasInputData)
  -> uint64_t
{
	return EnqueueInternal(
	  ProfileStoreOpMarkInputData{ std::move(scoreKey), hasInputData });
}

auto
ProfileStore::EnqueueUpsertRatingsBatch(
  std::vector<RatingByScoreKeyRecord> ratings) -> uint64_t
{
	if (ratings.empty()) {
		return m_enqueuedSeq.load(std::memory_order_acquire);
	}
	return EnqueueInternal(
	  ProfileStoreOpUpsertRatingsBatch{ std::move(ratings) });
}

auto
ProfileStore::EnqueueUpsertEvaluation(std::string scoreKey,
									  PlayEvaluationRecord evaluation)
  -> uint64_t
{
	return EnqueueInternal(ProfileStoreOpUpsertEvaluation{
	  std::move(scoreKey), std::move(evaluation) });
}

auto
ProfileStore::EnqueueSetChartFlag(ChartFlagRecord flag) -> uint64_t
{
	return EnqueueInternal(ProfileStoreOpSetChartFlag{ std::move(flag) });
}

auto
ProfileStore::EnqueueBackfillStepsTypes(
  std::vector<std::pair<std::string, std::string>> updates) -> uint64_t
{
	if (updates.empty()) {
		return m_enqueuedSeq.load(std::memory_order_acquire);
	}
	return EnqueueInternal(
	  ProfileStoreOpBackfillStepsTypes{ std::move(updates) });
}

void
ProfileStore::Flush(uint64_t minSeq)
{
	std::unique_lock<std::mutex> lock(m_queueMutex);
	const uint64_t latest = m_enqueuedSeq.load(std::memory_order_acquire);
	const uint64_t target =
	  (minSeq == UINT64_MAX) ? latest : std::min(minSeq, latest);
	m_commitCv.wait(lock, [&]() {
		return m_committedSeq.load(std::memory_order_acquire) >= target ||
			   !m_workerRunning;
	});
}

void
ProfileStore::FlushIfDirty()
{
	if (m_committedSeq.load(std::memory_order_acquire) <
		m_enqueuedSeq.load(std::memory_order_acquire)) {
		Flush();
	}
}

auto
ProfileStore::ImportBatchSync(std::vector<PlayUpsertRecord> records,
							  std::vector<ChartFlagRecord> flags,
							  bool markXmlImportCompleted) -> bool
{
	if (!IsOpen()) {
		return false;
	}
	const uint64_t seq = EnqueueInternal(ProfileStoreOpImportBatch{
	  std::move(records), std::move(flags), markXmlImportCompleted });
	if (seq == 0) {
		return false;
	}
	Flush(seq);
	if (markXmlImportCompleted) {
		return IsXmlImportCompleted();
	}
	return true;
}

void
ProfileStore::WorkerLoop()
{
	std::vector<QueuedOp> batch;
	batch.reserve(kMaxBatchOps);

	while (true) {
		batch.clear();
		{
			std::unique_lock<std::mutex> lock(m_queueMutex);
			m_queueCv.wait(lock,
						   [&]() { return m_stopping || !m_queue.empty(); });
			if (m_queue.empty() && m_stopping) {
				m_workerRunning = false;
				m_commitCv.notify_all();
				return;
			}
			while (!m_queue.empty() && batch.size() < kMaxBatchOps) {
				const bool isImport =
				  std::holds_alternative<ProfileStoreOpImportBatch>(
					m_queue.front().op);
				if (isImport && !batch.empty()) {
					break;
				}
				batch.push_back(std::move(m_queue.front()));
				m_queue.pop_front();
				if (isImport) {
					break;
				}
			}
		}

		if (batch.empty()) {
			continue;
		}
		const uint64_t lastSeq = batch.back().seq;
		try {
			SQLite::Transaction tx(*m_writerDb);
			for (const auto& item : batch) {
				ExecuteOp(item.op);
			}
			tx.commit();
		} catch (const std::exception& e) {
			LogWarn("ProfileStore batch write failed: " +
					std::string(e.what()));
			if (batch.size() > 1) {
				for (const auto& item : batch) {
					try {
						SQLite::Transaction singleTx(*m_writerDb);
						ExecuteOp(item.op);
						singleTx.commit();
					} catch (const std::exception& singleErr) {
						LogWarn("ProfileStore single write failed: " +
								std::string(singleErr.what()));
					}
				}
			}
		}
		{
			std::lock_guard<std::mutex> lock(m_queueMutex);
			m_committedSeq.store(lastSeq, std::memory_order_release);
		}
		m_commitCv.notify_all();
	}
}

void
ProfileStore::ApplyUpsertEvaluation(int64_t playId,
									const PlayEvaluationRecord& eval)
{
	SQLite::Statement stmt(
	  *m_writerDb,
	  "INSERT INTO play_evaluations ("
	  " play_id, ruleset_id, ruleset_version, source, accuracy, "
	  " ssr_norm_percent, grade, grade_rank, lamp, is_rate_pb, max_combo, "
	  " combo_breaks, t_w1, t_w2, t_w3, t_w4, t_w5, t_miss, h_held, "
	  " h_let_go, h_missed, mines_hit, mean_ms, sd_ms"
	  ") VALUES ("
	  " ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12,"
	  " ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23, ?24"
	  ") ON CONFLICT(play_id, ruleset_id, ruleset_version) DO UPDATE SET"
	  " source = excluded.source,"
	  " accuracy = excluded.accuracy,"
	  " ssr_norm_percent = excluded.ssr_norm_percent,"
	  " grade = excluded.grade,"
	  " grade_rank = excluded.grade_rank,"
	  " lamp = excluded.lamp,"
	  " is_rate_pb = excluded.is_rate_pb,"
	  " max_combo = excluded.max_combo,"
	  " combo_breaks = excluded.combo_breaks,"
	  " t_w1 = excluded.t_w1, t_w2 = excluded.t_w2, t_w3 = excluded.t_w3,"
	  " t_w4 = excluded.t_w4, t_w5 = excluded.t_w5, t_miss = excluded.t_miss,"
	  " h_held = excluded.h_held, h_let_go = excluded.h_let_go,"
	  " h_missed = excluded.h_missed, mines_hit = excluded.mines_hit,"
	  " mean_ms = excluded.mean_ms, sd_ms = excluded.sd_ms;");
	stmt.bind(1, playId);
	stmt.bind(2, eval.rulesetId);
	stmt.bind(3, eval.rulesetVersion);
	stmt.bind(4, eval.source);
	stmt.bind(5, eval.accuracy);
	stmt.bind(6, eval.ssrNormPercent);
	stmt.bind(7, eval.grade);
	stmt.bind(8, eval.gradeRank);
	stmt.bind(9, eval.lamp);
	stmt.bind(10, eval.isRatePb ? 1 : 0);
	stmt.bind(11, eval.maxCombo);
	stmt.bind(12, eval.comboBreaks);
	stmt.bind(13, eval.tW1);
	stmt.bind(14, eval.tW2);
	stmt.bind(15, eval.tW3);
	stmt.bind(16, eval.tW4);
	stmt.bind(17, eval.tW5);
	stmt.bind(18, eval.tMiss);
	stmt.bind(19, eval.hHeld);
	stmt.bind(20, eval.hLetGo);
	stmt.bind(21, eval.hMissed);
	stmt.bind(22, eval.minesHit);
	if (eval.meanMs.has_value()) {
		stmt.bind(23, *eval.meanMs);
	} else {
		stmt.bind(23);
	}
	if (eval.sdMs.has_value()) {
		stmt.bind(24, *eval.sdMs);
	} else {
		stmt.bind(24);
	}
	stmt.exec();
}

void
ProfileStore::ApplyUpsertRating(int64_t playId, const PlayRatingRecord& rating)
{
	SQLite::Statement stmt(
	  *m_writerDb,
	  "INSERT INTO play_ratings ("
	  " play_id, calc_family, calc_version, ruleset_id, overall,"
	  " s1, s2, s3, s4, s5, s6, s7, s8"
	  ") VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13)"
	  " ON CONFLICT(play_id, calc_family, calc_version, ruleset_id) DO UPDATE "
	  "SET overall = excluded.overall,"
	  " s1 = excluded.s1, s2 = excluded.s2, s3 = excluded.s3, s4 = excluded.s4,"
	  " s5 = excluded.s5, s6 = excluded.s6, s7 = excluded.s7, s8 = "
	  "excluded.s8;");
	stmt.bind(1, playId);
	stmt.bind(2, rating.calcFamily);
	stmt.bind(3, rating.calcVersion);
	stmt.bind(4, rating.rulesetId);
	stmt.bind(5, rating.overall);
	for (int i = 0; i < 8; ++i) {
		stmt.bind(6 + i, rating.skillsets[static_cast<size_t>(i)]);
	}
	stmt.exec();
}

void
ProfileStore::RecomputeRatePb(const std::string& chartKey,
							  int ratePermille,
							  const std::string& rulesetId)
{
	SQLite::Statement clearStmt(
	  *m_writerDb,
	  "UPDATE play_evaluations SET is_rate_pb = 0 "
	  "WHERE ruleset_id = ?1 AND is_rate_pb = 1 AND play_id IN ("
	  " SELECT play_id FROM plays WHERE chart_key = ?2 AND rate_permille = ?3"
	  ");");
	clearStmt.bind(1, rulesetId);
	clearStmt.bind(2, chartKey);
	clearStmt.bind(3, ratePermille);
	clearStmt.exec();

	SQLite::Statement bestStmt(
	  *m_writerDb,
	  "SELECT e.play_id, e.ruleset_version "
	  "FROM play_evaluations e "
	  "JOIN plays p ON p.play_id = e.play_id "
	  "WHERE p.chart_key = ?1 AND p.rate_permille = ?2 AND e.ruleset_id = ?3 "
	  "ORDER BY (CASE WHEN e.grade != 'Grade_Failed' AND e.lamp != 'fail' "
	  "   THEN 1 ELSE 0 END) DESC, "
	  " e.ssr_norm_percent DESC, e.accuracy DESC, p.played_epoch DESC, "
	  " p.play_id DESC "
	  "LIMIT 1;");
	bestStmt.bind(1, chartKey);
	bestStmt.bind(2, ratePermille);
	bestStmt.bind(3, rulesetId);
	if (bestStmt.executeStep()) {
		const int64_t bestPlayId = bestStmt.getColumn(0).getInt64();
		const int bestVersion = bestStmt.getColumn(1).getInt();
		SQLite::Statement setStmt(
		  *m_writerDb,
		  "UPDATE play_evaluations SET is_rate_pb = 1 "
		  "WHERE play_id = ?1 AND ruleset_id = ?2 AND ruleset_version = ?3;");
		setStmt.bind(1, bestPlayId);
		setStmt.bind(2, rulesetId);
		setStmt.bind(3, bestVersion);
		setStmt.exec();
	}
}

void
ProfileStore::ApplyChartFlag(const ChartFlagRecord& flag)
{
	if (flag.chartKey.empty()) {
		return;
	}
	if (flag.isFavorite.has_value() && flag.isPermaMirror.has_value()) {
		SQLite::Statement stmt(
		  *m_writerDb,
		  "INSERT INTO profile_chart_flags("
		  " chart_key, is_favorite, is_permamirror, updated_epoch"
		  ") VALUES(?1, ?2, ?3, ?4) "
		  "ON CONFLICT(chart_key) DO UPDATE SET "
		  " is_favorite = excluded.is_favorite, "
		  " is_permamirror = excluded.is_permamirror, "
		  " updated_epoch = excluded.updated_epoch;");
		stmt.bind(1, flag.chartKey);
		stmt.bind(2, *flag.isFavorite ? 1 : 0);
		stmt.bind(3, *flag.isPermaMirror ? 1 : 0);
		stmt.bind(4, flag.updatedEpoch);
		stmt.exec();
	} else if (flag.isFavorite.has_value()) {
		SQLite::Statement stmt(
		  *m_writerDb,
		  "INSERT INTO profile_chart_flags("
		  " chart_key, is_favorite, is_permamirror, updated_epoch"
		  ") VALUES(?1, ?2, 0, ?3) "
		  "ON CONFLICT(chart_key) DO UPDATE SET "
		  " is_favorite = excluded.is_favorite, "
		  " updated_epoch = excluded.updated_epoch;");
		stmt.bind(1, flag.chartKey);
		stmt.bind(2, *flag.isFavorite ? 1 : 0);
		stmt.bind(3, flag.updatedEpoch);
		stmt.exec();
	} else if (flag.isPermaMirror.has_value()) {
		SQLite::Statement stmt(
		  *m_writerDb,
		  "INSERT INTO profile_chart_flags("
		  " chart_key, is_favorite, is_permamirror, updated_epoch"
		  ") VALUES(?1, 0, ?2, ?3) "
		  "ON CONFLICT(chart_key) DO UPDATE SET "
		  " is_permamirror = excluded.is_permamirror, "
		  " updated_epoch = excluded.updated_epoch;");
		stmt.bind(1, flag.chartKey);
		stmt.bind(2, *flag.isPermaMirror ? 1 : 0);
		stmt.bind(3, flag.updatedEpoch);
		stmt.exec();
	}
}

void
ProfileStore::ApplyUpsertPlay(const PlayUpsertRecord& record, bool recomputePb)
{
	if (record.scoreKey.empty() || record.chartKey.empty()) {
		return;
	}
	std::string playedDate = record.playedDate;
	int64_t playedEpoch = record.playedEpoch;
	if (playedDate.empty() || (playedEpoch == 0 && !record.playedAt.empty())) {
		std::string parsedDate;
		int64_t parsedEpoch = 0;
		if (ParseLocalDateTime(record.playedAt, parsedDate, parsedEpoch)) {
			if (playedDate.empty()) {
				playedDate = parsedDate;
			}
			if (playedEpoch == 0) {
				playedEpoch = parsedEpoch;
			}
		} else if (playedDate.empty()) {
			playedDate = "1970-01-01";
		}
	}

	std::string prevChartKey;
	int prevRatePermille = 0;
	bool hadPrevPlay = false;
	if (recomputePb) {
		SQLite::Statement prevStmt(
		  *m_writerDb,
		  "SELECT chart_key, rate_permille FROM plays WHERE score_key = ?1;");
		prevStmt.bind(1, record.scoreKey);
		if (prevStmt.executeStep()) {
			prevChartKey = prevStmt.getColumn(0).getString();
			prevRatePermille = prevStmt.getColumn(1).getInt();
			hadPrevPlay = true;
		}
	}

	const int64_t candidatePlayId = NextPlayId(playedEpoch);
	SQLite::Statement stmt(
	  *m_writerDb,
	  "INSERT INTO plays ("
	  " play_id, score_key, chart_key, steps_type, rate_permille, played_at,"
	  " played_date, played_epoch, played_seconds, total_notes, song_offset_us,"
	  " global_offset_us, chart_od_centi, origin_ruleset_id, judge_scale, mods,"
	  " stage_seed, no_chord_cohesion, etterna_valid, used_ds, has_input_data,"
	  " wife_version, machine_guid"
	  ") VALUES ("
	  " ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15,"
	  " ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23"
	  ") ON CONFLICT(score_key) DO UPDATE SET"
	  " chart_key = excluded.chart_key,"
	  " steps_type = CASE WHEN excluded.steps_type = 'unknown' AND "
	  "   plays.steps_type != 'unknown' THEN plays.steps_type "
	  "   ELSE excluded.steps_type END,"
	  " rate_permille = excluded.rate_permille,"
	  " played_at = excluded.played_at,"
	  " played_date = excluded.played_date,"
	  " played_epoch = excluded.played_epoch,"
	  " played_seconds = excluded.played_seconds,"
	  " total_notes = excluded.total_notes,"
	  " song_offset_us = excluded.song_offset_us,"
	  " global_offset_us = excluded.global_offset_us,"
	  " chart_od_centi = excluded.chart_od_centi,"
	  " origin_ruleset_id = excluded.origin_ruleset_id,"
	  " judge_scale = excluded.judge_scale,"
	  " mods = excluded.mods,"
	  " stage_seed = excluded.stage_seed,"
	  " no_chord_cohesion = excluded.no_chord_cohesion,"
	  " etterna_valid = excluded.etterna_valid,"
	  " used_ds = excluded.used_ds,"
	  " has_input_data = MAX(plays.has_input_data, excluded.has_input_data),"
	  " wife_version = excluded.wife_version,"
	  " machine_guid = excluded.machine_guid "
	  "RETURNING play_id;");

	stmt.bind(1, candidatePlayId);
	stmt.bind(2, record.scoreKey);
	stmt.bind(3, record.chartKey);
	stmt.bind(4, record.stepsType.empty() ? "unknown" : record.stepsType);
	stmt.bind(5, record.ratePermille);
	stmt.bind(6, record.playedAt);
	stmt.bind(7, playedDate);
	stmt.bind(8, playedEpoch);
	stmt.bind(9, record.playedSeconds);
	stmt.bind(10, record.totalNotes);
	stmt.bind(11, record.songOffsetUs);
	stmt.bind(12, record.globalOffsetUs);
	stmt.bind(13, record.chartOdCenti);
	stmt.bind(14, record.originRulesetId);
	stmt.bind(15, record.judgeScale);
	stmt.bind(16, record.mods);
	stmt.bind(17, record.stageSeed);
	stmt.bind(18, record.noChordCohesion ? 1 : 0);
	stmt.bind(19, record.etternaValid ? 1 : 0);
	stmt.bind(20, record.usedDs ? 1 : 0);
	stmt.bind(21, record.hasInputData ? 1 : 0);
	stmt.bind(22, record.wifeVersion);
	stmt.bind(23, record.machineGuid);

	int64_t actualPlayId = candidatePlayId;
	if (stmt.executeStep()) {
		actualPlayId = stmt.getColumn(0).getInt64();
	}

	std::set<std::string> touchedRulesets;
	for (const auto& eval : record.evaluations) {
		ApplyUpsertEvaluation(actualPlayId, eval);
		if (recomputePb) {
			touchedRulesets.insert(eval.rulesetId);
		}
	}
	for (const auto& rating : record.ratings) {
		ApplyUpsertRating(actualPlayId, rating);
	}
	if (recomputePb) {
		const bool movedGroup =
		  hadPrevPlay && (prevChartKey != record.chartKey ||
						  prevRatePermille != record.ratePermille);
		if (movedGroup) {
			SQLite::Statement rsStmt(
			  *m_writerDb,
			  "SELECT DISTINCT ruleset_id FROM play_evaluations "
			  "WHERE play_id = ?1;");
			rsStmt.bind(1, actualPlayId);
			while (rsStmt.executeStep()) {
				touchedRulesets.insert(rsStmt.getColumn(0).getString());
			}
		}
		for (const auto& rsId : touchedRulesets) {
			RecomputeRatePb(record.chartKey, record.ratePermille, rsId);
			if (movedGroup) {
				RecomputeRatePb(prevChartKey, prevRatePermille, rsId);
			}
		}
	}
}

void
ProfileStore::ExecuteOp(const ProfileStoreWriteOp& op)
{
	if (const auto* imp = std::get_if<ProfileStoreOpImportBatch>(&op)) {
		int64_t existingCount = 0;
		{
			SQLite::Statement cntStmt(*m_writerDb,
									  "SELECT COUNT(*) FROM plays;");
			if (cntStmt.executeStep()) {
				existingCount = cntStmt.getColumn(0).getInt64();
			}
		}
		const bool wasEmpty = (existingCount == 0);

		std::vector<size_t> order(imp->records.size());
		bool hasDuplicateScoreKeys = false;
		{
			std::unordered_set<std::string> seenKeys;
			seenKeys.reserve(imp->records.size());
			for (size_t i = 0; i < order.size(); ++i) {
				order[i] = i;
				const auto& sk = imp->records[i].scoreKey;
				if (!sk.empty() && !seenKeys.insert(sk).second) {
					hasDuplicateScoreKeys = true;
				}
			}
		}
		std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
			const auto& ra = imp->records[a];
			const auto& rb = imp->records[b];
			if (ra.playedEpoch != rb.playedEpoch) {
				return ra.playedEpoch < rb.playedEpoch;
			}
			return ra.scoreKey < rb.scoreKey;
		});

		const bool useFastEmptyPb = wasEmpty && !hasDuplicateScoreKeys;

		using PbKey = std::tuple<std::string, int, std::string>;
		struct PbWinner
		{
			size_t orderIdx = 0;
			size_t evalIdx = 0;
			bool passed = false;
			double ssrNorm = -1e9;
			double accuracy = -1e9;
			int64_t playedEpoch = INT64_MIN;
		};
		std::map<PbKey, PbWinner> bestByKey;
		std::set<PbKey> touchedKeys;

		if (useFastEmptyPb) {
			for (size_t oi = 0; oi < order.size(); ++oi) {
				const auto& rec = imp->records[order[oi]];
				if (rec.scoreKey.empty() || rec.chartKey.empty()) {
					continue;
				}
				for (size_t ei = 0; ei < rec.evaluations.size(); ++ei) {
					const auto& ev = rec.evaluations[ei];
					const PbKey key{ rec.chartKey,
									 rec.ratePermille,
									 ev.rulesetId };
					const bool passed =
					  (ev.grade != "Grade_Failed" && ev.lamp != "fail");
					const PbWinner cand{ oi,		  ei,
										 passed,	  ev.ssrNormPercent,
										 ev.accuracy, rec.playedEpoch };
					auto it = bestByKey.find(key);
					if (it == bestByKey.end() ||
						std::tie(cand.passed,
								 cand.ssrNorm,
								 cand.accuracy,
								 cand.playedEpoch,
								 cand.orderIdx) >
						  std::tie(it->second.passed,
								   it->second.ssrNorm,
								   it->second.accuracy,
								   it->second.playedEpoch,
								   it->second.orderIdx)) {
						bestByKey[key] = cand;
					}
				}
			}
		}

		for (size_t oi = 0; oi < order.size(); ++oi) {
			if (useFastEmptyPb) {
				PlayUpsertRecord copy = imp->records[order[oi]];
				for (size_t ei = 0; ei < copy.evaluations.size(); ++ei) {
					const PbKey key{ copy.chartKey,
									 copy.ratePermille,
									 copy.evaluations[ei].rulesetId };
					auto it = bestByKey.find(key);
					copy.evaluations[ei].isRatePb =
					  (it != bestByKey.end() && it->second.orderIdx == oi &&
					   it->second.evalIdx == ei);
				}
				ApplyUpsertPlay(copy, false);
			} else {
				const auto& rec = imp->records[order[oi]];
				ApplyUpsertPlay(rec, false);
				for (const auto& ev : rec.evaluations) {
					touchedKeys.emplace(
					  rec.chartKey, rec.ratePermille, ev.rulesetId);
				}
			}
		}
		if (!useFastEmptyPb) {
			for (const auto& [ck, ratePm, rsId] : touchedKeys) {
				RecomputeRatePb(ck, ratePm, rsId);
			}
		}
		for (const auto& flag : imp->flags) {
			ApplyChartFlag(flag);
		}
		if (imp->markXmlImportCompleted) {
			m_writerDb->exec("INSERT INTO schema_meta(key, value) "
							 "VALUES('xml_import_completed', '1') "
							 "ON CONFLICT(key) DO UPDATE SET value = '1';");
		}
		return;
	}

	if (const auto* up = std::get_if<ProfileStoreOpUpsertPlay>(&op)) {
		ApplyUpsertPlay(up->record, true);
		return;
	}

	if (const auto* mark = std::get_if<ProfileStoreOpMarkInputData>(&op)) {
		SQLite::Statement stmt(
		  *m_writerDb,
		  "UPDATE plays SET has_input_data = ?1 WHERE score_key = ?2;");
		stmt.bind(1, mark->hasInputData ? 1 : 0);
		stmt.bind(2, mark->scoreKey);
		stmt.exec();
		return;
	}

	if (const auto* batch =
		  std::get_if<ProfileStoreOpUpsertRatingsBatch>(&op)) {
		SQLite::Statement findStmt(
		  *m_writerDb, "SELECT play_id FROM plays WHERE score_key = ?1;");
		for (const auto& item : batch->ratings) {
			findStmt.reset();
			findStmt.clearBindings();
			findStmt.bind(1, item.scoreKey);
			if (findStmt.executeStep()) {
				ApplyUpsertRating(findStmt.getColumn(0).getInt64(),
								  item.rating);
			}
		}
		return;
	}

	if (const auto* evOp = std::get_if<ProfileStoreOpUpsertEvaluation>(&op)) {
		SQLite::Statement findStmt(
		  *m_writerDb,
		  "SELECT play_id, chart_key, rate_permille FROM plays WHERE "
		  "score_key = ?1;");
		findStmt.bind(1, evOp->scoreKey);
		if (findStmt.executeStep()) {
			const int64_t playId = findStmt.getColumn(0).getInt64();
			const std::string ck = findStmt.getColumn(1).getString();
			const int ratePm = findStmt.getColumn(2).getInt();
			ApplyUpsertEvaluation(playId, evOp->evaluation);
			RecomputeRatePb(ck, ratePm, evOp->evaluation.rulesetId);
		}
		return;
	}

	if (const auto* flagOp = std::get_if<ProfileStoreOpSetChartFlag>(&op)) {
		ApplyChartFlag(flagOp->flag);
		return;
	}

	if (const auto* bf = std::get_if<ProfileStoreOpBackfillStepsTypes>(&op)) {
		SQLite::Statement stmt(
		  *m_writerDb,
		  "UPDATE plays SET steps_type = ?1 "
		  "WHERE chart_key = ?2 AND steps_type = 'unknown';");
		for (const auto& [ck, st] : bf->updates) {
			if (ck.empty() || st.empty() || st == "unknown") {
				continue;
			}
			stmt.reset();
			stmt.clearBindings();
			stmt.bind(1, st);
			stmt.bind(2, ck);
			stmt.exec();
		}
	}
}

auto
ProfileStore::GetSchemaMeta(const std::string& key)
  -> std::optional<std::string>
{
	if (!IsOpen()) {
		return std::nullopt;
	}
	FlushIfDirty();
	std::lock_guard<std::mutex> lock(m_readerMutex);
	if (!m_readerDb) {
		return std::nullopt;
	}
	try {
		SQLite::Statement stmt(*m_readerDb,
							   "SELECT value FROM schema_meta WHERE key = ?1;");
		stmt.bind(1, key);
		if (stmt.executeStep()) {
			return stmt.getColumn(0).getString();
		}
	} catch (const std::exception& e) {
		LogWarn("ProfileStore::GetSchemaMeta failed: " + std::string(e.what()));
	}
	return std::nullopt;
}

auto
ProfileStore::IsXmlImportCompleted() -> bool
{
	const auto val = GetSchemaMeta("xml_import_completed");
	return val.has_value() && *val == "1";
}

auto
ProfileStore::QueryUnknownStepsTypeChartKeys() -> std::vector<std::string>
{
	std::vector<std::string> result;
	if (!IsOpen()) {
		return result;
	}
	FlushIfDirty();
	std::lock_guard<std::mutex> lock(m_readerMutex);
	if (!m_readerDb) {
		return result;
	}
	try {
		SQLite::Statement stmt(
		  *m_readerDb,
		  "SELECT DISTINCT chart_key FROM plays WHERE steps_type = 'unknown';");
		while (stmt.executeStep()) {
			result.push_back(stmt.getColumn(0).getString());
		}
	} catch (const std::exception& e) {
		LogWarn("ProfileStore::QueryUnknownStepsTypeChartKeys failed: " +
				std::string(e.what()));
	}
	return result;
}

auto
ProfileStore::QueryCachedEvaluation(const std::string& scoreKey,
									const std::string& rulesetId,
									int rulesetVersion)
  -> std::optional<PlayEvaluationRecord>
{
	if (!IsOpen() || scoreKey.empty() || rulesetId.empty()) {
		return std::nullopt;
	}
	FlushIfDirty();
	std::lock_guard<std::mutex> lock(m_readerMutex);
	if (!m_readerDb) {
		return std::nullopt;
	}
	try {
		SQLite::Statement stmt(
		  *m_readerDb,
		  "SELECT e.source, e.accuracy, e.ssr_norm_percent, e.grade, "
		  " e.grade_rank, e.lamp, e.is_rate_pb, e.max_combo, e.combo_breaks, "
		  " e.t_w1, e.t_w2, e.t_w3, e.t_w4, e.t_w5, e.t_miss, e.h_held, "
		  " e.h_let_go, e.h_missed, e.mines_hit, e.mean_ms, e.sd_ms "
		  "FROM play_evaluations e "
		  "JOIN plays p ON p.play_id = e.play_id "
		  "WHERE p.score_key = ?1 AND e.ruleset_id = ?2 "
		  "  AND e.ruleset_version = ?3;");
		stmt.bind(1, scoreKey);
		stmt.bind(2, rulesetId);
		stmt.bind(3, rulesetVersion);
		if (stmt.executeStep()) {
			PlayEvaluationRecord rec;
			rec.rulesetId = rulesetId;
			rec.rulesetVersion = rulesetVersion;
			rec.source = stmt.getColumn(0).getString();
			rec.accuracy = stmt.getColumn(1).getDouble();
			rec.ssrNormPercent = stmt.getColumn(2).getDouble();
			rec.grade = stmt.getColumn(3).getString();
			rec.gradeRank = stmt.getColumn(4).getInt();
			rec.lamp = stmt.getColumn(5).getString();
			rec.isRatePb = stmt.getColumn(6).getInt() != 0;
			rec.maxCombo = stmt.getColumn(7).getInt();
			rec.comboBreaks = stmt.getColumn(8).getInt();
			rec.tW1 = stmt.getColumn(9).getInt();
			rec.tW2 = stmt.getColumn(10).getInt();
			rec.tW3 = stmt.getColumn(11).getInt();
			rec.tW4 = stmt.getColumn(12).getInt();
			rec.tW5 = stmt.getColumn(13).getInt();
			rec.tMiss = stmt.getColumn(14).getInt();
			rec.hHeld = stmt.getColumn(15).getInt();
			rec.hLetGo = stmt.getColumn(16).getInt();
			rec.hMissed = stmt.getColumn(17).getInt();
			rec.minesHit = stmt.getColumn(18).getInt();
			if (!stmt.getColumn(19).isNull()) {
				rec.meanMs = stmt.getColumn(19).getDouble();
			}
			if (!stmt.getColumn(20).isNull()) {
				rec.sdMs = stmt.getColumn(20).getDouble();
			}
			return rec;
		}
	} catch (const std::exception& e) {
		LogWarn("ProfileStore::QueryCachedEvaluation failed: " +
				std::string(e.what()));
	}
	return std::nullopt;
}

auto
ProfileStore::QueryDailyActivity(int weeks,
								 const std::string& stepsType,
								 const std::string& todayOverride)
  -> DailyActivityReport
{
	DailyActivityReport report;
	report.weeks = std::clamp(weeks, 1, 104);
	const int totalDays = report.weeks * 7;

	std::chrono::sys_days todayDay = LocalTodayDays();
	if (!todayOverride.empty()) {
		std::chrono::sys_days parsed;
		if (ParseYmd(todayOverride, parsed)) {
			todayDay = parsed;
		}
	}
	const std::chrono::sys_days startDay =
	  todayDay - std::chrono::days(totalDays - 1);
	report.startDate = FormatYmd(startDay);
	report.endDate = FormatYmd(todayDay);
	report.days.resize(static_cast<size_t>(totalDays));
	for (int i = 0; i < totalDays; ++i) {
		report.days[static_cast<size_t>(i)].date =
		  FormatYmd(startDay + std::chrono::days(i));
	}

	if (!IsOpen()) {
		return report;
	}
	FlushIfDirty();

	const std::string normSt = NormalizeStepsTypeFilter(stepsType);
	std::unordered_map<std::string, DailyActivityDay> byDate;
	{
		std::lock_guard<std::mutex> lock(m_readerMutex);
		if (!m_readerDb) {
			return report;
		}
		try {
			SQLite::Statement stmt(
			  *m_readerDb,
			  "SELECT p.played_date, "
			  " COUNT(*) AS play_count, "
			  " COALESCE(SUM(p.played_seconds), 0.0) AS active_seconds, "
			  " COALESCE(SUM(p.total_notes), 0) AS total_notes, "
			  " COALESCE(SUM(CASE WHEN e.is_rate_pb = 1 THEN 1 ELSE 0 END), "
			  "   0) AS pb_count "
			  "FROM plays p "
			  "LEFT JOIN play_evaluations e "
			  "  ON e.play_id = p.play_id AND e.ruleset_id = 'wife3:j4' "
			  "  AND e.ruleset_version = 1 "
			  "WHERE p.played_date >= ?1 AND p.played_date <= ?2 "
			  "  AND (?3 = '' OR p.steps_type = ?3) "
			  "GROUP BY p.played_date "
			  "ORDER BY p.played_date ASC;");
			stmt.bind(1, report.startDate);
			stmt.bind(2, report.endDate);
			stmt.bind(3, normSt);
			while (stmt.executeStep()) {
				DailyActivityDay row;
				row.date = stmt.getColumn(0).getString();
				row.playCount = stmt.getColumn(1).getInt();
				row.activeSeconds = stmt.getColumn(2).getDouble();
				row.totalNotes = stmt.getColumn(3).getInt64();
				row.pbCount = stmt.getColumn(4).getInt();
				byDate.emplace(row.date, std::move(row));
			}
		} catch (const std::exception& e) {
			LogWarn("ProfileStore::QueryDailyActivity failed: " +
					std::string(e.what()));
			return report;
		}
	}

	int runStreak = 0;
	for (auto& d : report.days) {
		auto it = byDate.find(d.date);
		if (it != byDate.end()) {
			d = it->second;
		}
		report.totalPlays += d.playCount;
		report.activeSeconds += d.activeSeconds;
		report.totalNotes += d.totalNotes;
		if (d.playCount > report.maxDailyPlays) {
			report.maxDailyPlays = d.playCount;
		}
		if (d.playCount > 0) {
			++report.activeDays;
			++runStreak;
			if (runStreak > report.longestStreak) {
				report.longestStreak = runStreak;
			}
		} else {
			runStreak = 0;
		}
	}

	int idx = static_cast<int>(report.days.size()) - 1;
	if (idx >= 0 && report.days[static_cast<size_t>(idx)].playCount == 0) {
		--idx;
	}
	int current = 0;
	while (idx >= 0 && report.days[static_cast<size_t>(idx)].playCount > 0) {
		++current;
		--idx;
	}
	report.currentStreak = current;
	return report;
}

auto
ProfileStore::QueryRecentPBs(int limit,
							 const std::string& stepsType,
							 const std::string& rulesetId)
  -> std::vector<RecentPBEntry>
{
	std::vector<RecentPBEntry> results;
	if (!IsOpen()) {
		return results;
	}
	FlushIfDirty();

	const int clampedLimit = std::clamp(limit, 1, 100);
	const std::string normSt = NormalizeStepsTypeFilter(stepsType);
	const std::string effectiveRs = rulesetId.empty() ? "wife3:j4" : rulesetId;

	std::lock_guard<std::mutex> lock(m_readerMutex);
	if (!m_readerDb) {
		return results;
	}
	try {
		SQLite::Statement stmt(
		  *m_readerDb,
		  "SELECT p.play_id, p.score_key, p.chart_key, p.steps_type, "
		  " p.rate_permille, p.played_at, p.played_epoch, p.has_input_data, "
		  " e.ruleset_id, "
		  " COALESCE((SELECT ew.accuracy FROM play_evaluations ew "
		  "   WHERE ew.play_id = p.play_id AND ew.ruleset_id = 'wife3:j4' "
		  "   ORDER BY ew.ruleset_version DESC LIMIT 1), e.accuracy) "
		  "   AS wife_score, "
		  " e.accuracy, e.ssr_norm_percent, e.grade, e.lamp, e.max_combo, "
		  " e.combo_breaks, "
		  " COALESCE("
		  "   (SELECT r.overall FROM play_ratings r "
		  "    WHERE r.play_id = p.play_id "
		  "      AND r.calc_family IN ('proj7k','prism','multikey') "
		  "      AND r.ruleset_id = 'wife3:j4' "
		  "    ORDER BY r.calc_version DESC LIMIT 1), "
		  "   (SELECT r.overall FROM play_ratings r "
		  "    WHERE r.play_id = p.play_id AND r.calc_family = 'minacalc' "
		  "      AND r.ruleset_id = 'wife3:j4' "
		  "    ORDER BY r.calc_version DESC LIMIT 1), "
		  "   0.0) AS overall_ssr, "
		  " COALESCE("
		  "   (SELECT r.calc_family FROM play_ratings r "
		  "    WHERE r.play_id = p.play_id "
		  "      AND r.calc_family IN ('proj7k','prism','multikey') "
		  "      AND r.ruleset_id = 'wife3:j4' "
		  "    ORDER BY r.calc_version DESC LIMIT 1), "
		  "   (SELECT r.calc_family FROM play_ratings r "
		  "    WHERE r.play_id = p.play_id AND r.calc_family = 'minacalc' "
		  "      AND r.ruleset_id = 'wife3:j4' "
		  "    ORDER BY r.calc_version DESC LIMIT 1), "
		  "   '') AS calc_family "
		  "FROM play_evaluations e "
		  "JOIN plays p ON p.play_id = e.play_id "
		  "WHERE e.ruleset_id = ?1 AND e.is_rate_pb = 1 "
		  "  AND e.grade != 'Grade_Failed' AND e.lamp != 'fail' "
		  "  AND (?2 = '' OR p.steps_type = ?2) "
		  // Benchmark charts are practice drills whose ratings are not
		  // comparable with songs. The filter sits in the WHERE clause so
		  // LIMIT counts only the rows that are returned.
		  "  AND p.chart_key NOT IN (SELECT chart_key FROM "
		  "temp.benchmark_keys) "
		  "ORDER BY p.played_epoch DESC, p.play_id DESC "
		  "LIMIT ?3;");
		stmt.bind(1, effectiveRs);
		stmt.bind(2, normSt);
		stmt.bind(3, clampedLimit);
		while (stmt.executeStep()) {
			RecentPBEntry entry;
			entry.playId = stmt.getColumn(0).getInt64();
			entry.scoreKey = stmt.getColumn(1).getString();
			entry.chartKey = stmt.getColumn(2).getString();
			entry.stepsType = stmt.getColumn(3).getString();
			entry.ratePermille = stmt.getColumn(4).getInt();
			entry.playedAt = stmt.getColumn(5).getString();
			entry.playedEpoch = stmt.getColumn(6).getInt64();
			entry.hasInputData = stmt.getColumn(7).getInt() != 0;
			entry.rulesetId = stmt.getColumn(8).getString();
			entry.wifeScore = stmt.getColumn(9).getDouble();
			entry.rulesetScore = stmt.getColumn(10).getDouble();
			entry.ssrNormPercent = stmt.getColumn(11).getDouble();
			entry.grade = stmt.getColumn(12).getString();
			entry.lamp = stmt.getColumn(13).getString();
			entry.maxCombo = stmt.getColumn(14).getInt();
			entry.comboBreaks = stmt.getColumn(15).getInt();
			entry.overallSsr = stmt.getColumn(16).getDouble();
			entry.calcFamily = stmt.getColumn(17).getString();
			results.push_back(std::move(entry));
		}
	} catch (const std::exception& e) {
		LogWarn("ProfileStore::QueryRecentPBs failed: " +
				std::string(e.what()));
	}
	return results;
}

auto
ProfileStore::QueryJumpBackInCandidates(int limit, const std::string& stepsType)
  -> std::vector<JumpBackInCandidate>
{
	std::vector<JumpBackInCandidate> results;
	if (!IsOpen()) {
		return results;
	}
	FlushIfDirty();

	const int clampedLimit = std::clamp(limit, 1, 24);
	const int fetchLimit = clampedLimit * 4;
	const std::string normSt = NormalizeStepsTypeFilter(stepsType);
	std::unordered_set<std::string> seenChartKeys;

	std::lock_guard<std::mutex> lock(m_readerMutex);
	if (!m_readerDb) {
		return results;
	}
	try {
		SQLite::Statement recentStmt(
		  *m_readerDb,
		  "WITH recent AS ("
		  "  SELECT chart_key, COUNT(*) AS play_count, "
		  "         MAX(played_epoch) AS last_played_epoch "
		  "  FROM plays "
		  "  WHERE (?1 = '' OR steps_type = ?1) "
		  // Benchmark charts are practice drills whose ratings are not
		  // comparable with songs. The filter precedes GROUP BY and LIMIT
		  // so the limit counts only the charts that are returned.
		  "    AND chart_key NOT IN (SELECT chart_key FROM "
		  "temp.benchmark_keys) "
		  "  GROUP BY chart_key "
		  "  ORDER BY last_played_epoch DESC "
		  "  LIMIT ?2"
		  ") "
		  "SELECT r.chart_key, "
		  " (SELECT p2.steps_type FROM plays p2 "
		  "  WHERE p2.chart_key = r.chart_key "
		  "    AND (?1 = '' OR p2.steps_type = ?1) "
		  "  ORDER BY p2.played_epoch DESC, p2.play_id DESC LIMIT 1) AS st, "
		  " r.play_count, "
		  " r.last_played_epoch, "
		  " (SELECT p2.played_at FROM plays p2 "
		  "  WHERE p2.chart_key = r.chart_key "
		  "    AND (?1 = '' OR p2.steps_type = ?1) "
		  "  ORDER BY p2.played_epoch DESC, p2.play_id DESC LIMIT 1) "
		  "   AS last_played_at, "
		  " COALESCE((SELECT MAX(CASE WHEN e.grade != 'Grade_Failed' "
		  "     AND e.lamp != 'fail' THEN e.accuracy ELSE 0.0 END) "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = r.chart_key), 0.0) AS best_score, "
		  " COALESCE((SELECT e.grade "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = r.chart_key "
		  "   ORDER BY e.grade_rank ASC, e.accuracy DESC LIMIT 1), "
		  "   'Grade_Invalid') AS best_grade, "
		  " COALESCE((SELECT e.lamp "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = r.chart_key "
		  "   ORDER BY CASE e.lamp WHEN 'pfc' THEN 5 WHEN 'fc' THEN 4 "
		  "     WHEN 'sdcb' THEN 3 WHEN 'clear' THEN 2 WHEN 'fail' THEN 1 "
		  "     ELSE 0 END DESC LIMIT 1), 'none') AS best_lamp, "
		  " COALESCE((SELECT f.is_favorite FROM profile_chart_flags f "
		  "   WHERE f.chart_key = r.chart_key), 0) AS is_favorite "
		  "FROM recent r "
		  "ORDER BY r.last_played_epoch DESC;");
		recentStmt.bind(1, normSt);
		recentStmt.bind(2, fetchLimit);
		while (recentStmt.executeStep()) {
			JumpBackInCandidate c;
			c.chartKey = recentStmt.getColumn(0).getString();
			c.stepsType = recentStmt.getColumn(1).getString();
			c.playCount = recentStmt.getColumn(2).getInt();
			c.lastPlayedEpoch = recentStmt.getColumn(3).getInt64();
			c.lastPlayedAt = recentStmt.getColumn(4).getString();
			c.bestScore = recentStmt.getColumn(5).getDouble();
			c.bestGrade = recentStmt.getColumn(6).getString();
			c.lamp = recentStmt.getColumn(7).getString();
			c.isFavorite = recentStmt.getColumn(8).getInt() != 0;
			seenChartKeys.insert(c.chartKey);
			results.push_back(std::move(c));
		}

		SQLite::Statement favStmt(
		  *m_readerDb,
		  "WITH favs AS ("
		  "  SELECT chart_key, updated_epoch "
		  "  FROM profile_chart_flags "
		  "  WHERE is_favorite = 1 "
		  // Same rule as above: filter before LIMIT.
		  "    AND chart_key NOT IN (SELECT chart_key FROM "
		  "temp.benchmark_keys) "
		  "  ORDER BY updated_epoch DESC, chart_key ASC "
		  "  LIMIT ?1"
		  ") "
		  "SELECT f.chart_key, "
		  " COALESCE((SELECT p2.steps_type FROM plays p2 "
		  "   WHERE p2.chart_key = f.chart_key "
		  "   ORDER BY p2.played_epoch DESC, p2.play_id DESC LIMIT 1), "
		  "   'unknown') AS st, "
		  " (SELECT COUNT(*) FROM plays p2 "
		  "   WHERE p2.chart_key = f.chart_key) AS play_count, "
		  " COALESCE((SELECT MAX(p2.played_epoch) FROM plays p2 "
		  "   WHERE p2.chart_key = f.chart_key), 0) AS last_played_epoch, "
		  " COALESCE((SELECT p2.played_at FROM plays p2 "
		  "   WHERE p2.chart_key = f.chart_key "
		  "   ORDER BY p2.played_epoch DESC, p2.play_id DESC LIMIT 1), '') "
		  "   AS last_played_at, "
		  " COALESCE((SELECT MAX(CASE WHEN e.grade != 'Grade_Failed' "
		  "     AND e.lamp != 'fail' THEN e.accuracy ELSE 0.0 END) "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = f.chart_key), 0.0) AS best_score, "
		  " COALESCE((SELECT e.grade "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = f.chart_key "
		  "   ORDER BY e.grade_rank ASC, e.accuracy DESC LIMIT 1), "
		  "   'Grade_Invalid') AS best_grade, "
		  " COALESCE((SELECT e.lamp "
		  "   FROM plays p3 JOIN play_evaluations e "
		  "     ON e.play_id = p3.play_id AND e.ruleset_id = 'wife3:j4' "
		  "   WHERE p3.chart_key = f.chart_key "
		  "   ORDER BY CASE e.lamp WHEN 'pfc' THEN 5 WHEN 'fc' THEN 4 "
		  "     WHEN 'sdcb' THEN 3 WHEN 'clear' THEN 2 WHEN 'fail' THEN 1 "
		  "     ELSE 0 END DESC LIMIT 1), 'none') AS best_lamp "
		  "FROM favs f "
		  "ORDER BY f.updated_epoch DESC, f.chart_key ASC;");
		favStmt.bind(1, fetchLimit);
		while (favStmt.executeStep()) {
			const std::string ck = favStmt.getColumn(0).getString();
			if (seenChartKeys.find(ck) != seenChartKeys.end()) {
				continue;
			}
			const std::string st = favStmt.getColumn(1).getString();
			if (!normSt.empty() && st != "unknown" && st != normSt) {
				continue;
			}
			JumpBackInCandidate c;
			c.chartKey = ck;
			c.stepsType = st;
			c.playCount = favStmt.getColumn(2).getInt();
			c.lastPlayedEpoch = favStmt.getColumn(3).getInt64();
			c.lastPlayedAt = favStmt.getColumn(4).getString();
			c.bestScore = favStmt.getColumn(5).getDouble();
			c.bestGrade = favStmt.getColumn(6).getString();
			c.lamp = favStmt.getColumn(7).getString();
			c.isFavorite = true;
			seenChartKeys.insert(ck);
			results.push_back(std::move(c));
		}
	} catch (const std::exception& e) {
		LogWarn("ProfileStore::QueryJumpBackInCandidates failed: " +
				std::string(e.what()));
	}
	return results;
}
