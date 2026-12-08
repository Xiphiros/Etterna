// Standalone C++20 ASan+UBSan verification suite for Trials PlayerOptions
// isolation: stripping note-changing/disqualifying modifiers across all four
// ModsLevels on StartChart, preserving visual/scroll comfort settings, rolling
// back on StartPrivateChart refusal, and restoring on RestoreAfterPlay.

#include <array>
#include <cmath>
#include <cstddef>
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

// Mirror exact PlayerOptions enum counts from PlayerOptions.h.
constexpr int kNumTransforms = 27;
constexpr int kTransformNoHolds = 0;
constexpr int kTransformInverse = 19;

constexpr int kNumTurns = 9;
constexpr int kTurnMirror = 1;
constexpr int kTurnShuffle = 5;

constexpr int kNumEffects = 14;
constexpr int kEffectMini = 3;
constexpr int kEffectTiny = 4;
constexpr int kEffectInvert = 6;

constexpr int kNumScrolls = 5;
constexpr int kScrollReverse = 0;

constexpr int kNumAppearances = 7;
constexpr int kAppearanceHidden = 0;

struct MockPlayerOptions
{
	float m_fTimeSpacing = 0.F;
	float m_fScrollSpeed = 1.F;
	float m_fScrollBPM = 200.F;
	float m_fMaxScrollBPM = 0.F;
	float m_fDark = 0.F;
	float m_fCover = 0.F;
	std::array<float, kNumEffects> m_fEffects{};
	std::array<float, kNumScrolls> m_fScrolls{};
	std::array<float, kNumAppearances> m_fAppearances{};
	std::array<bool, kNumTurns> m_bTurns{};
	std::array<bool, kNumTransforms> m_bTransforms{};
	bool m_bPractice = false;
	std::string m_sNoteSkin = "default";
};

struct MockModsGroup
{
	MockPlayerOptions preferred;
	MockPlayerOptions song;
	MockPlayerOptions current;
	MockPlayerOptions stage;

	auto GetPreferred() -> MockPlayerOptions& { return preferred; }
	auto GetSong() -> MockPlayerOptions& { return song; }
	auto GetCurrent() -> MockPlayerOptions& { return current; }
	auto GetStage() -> MockPlayerOptions& { return stage; }
};

struct SavedTrialPlayerMods
{
	std::array<bool, kNumTransforms> transforms{};
	std::array<bool, kNumTurns> turns{};
	float effectInvert = 0.F;
	bool practice = false;
};

using SavedTrialPlayerModsGroup = std::array<SavedTrialPlayerMods, 4>;

enum class IsolationMode
{
	PreFixUnstripped,
	FixedFullIsolation,
	BugOnlyPreferredStripped,
	BugKeepInvertAndPractice,
	BugNoRollbackOnRefuse,
	BugClobberVisualsOnRestore,
};

auto
SnapshotAndStripOne(MockPlayerOptions& options, bool stripInvertAndPractice)
  -> SavedTrialPlayerMods
{
	SavedTrialPlayerMods saved;
	for (int i = 0; i < kNumTransforms; ++i) {
		saved.transforms[static_cast<std::size_t>(i)] =
		  options.m_bTransforms[static_cast<std::size_t>(i)];
		options.m_bTransforms[static_cast<std::size_t>(i)] = false;
	}
	for (int i = 0; i < kNumTurns; ++i) {
		saved.turns[static_cast<std::size_t>(i)] =
		  options.m_bTurns[static_cast<std::size_t>(i)];
		options.m_bTurns[static_cast<std::size_t>(i)] = false;
	}
	saved.effectInvert = options.m_fEffects[kEffectInvert];
	saved.practice = options.m_bPractice;
	if (stripInvertAndPractice) {
		options.m_fEffects[kEffectInvert] = 0.F;
		options.m_bPractice = false;
	}
	return saved;
}

void
RestoreOne(MockPlayerOptions& options, const SavedTrialPlayerMods& saved)
{
	for (int i = 0; i < kNumTransforms; ++i) {
		options.m_bTransforms[static_cast<std::size_t>(i)] =
		  saved.transforms[static_cast<std::size_t>(i)];
	}
	for (int i = 0; i < kNumTurns; ++i) {
		options.m_bTurns[static_cast<std::size_t>(i)] =
		  saved.turns[static_cast<std::size_t>(i)];
	}
	options.m_fEffects[kEffectInvert] = saved.effectInvert;
	options.m_bPractice = saved.practice;
}

auto
LevelPtrs(MockModsGroup& group) -> std::array<MockPlayerOptions*, 4>
{
	return { &group.GetPreferred(),
			 &group.GetSong(),
			 &group.GetCurrent(),
			 &group.GetStage() };
}

auto
LevelIsClean(const MockPlayerOptions& o) -> bool
{
	for (const bool t : o.m_bTransforms) {
		if (t) {
			return false;
		}
	}
	for (const bool t : o.m_bTurns) {
		if (t) {
			return false;
		}
	}
	return o.m_fEffects[kEffectInvert] == 0.F && !o.m_bPractice;
}

struct MockSessionHarness
{
	MockModsGroup playerMods;
	std::array<float, 4> rates{ 1.25F, 1.25F, 1.25F, 1.25F };
	int curSongId = 10;
	bool hasSession = false;
	int sessionPrivateSongId = 0;
	int sessionPreviousSongId = 0;
	std::array<float, 4> previousRates{};
	SavedTrialPlayerModsGroup previousMods{};
	std::array<MockPlayerOptions, 4> fullSnapshotForBug{};
	std::vector<std::string> broadcasts;

	auto StartChart(int privateSongId,
					bool startPrivateSucceeds,
					IsolationMode mode) -> bool
	{
		if (hasSession) {
			return false;
		}
		previousRates = rates;
		auto levels = LevelPtrs(playerMods);
		if (mode == IsolationMode::BugClobberVisualsOnRestore) {
			for (std::size_t i = 0; i < 4; ++i) {
				fullSnapshotForBug[i] = *levels[i];
			}
		}
		if (mode == IsolationMode::FixedFullIsolation ||
			mode == IsolationMode::BugNoRollbackOnRefuse ||
			mode == IsolationMode::BugClobberVisualsOnRestore) {
			for (std::size_t i = 0; i < 4; ++i) {
				previousMods[i] = SnapshotAndStripOne(*levels[i], true);
			}
		} else if (mode == IsolationMode::BugOnlyPreferredStripped) {
			previousMods[0] = SnapshotAndStripOne(*levels[0], true);
		} else if (mode == IsolationMode::BugKeepInvertAndPractice) {
			for (std::size_t i = 0; i < 4; ++i) {
				previousMods[i] = SnapshotAndStripOne(*levels[i], false);
			}
		}

		if (!startPrivateSucceeds) {
			if (mode == IsolationMode::FixedFullIsolation ||
				mode == IsolationMode::BugClobberVisualsOnRestore) {
				for (std::size_t i = 0; i < 4; ++i) {
					RestoreOne(*levels[i], previousMods[i]);
				}
			}
			return false;
		}

		sessionPrivateSongId = privateSongId;
		sessionPreviousSongId = curSongId;
		curSongId = privateSongId;
		rates = { 1.F, 1.F, 1.F, 1.F };
		broadcasts.emplace_back("RateChanged");
		hasSession = true;
		return true;
	}

	void RestoreAfterPlay(IsolationMode mode)
	{
		if (!hasSession) {
			return;
		}
		hasSession = false;
		if (curSongId != sessionPrivateSongId) {
			return;
		}
		curSongId = sessionPreviousSongId;
		rates = previousRates;
		auto levels = LevelPtrs(playerMods);
		if (mode == IsolationMode::BugClobberVisualsOnRestore) {
			for (std::size_t i = 0; i < 4; ++i) {
				*levels[i] = fullSnapshotForBug[i];
			}
		} else if (mode != IsolationMode::PreFixUnstripped) {
			for (std::size_t i = 0; i < 4; ++i) {
				RestoreOne(*levels[i], previousMods[i]);
			}
		}
		broadcasts.emplace_back("RateChanged");
		if (mode != IsolationMode::PreFixUnstripped) {
			broadcasts.emplace_back("PlayerOptionsChanged");
		}
	}
};

void
ConfigureRepresentativeMods(MockSessionHarness& h)
{
	auto levels = LevelPtrs(h.playerMods);
	for (std::size_t i = 0; i < 4; ++i) {
		auto& o = *levels[i];
		o.m_fTimeSpacing = 1.F;
		o.m_fScrollBPM = 780.F + static_cast<float>(i);
		o.m_fScrollSpeed = 2.5F;
		o.m_fMaxScrollBPM = 650.F;
		o.m_fScrolls[kScrollReverse] = 1.F;
		o.m_fEffects[kEffectMini] = 0.25F;
		o.m_fEffects[kEffectTiny] = 0.1F;
		o.m_fDark = 0.5F;
		o.m_fCover = 0.3F;
		o.m_fAppearances[kAppearanceHidden] = 0.4F;
		o.m_sNoteSkin = "bar-flat";

		o.m_bTransforms[kTransformInverse] = true;
		o.m_bTransforms[kTransformNoHolds] = (i % 2 == 0);
		o.m_bTurns[kTurnMirror] = true;
		o.m_bTurns[kTurnShuffle] = (i == 3);
		o.m_fEffects[kEffectInvert] = 1.F;
		o.m_bPractice = true;
	}
}

auto
RunReproductionContract(IsolationMode mode) -> bool
{
	// 1) Refused StartPrivateChart must leave every ModsLevel unchanged.
	{
		MockSessionHarness h;
		ConfigureRepresentativeMods(h);
		const bool started = h.StartChart(99, false, mode);
		if (started) {
			return false;
		}
		auto levels = LevelPtrs(h.playerMods);
		for (std::size_t i = 0; i < 4; ++i) {
			if (!levels[i]->m_bTransforms[kTransformInverse] ||
				!levels[i]->m_bTurns[kTurnMirror] ||
				levels[i]->m_fEffects[kEffectInvert] != 1.F ||
				!levels[i]->m_bPractice) {
				return false;
			}
		}
	}

	// 2) Successful StartChart strips all note-changing/disqualifying mods
	// across all 4 levels while keeping visual/scroll settings intact.
	MockSessionHarness h;
	ConfigureRepresentativeMods(h);
	if (!h.StartChart(99, true, mode)) {
		return false;
	}
	auto levels = LevelPtrs(h.playerMods);
	for (std::size_t i = 0; i < 4; ++i) {
		if (!LevelIsClean(*levels[i])) {
			return false;
		}
		if (levels[i]->m_fTimeSpacing != 1.F ||
			levels[i]->m_fScrollBPM != 780.F + static_cast<float>(i) ||
			levels[i]->m_fScrollSpeed != 2.5F ||
			levels[i]->m_fMaxScrollBPM != 650.F ||
			levels[i]->m_fScrolls[kScrollReverse] != 1.F ||
			levels[i]->m_fEffects[kEffectMini] != 0.25F ||
			levels[i]->m_fEffects[kEffectTiny] != 0.1F ||
			levels[i]->m_fDark != 0.5F || levels[i]->m_fCover != 0.3F ||
			levels[i]->m_fAppearances[kAppearanceHidden] != 0.4F ||
			levels[i]->m_sNoteSkin != "bar-flat") {
			return false;
		}
	}

	// 3) Mid-gameplay scroll speed tweak must survive RestoreAfterPlay.
	h.playerMods.GetPreferred().m_fScrollBPM = 815.F;
	h.RestoreAfterPlay(mode);
	if (h.playerMods.GetPreferred().m_fScrollBPM != 815.F) {
		return false;
	}
	for (std::size_t i = 0; i < 4; ++i) {
		if (!levels[i]->m_bTransforms[kTransformInverse] ||
			levels[i]->m_bTransforms[kTransformNoHolds] != (i % 2 == 0) ||
			!levels[i]->m_bTurns[kTurnMirror] ||
			levels[i]->m_bTurns[kTurnShuffle] != (i == 3) ||
			levels[i]->m_fEffects[kEffectInvert] != 1.F ||
			!levels[i]->m_bPractice) {
			return false;
		}
	}
	bool sawRate = false;
	bool sawOpts = false;
	for (const auto& b : h.broadcasts) {
		if (b == "RateChanged") {
			sawRate = true;
		} else if (b == "PlayerOptionsChanged") {
			sawOpts = true;
		}
	}
	return sawRate && sawOpts;
}

void
TestThreeStateRepro()
{
	// State 1: pre-fix leaves Inverse/turns/invert/practice active -> fails.
	Check(!RunReproductionContract(IsolationMode::PreFixUnstripped),
		  "state 1 (before fix) must fail reproduction contract");
	// State 2: full isolation fix -> passes.
	Check(RunReproductionContract(IsolationMode::FixedFullIsolation),
		  "state 2 (with fix) must pass reproduction contract");
	// State 3: deliberately wrong variants -> all fail.
	Check(!RunReproductionContract(IsolationMode::BugOnlyPreferredStripped),
		  "state 3a (preferred-only strip) must fail reproduction contract");
	Check(!RunReproductionContract(IsolationMode::BugKeepInvertAndPractice),
		  "state 3b (keep invert/practice) must fail reproduction contract");
	Check(!RunReproductionContract(IsolationMode::BugNoRollbackOnRefuse),
		  "state 3c (no rollback on refusal) must fail reproduction contract");
	Check(!RunReproductionContract(IsolationMode::BugClobberVisualsOnRestore),
		  "state 3d (clobber visuals on restore) must fail contract");
}

void
TestTitleScreenResetGuard()
{
	MockSessionHarness h;
	ConfigureRepresentativeMods(h);
	Check(h.StartChart(99, true, IsolationMode::FixedFullIsolation),
		  "StartChart succeeds before title-screen reset");
	h.broadcasts.clear();
	// Simulate title screen reset changing curSong away from private song.
	h.curSongId = 0;
	h.RestoreAfterPlay(IsolationMode::FixedFullIsolation);
	Check(h.curSongId == 0, "RestoreAfterPlay leaves reset song untouched");
	Check(LevelIsClean(h.playerMods.GetPreferred()),
		  "RestoreAfterPlay does not overwrite player mods after reset");
	Check(h.broadcasts.empty(),
		  "RestoreAfterPlay emits no broadcasts after game state reset");
}

void
TestBoundedRandomizedProperty()
{
	std::mt19937 rng(0x54524941U);
	std::uniform_int_distribution<int> bitDist(0, 1);
	std::uniform_real_distribution<float> fDist(-1.F, 1.F);
	std::uniform_real_distribution<float> bpmDist(200.F, 1200.F);

	for (int iter = 0; iter < 500; ++iter) {
		MockSessionHarness h;
		auto levels = LevelPtrs(h.playerMods);
		std::array<MockPlayerOptions, 4> before{};
		for (std::size_t lvl = 0; lvl < 4; ++lvl) {
			auto& o = *levels[lvl];
			o.m_fTimeSpacing = static_cast<float>(bitDist(rng));
			o.m_fScrollBPM = bpmDist(rng);
			o.m_fScrollSpeed = 1.F + std::fabs(fDist(rng)) * 4.F;
			o.m_fMaxScrollBPM = (bitDist(rng) != 0) ? bpmDist(rng) : 0.F;
			o.m_fScrolls[kScrollReverse] = static_cast<float>(bitDist(rng));
			o.m_fEffects[kEffectMini] = fDist(rng);
			o.m_fEffects[kEffectTiny] = fDist(rng);
			o.m_fEffects[kEffectInvert] =
			  (bitDist(rng) != 0) ? fDist(rng) : 0.F;
			o.m_fDark = std::fabs(fDist(rng));
			o.m_fCover = std::fabs(fDist(rng));
			o.m_sNoteSkin = (bitDist(rng) != 0) ? "arrow-flat" : "circle-v2";
			for (int t = 0; t < kNumTransforms; ++t) {
				o.m_bTransforms[static_cast<std::size_t>(t)] =
				  (bitDist(rng) != 0);
			}
			for (int t = 0; t < kNumTurns; ++t) {
				o.m_bTurns[static_cast<std::size_t>(t)] = (bitDist(rng) != 0);
			}
			o.m_bPractice = (bitDist(rng) != 0);
			before[lvl] = o;
		}

		Check(h.StartChart(42, true, IsolationMode::FixedFullIsolation),
			  "randomized StartChart succeeds");
		for (std::size_t lvl = 0; lvl < 4; ++lvl) {
			const auto& o = *levels[lvl];
			Check(LevelIsClean(o), "all 4 levels stripped clean");
			Check(o.m_fTimeSpacing == before[lvl].m_fTimeSpacing &&
					o.m_fScrollBPM == before[lvl].m_fScrollBPM &&
					o.m_fScrollSpeed == before[lvl].m_fScrollSpeed &&
					o.m_fMaxScrollBPM == before[lvl].m_fMaxScrollBPM &&
					o.m_fScrolls[kScrollReverse] ==
					  before[lvl].m_fScrolls[kScrollReverse] &&
					o.m_fEffects[kEffectMini] ==
					  before[lvl].m_fEffects[kEffectMini] &&
					o.m_fEffects[kEffectTiny] ==
					  before[lvl].m_fEffects[kEffectTiny] &&
					o.m_fDark == before[lvl].m_fDark &&
					o.m_fCover == before[lvl].m_fCover &&
					o.m_sNoteSkin == before[lvl].m_sNoteSkin,
				  "visual and scroll settings preserved during trial");
		}

		h.RestoreAfterPlay(IsolationMode::FixedFullIsolation);
		for (std::size_t lvl = 0; lvl < 4; ++lvl) {
			const auto& o = *levels[lvl];
			Check(o.m_bTransforms == before[lvl].m_bTransforms &&
					o.m_bTurns == before[lvl].m_bTurns &&
					o.m_fEffects[kEffectInvert] ==
					  before[lvl].m_fEffects[kEffectInvert] &&
					o.m_bPractice == before[lvl].m_bPractice,
				  "all 4 levels restored bit-exact after trial");
		}
	}
}

auto
ReadWholeFile(const std::string& path) -> std::string
{
	std::ifstream in(path);
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

void
TestProductionSourceGuards()
{
	const auto src = ReadWholeFile("src/Etterna/Singletons/TrainingManager.cpp");
	Check(!src.empty(), "TrainingManager.cpp readable from repo root");
	Check(src.find("PlayerOptions::NUM_TRANSFORMS") != std::string::npos,
		  "strips full NUM_TRANSFORMS array");
	Check(src.find("PlayerOptions::NUM_TURNS") != std::string::npos,
		  "strips full NUM_TURNS array");
	Check(src.find("PlayerOptions::EFFECT_INVERT") != std::string::npos,
		  "strips and restores EFFECT_INVERT");
	Check(src.find("m_bPractice") != std::string::npos,
		  "strips and restores m_bPractice");
	Check(src.find("group.GetPreferred()") != std::string::npos &&
			src.find("group.GetSong()") != std::string::npos &&
			src.find("group.GetCurrent()") != std::string::npos &&
			src.find("group.GetStage()") != std::string::npos,
		  "snapshots, strips, and restores all 4 ModsLevels");

	const auto startPos = src.find("TrainingManager::StartChart(");
	const auto restorePos = src.find("TrainingManager::RestoreAfterPlay()");
	Check(startPos != std::string::npos && restorePos != std::string::npos &&
			startPos < restorePos,
		  "StartChart and RestoreAfterPlay found");
	if (startPos != std::string::npos && restorePos != std::string::npos) {
		const auto startBody = src.substr(startPos, restorePos - startPos);
		const auto stripCall =
		  startBody.find("SnapshotAndStripTrialModsGroup(");
		const auto privateCall = startBody.find("select->StartPrivateChart(");
		const auto rollbackCall = startBody.find("RestoreTrialModsGroup(");
		Check(stripCall != std::string::npos &&
				privateCall != std::string::npos && stripCall < privateCall,
			  "StartChart snapshots and strips before StartPrivateChart");
		Check(rollbackCall != std::string::npos && rollbackCall > privateCall,
			  "StartChart rolls back player mods when StartPrivateChart fails");
	}
	if (restorePos != std::string::npos) {
		const auto endPos = src.find("TrainingManager::GetScoringInForce",
									 restorePos);
		const auto restoreBody =
		  src.substr(restorePos, endPos - restorePos);
		Check(restoreBody.find("RestoreTrialModsGroup(") != std::string::npos,
			  "RestoreAfterPlay restores all 4 ModsLevels");
		Check(restoreBody.find("\"RateChanged\"") != std::string::npos &&
				restoreBody.find("\"PlayerOptionsChanged\"") !=
				  std::string::npos,
			  "RestoreAfterPlay broadcasts PlayerOptionsChanged with RateChanged");
	}
}

} // namespace

int
main()
{
	TestThreeStateRepro();
	TestTitleScreenResetGuard();
	TestBoundedRandomizedProperty();
	TestProductionSourceGuards();
	if (g_failures != 0) {
		std::fprintf(stderr, "[FAIL] %d check(s) failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("[ OK ] test_trials_mod_isolation: all checks passed\n");
	return EXIT_SUCCESS;
}
