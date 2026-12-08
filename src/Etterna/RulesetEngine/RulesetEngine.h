#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace RulesetEngine {

enum class Family
{
	Wife3,
	OsuManiaV1,
	OsuManiaLazer,
	EtternaSC,
	Quaver,
	// Wife3 scoring, with the release of a hold timed and scored as a note of
	// its own.
	Wife3Ln
};

// The families that score taps, mines and hold heads by the Wife curve.
constexpr auto
IsWifeFamily(Family family) -> bool
{
	return family == Family::Wife3 || family == Family::Wife3Ln;
}

inline constexpr double kWifeMaxPoints = 2.0;
inline constexpr double kWifeMissWeight = -5.5;
// Real-time span after an early release within which a press continues the
// hold, before it is scaled by the music rate.
inline constexpr double kWifeHoldGraceSec = 0.250;
// Wife3Ln reads the Wife curve at the release offset divided by this factor,
// and the release window is this factor times the tap window.
inline constexpr double kWife3LnReleaseFactor = 1.5;
// Points a release can score once the hold has been let go early and pressed
// again.
inline constexpr double kWife3LnBrokenReleaseCap = 0.0;
// Best tier such a release can get: W3, the worst tier that keeps the combo.
inline constexpr int kWife3LnBrokenReleaseTier = 2;

struct RulesetSpec
{
	Family family = Family::Wife3;
	int judge = 4;
	double od = 8.0;
	bool auto_od = true;
	double window_scale = 1.0;
};

struct RulesetMetadata
{
	Family family = Family::Wife3;
	std::string family_id = "wife3";
	int judge = 4;
	double od = 8.0;
	bool auto_od = true;
	double effective_od = 8.0;
	std::string short_label = "J4";
	std::string full_label = "Wife3 J4";
	std::array<std::string, 6> tier_labels = { "W1", "W2", "W3",
											   "W4", "W5", "Miss" };
	double window_scale = 1.0;
};

struct ChartNote
{
	int32_t col = 0;
	double head_sec = 0.0;
	double tail_sec = 0.0;
	bool is_hold = false;
	bool is_mine = false;
	// A hold the player keeps alive by re-tapping. Only meaningful with
	// is_hold. The Wife families score it as Wife3 scores a hold, so under
	// Wife3Ln it has no release judgment of its own.
	bool is_roll = false;
};

struct InputSample
{
	int32_t col = 0;
	double time_sec = 0.0;
	bool is_press = true;
};

struct JudgementEvent
{
	int32_t col = 0;
	int tier = 5;
	std::string label;
	double offset_ms = 0.0;
	bool is_release = false;
	bool is_miss = false;
	bool is_overhold = false;
	bool is_hold_drop = false;
	bool is_mine_hit = false;
	bool is_hold_break = false;
	bool is_head_visual_only = false;
	double accuracy = 100.0;
	std::string grade;
	std::array<int32_t, 6> counts{};
	int32_t hold_drops = 0;
	int32_t combo = 0;
	int32_t max_combo = 0;
	int32_t combo_breaks = 0;
	double mean_ms = 0.0;
	double sd_ms = 0.0;
};

struct EvaluationResult
{
	bool valid = false;
	std::string source;
	bool has_timed_ln = false;
	RulesetMetadata metadata;
	double accuracy = 100.0;
	std::string grade = "D";
	std::array<int32_t, 6> counts{};
	std::array<int32_t, 6> release_counts{};
	int32_t hold_drops = 0;
	int32_t overholds = 0;
	int32_t mines_hit = 0;
	int32_t combo = 0;
	int32_t max_combo = 0;
	int32_t combo_breaks = 0;
	double mean_ms = 0.0;
	double sd_ms = 0.0;
};

auto
FamilyToString(Family family) -> std::string_view;

auto
ParseFamily(std::string_view text) -> std::optional<Family>;

auto
Wife3TimingScale(int judge) -> double;

auto
Wife3Curve(double offset_ms, double timing_scale) -> double;

auto
ResolveEffectiveOd(const RulesetSpec& spec, double chart_od) -> double;

auto
DescribeRuleset(const RulesetSpec& spec, double chart_od = -1.0)
  -> RulesetMetadata;

auto
ComputeGrade(Family family,
			 double accuracy_pct,
			 const std::array<int32_t, 6>& counts) -> std::string;

inline constexpr int32_t kMaxColumns = 32;
inline constexpr double kMaxChartTimeSec = 1e9;

class LiveSession
{
  public:
	LiveSession(const std::vector<ChartNote>& notes,
				double music_rate,
				double chart_od,
				const RulesetSpec& spec);

	void OnInput(int32_t col,
				 double time_sec,
				 bool is_press,
				 std::vector<JudgementEvent>& out);

	auto OnInput(int32_t col, double time_sec, bool is_press)
	  -> std::vector<JudgementEvent>;

	void AdvanceTo(double time_sec, std::vector<JudgementEvent>& out);

	auto AdvanceTo(double time_sec) -> std::vector<JudgementEvent>;

	void Finish(std::vector<JudgementEvent>& out);

	auto Finish() -> std::vector<JudgementEvent>;

	auto Snapshot(std::string_view source = "input_data",
				  bool has_timed_ln = true) const -> EvaluationResult;

	auto Metadata() const -> const RulesetMetadata& { return metadata_; }

  private:
	enum class HoldState
	{
		None,
		Holding,
		Dropped,
		Regrabbed,
		MissedHeadDropped,
		MissedHeadRegrabbed
	};

	struct ColNote
	{
		double head_sec = 0.0;
		double tail_sec = 0.0;
		bool is_hold = false;
		bool is_roll = false;
		bool head_judged = false;
		bool head_missed = false;
		double head_offset_ms = 0.0;
		int head_tier = 5;
		bool tail_judged = false;
		// Wife3Ln only: a roll, which is judged as Wife3 judges every hold,
		// with no release of its own.
		bool wife_roll = false;
	};

	struct MineNote
	{
		double time_sec = 0.0;
		bool hit = false;
	};

	struct ColumnState
	{
		std::vector<ColNote> notes;
		std::vector<MineNote> mines;
		size_t head_cursor = 0;
		size_t mine_cursor = 0;
		bool key_down = false;
		double key_down_since_sec = 0.0;
		HoldState hold_state = HoldState::None;
		size_t hold_note_idx = 0;
		double wife_drop_deadline_sec = 0.0;
		// Wife3Ln: offset in ms of a release that waits for a press, and
		// whether the hold has been let go and pressed again since its head.
		double ln_pending_release_ms = 0.0;
		bool ln_broken = false;
		// Song time at which the active roll runs out of life without
		// another press.
		double roll_deadline_sec = 0.0;
	};

	// How a Wife3Ln release was judged: timed on the curve; dropped, when the
	// player let go and never regained the hold or never hit its head; or a
	// key still down past the release window.
	enum class ReleaseEnd
	{
		Timed,
		Dropped,
		Overheld
	};

	enum class DueKind
	{
		None,
		Mine,
		Hold,
		Head
	};

	struct ColumnDue
	{
		DueKind kind = DueKind::None;
		double time_sec = 0.0;
	};

	struct TimingConfig
	{
		double early_note_ms = -180.0;
		double late_note_ms = 180.0;
		double early_release_ms = -180.0;
		double late_release_ms = 180.0;
		double wife_ts = 1.0;
		std::array<double, 6> tap_windows_ms{};
		std::array<double, 6> release_windows_ms{};
		std::array<double, 6> weights{};
		double max_weight = 1.0;
		double osu_ln_320 = 0.0;
		double osu_ln_300 = 0.0;
		double osu_ln_200 = 0.0;
		double osu_ln_100 = 0.0;
		double osu_ln_50 = 0.0;
		double osu_overhold_200 = 0.0;
		double osu_overhold_100 = 0.0;
	};

	void BuildTimingConfig();
	auto ClassifyTap(double offset_ms) const -> int;
	auto TapPoints(int tier, double offset_ms) const -> double;
	void RecordOffsetStat(double offset_ms);
	auto CurrentAccuracy() const -> double;
	auto CurrentSd() const -> double;
	auto KeepsComboTier(int tier) const -> bool;
	auto SecondChanceEdgeMs() const -> double;
	auto UsesWife3Hold(const ColNote& note) const -> bool;
	auto UsesTimedRelease(const ColNote& note) const -> bool;
	auto ActiveHoldUsesWife3(const ColumnState& cs) const -> bool;
	void IncrementCombo();
	void BreakCombo();
	auto MakeEvent(int32_t col,
				   int tier,
				   double offset_ms,
				   bool is_release,
				   bool is_miss,
				   bool is_overhold,
				   bool is_hold_drop,
				   bool is_mine_hit,
				   bool is_hold_break = false,
				   bool is_head_visual_only = false) const -> JudgementEvent;
	auto NextColumnDue(int32_t col, double limit_sec) -> ColumnDue;
	void FireColumnDue(int32_t col,
					   const ColumnDue& due,
					   double limit_sec,
					   std::vector<JudgementEvent>& out);
	void ResolveHoldRelease(int32_t col,
							double rel_ms,
							bool expired,
							bool overheld,
							std::vector<JudgementEvent>& out);
	void ResolveWifeLnRelease(int32_t col,
							  double rel_ms,
							  bool overheld,
							  std::vector<JudgementEvent>& out);
	void ScoreWifeLnRelease(int32_t col,
							int tier,
							double points,
							double offset_ms,
							ReleaseEnd end,
							std::vector<JudgementEvent>& out);
	void ResolveRollTail(int32_t col, std::vector<JudgementEvent>& out);
	void KillActiveHold(int32_t col, std::vector<JudgementEvent>& out);
	auto FindHitCandidate(ColumnState& cs, double time_sec) -> int64_t;

	RulesetMetadata metadata_;
	TimingConfig cfg_;
	double rate_ = 1.0;
	double roll_window_sec_ = 0.0;
	double hold_grace_sec_ = 0.0;
	double release_window_sec_ = 0.0;
	double last_advance_sec_ = 0.0;
	std::vector<ColumnState> columns_;
	std::array<int32_t, 6> counts_{};
	std::array<int32_t, 6> release_counts_{};
	double points_scored_ = 0.0;
	double max_points_ = 0.0;
	int32_t hold_drops_ = 0;
	int32_t overholds_ = 0;
	int32_t mines_hit_ = 0;
	int32_t combo_ = 0;
	int32_t max_combo_ = 0;
	int32_t combo_breaks_ = 0;
	int64_t stat_count_ = 0;
	double stat_mean_ = 0.0;
	double stat_m2_ = 0.0;
};

auto
EvaluateReplay(const std::vector<ChartNote>& notes,
			   const std::vector<InputSample>& inputs,
			   double music_rate,
			   double chart_od,
			   const RulesetSpec& spec) -> EvaluationResult;

auto
EvaluateTapOffsetsFallback(const std::vector<double>& tap_offsets_sec,
						   int32_t holds_let_go,
						   int32_t holds_held,
						   int32_t mines_hit,
						   double music_rate,
						   double chart_od,
						   const RulesetSpec& spec) -> EvaluationResult;

} // namespace RulesetEngine
