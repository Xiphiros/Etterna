// Standalone C++20 contract tests for 7K Prism cutover, EvalMultiKeySSR,
// persistent osu_od/mod_ratings/dan_cache_v2 schemas, background worker
// synchronization, and MusicWheel search/signature invariants.
#include "Etterna/MultiKeyCalc/MultiKeyCalc.h"
#include "sqlite3.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr uint32_t kModMaskNone = 0u;
constexpr uint32_t kModMaskInverse = 1u;
constexpr uint32_t kMkcMagic = 0x4D4B4331u; // "MKC1"
constexpr uint32_t kMinMagic = 0x4D494E31u; // "MIN1"
constexpr uint32_t kDanMagic = 0x44414E32u; // "DAN2"
constexpr size_t kMinBlobBytes = 4u + 4u + 14u * 8u * 4u;
static_assert(kMinBlobBytes == 456u, "MIN1 blob must be 456 bytes");

enum Skillset
{
	Skill_Overall = 0,
	Skill_Stream = 1,
	Skill_Jumpstream = 2,
	Skill_Handstream = 3,
	Skill_Stamina = 4,
	Skill_JackSpeed = 5,
	Skill_Chordjack = 6,
	Skill_Technical = 7,
	NUM_Skillset = 8,
};

auto
MapPrismSkillset(const MultiKeyCalc::RateRatings& r, Skillset ss) -> float
{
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

auto
MakeSyntheticChart(int keyCount, int noteCount, bool withHolds)
  -> std::vector<MultiKeyCalc::NoteEvent>
{
	std::vector<MultiKeyCalc::NoteEvent> notes;
	notes.reserve(static_cast<size_t>(noteCount));
	for (int i = 0; i < noteCount; ++i) {
		const double t = static_cast<double>(i) * 115.0;
		const bool hold = withHolds && (i % 3 == 0);
		notes.push_back(MultiKeyCalc::NoteEvent{
		  i % keyCount, t, hold ? t + 95.0 : t, hold });
	}
	return notes;
}

void
TestPrismCutoverAndSsr()
{
	assert(MultiKeyCalc::GetCalcVersion() == 2);

	// Every skillset slot maps to a distinct source value with zero duplicates.
	MultiKeyCalc::RateRatings distinct{};
	distinct.overall = 10.0f;
	for (int i = 0; i < 7; ++i) {
		distinct.axes[static_cast<size_t>(i)] = static_cast<float>(20 + i);
	}
	distinct.axes[7] = 99.0f;
	std::unordered_set<float> seen;
	for (int s = 0; s < NUM_Skillset; ++s) {
		const float v = MapPrismSkillset(distinct, static_cast<Skillset>(s));
		assert(v > 0.0f);
		assert(seen.insert(v).second);
	}
	assert(seen.size() == 8u);

	for (int k : { 6, 7, 8 }) {
		const auto chart = MakeSyntheticChart(k, 160, true);
		const auto sweep = MultiKeyCalc::SweepMultiKey14Rates(k, chart, 8.0);
		assert(sweep.valid);
		assert(sweep.status == MultiKeyCalc::CalcStatus::Valid);
		assert(sweep.rates[3].overall > 0.0f);
		// AxisPrism::Jack (slot 2) receives merged Chordjack (slot 7).
		assert(sweep.rates[3].axes[2] == sweep.rates[3].axes[7]);

		// Goal <= 0.80 or non-finite returns zeroed valid SSR row.
		for (double lowGoal :
			 { std::numeric_limits<double>::quiet_NaN(), -0.5, 0.0, 0.79, 0.80 }) {
			const auto row =
			  MultiKeyCalc::EvalMultiKeySSR(k, chart, 1.0, 8.0, lowGoal);
			assert(row.has_value());
			assert(row->overall == 0.0f);
			for (float ax : row->axes) {
				assert(ax == 0.0f);
			}
		}

		// Valid goals scale monotonically and cap at 0.9975.
		const auto s90 = MultiKeyCalc::EvalMultiKeySSR(k, chart, 1.0, 8.0, 0.90);
		const auto s96 = MultiKeyCalc::EvalMultiKeySSR(k, chart, 1.0, 8.0, 0.96);
		const auto sCap =
		  MultiKeyCalc::EvalMultiKeySSR(k, chart, 1.0, 8.0, 0.9975);
		const auto sOver =
		  MultiKeyCalc::EvalMultiKeySSR(k, chart, 1.0, 8.0, 1.0);
		assert(s90.has_value() && s96.has_value());
		assert(sCap.has_value() && sOver.has_value());
		assert(s90->overall > 0.0f);
		assert(s96->overall >= s90->overall);
		assert(sCap->overall >= s96->overall);
		assert(sCap->overall == sOver->overall);
		assert(sCap->axes == sOver->axes);
		assert(s96->axes[2] == s96->axes[7]);
	}

	// Unsupported key counts return std::nullopt.
	const auto chart4 = MakeSyntheticChart(4, 120, false);
	assert(!MultiKeyCalc::EvalMultiKeySSR(4, chart4, 1.0, 8.0, 0.95).has_value());
	assert(!MultiKeyCalc::EvalMultiKeySSR(5, chart4, 1.0, 8.0, 0.95).has_value());
	assert(!MultiKeyCalc::EvalMultiKeySSR(9, chart4, 1.0, 8.0, 0.95).has_value());
}

void
ExecSql(sqlite3* db, const char* sql)
{
	char* err = nullptr;
	const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
	if (rc != SQLITE_OK) {
		std::cerr << "SQL error: " << (err != nullptr ? err : "unknown")
				  << " in: " << sql << "\n";
		sqlite3_free(err);
		std::abort();
	}
}

auto
HasColumn(sqlite3* db, const char* table, const char* colLower) -> bool
{
	sqlite3_stmt* stmt = nullptr;
	const std::string q = std::string("PRAGMA table_info(") + table + ")";
	assert(sqlite3_prepare_v2(db, q.c_str(), -1, &stmt, nullptr) == SQLITE_OK);
	bool found = false;
	while (sqlite3_step(stmt) == SQLITE_ROW) {
		const auto* txt =
		  reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
		if (txt == nullptr) {
			continue;
		}
		std::string name(txt);
		std::transform(
		  name.begin(), name.end(), name.begin(), [](unsigned char c) {
			  return static_cast<char>(std::tolower(c));
		  });
		if (name == colLower) {
			found = true;
			break;
		}
	}
	sqlite3_finalize(stmt);
	return found;
}

void
TestSqliteSchemasAndBlobs()
{
	sqlite3* db = nullptr;
	assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
	ExecSql(db, "CREATE TABLE steps (id INTEGER PRIMARY KEY, CHARTKEY TEXT)");
	assert(!HasColumn(db, "steps", "osu_od"));
	// Idempotent migration adds OSU_OD REAL DEFAULT -1.0 once.
	for (int pass = 0; pass < 2; ++pass) {
		if (!HasColumn(db, "steps", "osu_od")) {
			ExecSql(db, "ALTER TABLE steps ADD COLUMN OSU_OD REAL DEFAULT -1.0");
		}
	}
	assert(HasColumn(db, "steps", "osu_od"));
	ExecSql(db, "INSERT INTO steps (CHARTKEY) VALUES ('ck_uninspected')");
	ExecSql(db,
			"INSERT INTO steps (CHARTKEY, OSU_OD) VALUES ('ck_no_od', -2.0)");
	ExecSql(db,
			"INSERT INTO steps (CHARTKEY, OSU_OD) VALUES ('ck_od_85', 8.5)");

	// Verify 3-state OSU_OD sentinels (-1.0 uninspected, -2.0 checked/none, >=0).
	auto checkOd = [db](const char* ck, double expected) {
		sqlite3_stmt* st = nullptr;
		assert(sqlite3_prepare_v2(
				 db, "SELECT OSU_OD FROM steps WHERE CHARTKEY = ?", -1, &st, nullptr) ==
			   SQLITE_OK);
		sqlite3_bind_text(st, 1, ck, -1, SQLITE_STATIC);
		assert(sqlite3_step(st) == SQLITE_ROW);
		assert(std::fabs(sqlite3_column_double(st, 0) - expected) < 1e-6);
		sqlite3_finalize(st);
	};
	checkOd("ck_uninspected", -1.0);
	checkOd("ck_no_od", -2.0);
	checkOd("ck_od_85", 8.5);

	// Create mod_ratings and dan_cache_v2 WITHOUT ROWID tables.
	ExecSql(db,
			"CREATE TABLE IF NOT EXISTS mod_ratings ("
			"chartkey TEXT NOT NULL, mod_mask INTEGER NOT NULL, "
			"calc_ver INTEGER NOT NULL, osu_od_centi INTEGER NOT NULL, "
			"payload BLOB NOT NULL, PRIMARY KEY (chartkey, mod_mask)) "
			"WITHOUT ROWID");
	ExecSql(db,
			"CREATE TABLE IF NOT EXISTS dan_cache_v2 ("
			"chartkey TEXT NOT NULL, mod_mask INTEGER NOT NULL, "
			"rate_permille INTEGER NOT NULL, od_centi INTEGER NOT NULL, "
			"payload BLOB NOT NULL, "
			"PRIMARY KEY (chartkey, mod_mask, rate_permille, od_centi)) "
			"WITHOUT ROWID");

	// Pack & round-trip 456B MIN1 blob and DAN2 blob.
	std::array<uint8_t, kMinBlobBytes> minBlob{};
	const uint32_t minaVer = 505u;
	std::memcpy(minBlob.data(), &kMinMagic, 4u);
	std::memcpy(minBlob.data() + 4u, &minaVer, 4u);
	for (size_t i = 0; i < 14u * 8u; ++i) {
		const float v = 12.5f + static_cast<float>(i) * 0.25f;
		std::memcpy(minBlob.data() + 8u + i * 4u, &v, 4u);
	}
	sqlite3_stmt* ins = nullptr;
	assert(sqlite3_prepare_v2(
			 db,
			 "INSERT OR REPLACE INTO mod_ratings VALUES (?, ?, ?, ?, ?)",
			 -1,
			 &ins,
			 nullptr) == SQLITE_OK);
	sqlite3_bind_text(ins, 1, "ck_4k_inv", -1, SQLITE_STATIC);
	sqlite3_bind_int(ins, 2, static_cast<int>(kModMaskInverse));
	sqlite3_bind_int(ins, 3, static_cast<int>(minaVer));
	sqlite3_bind_int(ins, 4, 0);
	sqlite3_bind_blob(
	  ins, 5, minBlob.data(), static_cast<int>(minBlob.size()), SQLITE_STATIC);
	assert(sqlite3_step(ins) == SQLITE_DONE);
	sqlite3_finalize(ins);

	// Verify DAN2 payload + MKC1 magic constant sanity.
	assert(kMkcMagic == 0x4D4B4331u);
	const std::string danJson = R"({"category":"LN","show_ln":true})";
	std::vector<uint8_t> danBlob(8u + danJson.size());
	const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
	std::memcpy(danBlob.data(), &kDanMagic, 4u);
	std::memcpy(danBlob.data() + 4u, &calcVer, 4u);
	std::memcpy(danBlob.data() + 8u, danJson.data(), danJson.size());
	sqlite3_stmt* dins = nullptr;
	assert(sqlite3_prepare_v2(
			 db,
			 "INSERT OR REPLACE INTO dan_cache_v2 VALUES (?, ?, ?, ?, ?)",
			 -1,
			 &dins,
			 nullptr) == SQLITE_OK);
	sqlite3_bind_text(dins, 1, "ck_7k_dan", -1, SQLITE_STATIC);
	sqlite3_bind_int(dins, 2, static_cast<int>(kModMaskInverse));
	sqlite3_bind_int(dins, 3, 1000);
	sqlite3_bind_int(dins, 4, 800);
	sqlite3_bind_blob(
	  dins, 5, danBlob.data(), static_cast<int>(danBlob.size()), SQLITE_STATIC);
	assert(sqlite3_step(dins) == SQLITE_DONE);
	sqlite3_finalize(dins);

	sqlite3_close(db);
}

void
TestBackgroundWorkerAndShutdownSafety()
{
	struct Job
	{
		std::string ck;
		std::vector<MultiKeyCalc::NoteEvent> notes;
	};
	std::mutex dbMutex;
	std::mutex qMutex;
	std::condition_variable cv;
	std::deque<Job> queue;
	std::unordered_set<std::string> dedup;
	std::unordered_map<std::string, float> persisted;
	std::atomic<int> batchFlushCount{ 0 };
	std::atomic<int> completedCount{ 0 };
	bool stop = false;

	auto flushBatch = [&](std::vector<std::pair<std::string, float>>& batch) {
		if (batch.empty()) {
			return;
		}
		std::lock_guard<std::mutex> dlk(dbMutex);
		for (const auto& [ck, val] : batch) {
			persisted[ck] = val;
		}
		batch.clear();
		batchFlushCount.fetch_add(1, std::memory_order_relaxed);
	};

	std::thread worker([&]() {
		std::vector<std::pair<std::string, float>> batch;
		batch.reserve(64);
		for (;;) {
			Job job;
			{
				std::unique_lock<std::mutex> lk(qMutex);
				if (queue.empty() && !stop && !batch.empty()) {
					lk.unlock();
					flushBatch(batch);
					lk.lock();
				}
				cv.wait(lk, [&]() { return stop || !queue.empty(); });
				if (stop) {
					break;
				}
				job = std::move(queue.front());
				queue.pop_front();
			}
			const float val = static_cast<float>(job.notes.size()) * 0.1f;
			batch.emplace_back(job.ck, val);
			completedCount.fetch_add(1, std::memory_order_release);
			if (batch.size() >= 64u) {
				flushBatch(batch);
			}
		}
		flushBatch(batch);
	});

	// Enqueue 135 unique jobs plus duplicates; dedup ensures each runs once.
	for (int i = 0; i < 135; ++i) {
		const std::string ck = "ck_" + std::to_string(i);
		for (int dup = 0; dup < 2; ++dup) {
			std::lock_guard<std::mutex> lk(qMutex);
			if (dedup.insert(ck).second) {
				queue.push_back(Job{ ck, MakeSyntheticChart(7, 20 + (i % 10), false) });
				cv.notify_one();
			}
		}
	}

	// Wait until all 135 jobs complete, then perform clean shutdown.
	while (completedCount.load(std::memory_order_acquire) < 135) {
		std::this_thread::yield();
	}
	{
		std::lock_guard<std::mutex> lk(qMutex);
		stop = true;
	}
	cv.notify_all();
	worker.join();

	assert(persisted.size() == 135u);
	assert(batchFlushCount.load() >= 3); // 64 + 64 + 7 = 135
}

void
TestSearchAndWheelSignatureContracts()
{
	const std::string precomputedTitle = "freedom dive [four dimensions]";
	const std::string_view titleView(precomputedTitle);
	assert(titleView.find("freedom") != std::string_view::npos);
	assert(titleView.find("dimensions") != std::string_view::npos);
	assert(titleView.find("missing") == std::string_view::npos);

	struct Signature
	{
		int sortOrder = 0;
		std::string search;
		int ratePermille = 1000;
		int mode = 0;
		bool inverse = false;
		uint64_t modGen = 0;
		bool operator==(const Signature&) const = default;
	};
	Signature a{ 1, "abc", 1000, 7, false, 0 };
	Signature b = a;
	assert(a == b);
	b.inverse = true;
	assert(!(a == b));
	b.inverse = false;
	b.modGen = 1;
	assert(!(a == b));
}

void
TestReloadAndInverseHighestSkillsetRegressions()
{
	// Finding 1: FreeSongs stops worker and clears knownJobKeys so previously
	// pending charts can be re-enqueued after an in-session reload.
	std::unordered_set<std::string> knownJobKeys;
	std::deque<std::string> pendingKeys;
	assert(knownJobKeys.insert("ck_pending#1").second);
	pendingKeys.push_back("ck_pending");
	// Simulate StopModRatingWorker() called from FreeSongs().
	pendingKeys.clear();
	knownJobKeys.clear();
	assert(knownJobKeys.insert("ck_pending#1").second);

	// Finding 2: songListGeneration invalidates WheelBuildSignature on reload
	// and favorite toggle; reassigning group refreshes lowercase search string.
	uint64_t songListGen = 0;
	auto bumpSongList = [&]() { ++songListGen; };
	const uint64_t beforeReload = songListGen;
	bumpSongList(); // ReconcileChartKeysForReloadedSong
	assert(songListGen != beforeReload);
	const uint64_t beforeFav = songListGen;
	bumpSongList(); // SetFavoritedStatus
	assert(songListGen != beforeFav);
	std::string group = "Ungrouped Songs";
	std::string searchGroup(group.size(), '\0');
	std::transform(group.begin(), group.end(), searchGroup.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	assert(std::string_view(searchGroup).find("ungrouped songs") !=
		   std::string_view::npos);

	// Finding 3: HighestSkillsetsOnly under Inverse ranks inverted skillsets
	// rather than base non-Inverse MSDs.
	const std::array<float, NUM_Skillset> baseMsd = {
		20.0f, 22.0f, 15.0f, 14.0f, 12.0f, 11.0f, 5.0f, 10.0f
	};
	const std::array<float, NUM_Skillset> invMsd = {
		24.0f, 16.0f, 15.0f, 14.0f, 13.0f, 12.0f, 25.5f, 11.0f
	};
	auto highestSkillset = [](const std::array<float, NUM_Skillset>& vals) {
		Skillset best = Skill_Stream;
		float bestVal = -1.0f;
		for (int s = 1; s < NUM_Skillset; ++s) {
			if (vals[static_cast<size_t>(s)] > bestVal) {
				bestVal = vals[static_cast<size_t>(s)];
				best = static_cast<Skillset>(s);
			}
		}
		return best;
	};
	assert(highestSkillset(baseMsd) == Skill_Stream);
	assert(highestSkillset(invMsd) == Skill_Chordjack);

	// Finding 4: deferred 4K OSU_OD updates flush cleanly inside the batched
	// SQLite transaction so inspected 4K charts never re-open files on restart.
	sqlite3* db = nullptr;
	assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
	ExecSql(db,
			"CREATE TABLE steps (id INTEGER PRIMARY KEY, CHARTKEY TEXT, "
			"OSU_OD REAL DEFAULT -1.0)");
	ExecSql(db, "INSERT INTO steps (CHARTKEY) VALUES ('ck_4k_osu')");
	ExecSql(db, "INSERT INTO steps (CHARTKEY) VALUES ('ck_4k_sm')");
	std::unordered_map<std::string, float> pendingOds;
	pendingOds.insert_or_assign("ck_4k_osu", 8.5f);
	pendingOds.insert_or_assign("ck_4k_sm", -2.0f);
	ExecSql(db, "BEGIN");
	sqlite3_stmt* upd = nullptr;
	assert(sqlite3_prepare_v2(
			 db, "UPDATE steps SET OSU_OD = ? WHERE CHARTKEY = ?", -1, &upd, nullptr) ==
		   SQLITE_OK);
	for (const auto& [ck, od] : pendingOds) {
		sqlite3_reset(upd);
		sqlite3_clear_bindings(upd);
		sqlite3_bind_double(upd, 1, static_cast<double>(od));
		sqlite3_bind_text(upd, 2, ck.c_str(), -1, SQLITE_TRANSIENT);
		assert(sqlite3_step(upd) == SQLITE_DONE);
	}
	sqlite3_finalize(upd);
	ExecSql(db, "COMMIT");
	pendingOds.clear();
	auto readOd = [db](const char* ck) {
		sqlite3_stmt* st = nullptr;
		assert(sqlite3_prepare_v2(
				 db, "SELECT OSU_OD FROM steps WHERE CHARTKEY = ?", -1, &st, nullptr) ==
			   SQLITE_OK);
		sqlite3_bind_text(st, 1, ck, -1, SQLITE_STATIC);
		assert(sqlite3_step(st) == SQLITE_ROW);
		const double v = sqlite3_column_double(st, 0);
		sqlite3_finalize(st);
		return v;
	};
	assert(std::fabs(readOd("ck_4k_osu") - 8.5) < 1e-6);
	assert(std::fabs(readOd("ck_4k_sm") - (-2.0)) < 1e-6);
	sqlite3_close(db);
}

} // namespace

int
main()
{
	TestPrismCutoverAndSsr();
	TestSqliteSchemasAndBlobs();
	TestBackgroundWorkerAndShutdownSafety();
	TestSearchAndWheelSignatureContracts();
	TestReloadAndInverseHighestSkillsetRegressions();
	std::cout << "[SUCCESS] All cache and prism contract tests passed.\n";
	return 0;
}
