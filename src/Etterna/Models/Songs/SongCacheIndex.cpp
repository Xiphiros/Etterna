#include "Etterna/Globals/global.h"
#include "RageUtil/File/RageFileManager.h"
#include "Core/Services/Locator.hpp"
#include "RageUtil/Utils/RageUtil.h"
#include "RageUtil/Misc/RageThreads.h"
#include "Etterna/Models/NoteData/NoteData.h"
#include "Etterna/Singletons/GameManager.h"
#include "Etterna/Models/Songs/Song.h"
#include "SongCacheIndex.h"
#include "OsuCacheRefresh.h"
#include "SongCacheRepair.h"
#include "arch/LoadingWindow/LoadingWindow.h"
#include "Etterna/Globals/SpecialFiles.h"
#include "Etterna/MinaCalc/MinaCalc.h"
#include "Etterna/Models/Misc/CommonMetrics.h"
#include "Etterna/Models/StepsAndStyles/Steps.h"
#include "Etterna/Models/NoteLoaders/NotesLoaderSSC.h"
#include "Etterna/Models/NoteWriters/NotesWriterSSC.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <SQLiteCpp/Column.h>
#include "sqlite3.h"
#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <numeric>
#include <set>
#include <thread>

/*
 * A quick explanation of song cache hashes: Each song has two hashes; a hash of
 * the song path, and a hash of the song directory.  The former is
 * Song::GetCacheFilePath; it stays the same if the contents of the directory
 * change.  The latter is GetHashForDirectory(m_sSongDir), and changes on each
 * modification.
 *
 * The file hash is used as the cache filename.  We don't want to use the
 * directory hash: if we do that, then we'll write a new cache file every time
 * the song changes, and they'll accumulate or we'll have to be careful to
 * delete them.
 *
 * The directory hash is stored in here, indexed by the song path, and used to
 * determine if a song has changed.
 *
 * Another advantage of this system is that we can load songs from cache given
 * only their path; we don't have to actually look in the directory (to find out
 * the directory hash) in order to find the cache file.
 */
const std::string CACHE_DB = SpecialFiles::CACHE_DIR + "cache.db";
const unsigned int CACHE_DB_VERSION = 248;

SongCacheIndex* SONGINDEX; // global and accessible from anywhere in our program

namespace {

// Row names in the loader_versions table.
constexpr const char* kOsuLoaderName = "osu";
constexpr const char* kChartRowCheckName = "chart-row-check";

constexpr uint32_t kMultiKeyBlobMagic = 0x4D4B4331u; // "MKC1"
constexpr size_t kMultiKeyBlobBytes =
  sizeof(uint32_t) + sizeof(double) +
  static_cast<size_t>(MultiKeyCalc::kRateCount) *
	(1u + static_cast<size_t>(MultiKeyCalc::kAxisCount)) * sizeof(float);

using MultiKeyBlob = std::array<uint8_t, kMultiKeyBlobBytes>;

MultiKeyBlob
PackMultiKeyBlob(const StepsMultiKeyCache& cache)
{
	MultiKeyBlob buf{};
	size_t off = 0;
	auto append = [&](const void* src, size_t n) {
		std::memcpy(buf.data() + off, src, n);
		off += n;
	};
	append(&kMultiKeyBlobMagic, sizeof(kMultiKeyBlobMagic));
	append(&cache.lnRatio, sizeof(cache.lnRatio));
	for (int i = 0; i < MultiKeyCalc::kRateCount; ++i) {
		append(&cache.rates[i].overall, sizeof(float));
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			append(&cache.rates[i].axes[a], sizeof(float));
		}
	}
	return buf;
}

bool
IsSqliteCorruptError(int errCode)
{
	if (errCode < 0) {
		return false;
	}
	const int baseCode = errCode & 0xFF;
	return baseCode == SQLITE_CORRUPT || baseCode == SQLITE_NOTADB;
}

bool
UnpackMultiKeyBlob(const void* data,
				   int bytes,
				   int32_t calcVer,
				   float osuOd,
				   StepsMultiKeyCache& out)
{
	if (calcVer != MultiKeyCalc::GetCalcVersion()) {
		return false;
	}
	if (bytes == 0) {
		StepsMultiKeyCache sentinel;
		sentinel.valid = false;
		sentinel.populated = true;
		sentinel.calcVer = calcVer;
		sentinel.osuOd = std::isfinite(osuOd) ? osuOd : -1.0f;
		out = sentinel;
		return true;
	}
	if (data == nullptr || bytes != static_cast<int>(kMultiKeyBlobBytes)) {
		return false;
	}
	const auto* ptr = static_cast<const uint8_t*>(data);
	size_t off = 0;
	auto read = [&](void* dst, size_t n) {
		std::memcpy(dst, ptr + off, n);
		off += n;
	};
	uint32_t magic = 0;
	read(&magic, sizeof(magic));
	if (magic != kMultiKeyBlobMagic) {
		return false;
	}
	StepsMultiKeyCache tmp;
	tmp.valid = true;
	tmp.populated = true;
	tmp.calcVer = calcVer;
	tmp.osuOd = std::isfinite(osuOd) ? osuOd : -1.0f;
	read(&tmp.lnRatio, sizeof(tmp.lnRatio));
	if (!std::isfinite(tmp.lnRatio)) {
		return false;
	}
	for (int i = 0; i < MultiKeyCalc::kRateCount; ++i) {
		read(&tmp.rates[i].overall, sizeof(float));
		if (!std::isfinite(tmp.rates[i].overall)) {
			return false;
		}
		for (int a = 0; a < MultiKeyCalc::kAxisCount; ++a) {
			read(&tmp.rates[i].axes[a], sizeof(float));
			if (!std::isfinite(tmp.rates[i].axes[a])) {
				return false;
			}
		}
	}
	out = tmp;
	return true;
}

constexpr uint32_t kMinaModBlobMagic = 0x4D494E31u; // "MIN1"
constexpr size_t kMinaModBlobBytes =
  sizeof(uint32_t) + sizeof(uint32_t) +
  static_cast<size_t>(MultiKeyCalc::kRateCount) *
	static_cast<size_t>(NUM_Skillset) * sizeof(float);
static_assert(kMinaModBlobBytes == 456u, "MIN1 blob must be 456 bytes");

using MinaModBlob = std::array<uint8_t, kMinaModBlobBytes>;

MinaModBlob
PackMinaModBlob(const StepsModRatingCache& cache)
{
	MinaModBlob buf{};
	size_t off = 0;
	auto append = [&](const void* src, size_t n) {
		std::memcpy(buf.data() + off, src, n);
		off += n;
	};
	const auto calcVer = static_cast<uint32_t>(cache.calcVer);
	append(&kMinaModBlobMagic, sizeof(kMinaModBlobMagic));
	append(&calcVer, sizeof(calcVer));
	for (int r = 0; r < MultiKeyCalc::kRateCount; ++r) {
		for (int s = 0; s < NUM_Skillset; ++s) {
			append(&cache.minaRates[r][s], sizeof(float));
		}
	}
	return buf;
}

bool
UnpackModRatingBlob(const void* data,
					int bytes,
					int32_t calcVer,
					int32_t osuOdCenti,
					StepsModRatingCache& out)
{
	if (bytes == 0) {
		StepsModRatingCache sentinel;
		sentinel.populated = true;
		sentinel.valid = false;
		sentinel.calcVer = calcVer;
		sentinel.osuOdCenti = osuOdCenti;
		out = sentinel;
		return true;
	}
	if (data == nullptr || bytes < static_cast<int>(sizeof(uint32_t))) {
		return false;
	}
	uint32_t magic = 0;
	std::memcpy(&magic, data, sizeof(magic));
	if (magic == kMultiKeyBlobMagic) {
		StepsMultiKeyCache mk;
		const float odFloat =
		  osuOdCenti >= 0 ? static_cast<float>(osuOdCenti) / 100.0f : -1.0f;
		if (!UnpackMultiKeyBlob(data, bytes, calcVer, odFloat, mk)) {
			return false;
		}
		StepsModRatingCache res;
		res.populated = true;
		res.valid = mk.valid;
		res.isMultiKey = true;
		res.calcVer = calcVer;
		res.osuOdCenti = osuOdCenti;
		res.multiKey = mk;
		out = res;
		return true;
	}
	if (magic != kMinaModBlobMagic ||
		bytes != static_cast<int>(kMinaModBlobBytes) ||
		calcVer != GetCalcVersion()) {
		return false;
	}
	const auto* ptr = static_cast<const uint8_t*>(data);
	uint32_t blobVer = 0;
	std::memcpy(&blobVer, ptr + sizeof(uint32_t), sizeof(blobVer));
	if (static_cast<int32_t>(blobVer) != calcVer) {
		return false;
	}
	StepsModRatingCache res;
	res.populated = true;
	res.valid = true;
	res.isMultiKey = false;
	res.calcVer = calcVer;
	res.osuOdCenti = osuOdCenti;
	size_t off = sizeof(uint32_t) * 2;
	for (int r = 0; r < MultiKeyCalc::kRateCount; ++r) {
		for (int s = 0; s < NUM_Skillset; ++s) {
			float v = 0.0f;
			std::memcpy(&v, ptr + off, sizeof(float));
			off += sizeof(float);
			if (!std::isfinite(v)) {
				return false;
			}
			res.minaRates[r][s] = v;
		}
	}
	out = res;
	return true;
}

void
WriteDanBadgeJson(rapidjson::Writer<rapidjson::StringBuffer>& w,
				  const MultiKeyCalc::DanBadge& b)
{
	w.StartObject();
	w.Key("has_value");
	w.Bool(b.has_value);
	w.Key("raw_level");
	w.Double(std::isfinite(b.raw_level) ? b.raw_level : 0.0);
	w.Key("symbol_key");
	w.String(b.symbol_key.c_str(),
			 static_cast<rapidjson::SizeType>(b.symbol_key.size()));
	w.Key("display_symbol");
	w.String(b.display_symbol.c_str(),
			 static_cast<rapidjson::SizeType>(b.display_symbol.size()));
	w.Key("modifier");
	w.String(b.modifier.c_str(),
			 static_cast<rapidjson::SizeType>(b.modifier.size()));
	w.Key("full_title");
	w.String(b.full_title.c_str(),
			 static_cast<rapidjson::SizeType>(b.full_title.size()));
	w.Key("clear_floor");
	w.Double(std::isfinite(b.clear_floor) ? b.clear_floor : 0.0);
	w.EndObject();
}

bool
ReadDanBadgeJson(const rapidjson::Value& v, MultiKeyCalc::DanBadge& out)
{
	if (!v.IsObject()) {
		return false;
	}
	MultiKeyCalc::DanBadge b;
	if (!v.HasMember("has_value") || !v["has_value"].IsBool()) {
		return false;
	}
	b.has_value = v["has_value"].GetBool();
	if (!b.has_value) {
		out = b;
		return true;
	}
	if (v.HasMember("raw_level") && v["raw_level"].IsNumber()) {
		b.raw_level = v["raw_level"].GetDouble();
	}
	if (v.HasMember("symbol_key") && v["symbol_key"].IsString()) {
		b.symbol_key = v["symbol_key"].GetString();
	}
	if (v.HasMember("display_symbol") && v["display_symbol"].IsString()) {
		b.display_symbol = v["display_symbol"].GetString();
	}
	if (v.HasMember("modifier") && v["modifier"].IsString()) {
		b.modifier = v["modifier"].GetString();
	}
	if (v.HasMember("full_title") && v["full_title"].IsString()) {
		b.full_title = v["full_title"].GetString();
	}
	if (v.HasMember("clear_floor") && v["clear_floor"].IsNumber()) {
		b.clear_floor = v["clear_floor"].GetDouble();
	}
	out = b;
	return true;
}

std::string
SerializeDanEstimateJson(const MultiKeyCalc::DanEstimate& est)
{
	if (!est.valid) {
		return R"({"valid":false})";
	}
	rapidjson::StringBuffer sb;
	rapidjson::Writer<rapidjson::StringBuffer> w(sb);
	w.StartObject();
	w.Key("category");
	w.String(est.category.c_str(),
			 static_cast<rapidjson::SizeType>(est.category.size()));
	w.Key("ln_ratio");
	w.Double(std::isfinite(est.ln_ratio) ? est.ln_ratio : 0.0);
	w.Key("show_ln");
	w.Bool(est.show_ln);
	w.Key("sunny_sr");
	w.Double(std::isfinite(est.sunny_sr) ? est.sunny_sr : 0.0);
	w.Key("ln_sr");
	w.Double(std::isfinite(est.ln_sr) ? est.ln_sr : 0.0);
	w.Key("regular");
	WriteDanBadgeJson(w, est.regular_dan);
	if (est.ln_dan.has_value()) {
		w.Key("ln");
		WriteDanBadgeJson(w, *est.ln_dan);
	}
	w.EndObject();
	return std::string(sb.GetString(), sb.GetSize());
}

bool
DeserializeDanEstimateJson(const std::string& json,
						   MultiKeyCalc::DanEstimate& out)
{
	rapidjson::Document d;
	d.Parse(json.c_str(), json.size());
	if (d.HasParseError() || !d.IsObject()) {
		return false;
	}
	if (d.HasMember("valid") && d["valid"].IsBool() && !d["valid"].GetBool()) {
		MultiKeyCalc::DanEstimate sentinel;
		sentinel.valid = false;
		sentinel.status = MultiKeyCalc::CalcStatus::Unsupported;
		out = sentinel;
		return true;
	}
	MultiKeyCalc::DanEstimate est;
	est.valid = true;
	est.status = MultiKeyCalc::CalcStatus::Valid;
	if (d.HasMember("category") && d["category"].IsString()) {
		est.category = d["category"].GetString();
	}
	if (d.HasMember("ln_ratio") && d["ln_ratio"].IsNumber()) {
		est.ln_ratio = d["ln_ratio"].GetDouble();
	}
	if (d.HasMember("show_ln") && d["show_ln"].IsBool()) {
		est.show_ln = d["show_ln"].GetBool();
	}
	if (d.HasMember("sunny_sr") && d["sunny_sr"].IsNumber()) {
		est.sunny_sr = d["sunny_sr"].GetDouble();
	}
	if (d.HasMember("ln_sr") && d["ln_sr"].IsNumber()) {
		est.ln_sr = d["ln_sr"].GetDouble();
	}
	if (!d.HasMember("regular") ||
		!ReadDanBadgeJson(d["regular"], est.regular_dan)) {
		return false;
	}
	if (d.HasMember("ln")) {
		MultiKeyCalc::DanBadge lnBadge;
		if (!ReadDanBadgeJson(d["ln"], lnBadge)) {
			return false;
		}
		if (lnBadge.has_value) {
			est.ln_dan = lnBadge;
		}
	}
	if (!est.regular_dan.has_value && !est.ln_dan.has_value()) {
		return false;
	}
	out = est;
	return true;
}

constexpr uint32_t kDanV2BlobMagic = 0x44414E32u; // "DAN2"
constexpr size_t kDanV2HeaderBytes = sizeof(uint32_t) + sizeof(int32_t);
constexpr size_t kDanCacheAutoFlushThreshold = 32;

std::vector<uint8_t>
PackDanV2Blob(const MultiKeyCalc::DanEstimate& est, int32_t calcVer)
{
	const std::string json = SerializeDanEstimateJson(est);
	std::vector<uint8_t> out(kDanV2HeaderBytes + json.size());
	std::memcpy(out.data(), &kDanV2BlobMagic, sizeof(kDanV2BlobMagic));
	std::memcpy(out.data() + sizeof(kDanV2BlobMagic), &calcVer, sizeof(calcVer));
	if (!json.empty()) {
		std::memcpy(out.data() + kDanV2HeaderBytes, json.data(), json.size());
	}
	return out;
}

bool
UnpackDanV2Blob(const void* data,
				int bytes,
				int32_t expectedCalcVer,
				MultiKeyCalc::DanEstimate& out)
{
	if (data == nullptr || bytes <= static_cast<int>(kDanV2HeaderBytes)) {
		return false;
	}
	const auto* ptr = static_cast<const uint8_t*>(data);
	uint32_t magic = 0;
	int32_t calcVer = 0;
	std::memcpy(&magic, ptr, sizeof(magic));
	std::memcpy(&calcVer, ptr + sizeof(magic), sizeof(calcVer));
	if (magic != kDanV2BlobMagic || calcVer != expectedCalcVer) {
		return false;
	}
	const std::string json(reinterpret_cast<const char*>(ptr + kDanV2HeaderBytes),
						   static_cast<size_t>(bytes) - kDanV2HeaderBytes);
	return DeserializeDanEstimateJson(json, out);
}

} // namespace

std::string
SongCacheIndex::GetCacheFilePath(const std::string& sGroup,
								 const std::string& sPath)
{
	/* Don't use GetHashForFile, since we don't want to spend time
	 * checking the file size and date. */
	std::string s;

	if (sPath.size() > 2 && sPath[0] == '/' && sPath[sPath.size() - 1] == '/')
		s.assign(sPath, 1, sPath.size() - 2);
	else if (sPath.size() > 1 && sPath[0] == '/')
		s.assign(sPath, 1, sPath.size() - 1);
	else
		s = sPath;
	/* Change slashes and invalid utf-8 characters to _.
	 * http://en.wikipedia.org/wiki/UTF-8
	 * Mac OS X doesn't support precomposed unicode characters in files names
	 * and so we should probably replace them with combining diacritics.
	 * XXX How do we do this and is it even worth it? */
	const auto* invalid =
	  "/\xc0\xc1\xfe\xff\xf8\xf9\xfa\xfb\xfc\xfd\xf5\xf6\xf7";
	for (auto pos = s.find_first_of(invalid); pos != std::string::npos;
		 pos = s.find_first_of(invalid, pos))
		s[pos] = '_';
	// CACHE_DIR ends with a /.
	return ssprintf(
	  "%s%s/%s", SpecialFiles::CACHE_DIR.c_str(), sGroup.c_str(), s.c_str());
}

SongCacheIndex::SongCacheIndex()
{
	// Should prevent crashes when /Cache/ doesnt exist
	if (!FILEMAN->IsADirectory(SpecialFiles::CACHE_DIR))
		FILEMAN->CreateDir(SpecialFiles::CACHE_DIR);
	DBEmpty = !OpenDB();
	delay_save_cache = false;
}

int64_t
SongCacheIndex::InsertStepsTimingData(const TimingData& timing) const
{
	if (db == nullptr) {
		return -1;
	}
	SQLite::Statement insertTimingData(*db,
									   "INSERT INTO timingdatas VALUES (NULL, "
									   "?, ?, ?, "
									   "?, ?, ?, ?, "
									   "?, ?, ?, ?, ?)");
	/*SQLite::Statement insertTimingData(*db, "INSERT INTO timingdatas VALUES
	   (NULL, " "OFFSET=?, BPMS=?, STOPS=?, " "DELAYS=?, WARPS=?,
	   TIMESIGNATURESEGMENT=?, TICKCOUNTS=?, " "COMBOS=?, SPEEDS=?, SCROLLS=?,
	   FAKES=?, LABELS=?)");*/
	int timingDataIndex = 1;
	insertTimingData.bind(timingDataIndex++, timing.m_fBeat0OffsetInSeconds);
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_BPM);
		std::string bpms;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const BPMSegment* segment = ToBPM(seg);
				bpms.append(ssprintf("%.6f=%.6f,",
									 NoteRowToBeat(segment->GetRow()),
									 segment->GetBPM()));
			}
			bpms = bpms.substr(0, bpms.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, bpms);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_STOP);
		std::string stops;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const StopSegment* segment = ToStop(seg);
				stops.append(ssprintf("%.6f=%.6f,",
									  NoteRowToBeat(segment->GetRow()),
									  segment->GetPause()));
			}
			stops = stops.substr(0, stops.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, stops);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_DELAY);
		std::string delays;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const DelaySegment* segment = ToDelay(seg);
				delays.append(ssprintf("%.6f=%.6f,",
									   NoteRowToBeat(segment->GetRow()),
									   segment->GetPause()));
			}
			delays = delays.substr(0, delays.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, delays);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_WARP);
		std::string warps;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const WarpSegment* segment = ToWarp(seg);
				warps.append(ssprintf("%.6f=%.6f,",
									  NoteRowToBeat(segment->GetRow()),
									  segment->GetLength()));
			}
			warps = warps.substr(0, warps.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, warps);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_TIME_SIG);
		std::string timesigs;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const TimeSignatureSegment* segment = ToTimeSignature(seg);
				timesigs.append(ssprintf("%.6f=%d=%d,",
										 NoteRowToBeat(segment->GetRow()),
										 segment->GetNum(),
										 segment->GetDen()));
			}
			timesigs =
			  timesigs.substr(0, timesigs.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, timesigs);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_TICKCOUNT);
		std::string ticks;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const TickcountSegment* segment = ToTickcount(seg);
				ticks.append(ssprintf("%.6f=%d,",
									  NoteRowToBeat(segment->GetRow()),
									  segment->GetTicks()));
			}
			ticks = ticks.substr(0, ticks.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, ticks);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_COMBO);
		std::string combos;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const ComboSegment* segment = ToCombo(seg);
				if (segment->GetCombo() == segment->GetMissCombo()) {
					combos.append(ssprintf("%.6f=%d,",
										   NoteRowToBeat(segment->GetRow()),
										   segment->GetCombo()));
				} else {
					combos.append(ssprintf("%.6f=%d=%d,",
										   NoteRowToBeat(segment->GetRow()),
										   segment->GetCombo(),
										   segment->GetMissCombo()));
				}
			}
			combos = combos.substr(0, combos.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, combos);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_SPEED);
		std::string speeds;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const SpeedSegment* segment = ToSpeed(seg);
				speeds.append(ssprintf("%.6f=%.6f=%.6f=%hd,",
									   NoteRowToBeat(segment->GetRow()),
									   segment->GetRatio(),
									   segment->GetDelay(),
									   segment->GetUnit()));
			}
			speeds = speeds.substr(0, speeds.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, speeds);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_SCROLL);
		std::string scrolls;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const ScrollSegment* segment = ToScroll(seg);
				scrolls.append(ssprintf("%.6f=%.6f,",
										NoteRowToBeat(segment->GetRow()),
										segment->GetRatio()));
			}
			scrolls =
			  scrolls.substr(0, scrolls.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, scrolls);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_FAKE);
		std::string fakes;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const FakeSegment* segment = ToFake(seg);
				fakes.append(ssprintf("%.6f=%.6f,",
									  NoteRowToBeat(segment->GetRow()),
									  segment->GetLength()));
			}
			fakes = fakes.substr(0, fakes.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, fakes);
	}
	{
		auto const& segs = timing.GetTimingSegments(SEGMENT_LABEL);
		std::string labels;
		if (!segs.empty()) {
			for (auto&& seg : segs) {
				const LabelSegment* segment = ToLabel(seg);
				if (!segment->GetLabel().empty()) {
					labels.append(ssprintf("%.6f=%s,",
										   NoteRowToBeat(segment->GetRow()),
										   segment->GetLabel().c_str()));
				}
			}
			labels = labels.substr(0, labels.size() - 1); // Remove trailing ','
		}
		insertTimingData.bind(timingDataIndex++, labels);
	}
	try {
		insertTimingData.exec();
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to execute statement to insert TimingData from Cache: {}",
		  e.what());
	}
	return sqlite3_last_insert_rowid(db->getHandle());
}

int64_t
SongCacheIndex::InsertSteps(Steps* pSteps, int64_t songID) const
{
	if (db == nullptr || pSteps == nullptr) {
		return -1;
	}
	SQLite::Statement insertSteps(
	  *db,
	  "INSERT INTO steps (CHARTNAME, STEPSTYPE, DESCRIPTION, CHARTSTYLE, "
	  "DIFFICULTY, METER, MSD, CHARTKEY, MUSIC, RADARVALUES, CREDIT, "
	  "TIMINGDATAID, DISPLAYBPMMIN, DISPLAYBPMMAX, FIRSTSECOND, LASTSECOND, "
	  "STEPFILENAME, SERIALIZEDNOTEDATA, SONGID, OSU_OD) VALUES ("
	  "?, ?, ?, ?, ?, "
	  "?, ?, ?, "
	  "?, ?, ?, "
	  "?, ?, ?, ?, ?, ?, ?, ?, ?)");
	std::vector<std::string> lines;
	auto stepsIndex = 1;
	insertSteps.bind(stepsIndex++, pSteps->GetChartName());
	insertSteps.bind(stepsIndex++, pSteps->m_StepsTypeStr);
	insertSteps.bind(stepsIndex++, pSteps->GetDescription());
	insertSteps.bind(stepsIndex++, pSteps->GetChartStyle());
	insertSteps.bind(stepsIndex++, pSteps->GetDifficulty());
	insertSteps.bind(stepsIndex++, pSteps->GetMeter());

	const auto o = pSteps->GetAllMSD();
	insertSteps.bind(stepsIndex++, NotesWriterSSC::MSDToString(o));

	insertSteps.bind(stepsIndex++,
					 SmEscape(pSteps->GetChartKey()).c_str()); // chartkey

	insertSteps.bind(stepsIndex++, pSteps->GetMusicFile()); // musicfile

	std::vector<std::string> asRadarValues;
	const auto& rv = pSteps->GetRadarValues();
	FOREACH_ENUM(RadarCategory, rc)
	asRadarValues.emplace_back(ssprintf("%i", rv[rc]));
	insertSteps.bind(stepsIndex++, join(",", asRadarValues).c_str());

	insertSteps.bind(stepsIndex++, pSteps->GetCredit());

	// If the Steps TimingData is not empty, then they have their own
	// timing.  Write out the corresponding tags.
	if (pSteps->m_Timing.empty()) {
		insertSteps.bind(stepsIndex++);
	} else {
		const auto timingDataID = InsertStepsTimingData(pSteps->m_Timing);
		insertSteps.bind(stepsIndex++, timingDataID);
	}

	switch (pSteps->GetDisplayBPM()) {
		case DISPLAY_BPM_ACTUAL:
			insertSteps.bind(stepsIndex++);
			insertSteps.bind(stepsIndex++);
			break;
		case DISPLAY_BPM_SPECIFIED: {
			insertSteps.bind(stepsIndex++, pSteps->GetMinBPM());
			insertSteps.bind(stepsIndex++, pSteps->GetMaxBPM());
			break;
		}
		case DISPLAY_BPM_RANDOM:
			insertSteps.bind(stepsIndex++);
			insertSteps.bind(stepsIndex++, 0.0);
			break;
		default:
			insertSteps.bind(stepsIndex++);
			insertSteps.bind(stepsIndex++);
			break;
	}
	insertSteps.bind(stepsIndex++, pSteps->firstsecond);
	insertSteps.bind(stepsIndex++, pSteps->lastsecond);
	insertSteps.bind(stepsIndex++, pSteps->GetFilename().c_str());
	auto* td = pSteps->GetTimingData();
	NoteData nd;
	pSteps->GetNoteData(nd);
	auto serializednd = nd.SerializeNoteData2(td);
	insertSteps.bind(stepsIndex++,
					 serializednd.data(),
					 static_cast<int>(serializednd.size() * sizeof(NoteInfo)));
	insertSteps.bind(stepsIndex++, static_cast<int64_t>(songID));
	insertSteps.bind(stepsIndex++, static_cast<double>(pSteps->GetOsuOD()));
	try {
		insertSteps.exec();
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to execute statement to insert Steps from Cache: {}",
		  e.what());
	}
	const auto stepsRowId = sqlite3_last_insert_rowid(db->getHandle());
	if (pSteps->IsMultiKeyRatedStepsType() && pSteps->HasMultiKeyCacheEntry() &&
		!pSteps->GetChartKey().empty()) {
		SaveMultiKeyRating(pSteps->GetChartKey(), pSteps->GetMultiKeyCache());
	}
	return stepsRowId;
}
/*	Save a song to the cache db*/
bool
SongCacheIndex::CacheSong(Song& song, const std::string& dir) const
{
	std::lock_guard<std::mutex> cacheWriteLock(m_CacheWriteMutex);
	if (db == nullptr) {
		return false;
	}
	Locator::getLogger()->debug("Caching song {}", dir);
	DeleteSongFromDBByDirUnlocked(dir);
	try {
		SQLite::Statement insertSong(*db,
									 "INSERT INTO songs VALUES (NULL, "
									 "?, ?, ?, ?, ?, "
									 "?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, "
									 "?, ?, ?, "
									 "?, ?, ?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?, ?, "
									 "?, ?, ?)");
		int index = 1;
		insertSong.bind(index++, STEPFILE_VERSION_NUMBER);
		insertSong.bind(index++, song.m_sMainTitle);
		insertSong.bind(index++, song.m_sSubTitle);
		insertSong.bind(index++, song.m_sArtist);
		insertSong.bind(index++, song.m_sMainTitleTranslit);
		insertSong.bind(index++, song.m_sSubTitleTranslit);
		insertSong.bind(index++, song.m_sArtistTranslit);
		insertSong.bind(index++, song.m_sGenre);
		insertSong.bind(index++, song.m_sOrigin);
		insertSong.bind(index++, song.m_sCredit);
		insertSong.bind(index++, song.m_sBannerFile);
		insertSong.bind(index++, song.m_sBackgroundFile);
		insertSong.bind(index++, song.m_sPreviewVidFile);
		insertSong.bind(index++, song.m_sJacketFile);
		insertSong.bind(index++, song.m_sCDFile);
		insertSong.bind(index++, song.m_sDiscFile);
		insertSong.bind(index++, song.m_sLyricsFile);
		insertSong.bind(index++, song.m_sCDTitleFile);
		insertSong.bind(index++, song.m_sMusicFile);
		insertSong.bind(index++, song.m_PreviewFile);
		auto vs = song.GetInstrumentTracksToVectorString();
		if (!vs.empty()) {
			auto s = join(",", vs);
			insertSong.bind(index++, s);
		} else {
			insertSong.bind(index++);
		}
		insertSong.bind(index++, song.m_SongTiming.m_fBeat0OffsetInSeconds);
		insertSong.bind(index++, song.m_fMusicSampleStartSeconds);
		insertSong.bind(index++, song.m_fMusicSampleLengthSeconds);
		// Selectable should be stored as int
		switch (song.m_SelectionDisplay) {
			default:
				ASSERT_M(0,
						 "An invalid selectable value was found for this "
						 "song!"); // fall through
			case Song::SHOW_ALWAYS:
				insertSong.bind(index++, 0);
				break;
			case Song::SHOW_NEVER:
				insertSong.bind(index++, 1);
				break;
		}

		switch (song.m_DisplayBPMType) {
			case DISPLAY_BPM_ACTUAL:
				// write nothing(Both nulls)
				insertSong.bind(index++);
				insertSong.bind(index++);
				break;
			case DISPLAY_BPM_SPECIFIED:
				insertSong.bind(index++, song.m_fSpecifiedBPMMin);
				insertSong.bind(index++, song.m_fSpecifiedBPMMax);
				break;
			case DISPLAY_BPM_RANDOM:
				// Write only one as null
				insertSong.bind(index++);
				insertSong.bind(index++, 0.0);
				break;
			default:
				insertSong.bind(index++);
				insertSong.bind(index++);
				break;
		}
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_BPM, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_STOP, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_DELAY, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_WARP, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_TIME_SIG, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n",
			   song.m_SongTiming.ToVectorString(SEGMENT_TICKCOUNT, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_COMBO, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_SPEED, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_SCROLL, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_FAKE, 3)));
		insertSong.bind(
		  index++,
		  join(",\r\n", song.m_SongTiming.ToVectorString(SEGMENT_LABEL, 3)));
		if (song.GetSpecifiedLastSecond() > 0) {
			insertSong.bind(index++, song.GetSpecifiedLastSecond());
		} else {
			insertSong.bind(index++);
		}
		/* Theres only 2 background layers
		// @brief The different background layers available.
		enum BackgroundLayer
		{
			BACKGROUND_LAYER_1,
			BACKGROUND_LAYER_2,
			//BACKGROUND_LAYER_3, // StepCollection get
			NUM_BackgroundLayer,
			BACKGROUND_LAYER_Invalid
		}; */
		FOREACH_BackgroundLayer(b)
		{
			std::string bgchanges;
			if (song.GetBackgroundChanges(b).empty()) {
				insertSong.bind(index++);
				continue; // skip
			}
			for (auto& bgc : song.GetBackgroundChanges(b)) {
				bgchanges.append(bgc.ToString() + ",");
			}

			/* If there's an animation plan at all, add a dummy "-nosongbg-" tag
			 * to indicate that this file doesn't want a song BG entry added at
			 * the end. See SSCLoader::TidyUpData. This tag will be removed on
			 * load. Add it at a very high beat, so it won't cause problems if
			 * loaded in older versions. */
			if (b == 0 && !song.GetBackgroundChanges(b).empty()) {
				bgchanges.append("99999=-nosongbg-=1.000=0=0=0");
			}
			insertSong.bind(index++, bgchanges);
		}

		if (!song.GetForegroundChanges().empty()) {
			std::string fgchanges;
			for (auto const& bgc : song.GetForegroundChanges()) {
				fgchanges.append(bgc.ToString() + ",");
			}
			insertSong.bind(index++, fgchanges);
		} else {
			insertSong.bind(index++);
		}

		if (!song.m_vsKeysoundFile.empty()) {
			std::string keysounds;
			for (unsigned i = 0; i < song.m_vsKeysoundFile.size(); i++) {
				keysounds.append(song.m_vsKeysoundFile[i]);
				if (i != song.m_vsKeysoundFile.size() - 1) {
					keysounds.append(",");
				}
			}
			insertSong.bind(index++, keysounds);
		} else {
			insertSong.bind(index++);
		}
		insertSong.bind(index++, song.GetFirstSecond());
		insertSong.bind(index++, song.GetLastSecond());
		insertSong.bind(index++, song.m_sSongFileName.c_str());
		insertSong.bind(index++, static_cast<int>(song.m_bHasMusic));
		insertSong.bind(index++, static_cast<int>(song.m_bHasBanner));
		insertSong.bind(index++, song.m_fMusicLengthSeconds);
		insertSong.bind(index++, GetHashForDirectory(song.GetSongDir()));
		insertSong.bind(index++, song.GetSongDir());

		insertSong.bind(index++, song.m_sMusicPath);
		insertSong.bind(index++, song.m_PreviewPath);
		insertSong.bind(index++, song.m_sBannerPath);
		insertSong.bind(index++, song.m_sJacketPath);
		insertSong.bind(index++, song.m_sCDPath);
		insertSong.bind(index++, song.m_sDiscPath);
		insertSong.bind(index++, song.m_sLyricsPath);
		insertSong.bind(index++, song.m_sBackgroundPath);
		insertSong.bind(index++, song.m_sCDTitlePath);
		insertSong.bind(index++, song.m_sPreviewVidPath);
		insertSong.bind(index++, song.GetDateAdded().GetString());

		insertSong.exec();
		auto songID = sqlite3_last_insert_rowid(db->getHandle());
		auto vpStepsToSave = song.GetStepsToSave();
		for (auto* steps : vpStepsToSave) {
			if (steps->m_StepsType >= NUM_StepsType) {
				Locator::getLogger()->info(
				  "Not caching unrecognized stepstype in file {}", dir.c_str());
				continue;
			}
			if (steps->GetChartKey().empty()) { // Avoid writing cache tags for
												// invalid chartkey files(empty
												// steps) -Mina
				Locator::getLogger()->info(
				  "Not caching empty difficulty in file {}", dir.c_str());
				continue;
			}
			InsertSteps(steps, songID);
		}
		return true;
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Error saving song {} to cache db: {}", dir.c_str(), e.what());
		return false;
	}
}

void
SongCacheIndex::ConfigureDBPragmas() const
{
	if (db == nullptr) {
		return;
	}
	try {
		db->exec("PRAGMA busy_timeout=5000;");
		db->exec("PRAGMA journal_mode=WAL;");
		db->exec("PRAGMA synchronous=NORMAL;");
		db->exec("PRAGMA temp_store=MEMORY;");
		db->exec("PRAGMA mmap_size=268435456;");
		db->exec("PRAGMA cache_size=-65536;");
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Failed to configure cache db pragmas: {}",
								   e.what());
	}
}

/*	Reset the DB/
Must be open already	*/
void
SongCacheIndex::DeleteDB()
{
	if (curTransaction != nullptr) {
		delete curTransaction;
		curTransaction = nullptr;
	}
	delete db;
	db = nullptr;
	FILEMAN->FlushDirCache("/" + SpecialFiles::CACHE_DIR);
	if (FILEMAN->IsAFile("/" + CACHE_DB)) {
		const auto unixTs = static_cast<long long>(std::time(nullptr));
		const std::string corruptPath =
		  CACHE_DB + ".corrupt." + std::to_string(unixTs);
		if (FILEMAN->Move(CACHE_DB, corruptPath)) {
			Locator::getLogger()->warn(
			  "Quarantined bad cache db '{}' to '{}'", CACHE_DB, corruptPath);
		} else {
			Locator::getLogger()->warn(
			  "Failed to quarantine bad cache db '{}' to '{}'; leaving file "
			  "intact",
			  CACHE_DB,
			  corruptPath);
			return;
		}
	}
	FILEMAN->Remove(CACHE_DB + "-wal");
	FILEMAN->Remove(CACHE_DB + "-shm");
	try {
		db = new SQLite::Database(FILEMAN->ResolvePath(CACHE_DB),
								  SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE |
									SQLITE_OPEN_FULLMUTEX);
		ConfigureDBPragmas();
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Error reading cache db: {}", e.what());
		if (curTransaction != nullptr) {
			delete curTransaction;
			curTransaction = nullptr;
		}
	}
}
void
SongCacheIndex::ResetDB()
{
	const bool restartTx = (curTransaction != nullptr);
	DeleteDB();
	CreateDBTables();
	if (restartTx && db != nullptr) {
		StartTransaction();
	}
}
void
SongCacheIndex::CreateDBTables() const
{
	if (db == nullptr) {
		return;
	}
	try {
		db->exec("CREATE TABLE IF NOT EXISTS dbinfo (ID INTEGER PRIMARY KEY, "
				 "VERSION INTEGER)");
		db->exec(
		  "CREATE TABLE IF NOT EXISTS timingdatas (ID INTEGER PRIMARY KEY, "
		  "OFFSET TEXT, BPMS TEXT, STOPS TEXT, "
		  "DELAYS TEXT, WARPS TEXT, TIMESIGNATURESEGMENT TEXT, TICKCOUNTS "
		  "TEXT, "
		  "COMBOS TEXT, SPEEDS TEXT, SCROLLS TEXT, FAKES TEXT, LABELS TEXT)");
		db->exec(
		  "CREATE TABLE IF NOT EXISTS songs (ID INTEGER PRIMARY KEY, "
		  "VERSION FLOAT, TITLE TEXT, SUBTITLE TEXT, ARTIST TEXT, "
		  "TITLETRANSLIT TEXT, "
		  "SUBTITLETRANSLIT TEXT, ARTISTTRANSLIT TEXT, GENRE TEXT, "
		  "ORIGIN TEXT, CREDIT TEXT, BANNER TEXT, BACKGROUND TEXT, "
		  "PREVIEWVID TEXT, JACKET TEXT, CDIMAGE TEXT, DISCIMAGE TEXT, "
		  "LYRICSFILE TEXT, CDTITLE TEXT, MUSIC TEXT, PREVIEW TEXT, "
		  "INSTRUMENTTRACK TEXT, "
		  "OFFSET FLOAT, SAMPLESTART FLOAT, SAMPLELENGTH FLOAT, SELECTABLE "
		  "INTEGER, "
		  "DISPLAYBPMMIN FLOAT, DISPLAYBPMMAX FLOAT, BPMS TEXT, STOPS TEXT, "
		  "DELAYS TEXT, WARPS TEXT, "
		  "TIMESIGNATURES TEXT, TICKCOUNTS TEXT, COMBOS TEXT, SPEEDS TEXT, "
		  "SCROLLS TEXT, FAKES TEXT, LABELS TEXT, LASTSECONDHINT FLOAT, "
		  "BGCHANGESLAYER1 TEXT, BGCHANGESLAYER2 TEXT, FGCHANGES TEXT, "
		  "KEYSOUNDS TEXT, FIRSTSECOND FLOAT, LASTSECOND FLOAT, "
		  "SONGFILENAME TEXT, HASMUSIC INTEGER, HASBANNER INTEGER, "
		  "MUSICLENGTH FLOAT, DIRHASH INTEGER, DIR TEXT, "
		  "MUSICPATH TEXT, PREVIEWPATH TEXT, BANNERPATH TEXT, JACKETPATH TEXT, "
		  "CDPATH TEXT, DISCPATH TEXT, LYRICSPATH TEXT, BACKGROUNDPATH TEXT, "
		  "CDTITLEPATH TEXT, PREVIEWVIDPATH TEXT, DATEADDED TEXT)");
		db->exec(
		  "CREATE TABLE IF NOT EXISTS steps (id INTEGER PRIMARY KEY, "
		  "CHARTNAME TEXT, STEPSTYPE TEXT, DESCRIPTION TEXT, CHARTSTYLE "
		  "TEXT, DIFFICULTY INTEGER, "
		  "METER INTEGER, MSD TEXT, CHARTKEY TEXT, "
		  "MUSIC TEXT, RADARVALUES TEXT, CREDIT TEXT, "
		  "TIMINGDATAID INTEGER, DISPLAYBPMMIN FLOAT, DISPLAYBPMMAX FLOAT, "
		  "FIRSTSECOND FLOAT, LASTSECOND FLOAT, "
		  "STEPFILENAME TEXT, SERIALIZEDNOTEDATA BLOB, SONGID INTEGER, "
		  "OSU_OD REAL DEFAULT -1.0, "
		  "CONSTRAINT fk_songid FOREIGN KEY (SONGID) REFERENCES songs(ID), "
		  "CONSTRAINT fk_timingdataid FOREIGN KEY (TIMINGDATAID) REFERENCES "
		  "timingdatas(ID), "
		  "CONSTRAINT unique_diff UNIQUE(SONGID, DIFFICULTY, STEPSTYPE, "
		  "CHARTNAME))");
		db->exec("CREATE INDEX IF NOT EXISTS idx_dirs "
				 "ON songs(DIR, DIRHASH)");
		db->exec("CREATE INDEX IF NOT EXISTS idx_timingdatas "
				 "ON timingdatas(ID)");
		db->exec("CREATE INDEX IF NOT EXISTS idx_steps "
				 "ON steps(SONGID)");
		db->exec("CREATE INDEX IF NOT EXISTS idx_steps_chartkey "
				 "ON steps(CHARTKEY)");
		db->exec("CREATE INDEX IF NOT EXISTS idx_steps_timingdataid "
				 "ON steps(TIMINGDATAID)");
		db->exec("INSERT INTO dbinfo VALUES (NULL, " +
				 std::to_string(CACHE_DB_VERSION) + ")");
		EnsureMultiKeyTables();
		EnsureLoaderVersionTable();
		// A new database holds no osu! rows from an older loader and no chart
		// rows filed under the wrong song.
		WriteLoaderVersionUnlocked(kOsuLoaderName,
								   OsuCacheRefresh::loaderVersion);
		WriteLoaderVersionUnlocked(kChartRowCheckName,
								   SongCacheRepair::checkVersion);
	} catch (SQLite::Exception& e) {
		Locator::getLogger()->warn("Failed to create Cache DB Tables: {}",
								   e.what());
	}
}

// One row per maintenance step that runs once over the whole cache, named after
// the step: the osu! loader and the chart row check. Kept apart from dbinfo:
// that table holds one row that older builds read by position, and a database
// that lacks this table is a valid older database.
void
SongCacheIndex::EnsureLoaderVersionTable() const
{
	if (db == nullptr) {
		return;
	}
	try {
		db->exec("CREATE TABLE IF NOT EXISTS loader_versions ("
				 "name TEXT PRIMARY KEY, "
				 "version INTEGER NOT NULL) WITHOUT ROWID");
	} catch (SQLite::Exception& e) {
		Locator::getLogger()->warn(
		  "Failed to create loader version Cache DB Table: {}", e.what());
	}
}

int
SongCacheIndex::GetOsuLoaderVersion() const
{
	return ReadLoaderVersion(kOsuLoaderName);
}

void
SongCacheIndex::SetOsuLoaderVersion(int version) const
{
	std::lock_guard<std::mutex> cacheWriteLock(m_CacheWriteMutex);
	WriteLoaderVersionUnlocked(kOsuLoaderName, version);
}

int
SongCacheIndex::GetChartRowCheckVersion() const
{
	return ReadLoaderVersion(kChartRowCheckName);
}

void
SongCacheIndex::SetChartRowCheckVersion(int version) const
{
	std::lock_guard<std::mutex> cacheWriteLock(m_CacheWriteMutex);
	WriteLoaderVersionUnlocked(kChartRowCheckName, version);
}

int
SongCacheIndex::ReadLoaderVersion(const char* name) const
{
	if (db == nullptr) {
		return 0;
	}
	try {
		SQLite::Statement q(
		  *db, "SELECT version FROM loader_versions WHERE name = ?");
		q.bind(1, name);
		if (q.executeStep()) {
			return q.getColumn(0).getInt();
		}
	} catch (std::exception& e) {
		// Reporting the oldest version runs the refresh or the check again,
		// which is slower than trusting the rows but never leaves a stale or
		// misfiled row in use.
		Locator::getLogger()->warn(
		  "Failed to read loader version '{}': {}", name, e.what());
	}
	return 0;
}

void
SongCacheIndex::WriteLoaderVersionUnlocked(const char* name, int version) const
{
	if (db == nullptr) {
		return;
	}
	try {
		SQLite::Statement q(
		  *db, "INSERT OR REPLACE INTO loader_versions VALUES (?, ?)");
		q.bind(1, name);
		q.bind(2, version);
		q.exec();
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to store loader version '{}': {}", name, e.what());
	}
}

auto
SongCacheIndex::RemoveMisfiledCharts() const -> MisfiledCharts
{
	MisfiledCharts result;
	if (db == nullptr) {
		return result;
	}
	std::lock_guard<std::mutex> cacheWriteLock(m_CacheWriteMutex);
	// The folders of the songs that own or hold the removed charts, and later
	// of every song left without a chart. Ordered, so a start is repeatable.
	std::set<std::string> songDirs;
	try {
		// The rows are collected first and deleted afterwards: the decision
		// is made in C++ by the rule the tests cover, and no statement stays
		// open over the table it deletes from.
		std::vector<int64_t> badChartIds;
		{
			SQLite::Statement q(
			  *db,
			  "SELECT s.id, s.STEPFILENAME, g.DIR, g.ID FROM steps s LEFT "
			  "JOIN songs g ON g.ID = s.SONGID");
			while (q.executeStep()) {
				const auto ownerless = q.getColumn(3).isNull();
				const std::string chartFile =
				  q.getColumn(1).isNull() ? std::string()
										  : q.getColumn(1).getString();
				const std::string songDir =
				  q.getColumn(2).isNull() ? std::string()
										  : q.getColumn(2).getString();
				if (!ownerless &&
					!SongCacheRepair::isMisfiled(songDir, chartFile)) {
					continue;
				}
				badChartIds.push_back(q.getColumn(0).getInt64());
				const auto ownerDir = SongCacheRepair::chartFolder(chartFile);
				if (!ownerDir.empty()) {
					songDirs.insert(ownerDir);
				}
				// The cache keeps one chart per song, difficulty, type and
				// name, so the holding song can lack its own chart that matches
				// the stray row; it is read again as well.
				if (!ownerless) {
					songDirs.insert(songDir);
				}
			}
		}
		{
			// The timing id of a bad row can name a timing row that another
			// chart uses, so a timing row is deleted only when no other chart
			// points at it.
			SQLite::Statement deleteTiming(
			  *db,
			  "DELETE FROM timingdatas WHERE ID = (SELECT TIMINGDATAID FROM "
			  "steps WHERE id = ?1) AND NOT EXISTS (SELECT 1 FROM steps "
			  "WHERE TIMINGDATAID = timingdatas.ID AND id != ?1)");
			SQLite::Statement deleteChart(*db,
										  "DELETE FROM steps WHERE id = ?");
			for (const auto chartId : badChartIds) {
				deleteTiming.reset();
				deleteTiming.bind(1, chartId);
				deleteTiming.exec();
				deleteChart.reset();
				deleteChart.bind(1, chartId);
				deleteChart.exec();
				++result.removedCharts;
			}
		}
		// A song without a chart row is read again whatever left it empty: it
		// held only stray charts, or its own rows were filed under another
		// song or never stored.
		{
			SQLite::Statement q(
			  *db,
			  "SELECT DIR FROM songs g WHERE NOT EXISTS (SELECT 1 FROM steps s "
			  "WHERE s.SONGID = g.ID)");
			while (q.executeStep()) {
				if (!q.getColumn(0).isNull()) {
					songDirs.insert(q.getColumn(0).getString());
				}
			}
		}
		result.completed = true;
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to remove misfiled charts from Cache DB: {}", e.what());
	}
	result.songDirs.assign(songDirs.begin(), songDirs.end());
	return result;
}

void
SongCacheIndex::EnsureMultiKeyTables() const
{
	if (db == nullptr) {
		return;
	}
	try {
		db->exec("CREATE INDEX IF NOT EXISTS idx_steps_chartkey "
				 "ON steps(CHARTKEY)");
		db->exec("CREATE INDEX IF NOT EXISTS idx_steps_timingdataid "
				 "ON steps(TIMINGDATAID)");
		bool hasOsuOdCol = false;
		{
			SQLite::Statement q(*db, "PRAGMA table_info(steps)");
			while (q.executeStep()) {
				const std::string colName =
				  make_lower(q.getColumn(1).getString());
				if (colName == "osu_od") {
					hasOsuOdCol = true;
					break;
				}
			}
		}
		if (!hasOsuOdCol) {
			db->exec("ALTER TABLE steps ADD COLUMN OSU_OD REAL DEFAULT -1.0");
		}
		db->exec("CREATE TABLE IF NOT EXISTS multikey_ratings ("
				 "chartkey TEXT PRIMARY KEY, "
				 "calc_ver INTEGER NOT NULL, "
				 "osu_od REAL NOT NULL, "
				 "blob BLOB NOT NULL) WITHOUT ROWID");
		db->exec("CREATE TABLE IF NOT EXISTS mod_ratings ("
				 "chartkey TEXT NOT NULL, "
				 "mod_mask INTEGER NOT NULL, "
				 "calc_ver INTEGER NOT NULL, "
				 "osu_od_centi INTEGER NOT NULL, "
				 "payload BLOB NOT NULL, "
				 "PRIMARY KEY (chartkey, mod_mask)) WITHOUT ROWID");
		db->exec(
		  "CREATE TABLE IF NOT EXISTS dan_cache ("
		  "chartkey TEXT NOT NULL, "
		  "rate_permille INTEGER NOT NULL, "
		  "od_centi INTEGER NOT NULL, "
		  "calc_ver INTEGER NOT NULL, "
		  "payload TEXT NOT NULL, "
		  "PRIMARY KEY (chartkey, rate_permille, od_centi)) WITHOUT ROWID");
		db->exec("CREATE TABLE IF NOT EXISTS dan_cache_v2 ("
				 "chartkey TEXT NOT NULL, "
				 "mod_mask INTEGER NOT NULL, "
				 "rate_permille INTEGER NOT NULL, "
				 "od_centi INTEGER NOT NULL, "
				 "payload BLOB NOT NULL, "
				 "PRIMARY KEY (chartkey, mod_mask, rate_permille, od_centi)) "
				 "WITHOUT ROWID");
	} catch (SQLite::Exception& e) {
		Locator::getLogger()->warn(
		  "Failed to create multi-key Cache DB Tables: {}", e.what());
	}
}
/*	Returns weather or not the db had valid data*/
bool
SongCacheIndex::OpenDB()
{
	const auto ret = FILEMAN->IsAFile("/" + CACHE_DB);
	if (!ret) {
		ResetDB();
		return false;
	}
	// Try to open an existing db
	try {
		db = new SQLite::Database(FILEMAN->ResolvePath(CACHE_DB),
								  SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE |
									SQLITE_OPEN_FULLMUTEX);
		ConfigureDBPragmas();
		StartTransaction();
		if (db == nullptr) {
			return false;
		}
		SQLite::Statement qDBInfo(*db, "SELECT * FROM dbinfo");

		// Should only have one row so no executeStep loop
		if (!qDBInfo.executeStep()) {
			if (curTransaction != nullptr) {
				delete curTransaction;
				curTransaction = nullptr;
			}
			ResetDB();
			return false;
		}
		const unsigned int cacheVersion = qDBInfo.getColumn(1);
		if (cacheVersion == CACHE_DB_VERSION) {
			EnsureMultiKeyTables();
			EnsureLoaderVersionTable();
			FinishTransaction();
			return true;
		}
		FinishTransaction();
		ResetDB();
		return false;
	} catch (SQLite::Exception& e) {
		Locator::getLogger()->warn(
		  "Error reading cache db (code {}): {}", e.getErrorCode(), e.what());
		if (curTransaction != nullptr) {
			delete curTransaction;
			curTransaction = nullptr;
		}
		if (IsSqliteCorruptError(e.getErrorCode())) {
			ResetDB();
		}
		return false;
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Error reading cache db: {}", e.what());
		if (curTransaction != nullptr) {
			delete curTransaction;
			curTransaction = nullptr;
		}
		return false;
	}
}

SongCacheIndex::~SongCacheIndex()
{
	FlushDanCacheBatch();
	if (curTransaction != nullptr) {
		try {
			curTransaction->commit();
		} catch (...) {
			// DB transaction commit failed, we're destructing so we dont care.
			// There really shouldnt be a transaction left anyways
		}
		delete curTransaction;
		curTransaction = nullptr;
	}
	if (db != nullptr) {
		delete db;
		db = nullptr;
	}
}

void
SongCacheIndex::LoadHyperCache(LoadingWindow* ld,
							   std::map<std::string, Song*>& hyperCache)
{
	if (db == nullptr) {
		return;
	}
	std::string lastDir;
	try {
		const int count = db->execAndGet("SELECT COUNT(*) FROM songs");
		if ((ld != nullptr) && count > 0) {
			ld->SetProgress(0);
			ld->SetIndeterminate(false);
			ld->SetTotalWork(count);
		}
		auto progress = 0;
		const auto onePercent = std::max(count / 100, 1);
		SQLite::Statement query(*db, "SELECT * FROM songs");

		while (query.executeStep()) {
			auto* s = new Song;
			auto songID = SongFromStatement(s, query);
			hyperCache[songID.first] = s;
			lastDir = songID.first;
			lastDir = lastDir.substr(0, lastDir.find_last_of('/'));
			lastDir = lastDir.substr(0, lastDir.find_last_of('/'));
			// this is a song directory. Load a new song.
			progress++;
			if ((ld != nullptr) && progress % onePercent == 0) {
				ld->SetProgress(progress);
				ld->SetText("Loading Cache\n" + lastDir);
			}
		}

	} catch (SQLite::Exception& e) {
		Locator::getLogger()->warn(
		  "Error reading cache. last dir: {} . Error (code {}): {}",
		  lastDir.c_str(),
		  e.getErrorCode(),
		  e.what());
		if (IsSqliteCorruptError(e.getErrorCode())) {
			ResetDB();
		}
		return;
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Error reading cache. last dir: {} . Error: {}",
		  lastDir.c_str(),
		  e.what());
		return;
	}
}

template<template<class, class...> class R1,
		 template<class, class...> class R2,
		 class T,
		 class... A1,
		 class... A2>
R1<T, A2...>
join(R1<R2<T, A2...>, A1...> const& outer)
{
	R1<T, A2...> joined;
	joined.reserve(std::accumulate(
	  outer.begin(),
	  outer.end(),
	  std::size_t{},
	  [](auto size, auto const& inner) { return size + inner.size(); }));
	for (R2<T, A2...> const& inner : outer)
		joined.insert(joined.end(), inner.begin(), inner.end());
	return joined;
}

void
SongCacheIndex::LoadCache(
  LoadingWindow* ld,
  std::vector<std::pair<std::pair<std::string, unsigned int>, Song*>*>& cache)
  const
{
	Locator::getLogger()->info("Beginning LoadCache");
	if (db == nullptr) {
		return;
	}
	auto count = 0;
	try {
		count = db->execAndGet("SELECT COUNT(*) FROM songs");
		if (ld != nullptr && count > 0) {
			ld->SetProgress(0);
			ld->SetIndeterminate(false);
			ld->SetText("Loading Cache\n");
			ld->SetTotalWork(count);
		}
	} catch (SQLite::Exception& e) {
		if (IsSqliteCorruptError(e.getErrorCode())) {
			Locator::getLogger()->warn(
			  "Failed to count songs in Cache DB (code {}): {}; resetting "
			  "cache DB",
			  e.getErrorCode(),
			  e.what());
			if (SONGINDEX != nullptr) {
				SONGINDEX->ResetDB();
			}
		} else {
			Locator::getLogger()->warn(
			  "Failed to count songs in Cache DB (code {}): {}; leaving "
			  "cache DB intact",
			  e.getErrorCode(),
			  e.what());
		}
		return;
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to count all from songs table in Cache DB: {}; leaving "
		  "cache DB intact",
		  e.what());
		return;
	}
	if (count <= 0) {
		Locator::getLogger()->info("Finished LoadCache");
		return;
	}
	cache.reserve(count);
	auto fivePercent = std::max(count / 100 * 5, 1);
	const unsigned int threads = std::thread::hardware_concurrency();
	const unsigned int limit =
	  std::ceil(static_cast<float>(count) / static_cast<float>(threads));

	ThreadData data;
	std::atomic<bool> abort(false);
	std::atomic<bool> corrupt(false);
	auto threadCallback =
	  [&data, fivePercent, &abort, &corrupt](
		int limit,
		int offset,
		std::vector<std::pair<std::pair<std::string, unsigned int>, Song*>*>*
		  cachePart,
		int index) {
		  auto counter = 0;
		  auto lastUpdate = 0;
		  try {
			  if (SONGINDEX == nullptr || SONGINDEX->db == nullptr) {
				  abort = true;
				  data.setUpdated(true);
				  return;
			  }
			  SQLite::Statement query(*SONGINDEX->db,
									  "SELECT * FROM songs LIMIT " +
										std::to_string(limit) + " OFFSET " +
										std::to_string(offset));
			  while (query.executeStep()) {
				  if (abort) {
					  return;
				  }
				  auto* s = new Song;
				  auto songID = SONGINDEX->SongFromStatement(s, query);
				  cachePart->emplace_back(
					new std::pair<std::pair<std::string, unsigned int>, Song*>(
					  songID, s));
				  // this is a song directory. Load a new song.
				  counter++;
				  if (counter % fivePercent == 0) {
					  data._progress += counter - lastUpdate;
					  lastUpdate = counter;
					  data.setUpdated(true);
				  }
			  }
		  } catch (SQLite::Exception& e) {
			  Locator::getLogger()->warn(
				"Error reading cache - ABORTING. Error (code {}): {}",
				e.getErrorCode(),
				e.what());
			  if (IsSqliteCorruptError(e.getErrorCode())) {
				  corrupt = true;
			  }
			  if (abort)
				  return;
			  abort = true;
			  data.setUpdated(true);
			  return;
		  } catch (std::exception& e) {
			  Locator::getLogger()->warn(
				"Error reading cache - ABORTING. Error: {}", e.what());
			  if (abort)
				  return;
			  abort = true;
			  data.setUpdated(true);
			  return;
		  }
		  Locator::getLogger()->info("LoadCache Thread {} Finished", index);
		  data._threadsFinished++;
		  data.setUpdated(true);
	  };
	std::vector<std::thread> threadpool;
	std::vector<
	  std::vector<std::pair<std::pair<std::string, unsigned int>, Song*>*>>
	  cacheParts;
	cacheParts.reserve(threads);
	for (unsigned int i = 0; i < threads; i++)
		cacheParts.emplace_back(
		  std::vector<
			std::pair<std::pair<std::string, unsigned int>, Song*>*>());
	threadpool.reserve(threads);
	for (unsigned int i = 0; i < threads; i++)
		threadpool.emplace_back(
		  std::thread(threadCallback, limit, i * limit, &(cacheParts[i]), i));
	Locator::getLogger()->info("LoadCache Started {} Threads", threads);
	while (data._threadsFinished < static_cast<int>(threads)) {
		data.waitForUpdate();
		if (abort) {
			break;
		}
		if (ld != nullptr) {
			ld->SetProgress(data._progress);
		}
		data.setUpdated(false);
	}
	for (auto& thread : threadpool)
		thread.join();
	if (abort) {
		for (auto& part : cacheParts) {
			for (auto* entry : part) {
				if (entry != nullptr) {
					delete entry->second;
					delete entry;
				}
			}
			part.clear();
		}
		if (corrupt && SONGINDEX != nullptr) {
			SONGINDEX->ResetDB();
		}
		return;
	}
	cache = join(cacheParts);
	Locator::getLogger()->info("Finished LoadCache");
}
void
SongCacheIndex::DeleteSongFromDBByCondition(const std::string& condition) const
{
	if (db == nullptr) {
		return;
	}
	try {
		db->exec(
		  ("DELETE FROM timingdatas WHERE ID IN (SELECT TIMINGDATAID FROM "
		   "steps WHERE SONGID IN(SELECT ID from songs WHERE " +
		   condition + "))")
			.c_str());
		db->exec(
		  ("DELETE FROM steps WHERE SONGID IN (SELECT ID from songs WHERE " +
		   condition + ")")
			.c_str());
		db->exec(("DELETE FROM songs WHERE " + condition).c_str());
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to execute Song Deletion from DB with condition "
		  "'{}'\nException: {}",
		  condition.c_str(),
		  e.what());
	}
}
void
SongCacheIndex::DeleteSongFromDB(Song* songPtr) const
{
	if (db == nullptr || songPtr == nullptr) {
		return;
	}
	const std::string& dir = songPtr->GetSongDir();
	const int64_t dirHash = static_cast<int64_t>(GetHashForDirectory(dir));
	try {
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM timingdatas WHERE ID IN (SELECT TIMINGDATAID FROM "
			  "steps WHERE SONGID IN (SELECT ID FROM songs WHERE DIR = ? AND "
			  "DIRHASH = ?))");
			q.bind(1, dir);
			q.bind(2, dirHash);
			q.exec();
		}
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM steps WHERE SONGID IN (SELECT ID FROM songs WHERE "
			  "DIR = ? AND DIRHASH = ?)");
			q.bind(1, dir);
			q.bind(2, dirHash);
			q.exec();
		}
		{
			SQLite::Statement q(
			  *db, "DELETE FROM songs WHERE DIR = ? AND DIRHASH = ?");
			q.bind(1, dir);
			q.bind(2, dirHash);
			q.exec();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to delete song '{}' (dirhash {}) from Cache DB: {}",
		  dir,
		  dirHash,
		  e.what());
	}
}
void
SongCacheIndex::DeleteSongFromDBByDir(const std::string& dir) const
{
	std::lock_guard<std::mutex> cacheWriteLock(m_CacheWriteMutex);
	DeleteSongFromDBByDirUnlocked(dir);
}
void
SongCacheIndex::DeleteSongFromDBByDirUnlocked(const std::string& dir) const
{
	if (db == nullptr) {
		return;
	}
	try {
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM timingdatas WHERE ID IN (SELECT TIMINGDATAID FROM "
			  "steps WHERE SONGID IN (SELECT ID FROM songs WHERE DIR = ?))");
			q.bind(1, dir);
			q.exec();
		}
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM steps WHERE SONGID IN (SELECT ID FROM songs WHERE "
			  "DIR = ?)");
			q.bind(1, dir);
			q.exec();
		}
		{
			SQLite::Statement q(*db, "DELETE FROM songs WHERE DIR = ?");
			q.bind(1, dir);
			q.exec();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to delete song by dir '{}' from Cache DB: {}", dir, e.what());
	}
}
void
SongCacheIndex::DeleteSongFromDBByDirHash(unsigned int hash) const
{
	if (db == nullptr) {
		return;
	}
	const int64_t dirHash = static_cast<int64_t>(hash);
	try {
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM timingdatas WHERE ID IN (SELECT TIMINGDATAID FROM "
			  "steps WHERE SONGID IN (SELECT ID FROM songs WHERE DIRHASH = "
			  "?))");
			q.bind(1, dirHash);
			q.exec();
		}
		{
			SQLite::Statement q(
			  *db,
			  "DELETE FROM steps WHERE SONGID IN (SELECT ID FROM songs WHERE "
			  "DIRHASH = ?)");
			q.bind(1, dirHash);
			q.exec();
		}
		{
			SQLite::Statement q(*db, "DELETE FROM songs WHERE DIRHASH = ?");
			q.bind(1, dirHash);
			q.exec();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to delete song by dirhash {} from Cache DB: {}",
		  dirHash,
		  e.what());
	}
}

unsigned
SongCacheIndex::GetCacheHash(const std::string& path) const
{
	unsigned iDirHash = 0;
	if (!CacheIndex.GetValue("Cache", MangleName(path), iDirHash))
		return 0;
	if (iDirHash == 0)
		++iDirHash; /* no 0 hash values */
	return iDirHash;
}

std::string
SongCacheIndex::MangleName(const std::string& Name)
{
	/* We store paths in an INI.  We can't store '='. */
	auto ret = Name;
	s_replace(ret, "=", "");
	return ret;
}

void
SongCacheIndex::StartTransaction()
{
	if (db == nullptr)
		return;
	if (curTransaction != nullptr)
		return;
	try {
		curTransaction = new SQLite::Transaction(*db);
	} catch (SQLite::Exception& e) {
		if (IsSqliteCorruptError(e.getErrorCode())) {
			Locator::getLogger()->warn(
			  "Failed to start transaction because DB was malformed (code {}). "
			  "Resetting and trying again...",
			  e.getErrorCode());
			ResetDB();
			if (db != nullptr) {
				try {
					curTransaction = new SQLite::Transaction(*db);
				} catch (std::exception& ee) {
					Locator::getLogger()->error(
					  "Failed to start transaction after trying a second time: "
					  "{}",
					  ee.what());
				}
			}
		} else {
			Locator::getLogger()->warn(
			  "Failed to start transaction due to SQLite Exception {}: {}",
			  e.getErrorCode(),
			  e.what());
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to start transaction due to exception: {}", e.what());
	}
}
void
SongCacheIndex::FinishTransaction()
{
	FlushDanCacheBatch();
	if (curTransaction == nullptr)
		return;
	try {
		curTransaction->commit();
	} catch (std::exception& e) {
		// DB transaction commit failed, we're destructing so we dont care.
		// There really shouldnt be a transaction left anyways
		Locator::getLogger()->warn(
		  "Failed to commit transaction due to exception: {}", e.what());
	}
	delete curTransaction;
	curTransaction = nullptr;
}

inline std::pair<std::string, int>
SongCacheIndex::SongFromStatement(Song* song, SQLite::Statement& query) const
{
	// SSC::StepsTagInfo reused_steps_info(&*song, &out, dir, true);
	SSCLoader loader;
	std::string dir;
	int dirhash = 0;

	try {
		int songid = query.getColumn(0);
		auto index = 1;
		song->m_fVersion =
		  static_cast<float>(static_cast<double>(query.getColumn(index++)));
		song->m_sMainTitle = static_cast<const char*>(query.getColumn(index++));
		song->m_sSubTitle = static_cast<const char*>(query.getColumn(index++));
		song->m_sArtist = static_cast<const char*>(query.getColumn(index++));
		song->m_sMainTitleTranslit =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sSubTitleTranslit =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sArtistTranslit =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sGenre = static_cast<const char*>(query.getColumn(index++));
		song->m_sOrigin = static_cast<const char*>(query.getColumn(index++));
		song->m_sCredit = static_cast<const char*>(query.getColumn(index++));
		Trim(song->m_sCredit);
		song->m_sBannerFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sBackgroundFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sPreviewVidFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sJacketFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sCDFile = static_cast<const char*>(query.getColumn(index++));
		song->m_sDiscFile = static_cast<const char*>(query.getColumn(index++));
		song->m_sLyricsFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sCDTitleFile =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sMusicFile = static_cast<const char*>(query.getColumn(index++));
		song->m_PreviewFile =
		  static_cast<const char*>(query.getColumn(index++));
		loader.ProcessInstrumentTracks(
		  *song, static_cast<const char*>(query.getColumn(index++)));
		song->m_SongTiming.m_fBeat0OffsetInSeconds =
		  static_cast<float>(static_cast<double>(query.getColumn(index++)));
		song->m_fMusicSampleStartSeconds =
		  static_cast<float>(static_cast<double>(query.getColumn(index++)));
		song->m_fMusicSampleLengthSeconds =
		  static_cast<float>(static_cast<double>(query.getColumn(index++)));

		auto selection = static_cast<int>(query.getColumn(index++));
		if (selection == 0)
			song->m_SelectionDisplay = song->SHOW_ALWAYS;
		else
			song->m_SelectionDisplay = song->SHOW_NEVER;

		auto bpmminIndex = index++;
		auto bpmmaxIndex = index++;
		auto BPMmin =
		  static_cast<float>(static_cast<double>(query.getColumn(bpmminIndex)));
		auto BPMmax =
		  static_cast<float>(static_cast<double>(query.getColumn(bpmmaxIndex)));
		if (query.isColumnNull(bpmminIndex) ||
			query.isColumnNull(bpmmaxIndex)) {
			if (query.isColumnNull(bpmminIndex) &&
				query.isColumnNull(bpmmaxIndex))
				song->m_DisplayBPMType = DISPLAY_BPM_ACTUAL;
			else
				song->m_DisplayBPMType = DISPLAY_BPM_RANDOM;
		} else {
			song->m_DisplayBPMType = DISPLAY_BPM_SPECIFIED;
			song->m_fSpecifiedBPMMin = BPMmin;
			song->m_fSpecifiedBPMMax = BPMmax;
		}

		auto title = song->GetMainTitle();
		SSCLoader::ProcessBPMs(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)),
		  title);
		SSCLoader::ProcessStops(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)),
		  title);
		loader.ProcessDelays(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)));
		SSCLoader::ProcessWarps(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)),
		  song->m_fVersion,
		  title);
		loader.ProcessTimeSignatures(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)));
		loader.ProcessTickcounts(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)));
		loader.ProcessCombos(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)));
		loader.ProcessSpeeds(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)));
		SSCLoader::ProcessScrolls(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)),
		  title);
		loader.ProcessFakes(song->m_SongTiming,
							static_cast<const char*>(query.getColumn(index++)));
		SSCLoader::ProcessLabels(
		  song->m_SongTiming,
		  static_cast<const char*>(query.getColumn(index++)),
		  title);

		song->SetSpecifiedLastSecond(
		  static_cast<float>(static_cast<double>(query.getColumn(index++))));

		std::string animations =
		  static_cast<const char*>(query.getColumn(index++));
		std::string animationstwo =
		  static_cast<const char*>(query.getColumn(index++));

		std::vector<std::string> aFGChangeExpressions;
		split(static_cast<const char*>(query.getColumn(index++)),
			  ",",
			  aFGChangeExpressions);

		for (size_t b = 0; b < aFGChangeExpressions.size(); ++b) {
			BackgroundChange change;
			if (loader.LoadFromBGChangesString(change,
											   aFGChangeExpressions[b])) {
				song->AddForegroundChange(change);
			}
		}
		std::string keysounds =
		  static_cast<const char*>(query.getColumn(index++));
		if (keysounds.length() >= 2 && keysounds.substr(0, 2) == "\\#") {
			keysounds = keysounds.substr(1);
		}
		split(keysounds, ",", song->m_vsKeysoundFile);
		song->SetFirstSecond(
		  static_cast<float>(static_cast<double>(query.getColumn(index++))));
		song->SetLastSecond(
		  static_cast<float>(static_cast<double>(query.getColumn(index++))));
		song->m_sSongFileName =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_bHasMusic = static_cast<int>(query.getColumn(index++)) != 0;
		song->m_bHasBanner = static_cast<int>(query.getColumn(index++)) != 0;
		song->m_fMusicLengthSeconds =
		  static_cast<float>(static_cast<double>(query.getColumn(index++)));
		dirhash = query.getColumn(index++);
		std::string dirt = query.getColumn(index++);
		dir = dirt;

		song->SetSongDir(dir);

		loader.ProcessBGChanges(*song, "BGCHANGES1", dir, animations);
		loader.ProcessBGChanges(*song, "BGCHANGES2", dir, animationstwo);

		Steps* pNewNotes = nullptr;

		SQLite::Statement qSteps(
		  *db, "SELECT * FROM steps WHERE SONGID=" + std::to_string(songid));

		while (qSteps.executeStep()) {
			auto stepsIndex = 0;

			pNewNotes = song->CreateSteps();
			qSteps.getColumn(stepsIndex++); // stepsID
			std::string chartName =
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++));
			pNewNotes->SetChartName(chartName);
			std::string stepsType =
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++));
			pNewNotes->m_StepsType = GAMEMAN->StringToStepsType(stepsType);
			pNewNotes->m_StepsTypeStr = stepsType;
			std::string description =
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++));
			pNewNotes->SetDescription(description);
			pNewNotes->SetChartStyle(
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++)));
			pNewNotes->SetDifficulty(static_cast<Difficulty>(
			  static_cast<int>(qSteps.getColumn(stepsIndex++))));
			pNewNotes->SetMeter(qSteps.getColumn(stepsIndex++));

			std::vector<std::vector<float>> o;
			std::stringstream msds;
			msds.str(static_cast<const char*>(qSteps.getColumn(stepsIndex++)));
			std::string msdsatrate;
			while (std::getline(msds, msdsatrate, ':')) {
				auto m = SSC::msdsplit(msdsatrate);
				o.push_back({ m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7] });
			}
			pNewNotes->SetAllMSD(o);

			pNewNotes->SetChartKey(
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++)));
			pNewNotes->SetMusicFile(
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++)));
			std::string radarValues =
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++));
			std::vector<std::string> values;
			split(radarValues, ",", values, true);
			RadarValues rv;
			rv.Zero();
			for (int i = 0; i < NUM_RadarCategory; ++i)
				rv[i] = StringToInt(values[i]);
			pNewNotes->SetCachedRadarValues(rv);
			pNewNotes->SetCredit(
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++)));

			/* If this is called, the chart does not use the same attacks
			 * as the Song's timing. No other changes are required. */
			if (!qSteps.isColumnNull(stepsIndex)) {
				int timingID = qSteps.getColumn(stepsIndex++);
				auto timingIndex = 1; // Skip the first value, the id
				SQLite::Statement qTiming(
				  *db,
				  "SELECT * FROM timingdatas WHERE ID=" +
					std::to_string(timingID));
				if (qTiming.executeStep()) {
					auto stepsTiming =
					  TimingData(song->m_SongTiming.m_fBeat0OffsetInSeconds);
					// Load timing data
					stepsTiming.m_fBeat0OffsetInSeconds = static_cast<float>(
					  static_cast<double>(qTiming.getColumn(timingIndex++)));
					SSCLoader::ProcessBPMs(stepsTiming,
										   static_cast<const char*>(
											 qTiming.getColumn(timingIndex++)),
										   dir);
					// steps_tag_handlers["BPMS"] = &SetStepsBPMs;
					SSCLoader::ProcessStops(stepsTiming,
											static_cast<const char*>(
											  qTiming.getColumn(timingIndex++)),
											dir);
					// steps_tag_handlers["STOPS"] = &SetStepsStops;
					SSCLoader::ProcessDelays(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["DELAYS"] = &SetStepsDelays;
					SSCLoader::ProcessWarps(stepsTiming,
											static_cast<const char*>(
											  qTiming.getColumn(timingIndex++)),
											song->m_fVersion,
											dir);
					// steps_tag_handlers["WARPS"] = &SetStepsWarps;
					SSCLoader::ProcessTimeSignatures(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["TIMESIGNATURES"] =
					// &SetStepsTimeSignatures;
					SSCLoader::ProcessTickcounts(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["TICKCOUNTS"] = &SetStepsTickCounts;
					SSCLoader::ProcessCombos(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["COMBOS"] = &SetStepsCombos;
					SSCLoader::ProcessSpeeds(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["SPEEDS"] = &SetStepsSpeeds;
					SSCLoader::ProcessScrolls(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					// steps_tag_handlers["SCROLLS"] = &SetStepsScrolls;
					SSCLoader::ProcessFakes(stepsTiming,
											static_cast<const char*>(
											  qTiming.getColumn(timingIndex++)),
											dir);
					// steps_tag_handlers["FAKES"] = &SetStepsFakes;
					SSCLoader::ProcessLabels(
					  stepsTiming,
					  static_cast<const char*>(
						qTiming.getColumn(timingIndex++)),
					  dir);
					stepsTiming.TidyUpData(true);
					pNewNotes->m_Timing = stepsTiming;
				}
			} else
				qSteps.getColumn(stepsIndex++);

			auto bpmminIndex = stepsIndex++;
			auto bpmmaxIndex = stepsIndex++;
			auto BPMmin = static_cast<float>(
			  static_cast<double>(qSteps.getColumn(bpmminIndex)));
			auto BPMmax = static_cast<float>(
			  static_cast<double>(qSteps.getColumn(bpmmaxIndex)));
			if (qSteps.isColumnNull(bpmminIndex) ||
				qSteps.isColumnNull(bpmmaxIndex)) {
				if (qSteps.isColumnNull(bpmminIndex) &&
					qSteps.isColumnNull(bpmmaxIndex))
					pNewNotes->SetDisplayBPM(DISPLAY_BPM_ACTUAL);
				else
					pNewNotes->SetDisplayBPM(DISPLAY_BPM_RANDOM);
			} else {
				pNewNotes->SetDisplayBPM(DISPLAY_BPM_SPECIFIED);
				pNewNotes->SetMinBPM(BPMmin);
				pNewNotes->SetMaxBPM(BPMmax);
			}
			pNewNotes->SetFirstSecond(
			  static_cast<float>(qSteps.getColumn(stepsIndex++).getDouble()));
			pNewNotes->SetLastSecond(
			  static_cast<float>(qSteps.getColumn(stepsIndex++).getDouble()));
			// pNewNotes->SetSMNoteData("");
			pNewNotes->TidyUpData();
			pNewNotes->SetFilename(
			  static_cast<const char*>(qSteps.getColumn(stepsIndex++)));
			auto serialized_notedata_blob = qSteps.getColumn(stepsIndex++);
			const auto* serialized_notedata_data =
			  static_cast<const NoteInfo*>(serialized_notedata_blob.getBlob());
			auto serialized_notedata_size =
			  serialized_notedata_blob.getBytes() / sizeof(NoteInfo);
			// sqlite gives us null when the length is 0
			if (serialized_notedata_data != nullptr)
				pNewNotes->serializenotedatacache.assign(
				  serialized_notedata_data,
				  static_cast<const NoteInfo*>(serialized_notedata_data +
											   serialized_notedata_size));
			// Skip SONGID (column 19) and read optional OSU_OD (column 20).
			++stepsIndex;
			if (stepsIndex < qSteps.getColumnCount() &&
				!qSteps.isColumnNull(stepsIndex)) {
				const float cachedOd =
				  static_cast<float>(qSteps.getColumn(stepsIndex).getDouble());
				if (std::isfinite(cachedOd)) {
					pNewNotes->SetOsuOD(cachedOd);
				}
			}
			song->AddSteps(pNewNotes);
		}

		song->m_SongTiming.m_sFile =
		  dir; // songs still have their fallback timing.
		song->m_fVersion = STEPFILE_VERSION_NUMBER;

		song->m_sMusicPath = static_cast<const char*>(query.getColumn(index++));
		song->m_PreviewPath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sBannerPath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sJacketPath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sCDPath = static_cast<const char*>(query.getColumn(index++));
		song->m_sDiscPath = static_cast<const char*>(query.getColumn(index++));
		song->m_sLyricsPath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sBackgroundPath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sCDTitlePath =
		  static_cast<const char*>(query.getColumn(index++));
		song->m_sPreviewVidPath =
		  static_cast<const char*>(query.getColumn(index++));

		// DateTime::FromString returns false if it fails, the default is Today
		DateTime d = DateTime();
		auto success = d.FromString(query.getColumn(index++));
		if (success)
			song->dateAdded = d;

	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Exception occurred while loading file from cache: {}", e.what());
	}

	SMLoader::TidyUpData(*song, true);

	if (song->m_sMainTitle.empty() ||
		(song->m_sMusicFile.empty() && song->m_vsKeysoundFile.empty())) {
		/*Locator::getLogger()->warn("Main title or music file for '{}' came up
		   blank, forced to " "fall back on TidyUpData to fix title and paths.
		   Do not use "
				  "# or ; in a song title.", dir.c_str());*/
		// Tell TidyUpData that it's not loaded from the cache because it needs
		// to hit the song folder to find the files that weren't found. -Kyz
		song->TidyUpData(false, false);
	}
	return { dir, dirhash };
}
/*	Load a song from Cache DB
	Returns true if it was loaded**/
bool
SongCacheIndex::LoadSongFromCache(Song* song, const std::string& dir)
{
	if (db == nullptr || song == nullptr) {
		return false;
	}
	try {
		SQLite::Statement query(
		  *db, "SELECT * FROM songs WHERE DIR=? AND DIRHASH=?");
		query.bind(1, dir);
		query.bind(2, GetHashForDirectory(song->GetSongDir()));

		// No cache entry => return false
		if (!query.executeStep())
			return false;

		SongFromStatement(song, query);
		for (auto* steps : song->GetAllSteps()) {
			if (steps == nullptr || !steps->IsMultiKeyRatedStepsType() ||
				steps->GetChartKey().empty()) {
				continue;
			}
			StepsMultiKeyCache mk;
			if (LoadMultiKeyRating(steps->GetChartKey(), mk)) {
				const float stepsOd = steps->GetOsuOD();
				const bool odMatches =
				  stepsOd < 0.0f ||
				  (mk.osuOd >= 0.0f &&
				   std::llround(static_cast<double>(stepsOd) * 100.0) ==
					 std::llround(static_cast<double>(mk.osuOd) * 100.0));
				if (odMatches) {
					steps->SetMultiKeyCache(mk);
					if (stepsOd < 0.0f && mk.osuOd >= 0.0f) {
						steps->SetOsuOD(mk.osuOd);
					}
				}
			}
		}
	} catch (SQLite::Exception& e) {
		Locator::getLogger()->error(
		  "Error reading song {} from cache (code {}): {}",
		  dir.c_str(),
		  e.getErrorCode(),
		  e.what());
		if (IsSqliteCorruptError(e.getErrorCode())) {
			ResetDB();
		}
		return false;
	} catch (std::exception& e) {
		Locator::getLogger()->error(
		  "Error reading song {} from cache: {}", dir.c_str(), e.what());
		return false;
	}
	return true;
}

bool
SongCacheIndex::LoadMultiKeyRating(const std::string& chartkey,
								   StepsMultiKeyCache& out) const
{
	if (db == nullptr || chartkey.empty()) {
		return false;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		SQLite::Statement q(*db,
							"SELECT calc_ver, osu_od, blob FROM "
							"multikey_ratings WHERE chartkey = ?");
		q.bind(1, chartkey);
		if (!q.executeStep()) {
			return false;
		}
		const int32_t calcVer = q.getColumn(0).getInt();
		const float osuOd = static_cast<float>(q.getColumn(1).getDouble());
		const auto blobCol = q.getColumn(2);
		return UnpackMultiKeyBlob(
		  blobCol.getBlob(), blobCol.getBytes(), calcVer, osuOd, out);
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to load multikey_ratings row for {}: {}", chartkey, e.what());
		return false;
	}
}

void
SongCacheIndex::LoadAllMultiKeyRatings(
  std::unordered_map<std::string, StepsMultiKeyCache>& out) const
{
	out.clear();
	if (db == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		SQLite::Statement q(*db,
							"SELECT chartkey, calc_ver, osu_od, blob FROM "
							"multikey_ratings WHERE calc_ver = ?");
		q.bind(1, MultiKeyCalc::GetCalcVersion());
		while (q.executeStep()) {
			const std::string ck = static_cast<const char*>(q.getColumn(0));
			const int32_t calcVer = q.getColumn(1).getInt();
			const float osuOd = static_cast<float>(q.getColumn(2).getDouble());
			const auto blobCol = q.getColumn(3);
			StepsMultiKeyCache mk;
			if (!ck.empty() &&
				UnpackMultiKeyBlob(
				  blobCol.getBlob(), blobCol.getBytes(), calcVer, osuOd, mk)) {
				out.emplace(ck, mk);
			}
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Failed to bulk-load multikey_ratings: {}",
								   e.what());
	}
}

bool
SongCacheIndex::SaveMultiKeyRating(const std::string& chartkey,
								   const StepsMultiKeyCache& cache) const
{
	if (db == nullptr || chartkey.empty() ||
		(!cache.valid && !cache.populated)) {
		return false;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		static constexpr uint8_t kEmptyBlob = 0;
		SQLite::Statement stmt(
		  *db,
		  "INSERT OR REPLACE INTO multikey_ratings "
		  "(chartkey, calc_ver, osu_od, blob) VALUES (?, ?, ?, ?)");
		stmt.bind(1, chartkey);
		stmt.bind(2, MultiKeyCalc::GetCalcVersion());
		stmt.bind(3, static_cast<double>(cache.osuOd));
		if (cache.valid) {
			const auto blob = PackMultiKeyBlob(cache);
			stmt.bind(4, blob.data(), static_cast<int>(blob.size()));
			stmt.exec();
		} else {
			stmt.bind(4, static_cast<const void*>(&kEmptyBlob), 0);
			stmt.exec();
		}
		return true;
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to save multikey_ratings row for {}: {}", chartkey, e.what());
		return false;
	}
}

void
SongCacheIndex::SaveMultiKeyRatingsBatch(
  const std::vector<std::pair<std::string, StepsMultiKeyCache>>& rows) const
{
	if (db == nullptr || rows.empty()) {
		return;
	}
	std::scoped_lock lk(m_CacheWriteMutex, m_MultiKeyDbMutex);
	try {
		std::unique_ptr<SQLite::Transaction> localTxn;
		if (sqlite3_get_autocommit(db->getHandle()) != 0) {
			localTxn = std::make_unique<SQLite::Transaction>(*db);
		}
		const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
		static constexpr uint8_t kEmptyBlob = 0;
		SQLite::Statement stmt(
		  *db,
		  "INSERT OR REPLACE INTO multikey_ratings "
		  "(chartkey, calc_ver, osu_od, blob) VALUES (?, ?, ?, ?)");
		for (const auto& [ck, cache] : rows) {
			if (ck.empty() || (!cache.valid && !cache.populated)) {
				continue;
			}
			stmt.reset();
			stmt.clearBindings();
			stmt.bind(1, ck);
			stmt.bind(2, calcVer);
			stmt.bind(3, static_cast<double>(cache.osuOd));
			if (cache.valid) {
				const auto blob = PackMultiKeyBlob(cache);
				stmt.bind(4, blob.data(), static_cast<int>(blob.size()));
				stmt.exec();
			} else {
				stmt.bind(4, static_cast<const void*>(&kEmptyBlob), 0);
				stmt.exec();
			}
		}
		if (localTxn != nullptr) {
			localTxn->commit();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to batch-save multikey_ratings ({} rows): {}",
		  rows.size(),
		  e.what());
	}
}

void
SongCacheIndex::QueueStepsOsuODUpdate(const std::string& chartkey,
									  float osuOd) const
{
	if (db == nullptr || chartkey.empty() || !std::isfinite(osuOd)) {
		return;
	}
	bool shouldFlush = false;
	{
		std::lock_guard<std::mutex> pendingLk(m_PendingDanMutex);
		m_PendingOsuOdUpdates.insert_or_assign(chartkey, osuOd);
		shouldFlush = (m_PendingDanWrites.size() +
					   m_PendingOsuOdUpdates.size()) >=
					  kDanCacheAutoFlushThreshold;
	}
	if (shouldFlush) {
		FlushDanCacheBatch();
	}
}

void
SongCacheIndex::UpdateStepsOsuODBatch(
  const std::vector<std::pair<std::string, float>>& rows) const
{
	if (db == nullptr || rows.empty()) {
		return;
	}
	std::scoped_lock lk(m_CacheWriteMutex, m_MultiKeyDbMutex);
	try {
		std::unique_ptr<SQLite::Transaction> localTxn;
		if (sqlite3_get_autocommit(db->getHandle()) != 0) {
			localTxn = std::make_unique<SQLite::Transaction>(*db);
		}
		SQLite::Statement stmt(
		  *db, "UPDATE steps SET OSU_OD = ? WHERE CHARTKEY = ?");
		for (const auto& [ck, od] : rows) {
			if (ck.empty() || !std::isfinite(od)) {
				continue;
			}
			stmt.reset();
			stmt.clearBindings();
			stmt.bind(1, static_cast<double>(od));
			stmt.bind(2, ck);
			stmt.exec();
		}
		if (localTxn != nullptr) {
			localTxn->commit();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to batch-update steps.OSU_OD ({} rows): {}",
		  rows.size(),
		  e.what());
	}
}

bool
SongCacheIndex::LoadModRating(const std::string& chartkey,
							  uint32_t modMask,
							  StepsModRatingCache& out) const
{
	if (db == nullptr || chartkey.empty() || modMask == 0u) {
		return false;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		SQLite::Statement q(*db,
							"SELECT calc_ver, osu_od_centi, payload FROM "
							"mod_ratings WHERE chartkey = ? AND mod_mask = ?");
		q.bind(1, chartkey);
		q.bind(2, static_cast<int64_t>(modMask));
		if (!q.executeStep()) {
			return false;
		}
		const int32_t calcVer = q.getColumn(0).getInt();
		const int32_t odCenti = q.getColumn(1).getInt();
		const auto blobCol = q.getColumn(2);
		return UnpackModRatingBlob(
		  blobCol.getBlob(), blobCol.getBytes(), calcVer, odCenti, out);
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to load mod_ratings row for {}: {}", chartkey, e.what());
		return false;
	}
}

void
SongCacheIndex::LoadAllModRatings(
  uint32_t modMask,
  std::unordered_map<std::string, StepsModRatingCache>& out) const
{
	out.clear();
	if (db == nullptr || modMask == 0u) {
		return;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		SQLite::Statement q(*db,
							"SELECT chartkey, calc_ver, osu_od_centi, payload "
							"FROM mod_ratings WHERE mod_mask = ?");
		q.bind(1, static_cast<int64_t>(modMask));
		while (q.executeStep()) {
			const std::string ck = static_cast<const char*>(q.getColumn(0));
			const int32_t calcVer = q.getColumn(1).getInt();
			const int32_t odCenti = q.getColumn(2).getInt();
			const auto blobCol = q.getColumn(3);
			StepsModRatingCache cache;
			if (!ck.empty() &&
				UnpackModRatingBlob(blobCol.getBlob(),
									blobCol.getBytes(),
									calcVer,
									odCenti,
									cache)) {
				out.emplace(ck, cache);
			}
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Failed to bulk-load mod_ratings: {}",
								   e.what());
	}
}

bool
SongCacheIndex::SaveModRating(const std::string& chartkey,
							  uint32_t modMask,
							  const StepsModRatingCache& cache) const
{
	if (db == nullptr || chartkey.empty() || modMask == 0u ||
		(!cache.valid && !cache.populated)) {
		return false;
	}
	SaveModRatingsBatch({ ModRatingRow{ chartkey, modMask, cache } });
	return true;
}

void
SongCacheIndex::SaveModRatingsBatch(const std::vector<ModRatingRow>& rows) const
{
	if (db == nullptr || rows.empty()) {
		return;
	}
	std::scoped_lock lk(m_CacheWriteMutex, m_MultiKeyDbMutex);
	try {
		std::unique_ptr<SQLite::Transaction> localTxn;
		if (sqlite3_get_autocommit(db->getHandle()) != 0) {
			localTxn = std::make_unique<SQLite::Transaction>(*db);
		}
		static constexpr uint8_t kEmptyBlob = 0;
		SQLite::Statement stmt(
		  *db,
		  "INSERT OR REPLACE INTO mod_ratings "
		  "(chartkey, mod_mask, calc_ver, osu_od_centi, payload) "
		  "VALUES (?, ?, ?, ?, ?)");
		for (const auto& row : rows) {
			if (row.chartkey.empty() || row.modMask == 0u ||
				(!row.cache.valid && !row.cache.populated)) {
				continue;
			}
			stmt.reset();
			stmt.clearBindings();
			stmt.bind(1, row.chartkey);
			stmt.bind(2, static_cast<int64_t>(row.modMask));
			stmt.bind(3, row.cache.calcVer);
			stmt.bind(4, row.cache.osuOdCenti);
			if (!row.cache.valid) {
				stmt.bind(5, static_cast<const void*>(&kEmptyBlob), 0);
				stmt.exec();
			} else if (row.cache.isMultiKey) {
				const auto blob = PackMultiKeyBlob(row.cache.multiKey);
				stmt.bind(5, blob.data(), static_cast<int>(blob.size()));
				stmt.exec();
			} else {
				const auto blob = PackMinaModBlob(row.cache);
				stmt.bind(5, blob.data(), static_cast<int>(blob.size()));
				stmt.exec();
			}
		}
		if (localTxn != nullptr) {
			localTxn->commit();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn("Failed to batch-save mod_ratings ({} rows): {}",
								   rows.size(),
								   e.what());
	}
}

bool
SongCacheIndex::LoadDanCache(const std::string& chartkey,
							 int ratePermille,
							 int odCenti,
							 MultiKeyCalc::DanEstimate& out) const
{
	return LoadDanCacheV2(chartkey, kModMaskNone, ratePermille, odCenti, out);
}

bool
SongCacheIndex::SaveDanCache(const std::string& chartkey,
							 int ratePermille,
							 int odCenti,
							 const MultiKeyCalc::DanEstimate& est) const
{
	return SaveDanCacheV2(chartkey, kModMaskNone, ratePermille, odCenti, est);
}

bool
SongCacheIndex::LoadDanCacheV2(const std::string& chartkey,
							   uint32_t modMask,
							   int ratePermille,
							   int odCenti,
							   MultiKeyCalc::DanEstimate& out) const
{
	if (chartkey.empty()) {
		return false;
	}
	const DanCacheKey key{ chartkey, modMask, ratePermille, odCenti };
	{
		std::lock_guard<std::mutex> pendingLk(m_PendingDanMutex);
		if (const auto it = m_PendingDanWrites.find(key);
			it != m_PendingDanWrites.end()) {
			out = it->second;
			return true;
		}
	}
	if (db == nullptr) {
		return false;
	}
	std::lock_guard<std::mutex> lk(m_MultiKeyDbMutex);
	try {
		SQLite::Statement q(
		  *db,
		  "SELECT payload FROM dan_cache_v2 WHERE chartkey = ? AND "
		  "mod_mask = ? AND rate_permille = ? AND od_centi = ?");
		q.bind(1, chartkey);
		q.bind(2, static_cast<int64_t>(modMask));
		q.bind(3, ratePermille);
		q.bind(4, odCenti);
		if (!q.executeStep()) {
			return false;
		}
		const auto blobCol = q.getColumn(0);
		return UnpackDanV2Blob(blobCol.getBlob(),
							   blobCol.getBytes(),
							   MultiKeyCalc::GetCalcVersion(),
							   out);
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to load dan_cache_v2 row for {}: {}", chartkey, e.what());
		return false;
	}
}

bool
SongCacheIndex::SaveDanCacheV2(const std::string& chartkey,
							   uint32_t modMask,
							   int ratePermille,
							   int odCenti,
							   const MultiKeyCalc::DanEstimate& est) const
{
	const bool isUnsupportedSentinel =
	  !est.valid && est.status == MultiKeyCalc::CalcStatus::Unsupported;
	if (db == nullptr || chartkey.empty() ||
		(!est.valid && !isUnsupportedSentinel)) {
		return false;
	}
	bool shouldFlush = false;
	{
		std::lock_guard<std::mutex> pendingLk(m_PendingDanMutex);
		m_PendingDanWrites.insert_or_assign(
		  DanCacheKey{ chartkey, modMask, ratePermille, odCenti }, est);
		shouldFlush = (m_PendingDanWrites.size() +
					   m_PendingOsuOdUpdates.size()) >=
					  kDanCacheAutoFlushThreshold;
	}
	if (shouldFlush) {
		FlushDanCacheBatch();
	}
	return true;
}

size_t
SongCacheIndex::PendingDanWriteCount() const
{
	std::lock_guard<std::mutex> pendingLk(m_PendingDanMutex);
	return m_PendingDanWrites.size() + m_PendingOsuOdUpdates.size();
}

void
SongCacheIndex::FlushDanCacheBatch() const
{
	if (db == nullptr) {
		return;
	}
	std::unordered_map<DanCacheKey, MultiKeyCalc::DanEstimate, DanCacheKeyHash>
	  batch;
	std::unordered_map<std::string, float> odBatch;
	{
		std::lock_guard<std::mutex> pendingLk(m_PendingDanMutex);
		if (m_PendingDanWrites.empty() && m_PendingOsuOdUpdates.empty()) {
			return;
		}
		batch.swap(m_PendingDanWrites);
		odBatch.swap(m_PendingOsuOdUpdates);
	}
	std::scoped_lock lk(m_CacheWriteMutex, m_MultiKeyDbMutex);
	try {
		std::unique_ptr<SQLite::Transaction> localTxn;
		if (sqlite3_get_autocommit(db->getHandle()) != 0) {
			localTxn = std::make_unique<SQLite::Transaction>(*db);
		}
		if (!batch.empty()) {
			const int32_t calcVer = MultiKeyCalc::GetCalcVersion();
			SQLite::Statement stmt(
			  *db,
			  "INSERT OR REPLACE INTO dan_cache_v2 "
			  "(chartkey, mod_mask, rate_permille, od_centi, payload) "
			  "VALUES (?, ?, ?, ?, ?)");
			for (const auto& [key, est] : batch) {
				const auto blob = PackDanV2Blob(est, calcVer);
				stmt.reset();
				stmt.clearBindings();
				stmt.bind(1, key.chartkey);
				stmt.bind(2, static_cast<int64_t>(key.modMask));
				stmt.bind(3, key.ratePermille);
				stmt.bind(4, key.odCenti);
				stmt.bind(5, blob.data(), static_cast<int>(blob.size()));
				stmt.exec();
			}
		}
		if (!odBatch.empty()) {
			SQLite::Statement odStmt(
			  *db, "UPDATE steps SET OSU_OD = ? WHERE CHARTKEY = ?");
			for (const auto& [ck, od] : odBatch) {
				if (ck.empty() || !std::isfinite(od)) {
					continue;
				}
				odStmt.reset();
				odStmt.clearBindings();
				odStmt.bind(1, static_cast<double>(od));
				odStmt.bind(2, ck);
				odStmt.exec();
			}
		}
		if (localTxn != nullptr) {
			localTxn->commit();
		}
	} catch (std::exception& e) {
		Locator::getLogger()->warn(
		  "Failed to batch-flush dan_cache_v2/OSU_OD ({} dan, {} od rows): {}",
		  batch.size(),
		  odBatch.size(),
		  e.what());
	}
}
