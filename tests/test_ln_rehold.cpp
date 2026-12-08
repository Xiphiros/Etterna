// Standalone C++20 verification suite for long-note re-hold visual lighting,
// unshrunk broken-hold geometry, scoring isolation, and production guards.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void
Check(bool cond, const std::string& msg)
{
	if (!cond) {
		++g_failures;
		std::fprintf(stderr, "[FAIL] %s\n", msg.c_str());
	}
}

constexpr float kGrayPercent = 0.4f;
constexpr int kRowsPerBeat = 48;

auto
ScaleValue(float x, float l1, float h1, float l2, float h2) -> float
{
	return (x - l1) * (h2 - l2) / (h1 - l1) + l2;
}

auto
NoteRowToBeat(int row) -> float
{
	return static_cast<float>(row) / static_cast<float>(kRowsPerBeat);
}

enum TapNoteType
{
	TapNoteType_HoldHead,
	TapNoteType_Tap,
};

enum TapNoteSubType
{
	TapNoteSubType_Hold,
	TapNoteSubType_Roll,
};

enum TapNoteScore
{
	TNS_None,
	TNS_Miss,
	TNS_W1,
};

enum HoldNoteScore
{
	HNS_None,
	HNS_LetGo,
	HNS_Held,
	HNS_Missed,
};

enum PlayerController
{
	PC_HUMAN,
	PC_AUTOPLAY,
	PC_REPLAY,
	PC_SPECTATE,
};

struct HoldNoteResult
{
	TapNoteScore tns = TNS_None;
	HoldNoteScore hns = HNS_None;
	float fLife = 1.0f;
	float fOverlappedTime = 0.0f;
	int iLastHeldRow = -1;
	bool bHeld = false;
	bool bActive = false;
};

struct TapNote
{
	TapNoteType type = TapNoteType_HoldHead;
	TapNoteSubType subType = TapNoteSubType_Hold;
	int iStartRow = 0;
	int iDuration = 192;
	HoldNoteResult HoldResult;
};

struct HoldSim
{
	std::vector<TapNote> notes;
	size_t iterIdx = 0;
	PlayerController controller = PC_HUMAN;
	bool immediateHoldLetGo = true;
	bool requireStepOnHoldHeads = true;
	bool scoreMissedHolds = false;
	float holdWindowSeconds = 0.25f;
	int activeSecondsCalls = 0;
	int handleHoldScoreCalls = 0;

	static auto NeedsHoldJudging(const TapNote& tn) -> bool
	{
		return tn.type == TapNoteType_HoldHead && tn.HoldResult.hns == HNS_None;
	}

	void UpdateHoldNote(int iSongRow, float fDeltaTime, TapNote& tn, bool keyDown)
	{
		const int iStartRow = tn.iStartRow;
		const int iMaxEndRow = iStartRow + tn.iDuration;
		tn.HoldResult.bHeld = false;
		tn.HoldResult.bActive = false;
		if (iStartRow <= iSongRow && iStartRow <= iMaxEndRow) {
			tn.HoldResult.fOverlappedTime += fDeltaTime;
		} else {
			tn.HoldResult.fOverlappedTime = 0.0f;
		}

		auto hns = tn.HoldResult.hns;
		auto fLife = tn.HoldResult.fLife;
		if (hns != HNS_None) {
			if (hns == HNS_LetGo && tn.subType == TapNoteSubType_Hold &&
				iStartRow <= iSongRow && iSongRow < iMaxEndRow &&
				controller == PC_HUMAN) {
				bool bIsHoldingButton = true;
				if (!immediateHoldLetGo || iMaxEndRow > iSongRow) {
					bIsHoldingButton &= keyDown;
				}
				tn.HoldResult.bHeld = bIsHoldingButton;
			}
			return;
		}

		const bool bSteppedOnHead =
		  (tn.HoldResult.tns != TNS_Miss && tn.HoldResult.tns != TNS_None);
		bool bHeadJudged = (tn.HoldResult.tns != TNS_None);
		bool bInitiatedNote = requireStepOnHoldHeads
								? (bSteppedOnHead || controller == PC_SPECTATE)
								: true;
		if (!requireStepOnHoldHeads) {
			bHeadJudged = true;
		}

		bool bIsHoldingButton = true;
		if (!immediateHoldLetGo || iMaxEndRow > iSongRow) {
			if (controller == PC_HUMAN) {
				bIsHoldingButton &= keyDown;
			}
		}

		if (bInitiatedNote && fLife != 0.0f && bHeadJudged) {
			tn.HoldResult.iLastHeldRow = std::min(iSongRow, iMaxEndRow);
		}
		if (iStartRow <= iSongRow && iStartRow <= iMaxEndRow && bHeadJudged) {
			if (tn.subType == TapNoteSubType_Hold) {
				const bool bReholdVisual =
				  !bInitiatedNote && iSongRow < iMaxEndRow &&
				  controller == PC_HUMAN;
				tn.HoldResult.bHeld =
				  bIsHoldingButton && (bInitiatedNote || bReholdVisual);
				tn.HoldResult.bActive = bInitiatedNote;
				if (bInitiatedNote && bIsHoldingButton) {
					fLife = 1.0f;
				} else {
					fLife = std::max(0.0f, fLife - fDeltaTime / holdWindowSeconds);
				}
			} else {
				tn.HoldResult.bHeld = true;
				tn.HoldResult.bActive = bInitiatedNote;
				fLife = std::max(0.0f, fLife - fDeltaTime / holdWindowSeconds);
			}
		}
		if (tn.HoldResult.bActive) {
			++activeSecondsCalls;
		}
		if (immediateHoldLetGo && bInitiatedNote && fLife == 0.0f && bHeadJudged) {
			hns = HNS_LetGo;
		}
		if (iSongRow >= iMaxEndRow && bHeadJudged) {
			const bool bLetGo = (fLife == 0.0f);
			if (bInitiatedNote) {
				if (!bLetGo) {
					fLife = 1.0f;
					hns = HNS_Held;
				}
			} else {
				hns = scoreMissedHolds ? HNS_LetGo : HNS_Missed;
			}
		}
		tn.HoldResult.fLife = fLife;
		tn.HoldResult.hns = hns;
		if (hns != HNS_None) {
			tn.HoldResult.bActive = false;
			++handleHoldScoreCalls;
		}
	}

	void StepUpdate(int iSongRow, float fDeltaTime, bool keyDown)
	{
		while (iterIdx < notes.size() && notes[iterIdx].iStartRow <= iSongRow &&
			   !NeedsHoldJudging(notes[iterIdx])) {
			auto& tn = notes[iterIdx];
			if (tn.type == TapNoteType_HoldHead &&
				tn.subType == TapNoteSubType_Hold &&
				tn.HoldResult.hns == HNS_LetGo) {
				if (tn.iStartRow + tn.iDuration > iSongRow &&
					controller == PC_HUMAN) {
					break;
				}
				tn.HoldResult.bHeld = false;
			}
			++iterIdx;
		}
		for (size_t i = iterIdx;
			 i < notes.size() && notes[i].iStartRow <= iSongRow;
			 ++i) {
			if (notes[i].type == TapNoteType_HoldHead) {
				UpdateHoldNote(iSongRow, fDeltaTime, notes[i], keyDown);
			}
		}
	}
};

struct HoldDrawState
{
	float topBeat = 0.0f;
	float headSplineBeat = 0.0f;
	float startBeat = 0.0f;
	bool anchoredAtReceptor = false;
	float colorScale = 1.0f;
	bool activeSprites = false;
};

auto
ComputeDrawHold(const TapNote& tn, float songBeat) -> HoldDrawState
{
	HoldDrawState out;
	const bool bIsBeingHeld = tn.HoldResult.bHeld;
	const float beat = NoteRowToBeat(tn.iStartRow);
	out.topBeat = (bIsBeingHeld && tn.HoldResult.bActive) ? songBeat : beat;
	out.headSplineBeat = (bIsBeingHeld && tn.HoldResult.bActive) ? songBeat : beat;
	out.startBeat = NoteRowToBeat(std::max(tn.HoldResult.iLastHeldRow, tn.iStartRow));
	out.anchoredAtReceptor = (tn.HoldResult.bActive && tn.HoldResult.fLife > 0.0f);
	out.colorScale = (bIsBeingHeld && tn.subType == TapNoteSubType_Hold)
					   ? 1.0f
					   : ScaleValue(tn.HoldResult.fLife, 0.0f, 1.0f, kGrayPercent, 1.0f);
	out.activeSprites = bIsBeingHeld;
	return out;
}

void
TestDroppedHoldReholdAndReleaseParity()
{
	HoldSim sim;
	TapNote hold;
	hold.iStartRow = 48;
	hold.iDuration = 192; // end row 240
	hold.HoldResult.tns = TNS_W1;
	sim.notes.push_back(hold);

	// Active hold while pressed.
	sim.StepUpdate(72, 0.05f, true);
	Check(sim.notes[0].HoldResult.bHeld && sim.notes[0].HoldResult.bActive,
		  "active hold sets bHeld and bActive");
	Check(sim.notes[0].HoldResult.iLastHeldRow == 72,
		  "active hold advances iLastHeldRow");

	// Release until life reaches 0 and triggers HNS_LetGo.
	sim.StepUpdate(96, 0.30f, false);
	const int dropRow = sim.notes[0].HoldResult.iLastHeldRow;
	const int activeCallsAtDrop = sim.activeSecondsCalls;
	const int scoreCallsAtDrop = sim.handleHoldScoreCalls;
	Check(sim.notes[0].HoldResult.hns == HNS_LetGo, "dropped hold gets HNS_LetGo");
	Check(sim.notes[0].HoldResult.fLife == 0.0f, "dropped hold fLife is 0");
	Check(scoreCallsAtDrop == 1, "dropped hold scored exactly once");

	// Re-press while body is still crossing the receptor.
	sim.StepUpdate(144, 0.05f, true);
	const auto& tn = sim.notes[0];
	Check(tn.HoldResult.bHeld, "re-pressed dropped hold lights bHeld");
	Check(!tn.HoldResult.bActive, "re-pressed dropped hold keeps bActive=false");
	Check(tn.HoldResult.hns == HNS_LetGo, "re-pressed dropped hold keeps HNS_LetGo");
	Check(tn.HoldResult.fLife == 0.0f, "re-pressed dropped hold keeps fLife=0");
	Check(tn.HoldResult.iLastHeldRow == dropRow, "dropped hold iLastHeldRow frozen");
	Check(sim.activeSecondsCalls == activeCallsAtDrop, "no extra active seconds");
	Check(sim.handleHoldScoreCalls == scoreCallsAtDrop, "no double hold scoring");

	const auto lit = ComputeDrawHold(tn, NoteRowToBeat(144));
	Check(lit.activeSprites && std::fabs(lit.colorScale - 1.0f) < 1e-6f,
		  "re-pressed dropped hold renders active sprites at full brightness");
	Check(std::fabs(lit.topBeat - NoteRowToBeat(48)) < 1e-6f,
		  "re-pressed dropped hold does not snap top_beat to song_beat");
	Check(std::fabs(lit.headSplineBeat - NoteRowToBeat(48)) < 1e-6f,
		  "re-pressed dropped hold does not snap head spline_beat");
	Check(!lit.anchoredAtReceptor &&
			std::fabs(lit.startBeat - NoteRowToBeat(dropRow)) < 1e-6f,
		  "re-pressed dropped hold keeps unshrunk frozen drop startBeat");

	// Release again before tail -> dims back to gray.
	sim.StepUpdate(192, 0.05f, false);
	const auto dim = ComputeDrawHold(sim.notes[0], NoteRowToBeat(192));
	Check(!sim.notes[0].HoldResult.bHeld, "releasing dropped hold clears bHeld");
	Check(!dim.activeSprites && std::fabs(dim.colorScale - kGrayPercent) < 1e-6f,
		  "released dropped hold dims to m_fHoldLetGoGrayPercent");

	// Re-press right before tail, then cross tail -> bHeld must clear cleanly.
	sim.StepUpdate(239, 0.01f, true);
	Check(sim.notes[0].HoldResult.bHeld, "re-press before tail lights bHeld");
	sim.StepUpdate(240, 0.01f, true);
	Check(!sim.notes[0].HoldResult.bHeld, "crossing tail clears dropped bHeld");
	Check(sim.iterIdx == 1, "iterator advances once dropped hold passes tail");
}

void
TestMissedHeadHoldReholdParity()
{
	HoldSim sim;
	TapNote hold;
	hold.iStartRow = 48;
	hold.iDuration = 192; // end row 240
	hold.HoldResult.tns = TNS_Miss;
	sim.notes.push_back(hold);

	// Hold key while missed-head body crosses receptor.
	sim.StepUpdate(96, 0.30f, true);
	const auto& tn = sim.notes[0];
	Check(tn.HoldResult.bHeld, "holding missed-head hold sets bHeld=true");
	Check(!tn.HoldResult.bActive, "missed-head hold keeps bActive=false");
	Check(tn.HoldResult.hns == HNS_None, "missed-head hold waits until end row");
	Check(tn.HoldResult.fLife == 0.0f, "missed-head hold does not restore fLife");
	Check(tn.HoldResult.iLastHeldRow == -1, "missed-head iLastHeldRow stays -1");
	Check(sim.activeSecondsCalls == 0, "missed-head never logs active seconds");
	Check(sim.handleHoldScoreCalls == 0, "missed-head not scored before tail");

	const auto lit = ComputeDrawHold(tn, NoteRowToBeat(96));
	Check(lit.activeSprites && std::fabs(lit.colorScale - 1.0f) < 1e-6f,
		  "held missed-head renders active sprites at full brightness");
	Check(std::fabs(lit.topBeat - NoteRowToBeat(48)) < 1e-6f &&
			!lit.anchoredAtReceptor &&
			std::fabs(lit.startBeat - NoteRowToBeat(48)) < 1e-6f,
		  "held missed-head keeps unshrunk original head geometry");

	// Release before tail -> dims to gray.
	sim.StepUpdate(144, 0.05f, false);
	const auto dim = ComputeDrawHold(sim.notes[0], NoteRowToBeat(144));
	Check(!sim.notes[0].HoldResult.bHeld, "releasing missed-head clears bHeld");
	Check(std::fabs(dim.colorScale - kGrayPercent) < 1e-6f,
		  "released missed-head dims to m_fHoldLetGoGrayPercent");

	// Cross tail while still pressing -> bHeld clears and hold scores once.
	sim.StepUpdate(240, 0.05f, true);
	Check(!sim.notes[0].HoldResult.bHeld, "missed-head clears bHeld at tail");
	Check(sim.notes[0].HoldResult.hns == HNS_Missed, "missed-head final hns");
	Check(sim.handleHoldScoreCalls == 1, "missed-head scored exactly once");
}

void
TestNonHumanAndRollIsolation()
{
	for (PlayerController ctrl : { PC_AUTOPLAY, PC_REPLAY, PC_SPECTATE }) {
		HoldSim sim;
		sim.controller = ctrl;
		TapNote dropped;
		dropped.iStartRow = 48;
		dropped.iDuration = 192;
		dropped.HoldResult.tns = TNS_W1;
		dropped.HoldResult.hns = HNS_LetGo;
		dropped.HoldResult.fLife = 0.0f;
		dropped.HoldResult.iLastHeldRow = 96;
		sim.notes.push_back(dropped);
		sim.StepUpdate(144, 0.05f, true);
		Check(!sim.notes[0].HoldResult.bHeld,
			  "non-human controller keeps dropped hold unlit");
	}
	for (PlayerController ctrl : { PC_AUTOPLAY, PC_REPLAY }) {
		HoldSim sim;
		sim.controller = ctrl;
		TapNote missed;
		missed.iStartRow = 48;
		missed.iDuration = 192;
		missed.HoldResult.tns = TNS_Miss;
		sim.notes.push_back(missed);
		sim.StepUpdate(144, 0.05f, true);
		Check(!sim.notes[0].HoldResult.bHeld,
			  "non-human controller keeps missed-head hold unlit");
	}

	// Rolls keep life-decay color scaling even while bHeld is true.
	TapNote roll;
	roll.subType = TapNoteSubType_Roll;
	roll.iStartRow = 48;
	roll.iDuration = 192;
	roll.HoldResult.bHeld = true;
	roll.HoldResult.bActive = true;
	roll.HoldResult.fLife = 0.5f;
	const auto rollDraw = ComputeDrawHold(roll, NoteRowToBeat(96));
	const float expected = ScaleValue(0.5f, 0.0f, 1.0f, kGrayPercent, 1.0f);
	Check(std::fabs(rollDraw.colorScale - expected) < 1e-6f,
		  "roll preserves life-decay color scaling when bHeld is true");
}

void
TestBoundedProperty1000HoldLifecycles()
{
	std::mt19937 rng(0xE081C0DEu);
	constexpr int kNumRuns = 1000;
	for (int run = 0; run < kNumRuns; ++run) {
		HoldSim sim;
		const int ctrlPick = static_cast<int>(rng() % 4);
		sim.controller = static_cast<PlayerController>(ctrlPick);
		const bool missedHead = (rng() % 2) == 0;
		const int startRow = static_cast<int>(24 + (rng() % 120));
		const int duration = static_cast<int>(48 + (rng() % 240));
		const int endRow = startRow + duration;

		TapNote hold;
		hold.iStartRow = startRow;
		hold.iDuration = duration;
		hold.HoldResult.tns = missedHead ? TNS_Miss : TNS_W1;
		sim.notes.push_back(hold);

		int frozenDropRow = -2;
		int frozenActiveCalls = -1;
		int frozenScoreCalls = -1;
		for (int row = startRow; row <= endRow + 16; row += 8) {
			const bool keyDown = (rng() % 2) == 0;
			sim.StepUpdate(row, 0.15f, keyDown);
			const auto& tn = sim.notes[0];
			const auto draw = ComputeDrawHold(tn, NoteRowToBeat(row));

			const bool wasAlreadyDropped = (frozenDropRow != -2);
			if (tn.HoldResult.hns == HNS_LetGo && !wasAlreadyDropped) {
				frozenDropRow = tn.HoldResult.iLastHeldRow;
				frozenActiveCalls = sim.activeSecondsCalls;
				frozenScoreCalls = sim.handleHoldScoreCalls;
			}
			const bool isDropped = (frozenDropRow != -2);
			const bool isBroken =
			  isDropped || (missedHead && sim.controller != PC_SPECTATE);

			if (wasAlreadyDropped) {
				if (tn.HoldResult.hns != HNS_LetGo || tn.HoldResult.bActive ||
					tn.HoldResult.fLife != 0.0f ||
					tn.HoldResult.iLastHeldRow != frozenDropRow ||
					sim.activeSecondsCalls != frozenActiveCalls ||
					sim.handleHoldScoreCalls != frozenScoreCalls) {
					Check(false,
						  "property dropped invariant failed run=" +
							std::to_string(run) + " row=" + std::to_string(row));
					return;
				}
			}
			if (isBroken && row >= endRow && tn.HoldResult.bHeld) {
				Check(false,
					  "property tail bHeld leak run=" + std::to_string(run) +
						" row=" + std::to_string(row));
				return;
			}
			if (wasAlreadyDropped && row < endRow && sim.controller == PC_HUMAN) {
				if (tn.HoldResult.bHeld != keyDown ||
					draw.activeSprites != keyDown ||
					draw.anchoredAtReceptor ||
					std::fabs(draw.topBeat - NoteRowToBeat(startRow)) > 1e-5f) {
					Check(false,
						  "property dropped human re-hold parity failed run=" +
							std::to_string(run) + " row=" + std::to_string(row));
					return;
				}
			}
			if (!isDropped && missedHead && sim.controller == PC_HUMAN &&
				row < endRow) {
				if (tn.HoldResult.bHeld != keyDown ||
					draw.activeSprites != keyDown ||
					draw.anchoredAtReceptor ||
					std::fabs(draw.topBeat - NoteRowToBeat(startRow)) > 1e-5f) {
					Check(false,
						  "property missed-head human re-hold parity failed run=" +
							std::to_string(run) + " row=" + std::to_string(row));
					return;
				}
			}
		}
		if (sim.handleHoldScoreCalls != 1) {
			Check(false,
				  "property expected exactly 1 HandleHoldScore call run=" +
					std::to_string(run) + " got=" +
					std::to_string(sim.handleHoldScoreCalls));
			return;
		}
	}
}

auto
ReadNormalizedFile(const std::string& path, std::string& out) -> bool
{
	std::ifstream in(path);
	if (!in.is_open()) {
		return false;
	}
	std::ostringstream ss;
	ss << in.rdbuf();
	const std::string raw = ss.str();
	out.clear();
	out.reserve(raw.size());
	bool inSpace = false;
	for (size_t i = 0; i < raw.size(); ++i) {
		if (raw[i] == '/' && i + 1 < raw.size() && raw[i + 1] == '/') {
			while (i < raw.size() && raw[i] != '\n') {
				++i;
			}
			if (!inSpace) {
				out.push_back(' ');
				inSpace = true;
			}
			continue;
		}
		if (raw[i] == '/' && i + 1 < raw.size() && raw[i + 1] == '*') {
			i += 2;
			while (i + 1 < raw.size() && !(raw[i] == '*' && raw[i + 1] == '/')) {
				++i;
			}
			++i;
			if (!inSpace) {
				out.push_back(' ');
				inSpace = true;
			}
			continue;
		}
		const char c = raw[i];
		const bool ws = (c == ' ' || c == '\t' || c == '\n' || c == '\r');
		if (ws) {
			if (!inSpace) {
				out.push_back(' ');
				inSpace = true;
			}
		} else {
			out.push_back(c);
			inSpace = false;
		}
	}
	return true;
}

auto
SliceBetween(const std::string& text,
			 const std::string& startMarker,
			 const std::string& endMarker) -> std::string
{
	const size_t s = text.find(startMarker);
	if (s == std::string::npos) {
		return {};
	}
	const size_t e = text.find(endMarker, s + startMarker.size());
	if (e == std::string::npos) {
		return {};
	}
	return text.substr(s, e - s);
}

void
VerifyProductionSources()
{
	std::string playerSrc;
	std::string displaySrc;
	Check(ReadNormalizedFile("src/Etterna/Actor/Gameplay/Player.cpp", playerSrc),
		  "load src/Etterna/Actor/Gameplay/Player.cpp");
	Check(ReadNormalizedFile("src/Etterna/Actor/Gameplay/NoteDisplay.cpp",
							 displaySrc),
		  "load src/Etterna/Actor/Gameplay/NoteDisplay.cpp");
	if (playerSrc.empty() || displaySrc.empty()) {
		return;
	}

	const std::string updateSlice = SliceBetween(
	  playerSrc, "auto& iter = *m_pIterNeedsHoldJudging;", "vHoldNotesToGradeTogether");
	Check(updateSlice.find("tn.HoldResult.hns == HNS_LetGo") != std::string::npos &&
			updateSlice.find("iter.Row() + tn.iDuration > iSongRow") != std::string::npos &&
			updateSlice.find("PC_HUMAN") != std::string::npos &&
			updateSlice.find("tn.HoldResult.bHeld = false;") != std::string::npos,
		  "Player::Update retains dropped holds until tail and clears bHeld past tail");

	const std::string updateHoldFn = SliceBetween(
	  playerSrc, "Player::UpdateHoldNotes(", "Player::DrawPrimitives()");
	const std::string earlyReturnSlice = SliceBetween(
	  updateHoldFn, "if (hns != HNS_None)", "auto bSteppedOnHead = true;");
	Check(earlyReturnSlice.find("hns == HNS_LetGo") != std::string::npos &&
			earlyReturnSlice.find("subType == TapNoteSubType_Hold") != std::string::npos &&
			earlyReturnSlice.find("iStartRow <= iSongRow && iSongRow < iMaxEndRow") !=
			  std::string::npos &&
			earlyReturnSlice.find("m_pPlayerState->m_PlayerController == PC_HUMAN") !=
			  std::string::npos &&
			earlyReturnSlice.find("INPUTMAPPER->IsBeingPressed") != std::string::npos &&
			earlyReturnSlice.find("trtn.pTN->HoldResult.bHeld = bIsHoldingButton;") !=
			  std::string::npos &&
			earlyReturnSlice.find("HandleHoldScore") == std::string::npos &&
			earlyReturnSlice.find("HandleHoldActiveSeconds") == std::string::npos &&
			earlyReturnSlice.find("iLastHeldRow") == std::string::npos,
		  "Player::UpdateHoldNotes updates bHeld on dropped holds without scoring or shifting iLastHeldRow");

	const std::string missedHeadSlice = SliceBetween(
	  updateHoldFn, "case TapNoteSubType_Hold:", "case TapNoteSubType_Roll:");
	Check(missedHeadSlice.find("!bInitiatedNote && iSongRow < iMaxEndRow") !=
			  std::string::npos &&
			missedHeadSlice.find("m_pPlayerState->m_PlayerController == PC_HUMAN") !=
			  std::string::npos &&
			missedHeadSlice.find("bIsHoldingButton && (bInitiatedNote || bReholdVisual)") !=
			  std::string::npos &&
			missedHeadSlice.find("trtn.pTN->HoldResult.bActive = bInitiatedNote;") !=
			  std::string::npos &&
			missedHeadSlice.find("if (bInitiatedNote && bIsHoldingButton)") !=
			  std::string::npos,
		  "Player::UpdateHoldNotes lights missed-head holds while preserving bActive and fLife decay");
	Check(updateHoldFn.find(
			"trtn.pTN->HoldResult.hns = hns; if (hns != HNS_None) { trtn.pTN->HoldResult.bActive = false; }") !=
			std::string::npos,
		  "Player::UpdateHoldNotes clears bActive immediately when hns becomes final");

	const std::string drawHoldSlice = SliceBetween(
	  displaySrc, "NoteDisplay::DrawHold(", "NoteDisplay::DrawActor(");
	Check(drawHoldSlice.find(
			"if (bIsBeingHeld && tn.HoldResult.bActive) { top_beat = column_args.song_beat; }") !=
			std::string::npos,
		  "NoteDisplay::DrawHold guards top_beat receptor snap with tn.HoldResult.bActive");
	Check(drawHoldSlice.find(
			"(bIsBeingHeld && tn.subType == TapNoteSubType_Hold) ? 1.0f : SCALE(") !=
			std::string::npos,
		  "NoteDisplay::DrawHold restores full brightness on held TapNoteSubType_Hold and dims on release");
	Check(drawHoldSlice.find(
			"fColorScale, bIsBeingHeld && tn.HoldResult.bActive);") !=
			std::string::npos,
		  "NoteDisplay::DrawHold guards hold-head spline_beat snap with tn.HoldResult.bActive");
}

} // namespace

int
main()
{
	TestDroppedHoldReholdAndReleaseParity();
	TestMissedHeadHoldReholdParity();
	TestNonHumanAndRollIsolation();
	TestBoundedProperty1000HoldLifecycles();
	VerifyProductionSources();

	if (g_failures != 0) {
		std::fprintf(stderr, "FAIL: test_ln_rehold (%d failure(s))\n", g_failures);
		return 1;
	}
	std::printf("PASS: test_ln_rehold (5/5 suites, 1000 bounded property runs)\n");
	return 0;
}
