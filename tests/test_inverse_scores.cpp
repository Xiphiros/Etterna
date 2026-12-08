// Standalone C++20 unit tests for Slice E-SCORES (Inverse score eligibility,
// O(1) token parsing, C++20 multi-key seam, J4 Wife3Ln norm percent,
// retroactive validity upgrade, variant-partitioned PBs/top-2, +Inv 4K rating
// track, RefreshMultiKeySSRs version skip, and 8192-entry LRU ruleset cache).
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <list>
#include <map>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

// Faithful copy of HighScore::HasInverseModifier.
auto
HasInverseModifier(std::string_view mods) -> bool
{
	auto iequals = [](std::string_view a, std::string_view b) -> bool {
		if (a.size() != b.size()) {
			return false;
		}
		for (size_t i = 0; i < a.size(); ++i) {
			auto ca = static_cast<unsigned char>(a[i]);
			auto cb = static_cast<unsigned char>(b[i]);
			if (ca >= 'A' && ca <= 'Z') {
				ca = static_cast<unsigned char>(ca + ('a' - 'A'));
			}
			if (cb >= 'A' && cb <= 'Z') {
				cb = static_cast<unsigned char>(cb + ('a' - 'A'));
			}
			if (ca != cb) {
				return false;
			}
		}
		return true;
	};
	auto isSpace = [](char ch) -> bool {
		return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
			   ch == '\f' || ch == '\v';
	};

	bool enabled = false;
	size_t pos = 0;
	while (pos < mods.size()) {
		size_t comma = mods.find(',', pos);
		if (comma == std::string_view::npos) {
			comma = mods.size();
		}
		const std::string_view clause = mods.substr(pos, comma - pos);
		pos = comma + 1;

		bool sawNo = false;
		size_t wpos = 0;
		while (wpos < clause.size()) {
			while (wpos < clause.size() && isSpace(clause[wpos])) {
				++wpos;
			}
			const size_t wstart = wpos;
			while (wpos < clause.size() && !isSpace(clause[wpos])) {
				++wpos;
			}
			if (wstart == wpos) {
				break;
			}
			const std::string_view tok = clause.substr(wstart, wpos - wstart);
			if (iequals(tok, "no")) {
				sawNo = true;
			} else if (iequals(tok, "inverse")) {
				enabled = !sawNo;
				sawNo = false;
			} else {
				sawNo = false;
			}
		}
	}
	return enabled;
}
void
TestInverseTokenParsing()
{
	assert(HasInverseModifier("Inverse"));
	assert(HasInverseModifier("inverse"));
	assert(HasInverseModifier("INVERSE"));
	assert(HasInverseModifier("C800, Inverse, Overhead, 1.0xMusic"));
	assert(HasInverseModifier("C800 Inverse Overhead"));
	assert(HasInverseModifier("  \tInverse\n "));
	assert(HasInverseModifier("Inverse,"));
	assert(HasInverseModifier(",Inverse"));
	assert(HasInverseModifier("C800,Mirror,Inverse"));
	assert(HasInverseModifier("no inverse, Inverse"));

	assert(!HasInverseModifier(""));
	assert(!HasInverseModifier("C800, Overhead"));
	assert(!HasInverseModifier("Invert"));
	assert(!HasInverseModifier("C800, Invert, Overhead"));
	assert(!HasInverseModifier("100% Invert"));
	assert(!HasInverseModifier("no inverse"));
	assert(!HasInverseModifier("C800, no Inverse, Overhead"));
	assert(!HasInverseModifier("Inverse, no inverse"));
	assert(!HasInverseModifier("NoInverse"));
	assert(!HasInverseModifier("InverseSkin"));
	assert(!HasInverseModifier("MyInverse"));
	assert(!HasInverseModifier("Reverse"));
}

enum TransformMod
{
	TF_NOHOLDS = 0,
	TF_NOROLLS,
	TF_NOMINES,
	TF_LITTLE,
	TF_INVERSE,
	TF_HOLDROLLS,
	NUM_TF
};

struct MiniPlayerOptions
{
	bool transforms[NUM_TF]{};
	bool turnMirror = false;
	bool turnShuffle = false;
	float effectInvert = 0.F;
	bool practice = false;

	[[nodiscard]] auto ContainsTransformOrTurn() const -> bool
	{
		for (int i = 0; i < NUM_TF; ++i) {
			if (i == TF_NOHOLDS || i == TF_NOROLLS || i == TF_NOMINES ||
				i == TF_INVERSE) {
				continue;
			}
			if (transforms[i]) {
				return true;
			}
		}
		if (turnShuffle) {
			return true;
		}
		return effectInvert != 0.F;
	}

	// Trials contract (TrainingProgress::modifiersChangeNotes) MUST still
	// reject Inverse.
	[[nodiscard]] auto TrialsModifiersChangeNotes() const -> bool
	{
		if (turnMirror || turnShuffle) {
			return true;
		}
		for (int i = TF_LITTLE; i < NUM_TF; ++i) {
			if (i == TF_HOLDROLLS) {
				continue;
			}
			if (transforms[i]) {
				return true;
			}
		}
		return effectInvert != 0.F;
	}
};

void
TestEligibilityAndTrialsRejection()
{
	MiniPlayerOptions invOnly;
	invOnly.transforms[TF_INVERSE] = true;
	assert(!invOnly.ContainsTransformOrTurn());
	assert(invOnly.TrialsModifiersChangeNotes());

	MiniPlayerOptions invAndMirror = invOnly;
	invAndMirror.turnMirror = true;
	assert(!invAndMirror.ContainsTransformOrTurn());
	assert(invAndMirror.TrialsModifiersChangeNotes());

	MiniPlayerOptions invAndLittle = invOnly;
	invAndLittle.transforms[TF_LITTLE] = true;
	assert(invAndLittle.ContainsTransformOrTurn());

	MiniPlayerOptions invAndInvert = invOnly;
	invAndInvert.effectInvert = 1.F;
	assert(invAndInvert.ContainsTransformOrTurn());

	MiniPlayerOptions invAndShuffle = invOnly;
	invAndShuffle.turnShuffle = true;
	assert(invAndShuffle.ContainsTransformOrTurn());
}
template<typename StepsT>
auto
ComputeMultiKeyDispatch(StepsT* steps, float rate, float pct, bool isInverse)
  -> std::vector<float>
{
	auto compute = [](auto* s, float r, float p, bool inv)
	  -> std::vector<float> {
		if (inv) {
			if constexpr (requires {
							  s->ComputeMultiKeySSRsForMods(
								r, p, std::string("Inverse"));
						  }) {
				return s->ComputeMultiKeySSRsForMods(
				  r, p, std::string("Inverse"));
			}
		}
		if (!s->HasMultiKeyCache()) {
			s->ComputeMultiKeyCache();
		}
		return s->ComputeMultiKeySSRs(r, p);
	};
	return compute(steps, rate, pct, isInverse);
}

struct LegacyStepsMock
{
	bool cached = false;
	int baseCalls = 0;

	[[nodiscard]] auto HasMultiKeyCache() const -> bool { return cached; }
	void ComputeMultiKeyCache() { cached = true; }
	auto ComputeMultiKeySSRs(float /*rate*/, float /*pct*/)
	  -> std::vector<float>
	{
		++baseCalls;
		return { 18.0F, 17.0F, 16.0F, 15.0F, 14.0F, 13.0F, 12.0F, 11.0F };
	}
};

struct IntegratedStepsMock
{
	bool cached = false;
	int baseCalls = 0;
	int modCalls = 0;
	std::string lastMod;

	[[nodiscard]] auto HasMultiKeyCache() const -> bool { return cached; }
	void ComputeMultiKeyCache() { cached = true; }
	auto ComputeMultiKeySSRs(float /*rate*/, float /*pct*/)
	  -> std::vector<float>
	{
		++baseCalls;
		return { 18.0F, 17.0F, 16.0F, 15.0F, 14.0F, 13.0F, 12.0F, 11.0F };
	}
	auto ComputeMultiKeySSRsForMods(float /*rate*/,
									float /*pct*/,
									const std::string& modStr)
	  -> std::vector<float>
	{
		++modCalls;
		lastMod = modStr;
		return { 24.5F, 22.0F, 21.0F, 20.0F, 19.0F, 18.0F, 17.0F, 16.0F };
	}
};

void
TestMultiKeyRequiresSeam()
{
	LegacyStepsMock legacy;
	const auto legacyInv = ComputeMultiKeyDispatch(&legacy, 1.0F, 0.95F, true);
	assert(legacy.cached);
	assert(legacy.baseCalls == 1);
	assert(std::fabs(legacyInv[0] - 18.0F) < 1e-5F);

	IntegratedStepsMock integrated;
	const auto modInv = ComputeMultiKeyDispatch(&integrated, 1.0F, 0.95F, true);
	assert(integrated.modCalls == 1);
	assert(integrated.baseCalls == 0);
	assert(integrated.lastMod == "Inverse");
	assert(std::fabs(modInv[0] - 24.5F) < 1e-5F);

	const auto modStd =
	  ComputeMultiKeyDispatch(&integrated, 1.0F, 0.95F, false);
	assert(integrated.modCalls == 1);
	assert(integrated.baseCalls == 1);
	assert(std::fabs(modStd[0] - 18.0F) < 1e-5F);
}

auto
ResolveInverseSSRNormPercent(bool failed,
							 bool isInverse,
							 float wife3Fallback,
							 bool lnValid,
							 double lnAccuracyPct) -> float
{
	if (failed) {
		return 0.F;
	}
	float normPct = wife3Fallback;
	if (isInverse && lnValid && std::isfinite(lnAccuracyPct)) {
		normPct = static_cast<float>(std::min(lnAccuracyPct / 100.0, 1.0));
	}
	return normPct;
}

void
TestWife3LnNormPercentScaling()
{
	assert(std::fabs(ResolveInverseSSRNormPercent(
					   false, true, 0.97F, true, 94.25) -
					 0.9425F) < 1e-6F);
	assert(std::fabs(ResolveInverseSSRNormPercent(
					   false, true, 0.97F, true, 100.5) -
					 1.0F) < 1e-6F);
	assert(std::fabs(ResolveInverseSSRNormPercent(
					   false, true, 0.97F, false, 0.0) -
					 0.97F) < 1e-6F);
	assert(std::fabs(ResolveInverseSSRNormPercent(
					   false, false, 0.97F, true, 94.25) -
					 0.97F) < 1e-6F);
	assert(ResolveInverseSSRNormPercent(true, true, 0.97F, true, 94.25) == 0.F);
}
constexpr int kGradeTier01 = 0;
constexpr int kGradeTier07 = 6;
constexpr int kGradeTier10 = 9;
constexpr int kGradeFailed = 16;
constexpr int kGradeInvalid = 17;
constexpr int kCalcVersion = 505;
constexpr int kMultiKeyCalcVersion = 2;

struct MiniHighScore
{
	std::string scoreKey;
	std::string chartKey = "Xchart1";
	std::string modifiers;
	bool bInverse = false;
	bool etternaValid = true;
	bool chordCohesion = false; // false == NoCC
	int grade = kGradeTier07;
	float wifeScore = 0.95F;
	float ssrNormPercent = 0.95F;
	int ssrCalcVersion = kCalcVersion;
	int multiKeyCalcVersion = 0;
	int topScore = 0;
	int totalTaps = 400;
	std::array<float, 8> ssrs{};
	std::array<float, 8> mkSsrs{};

	void SetModifiers(const std::string& m)
	{
		modifiers = m;
		bInverse = HasInverseModifier(m);
	}
	[[nodiscard]] auto IsInverse() const -> bool { return bInverse; }
	[[nodiscard]] auto HasMultiKeySSRs() const -> bool
	{
		return multiKeyCalcVersion > 0 && mkSsrs[0] > 0.F &&
			   grade != kGradeFailed;
	}
};

struct MiniScoresAtRate
{
	MiniHighScore* PBptr = nullptr;
	MiniHighScore* noccPBptr = nullptr;
	MiniHighScore* invPBptr = nullptr;
	MiniHighScore* invNoccPBptr = nullptr;
	int bestGrade = kGradeInvalid;
	float bestWifeScore = 0.F;
	int invBestGrade = kGradeInvalid;
	float invBestWifeScore = 0.F;
	std::unordered_map<std::string, MiniHighScore> scores;

	auto AddScore(const MiniHighScore& hs) -> MiniHighScore*
	{
		const bool isInv = hs.IsInverse();
		int& targetBestGrade = isInv ? invBestGrade : bestGrade;
		float& targetBestWife = isInv ? invBestWifeScore : bestWifeScore;
		MiniHighScore*& targetPB = isInv ? invPBptr : PBptr;
		MiniHighScore*& targetNoccPB = isInv ? invNoccPBptr : noccPBptr;

		targetBestGrade = std::min(hs.grade, targetBestGrade);
		if (hs.grade != kGradeFailed) {
			targetBestWife = std::max(hs.wifeScore, targetBestWife);
		}
		auto [it, _] = scores.emplace(hs.scoreKey, hs);
		MiniHighScore* stored = &it->second;
		if (targetPB == nullptr ||
			targetPB->ssrNormPercent < hs.ssrNormPercent) {
			targetPB = stored;
		}
		if (!hs.chordCohesion) {
			if (targetNoccPB == nullptr ||
				targetNoccPB->ssrNormPercent < hs.ssrNormPercent) {
				targetNoccPB = stored;
			}
		}
		return stored;
	}

	// Null-safe XML PB selection matching ScoresAtRate::CreateNode.
	[[nodiscard]] auto XmlPBKey() const -> std::string
	{
		const MiniHighScore* xmlPB = PBptr != nullptr ? PBptr : invPBptr;
		return xmlPB != nullptr ? xmlPB->scoreKey : std::string();
	}
};
struct MiniScoresForChart
{
	int bestGrade = kGradeInvalid;
	float bestWifeScore = 0.F;
	int invBestGrade = kGradeInvalid;
	float invBestWifeScore = 0.F;
	std::map<int, MiniScoresAtRate, std::greater<>> ScoresByRate;

	static auto RateToKey(float rate) -> int
	{
		return static_cast<int>(std::lround(rate * 10000.F));
	}

	auto AddScore(float rate, const MiniHighScore& hs) -> MiniHighScore*
	{
		int& targetBestGrade = hs.IsInverse() ? invBestGrade : bestGrade;
		float& targetBestWife =
		  hs.IsInverse() ? invBestWifeScore : bestWifeScore;
		targetBestGrade = std::min(hs.grade, targetBestGrade);
		if (hs.grade != kGradeFailed) {
			targetBestWife = std::max(hs.wifeScore, targetBestWife);
		}
		auto* stored = ScoresByRate[RateToKey(rate)].AddScore(hs);
		SetTopScores();
		return stored;
	}

	auto GetPBAt(float rate, bool isInverse = false) -> MiniHighScore*
	{
		auto it = ScoresByRate.find(RateToKey(rate));
		if (it != ScoresByRate.end()) {
			return isInverse ? it->second.invPBptr : it->second.PBptr;
		}
		return nullptr;
	}

	auto GetPBUpTo(float rate, bool isInverse = false) -> MiniHighScore*
	{
		const int key = RateToKey(rate);
		for (auto& kv : ScoresByRate) {
			if (kv.first <= key) {
				MiniHighScore* pb =
				  isInverse ? kv.second.invPBptr : kv.second.PBptr;
				if (pb != nullptr) {
					return pb;
				}
			}
		}
		return nullptr;
	}

	auto GetAllPBPtrs(bool includeInverse = false) -> std::vector<MiniHighScore*>
	{
		std::vector<MiniHighScore*> out;
		for (auto& kv : ScoresByRate) {
			if (kv.second.PBptr != nullptr) {
				out.push_back(kv.second.PBptr);
			}
			if (includeInverse && kv.second.invPBptr != nullptr) {
				out.push_back(kv.second.invPBptr);
			}
		}
		return out;
	}

	auto GetAllInversePBPtrs() -> std::vector<MiniHighScore*>
	{
		std::vector<MiniHighScore*> out;
		for (auto& kv : ScoresByRate) {
			if (kv.second.invPBptr != nullptr) {
				out.push_back(kv.second.invPBptr);
			}
		}
		return out;
	}

	void SetTopScores()
	{
		for (auto& rp : ScoresByRate) {
			for (auto& sp : rp.second.scores) {
				sp.second.topScore = 0;
			}
		}
		auto assignTopTwo = [this](bool isInverse) {
			std::vector<MiniHighScore*> eligible;
			for (auto& kv : ScoresByRate) {
				MiniHighScore* hs =
				  isInverse ? kv.second.invNoccPBptr : kv.second.noccPBptr;
				if (hs != nullptr &&
					(hs->ssrCalcVersion == kCalcVersion ||
					 hs->HasMultiKeySSRs()) &&
					hs->etternaValid && !hs->chordCohesion &&
					hs->grade != kGradeFailed) {
					eligible.push_back(hs);
				}
			}
			if (eligible.size() < 2) {
				for (auto& kv : ScoresByRate) {
					MiniHighScore* hs =
					  isInverse ? kv.second.invPBptr : kv.second.PBptr;
					if (hs != nullptr &&
						(hs->ssrCalcVersion == kCalcVersion ||
						 hs->HasMultiKeySSRs()) &&
						hs->etternaValid && hs->chordCohesion &&
						hs->grade != kGradeFailed) {
						eligible.push_back(hs);
					}
				}
			}
			if (eligible.empty()) {
				return;
			}
			if (eligible.size() == 1) {
				eligible[0]->topScore = 1;
				return;
			}
			std::sort(eligible.begin(),
					  eligible.end(),
					  [](const MiniHighScore* a, const MiniHighScore* b) {
						  const float av =
							a->HasMultiKeySSRs() ? a->mkSsrs[0] : a->ssrs[0];
						  const float bv =
							b->HasMultiKeySSRs() ? b->mkSsrs[0] : b->ssrs[0];
						  return av > bv;
					  });
			eligible[0]->topScore = 1;
			eligible[1]->topScore = 2;
		};
		assignTopTwo(false);
		assignTopTwo(true);
	}
};
void
TestVariantPartitionedPBsAndTopScores()
{
	MiniScoresForChart sfc;

	auto makeScore = [](const std::string& key,
						const std::string& mods,
						float wife,
						int grade,
						float overallSsr) {
		MiniHighScore hs;
		hs.scoreKey = key;
		hs.SetModifiers(mods);
		hs.wifeScore = wife;
		hs.ssrNormPercent = wife;
		hs.grade = grade;
		hs.ssrs.fill(overallSsr);
		return hs;
	};

	// Add 3 Standard scores across 1.0x, 1.1x, 1.2x.
	auto* s10 =
	  sfc.AddScore(1.0F, makeScore("S_std_10", "C800", 0.96F, kGradeTier07, 20.F));
	auto* s11 =
	  sfc.AddScore(1.1F, makeScore("S_std_11", "C800", 0.95F, kGradeTier07, 23.F));
	auto* s12 =
	  sfc.AddScore(1.2F, makeScore("S_std_12", "C800", 0.94F, kGradeTier10, 22.F));

	// Add 3 Inverse scores across 1.0x, 1.1x, 1.3x (1.3x has ONLY Inverse!).
	auto* i10 = sfc.AddScore(
	  1.0F, makeScore("S_inv_10", "C800, Inverse", 0.99F, kGradeTier01, 28.F));
	auto* i11 = sfc.AddScore(
	  1.1F, makeScore("S_inv_11", "C800, Inverse", 0.93F, kGradeTier10, 31.F));
	auto* i13 = sfc.AddScore(
	  1.3F, makeScore("S_inv_13", "C800, Inverse", 0.92F, kGradeTier10, 25.F));

	// Partitioned PBs at exact rate.
	assert(sfc.GetPBAt(1.0F, false) == s10);
	assert(sfc.GetPBAt(1.0F, true) == i10);
	assert(sfc.GetPBAt(1.3F, false) == nullptr);
	assert(sfc.GetPBAt(1.3F, true) == i13);

	// GetPBUpTo skips rates that only hold the other variant.
	assert(sfc.GetPBUpTo(1.3F, false) == s12);
	assert(sfc.GetPBUpTo(1.2F, true) == i11);

	// Best grade & best wife partitioned independently.
	assert(sfc.bestGrade == kGradeTier07);
	assert(std::fabs(sfc.bestWifeScore - 0.96F) < 1e-6F);
	assert(sfc.invBestGrade == kGradeTier01);
	assert(std::fabs(sfc.invBestWifeScore - 0.99F) < 1e-6F);

	// GetAllPBPtrs filters nullptrs and keeps Inverse out unless requested.
	const auto stdPbs = sfc.GetAllPBPtrs(false);
	assert(stdPbs.size() == 3);
	for (auto* p : stdPbs) {
		assert(p != nullptr && !p->IsInverse());
	}
	const auto allPbs = sfc.GetAllPBPtrs(true);
	assert(allPbs.size() == 6);
	const auto invPbs = sfc.GetAllInversePBPtrs();
	assert(invPbs.size() == 3);
	for (auto* p : invPbs) {
		assert(p != nullptr && p->IsInverse());
	}

	// CreateNode XML PB key null-safety when 1.3x has ONLY Inverse scores.
	const auto& invOnlyRate =
	  sfc.ScoresByRate.at(MiniScoresForChart::RateToKey(1.3F));
	assert(invOnlyRate.PBptr == nullptr);
	assert(invOnlyRate.XmlPBKey() == "S_inv_13");

	// Independent top-2 TopScore tags within Standard and within Inverse.
	assert(s11->topScore == 1); // 23.0
	assert(s12->topScore == 2); // 22.0
	assert(s10->topScore == 0); // 20.0
	assert(i11->topScore == 1); // 31.0
	assert(i10->topScore == 2); // 28.0
	assert(i13->topScore == 0); // 25.0
}

void
TestRetroactiveInverseValidityUpgrade()
{
	auto tryUpgrade = [](MiniHighScore& hs,
						 const MiniPlayerOptions& po,
						 bool chartHasMines,
						 bool chartHasHolds) -> bool {
		if (!hs.IsInverse() || hs.etternaValid) {
			return false;
		}
		bool disallowed = po.ContainsTransformOrTurn() || po.practice ||
						  hs.grade == kGradeFailed || hs.wifeScore < 0.1F;
		if (!disallowed) {
			if (po.transforms[TF_NOMINES] && chartHasMines) {
				disallowed = true;
			}
			if ((po.transforms[TF_NOHOLDS] || po.transforms[TF_NOROLLS]) &&
				chartHasHolds) {
				disallowed = true;
			}
		}
		if (hs.totalTaps > 0 && hs.totalTaps < 200 && hs.totalTaps != 4) {
			disallowed = true;
		}
		if (!disallowed) {
			hs.etternaValid = true;
			if (!hs.HasMultiKeySSRs()) {
				hs.multiKeyCalcVersion = 0;
			}
			return true;
		}
		return false;
	};

	MiniHighScore eligibleInv;
	eligibleInv.SetModifiers("C800, Inverse, Overhead");
	eligibleInv.etternaValid = false;
	eligibleInv.multiKeyCalcVersion = kMultiKeyCalcVersion;
	MiniPlayerOptions poOk;
	poOk.transforms[TF_INVERSE] = true;
	assert(tryUpgrade(eligibleInv, poOk, false, false));
	assert(eligibleInv.etternaValid);
	assert(eligibleInv.multiKeyCalcVersion == 0);

	// Inverse + Little stays invalid.
	MiniHighScore badInv;
	badInv.SetModifiers("C800, Inverse, Little");
	badInv.etternaValid = false;
	MiniPlayerOptions poLittle = poOk;
	poLittle.transforms[TF_LITTLE] = true;
	assert(!tryUpgrade(badInv, poLittle, false, false));
	assert(!badInv.etternaValid);

	// Failed Inverse score stays invalid.
	MiniHighScore failedInv;
	failedInv.SetModifiers("C800, Inverse");
	failedInv.etternaValid = false;
	failedInv.grade = kGradeFailed;
	assert(!tryUpgrade(failedInv, poOk, false, false));
	assert(!failedInv.etternaValid);

	// Short (< 200 taps) Inverse score stays invalid.
	MiniHighScore shortInv;
	shortInv.SetModifiers("C800, Inverse");
	shortInv.etternaValid = false;
	shortInv.totalTaps = 120;
	assert(!tryUpgrade(shortInv, poOk, false, false));
	assert(!shortInv.etternaValid);
}
void
TestRefreshMultiKeySSRsVersionSkipAndBatch()
{
	std::vector<MiniHighScore> scores(4);
	// 0: Already at current version with SSRs -> MUST be skipped.
	scores[0].scoreKey = "S_current";
	scores[0].multiKeyCalcVersion = kMultiKeyCalcVersion;
	scores[0].mkSsrs.fill(19.0F);
	// 1: Old calc version -> MUST be refreshed.
	scores[1].scoreKey = "S_oldver";
	scores[1].multiKeyCalcVersion = 1;
	scores[1].mkSsrs.fill(15.0F);
	// 2: Newly upgraded Inverse score with current version & zero SSRs ->
	// computed ONCE (even if result is 0 on <= 80% accuracy).
	scores[2].scoreKey = "S_inv_lowacc";
	scores[2].SetModifiers("Inverse");
	scores[2].ssrNormPercent = 0.75F;
	scores[2].multiKeyCalcVersion = kMultiKeyCalcVersion;
	// 3: Newly upgraded Inverse score with > 80% accuracy -> gets SSRs once.
	scores[3].scoreKey = "S_inv_highacc";
	scores[3].SetModifiers("Inverse");
	scores[3].ssrNormPercent = 0.96F;
	scores[3].multiKeyCalcVersion = kMultiKeyCalcVersion;

	std::unordered_set<std::string> attemptedInv;
	int evalCount = 0;
	auto runRefresh = [&]() -> std::vector<std::string> {
		std::vector<std::string> batchKeys;
		for (auto& hs : scores) {
			const bool eligible = hs.etternaValid && hs.ssrNormPercent > 0.F &&
								  hs.ssrNormPercent <= 1.F &&
								  hs.grade != kGradeFailed;
			const bool versionCurrent =
			  hs.multiKeyCalcVersion == kMultiKeyCalcVersion;
			const bool needsUpgradedInverse =
			  eligible && hs.IsInverse() && !hs.HasMultiKeySSRs() &&
			  attemptedInv.count(hs.scoreKey) == 0U;
			if (versionCurrent && !needsUpgradedInverse) {
				continue;
			}
			if (hs.IsInverse()) {
				attemptedInv.insert(hs.scoreKey);
			}
			++evalCount;
			if (hs.ssrNormPercent > 0.80F) {
				hs.mkSsrs.fill(hs.IsInverse() ? 24.0F : 20.0F);
			} else {
				hs.mkSsrs.fill(0.F);
			}
			hs.multiKeyCalcVersion = kMultiKeyCalcVersion;
			if (hs.HasMultiKeySSRs()) {
				batchKeys.push_back(hs.scoreKey);
			}
		}
		return batchKeys;
	};

	const auto batch1 = runRefresh();
	assert(evalCount == 3); // skipped S_current
	assert(batch1.size() == 2);
	assert(batch1[0] == "S_oldver");
	assert(batch1[1] == "S_inv_highacc");

	// Second pass MUST skip all 4 scores (zero recomputes, empty batch!).
	const auto batch2 = runRefresh();
	assert(evalCount == 3);
	assert(batch2.empty());
}

void
TestSeparateInverseRatingTrackAndSortForGame()
{
	MiniScoresForChart sfc;
	MiniHighScore stdHs;
	stdHs.scoreKey = "S_std";
	stdHs.SetModifiers("C800");
	stdHs.ssrs.fill(20.0F);
	sfc.AddScore(1.0F, stdHs);

	MiniHighScore invHs;
	invHs.scoreKey = "S_inv";
	invHs.SetModifiers("C800, Inverse");
	invHs.ssrs.fill(32.0F);
	sfc.AddScore(1.0F, invHs);

	// Standard sort sees only Standard PBs; Inverse sort sees only Inverse PBs.
	auto sortForGame = [&](bool isInverse) {
		auto ptrs =
		  isInverse ? sfc.GetAllInversePBPtrs() : sfc.GetAllPBPtrs(false);
		std::vector<MiniHighScore*> out;
		for (auto* p : ptrs) {
			if (p != nullptr && p->IsInverse() == isInverse) {
				out.push_back(p);
			}
		}
		return out;
	};

	const auto stdList = sortForGame(false);
	const auto invList = sortForGame(true);
	assert(stdList.size() == 1 && stdList[0]->scoreKey == "S_std");
	assert(invList.size() == 1 && invList[0]->scoreKey == "S_inv");
}
struct RulesetEvalCacheKey
{
	std::string scoreKey;
	std::string rulesetId;
	int64_t globalOffsetUs = 0;

	auto operator==(const RulesetEvalCacheKey& other) const -> bool
	{
		return globalOffsetUs == other.globalOffsetUs &&
			   scoreKey == other.scoreKey && rulesetId == other.rulesetId;
	}
};

struct RulesetEvalCacheKeyHash
{
	auto operator()(const RulesetEvalCacheKey& k) const noexcept -> size_t
	{
		size_t h = std::hash<std::string>{}(k.scoreKey);
		h ^= std::hash<std::string>{}(k.rulesetId) + 0x9e3779b97f4a7c15ULL +
			 (h << 6) + (h >> 2);
		h ^= std::hash<int64_t>{}(k.globalOffsetUs) + 0x9e3779b97f4a7c15ULL +
			 (h << 6) + (h >> 2);
		return h;
	}
};

void
TestRulesetEvalLruCache()
{
	constexpr size_t kCap = 8192;
	std::list<RulesetEvalCacheKey> order;
	std::unordered_map<
	  RulesetEvalCacheKey,
	  std::pair<double, std::list<RulesetEvalCacheKey>::iterator>,
	  RulesetEvalCacheKeyHash>
	  cache;

	int diskOpens = 0;
	auto lookupOrEval = [&](const std::string& sk,
							const std::string& rs,
							int64_t offUs,
							double computedVal) -> double {
		if (sk.empty()) {
			++diskOpens;
			return computedVal;
		}
		const RulesetEvalCacheKey key{ sk, rs, offUs };
		auto it = cache.find(key);
		if (it != cache.end()) {
			order.splice(order.begin(), order, it->second.second);
			return it->second.first;
		}
		++diskOpens;
		if (cache.size() >= kCap && !order.empty()) {
			cache.erase(order.back());
			order.pop_back();
		}
		order.push_front(key);
		cache.emplace(key, std::make_pair(computedVal, order.begin()));
		return computedVal;
	};

	// Repeated identical lookup hits in O(1) with zero additional disk opens.
	assert(lookupOrEval("S0", "wife3_ln:j4", 0, 96.5) == 96.5);
	assert(lookupOrEval("S0", "wife3_ln:j4", 0, 10.0) == 96.5);
	assert(diskOpens == 1);

	// Different rulesetId or globalOffsetUs misses.
	assert(lookupOrEval("S0", "wife3:j4", 0, 97.1) == 97.1);
	assert(lookupOrEval("S0", "wife3_ln:j4", -12000, 95.8) == 95.8);
	assert(diskOpens == 3);

	// Empty scoreKey bypasses cache.
	assert(lookupOrEval("", "wife3_ln:j4", 0, 88.0) == 88.0);
	assert(lookupOrEval("", "wife3_ln:j4", 0, 89.0) == 89.0);
	assert(diskOpens == 5);

	// Fill past 8192 capacity; touch S0 so S0 stays pinned while LRU evicts.
	for (size_t i = 0; i < kCap - 3; ++i) {
		lookupOrEval("S_fill_" + std::to_string(i), "wife3_ln:j4", 0, 90.0);
	}
	assert(cache.size() == kCap);
	const int opensAtCap = diskOpens;
	// Touch S0 -> moves to MRU.
	assert(lookupOrEval("S0", "wife3_ln:j4", 0, 0.0) == 96.5);
	assert(diskOpens == opensAtCap);
	// Insert one more -> evicts oldest ("S0"/"wife3:j4"/0), keeping size == 8192.
	lookupOrEval("S_overflow", "wife3_ln:j4", 0, 91.0);
	assert(cache.size() == kCap);
	assert(lookupOrEval("S0", "wife3_ln:j4", 0, 0.0) == 96.5);
	assert(diskOpens == opensAtCap + 1);
	// Evicted key must miss now.
	assert(lookupOrEval("S0", "wife3:j4", 0, 97.2) == 97.2);
	assert(diskOpens == opensAtCap + 2);
}

void
TestPackSummaryInverseOnlyClearAndFcParity()
{
	auto evalPackClearAndFc =
	  [](const MiniScoresForChart& sfc, bool hasFcScore) -> std::pair<bool, bool> {
		const bool cleared = (sfc.bestGrade != kGradeInvalid &&
							  sfc.bestGrade < kGradeFailed) ||
							 (sfc.invBestGrade != kGradeInvalid &&
							  sfc.invBestGrade < kGradeFailed);
		const bool fc = hasFcScore && cleared;
		return { cleared, fc };
	};

	// Inverse-only FC: bestGrade is Invalid, invBestGrade is Tier01 -> cleared & FC.
	MiniScoresForChart invOnlyFc;
	MiniHighScore fcHs;
	fcHs.scoreKey = "S_inv_fc";
	fcHs.SetModifiers("C800, Inverse");
	fcHs.grade = kGradeTier01;
	fcHs.wifeScore = 0.995F;
	fcHs.ssrNormPercent = 0.995F;
	invOnlyFc.AddScore(1.0F, fcHs);
	assert(invOnlyFc.bestGrade == kGradeInvalid);
	assert(invOnlyFc.invBestGrade == kGradeTier01);
	const auto [cleared1, fc1] = evalPackClearAndFc(invOnlyFc, true);
	assert(cleared1 && fc1);

	// Inverse-only fail: neither cleared nor FC.
	MiniScoresForChart invOnlyFail;
	MiniHighScore failHs;
	failHs.scoreKey = "S_inv_fail";
	failHs.SetModifiers("Inverse");
	failHs.grade = kGradeFailed;
	failHs.wifeScore = 0.60F;
	failHs.ssrNormPercent = 0.F;
	invOnlyFail.AddScore(1.0F, failHs);
	const auto [cleared2, fc2] = evalPackClearAndFc(invOnlyFail, false);
	assert(!cleared2 && !fc2);

	// Standard fail + Inverse pass: counts as cleared.
	MiniScoresForChart mixedChart;
	MiniHighScore stdFail;
	stdFail.scoreKey = "S_std_fail";
	stdFail.SetModifiers("C800");
	stdFail.grade = kGradeFailed;
	stdFail.wifeScore = 0.50F;
	stdFail.ssrNormPercent = 0.F;
	mixedChart.AddScore(1.0F, stdFail);
	MiniHighScore invPass;
	invPass.scoreKey = "S_inv_pass";
	invPass.SetModifiers("C800, Inverse");
	invPass.grade = kGradeTier07;
	invPass.wifeScore = 0.95F;
	invPass.ssrNormPercent = 0.95F;
	mixedChart.AddScore(1.0F, invPass);
	const auto [cleared3, fc3] = evalPackClearAndFc(mixedChart, false);
	assert(cleared3 && !fc3);
}

} // namespace

int
main()
{
	TestInverseTokenParsing();
	TestEligibilityAndTrialsRejection();
	TestMultiKeyRequiresSeam();
	TestWife3LnNormPercentScaling();
	TestVariantPartitionedPBsAndTopScores();
	TestRetroactiveInverseValidityUpgrade();
	TestRefreshMultiKeySSRsVersionSkipAndBatch();
	TestSeparateInverseRatingTrackAndSortForGame();
	TestRulesetEvalLruCache();
	TestPackSummaryInverseOnlyClearAndFcParity();
	std::printf("PASS: test_inverse_scores (10/10 suites)\n");
	return 0;
}
