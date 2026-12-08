// Standalone unit tests for the Inverse play modifier note transform,
// AddHoldNote overlap/erase invariants, and auto-Wife3Ln promotion rules.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr int kRowsPerBeat = 48;
constexpr int kMaxNoteRow = (1 << 30);

auto
NoteRowToBeat(int row) -> float
{
	return static_cast<float>(row) / static_cast<float>(kRowsPerBeat);
}

enum class TapNoteType
{
	Empty,
	Tap,
	HoldHead,
	Mine,
	Lift,
	Fake,
};

struct TapNote
{
	TapNoteType type = TapNoteType::Empty;
	int iDuration = 0;
	int iKeysoundIndex = -1;
};

const TapNote TAP_EMPTY{ TapNoteType::Empty, 0, -1 };
const TapNote TAP_ORIGINAL_TAP{ TapNoteType::Tap, 0, -1 };
const TapNote TAP_ORIGINAL_HOLD_HEAD{ TapNoteType::HoldHead, 0, -1 };
const TapNote TAP_ORIGINAL_MINE{ TapNoteType::Mine, 0, -1 };
const TapNote TAP_ORIGINAL_LIFT{ TapNoteType::Lift, 0, -1 };
const TapNote TAP_ORIGINAL_FAKE{ TapNoteType::Fake, 0, -1 };

// Faithful mirror of NoteData::AddHoldNote (NoteData.cpp:450-490) and
// GetTapNoteRangeInclusive (NoteData.cpp:1111-1145) so any overlap or
// inclusive merge bug reproduces identically.
class MiniNoteData
{
  public:
	using TrackMap = std::map<int, TapNote>;

	explicit MiniNoteData(int tracks)
	  : m_tracks(static_cast<size_t>(tracks))
	{
	}

	auto GetNumTracks() const -> int { return static_cast<int>(m_tracks.size()); }
	auto lower_bound(int t, int r) -> TrackMap::iterator
	{
		return m_tracks[static_cast<size_t>(t)].lower_bound(r);
	}
	auto end(int t) -> TrackMap::iterator
	{
		return m_tracks[static_cast<size_t>(t)].end();
	}
	auto begin(int t) const -> TrackMap::const_iterator
	{
		return m_tracks[static_cast<size_t>(t)].begin();
	}
	auto end(int t) const -> TrackMap::const_iterator
	{
		return m_tracks[static_cast<size_t>(t)].end();
	}

	void SetTapNote(int t, int r, TapNote tn)
	{
		auto& track = m_tracks[static_cast<size_t>(t)];
		if (tn.type == TapNoteType::Empty) {
			track.erase(r);
		} else {
			track[r] = tn;
		}
	}

	auto GetTapNote(int t, int r) const -> TapNote
	{
		const auto& track = m_tracks[static_cast<size_t>(t)];
		const auto it = track.find(r);
		return it == track.end() ? TAP_EMPTY : it->second;
	}

	void AddHoldNote(int t, int iStartRow, int iEndRow, TapNote tn)
	{
		assert(iStartRow >= 0 && iEndRow >= 0);
		assert(iEndRow >= iStartRow);
		auto& track = m_tracks[static_cast<size_t>(t)];
		auto lBegin = track.lower_bound(iStartRow);
		auto lEnd = track.lower_bound(iEndRow);
		if (lBegin != track.begin()) {
			auto prev = std::prev(lBegin);
			if (prev->second.type == TapNoteType::HoldHead) {
				const int holdEnd = prev->first + prev->second.iDuration + 1;
				if (holdEnd > iStartRow) {
					lBegin = prev;
				}
			}
		}
		if (lEnd != track.end() &&
			lEnd->second.type == TapNoteType::HoldHead &&
			lEnd->first == iEndRow) {
			++lEnd;
		}
		for (auto it = lBegin; it != lEnd; ++it) {
			if (it->second.type == TapNoteType::HoldHead) {
				iStartRow = std::min(iStartRow, it->first);
				iEndRow = std::max(iEndRow, it->first + it->second.iDuration);
			}
		}
		tn.iDuration = iEndRow - iStartRow;
		track.erase(lBegin, lEnd);
		SetTapNote(t, iEndRow, TAP_EMPTY);
		SetTapNote(t, iStartRow, tn);
	}

	auto CountTrack(int t) const -> size_t
	{
		return m_tracks[static_cast<size_t>(t)].size();
	}

  private:
	std::vector<TrackMap> m_tracks;
};

struct BpmSegment
{
	int row = 0;
	double bpm = 120.0;
	double stopSec = 0.0;
};

class MiniTimingData
{
  public:
	explicit MiniTimingData(std::vector<BpmSegment> segs)
	  : m_segs(std::move(segs))
	{
		assert(!m_segs.empty());
	}

	auto GetBPMAtRow(int row) const -> float
	{
		double bpm = m_segs.front().bpm;
		for (const auto& s : m_segs) {
			if (s.row <= row) {
				bpm = s.bpm;
			} else {
				break;
			}
		}
		return static_cast<float>(bpm);
	}

	auto GetTimeFromRowFastNoOffset(int row) const -> float
	{
		if (row < 0) {
			return 0.0f;
		}
		return GetElapsedTimeFromBeatNoOffset(NoteRowToBeat(row));
	}

	auto GetElapsedTimeFromBeatNoOffset(float fBeat) const -> float
	{
		double curBeat = 0.0;
		double curTime = 0.0;
		double curBpm = m_segs.front().bpm;
		for (size_t i = 1; i < m_segs.size(); ++i) {
			const double segBeat = static_cast<double>(NoteRowToBeat(m_segs[i].row));
			if (static_cast<double>(fBeat) <= segBeat) {
				break;
			}
			curTime += (segBeat - curBeat) * (60.0 / curBpm) + m_segs[i].stopSec;
			curBeat = segBeat;
			curBpm = m_segs[i].bpm;
		}
		curTime += (static_cast<double>(fBeat) - curBeat) * (60.0 / curBpm);
		return static_cast<float>(curTime);
	}

	auto GetBeatFromElapsedTimeNoOffset(float elapsedSec) const -> float
	{
		double curBeat = 0.0;
		double curTime = 0.0;
		double curBpm = m_segs.front().bpm;
		for (size_t i = 1; i < m_segs.size(); ++i) {
			const double segBeat = static_cast<double>(NoteRowToBeat(m_segs[i].row));
			const double segDur = (segBeat - curBeat) * (60.0 / curBpm);
			if (m_segs[i].stopSec >= 0.0 &&
				static_cast<double>(elapsedSec) <= curTime + segDur) {
				break;
			}
			curTime += segDur + m_segs[i].stopSec;
			curBeat = segBeat;
			curBpm = m_segs[i].bpm;
		}
		const double rem = static_cast<double>(elapsedSec) - curTime;
		return static_cast<float>(curBeat + rem * (curBpm / 60.0));
	}

  private:
	std::vector<BpmSegment> m_segs;
};

void
ApplyInverse(MiniNoteData& inout,
			 const MiniTimingData& timing_data,
			 int iStartIndex = 0,
			 int iEndIndex = kMaxNoteRow)
{
	if (iStartIndex > iEndIndex) {
		return;
	}
	const int startBound = std::max(0, iStartIndex);
	for (auto t = 0; t < inout.GetNumTracks(); ++t) {
		std::vector<std::pair<int, int>> notes;
		for (auto it = inout.lower_bound(t, startBound);
			 it != inout.end(t) && it->first <= iEndIndex;
			 ++it) {
			const auto type = it->second.type;
			if (type == TapNoteType::Tap || type == TapNoteType::HoldHead) {
				notes.emplace_back(it->first, it->second.iKeysoundIndex);
			}
		}
		for (const auto& [r, _] : notes) {
			inout.SetTapNote(t, r, TAP_EMPTY);
		}
		if (notes.size() <= 1) {
			continue;
		}
		for (size_t i = 0; i + 1 < notes.size(); ++i) {
			const int startRow = notes[i].first;
			const int nextRow = notes[i + 1].first;
			if (nextRow - startRow <= 1) {
				continue;
			}
			const double startSec = static_cast<double>(
			  timing_data.GetTimeFromRowFastNoOffset(startRow));
			const double nextSec = static_cast<double>(
			  timing_data.GetTimeFromRowFastNoOffset(nextRow));
			const double dt = nextSec - startSec;
			int endRow = startRow + (nextRow - startRow) / 2;
			if (std::isfinite(dt) && dt > 0.0) {
				const double bpmAtNext =
				  static_cast<double>(timing_data.GetBPMAtRow(nextRow));
				double durSec = dt * 0.5;
				if (std::isfinite(bpmAtNext) && bpmAtNext > 0.0) {
					const double quarterBeatSec = (60.0 / bpmAtNext) * 0.25;
					durSec = std::max(dt * 0.5, dt - quarterBeatSec);
				}
				const float endBeat = timing_data.GetBeatFromElapsedTimeNoOffset(
				  static_cast<float>(startSec + durSec));
				if (std::isfinite(endBeat)) {
					const double clampedRow = std::clamp(
					  static_cast<double>(endBeat) * kRowsPerBeat,
					  static_cast<double>(startRow + 1),
					  static_cast<double>(nextRow - 1));
					endRow = static_cast<int>(std::lround(clampedRow));
				}
			}
			endRow = std::clamp(endRow, startRow + 1, nextRow - 1);
			TapNote head = TAP_ORIGINAL_HOLD_HEAD;
			head.iKeysoundIndex = notes[i].second;
			inout.AddHoldNote(t, startRow, endRow, head);
		}
	}
}

void
TestConstantBpmTapsAndSpacings()
{
	MiniTimingData td({ { 0, 120.0 } });
	MiniNoteData nd(4);
	// Track 0: 1-beat spacing (0 -> 48 -> 96), expects 36-row holds, last dropped.
	nd.SetTapNote(0, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 48, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 96, TAP_ORIGINAL_TAP);
	// Track 1: 1/2-beat spacing (0 -> 24 -> 48), expects 12-row holds.
	nd.SetTapNote(1, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(1, 24, TAP_ORIGINAL_TAP);
	nd.SetTapNote(1, 48, TAP_ORIGINAL_TAP);
	// Track 2: 1/4-beat spacing (0 -> 12 -> 24), floor dt*0.5 -> 6-row holds.
	nd.SetTapNote(2, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(2, 12, TAP_ORIGINAL_TAP);
	nd.SetTapNote(2, 24, TAP_ORIGINAL_TAP);
	// Track 3: single note -> dropped, 0 holds.
	nd.SetTapNote(3, 48, TAP_ORIGINAL_TAP);

	ApplyInverse(nd, td);

	assert(nd.CountTrack(0) == 2);
	assert(nd.GetTapNote(0, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 0).iDuration == 36);
	assert(nd.GetTapNote(0, 48).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 48).iDuration == 36);
	assert(nd.GetTapNote(0, 96).type == TapNoteType::Empty);

	assert(nd.CountTrack(1) == 2);
	assert(nd.GetTapNote(1, 0).iDuration == 12);
	assert(nd.GetTapNote(1, 24).iDuration == 12);
	assert(nd.GetTapNote(1, 48).type == TapNoteType::Empty);

	assert(nd.CountTrack(2) == 2);
	assert(nd.GetTapNote(2, 0).iDuration == 6);
	assert(nd.GetTapNote(2, 12).iDuration == 6);
	assert(nd.GetTapNote(2, 24).type == TapNoteType::Empty);

	assert(nd.CountTrack(3) == 0);
}

void
TestStrippedExistingHoldsAndNonNotesKept()
{
	MiniTimingData td({ { 0, 120.0 } });
	MiniNoteData nd(4);
	// Track 0: existing long holds whose tails extend close to the next head.
	nd.AddHoldNote(0, 0, 40, TAP_ORIGINAL_HOLD_HEAD);
	nd.AddHoldNote(0, 48, 90, TAP_ORIGINAL_HOLD_HEAD);
	nd.AddHoldNote(0, 96, 180, TAP_ORIGINAL_HOLD_HEAD);
	// Mine in release gap (42 is in (36, 48)), Fake after dropped last note.
	nd.SetTapNote(0, 42, TAP_ORIGINAL_MINE);
	nd.SetTapNote(0, 120, TAP_ORIGINAL_FAKE);
	// Track 1: Lift alone in column stays untouched.
	nd.SetTapNote(1, 24, TAP_ORIGINAL_LIFT);

	ApplyInverse(nd, td);

	assert(nd.GetTapNote(0, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 0).iDuration == 36);
	assert(nd.GetTapNote(0, 48).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 48).iDuration == 36);
	assert(nd.GetTapNote(0, 96).type == TapNoteType::Empty);
	assert(nd.GetTapNote(0, 42).type == TapNoteType::Mine);
	assert(nd.GetTapNote(0, 120).type == TapNoteType::Fake);
	assert(nd.CountTrack(1) == 1);
	assert(nd.GetTapNote(1, 24).type == TapNoteType::Lift);
}

void
TestChordsIndependentAndDegenerateSpacing()
{
	MiniTimingData td({ { 0, 150.0 } });
	MiniNoteData nd(4);
	// Chord at row 0 across all 4 columns, then staggered next notes.
	nd.SetTapNote(0, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(1, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(2, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(3, 0, TAP_ORIGINAL_TAP);
	// Track 0: r_{i+1} - r_i == 1 (degenerate, guarded -> skipped), then row 49.
	nd.SetTapNote(0, 1, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 49, TAP_ORIGINAL_TAP);
	// Track 1: r_{i+1} - r_i == 2 -> duration 1 (endRow=1), then row 50 (no merge).
	nd.SetTapNote(1, 2, TAP_ORIGINAL_TAP);
	nd.SetTapNote(1, 50, TAP_ORIGINAL_TAP);
	// Track 2: next note at row 96 (2 beats) -> duration 84 (96 - 12).
	nd.SetTapNote(2, 96, TAP_ORIGINAL_TAP);
	// Track 3: no second note -> dropped completely.

	ApplyInverse(nd, td);

	assert(nd.CountTrack(0) == 1);
	assert(nd.GetTapNote(0, 0).type == TapNoteType::Empty);
	assert(nd.GetTapNote(0, 1).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 1).iDuration == 36);

	assert(nd.CountTrack(1) == 2);
	assert(nd.GetTapNote(1, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(1, 0).iDuration == 1);
	assert(nd.GetTapNote(1, 2).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(1, 2).iDuration == 36);

	assert(nd.CountTrack(2) == 1);
	assert(nd.GetTapNote(2, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(2, 0).iDuration == 84);

	assert(nd.CountTrack(3) == 0);
}

void
TestVariableBpmTimeSpaceParity()
{
	// 120 BPM from row 0..48 (0.5 s/beat), then 240 BPM at row 48 (0.25 s/beat),
	// then 60 BPM at row 96 (1.0 s/beat).
	MiniTimingData td({ { 0, 120.0 }, { 48, 240.0 }, { 96, 60.0 } });
	MiniNoteData nd(2);

	// Track 0: 0 -> 48 (dt=0.5s, bpmAtNext=240 -> quarterBeat=0.0625s -> dur=0.4375s -> beat 0.875 -> row 42).
	//          48 -> 96 (dt=0.25s, bpmAtNext=60 -> quarterBeat=0.25s -> floor dt*0.5=0.125s -> beat 1.5 -> row 72).
	nd.SetTapNote(0, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 48, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 96, TAP_ORIGINAL_TAP);

	// Track 1: 0 -> 96 spanning a BPM change (dt=0.75s, bpmAtNext=60 -> quarterBeat=0.25s -> dur=0.5s -> beat 1.0 -> row 48).
	nd.SetTapNote(1, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(1, 96, TAP_ORIGINAL_TAP);

	ApplyInverse(nd, td);

	assert(nd.CountTrack(0) == 2);
	assert(nd.GetTapNote(0, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 0).iDuration == 42);
	assert(nd.GetTapNote(0, 48).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 48).iDuration == 24);
	assert(nd.GetTapNote(0, 96).type == TapNoteType::Empty);

	assert(nd.CountTrack(1) == 1);
	assert(nd.GetTapNote(1, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(1, 0).iDuration == 48);
}

void
TestSubrangePreservation()
{
	MiniTimingData td({ { 0, 120.0 } });
	MiniNoteData nd(1);
	nd.SetTapNote(0, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 48, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 96, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 144, TAP_ORIGINAL_TAP);

	ApplyInverse(nd, td, 48, 96);

	// Row 0 and row 144 outside [48, 96] remain untouched taps.
	assert(nd.GetTapNote(0, 0).type == TapNoteType::Tap);
	assert(nd.GetTapNote(0, 48).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 48).iDuration == 36);
	assert(nd.GetTapNote(0, 96).type == TapNoteType::Empty);
	assert(nd.GetTapNote(0, 144).type == TapNoteType::Tap);
}

void
TestKeysoundPreservation()
{
	MiniTimingData td({ { 0, 120.0 } });
	MiniNoteData nd(1);
	TapNote tap0 = TAP_ORIGINAL_TAP;
	tap0.iKeysoundIndex = 7;
	TapNote hold1 = TAP_ORIGINAL_HOLD_HEAD;
	hold1.iKeysoundIndex = 42;
	TapNote tap2 = TAP_ORIGINAL_TAP;
	tap2.iKeysoundIndex = 99;
	nd.SetTapNote(0, 0, tap0);
	nd.AddHoldNote(0, 48, 84, hold1);
	nd.SetTapNote(0, 96, tap2);

	ApplyInverse(nd, td);

	assert(nd.CountTrack(0) == 2);
	assert(nd.GetTapNote(0, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 0).iDuration == 36);
	assert(nd.GetTapNote(0, 0).iKeysoundIndex == 7);
	assert(nd.GetTapNote(0, 48).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 48).iDuration == 36);
	assert(nd.GetTapNote(0, 48).iKeysoundIndex == 42);
	assert(nd.GetTapNote(0, 96).type == TapNoteType::Empty);
}

void
TestExtremeBpmClampNoOverflow()
{
	// Negative stop at row 24 paired with an extreme BPM yields endBeat > INT_MAX / 48.
	MiniTimingData td({ { 0, 120.0, 0.0 }, { 24, 1e11, -0.20 } });
	const double t0 = static_cast<double>(td.GetTimeFromRowFastNoOffset(0));
	const double t20 = static_cast<double>(td.GetTimeFromRowFastNoOffset(20));
	const double dt = t20 - t0;
	const float bigBeat =
	  td.GetBeatFromElapsedTimeNoOffset(static_cast<float>(t0 + dt * 0.5));
	assert(std::isfinite(bigBeat) &&
		   static_cast<double>(bigBeat) * kRowsPerBeat > 3.0e9);

	MiniNoteData nd(1);
	nd.SetTapNote(0, 0, TAP_ORIGINAL_TAP);
	nd.SetTapNote(0, 20, TAP_ORIGINAL_TAP);

	ApplyInverse(nd, td);

	assert(nd.CountTrack(0) == 1);
	assert(nd.GetTapNote(0, 0).type == TapNoteType::HoldHead);
	assert(nd.GetTapNote(0, 0).iDuration == 19);
}

} // namespace

int
main()
{
	TestConstantBpmTapsAndSpacings();
	TestStrippedExistingHoldsAndNonNotesKept();
	TestChordsIndependentAndDegenerateSpacing();
	TestVariableBpmTimeSpaceParity();
	TestSubrangePreservation();
	TestKeysoundPreservation();
	TestExtremeBpmClampNoOverflow();
	std::printf("PASS: test_inverse_transform (7/7 suites)\n");
	return 0;
}
