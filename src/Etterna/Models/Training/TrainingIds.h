#ifndef TRAINING_IDS_H
#define TRAINING_IDS_H

#include "TrainingTypes.h"

#include <string_view>

/* Stable lowercase text ids of the enumerations in TrainingTypes.h that the
 * scripting layer reads. An id is a contract with its readers: it never
 * changes once published, and a reader translates it into text for the
 * player. A value outside the enumeration has the id "unknown".
 *
 * Like TrainingTypes.h, this unit needs nothing beyond the C++ standard
 * library, so the standalone tests compile it without the engine. */
namespace Training {

constexpr std::string_view unknownId = "unknown";

constexpr auto
passCheckId(PassCheck value) -> std::string_view
{
	switch (value) {
		case PassCheck::CleanPass:
			return "clean_pass";
		case PassCheck::NonFiniteMetrics:
			return "non_finite_metrics";
		case PassCheck::FailedGrade:
			return "failed_grade";
		case PassCheck::InvalidatedScore:
			return "invalidated_score";
		case PassCheck::IncompletePlay:
			return "incomplete_play";
		case PassCheck::TensionFlagged:
			return "tension_flagged";
		case PassCheck::BelowWifeFloor:
			return "below_wife_floor";
		case PassCheck::SpreadGapExceeded:
			return "spread_gap_exceeded";
		case PassCheck::CbShareExceeded:
			return "cb_share_exceeded";
		case PassCheck::OrderSwapsDetected:
			return "order_swaps_detected";
	}
	return unknownId;
}

constexpr auto
epochCauseId(EpochCause value) -> std::string_view
{
	switch (value) {
		case EpochCause::FastTrack:
			return "fast_track";
		case EpochCause::TwoPassDays:
			return "two_pass_days";
		case EpochCause::OtherHandAdvanced:
			return "other_hand_advanced";
		case EpochCause::OverallWifeLow:
			return "overall_wife_low";
		case EpochCause::Half1WifeLow:
			return "half1_wife_low";
		case EpochCause::Half2WifeLow:
			return "half2_wife_low";
		case EpochCause::OrderSwaps:
			return "order_swaps";
		case EpochCause::CbShareHigh:
			return "cb_share_high";
		case EpochCause::SoftFailStreak:
			return "soft_fail_streak";
		case EpochCause::OtherHandDemoted:
			return "other_hand_demoted";
	}
	return unknownId;
}

constexpr auto
verdictKindId(VerdictKind value) -> std::string_view
{
	switch (value) {
		case VerdictKind::None:
			return "none";
		case VerdictKind::NonFiniteIgnored:
			return "non_finite_ignored";
		case VerdictKind::OffWorkingBpm:
			return "off_working_bpm";
		case VerdictKind::IncompleteIgnored:
			return "incomplete_ignored";
		case VerdictKind::Demoted:
			return "demoted";
		case VerdictKind::SoftFailWarning:
			return "soft_fail_warning";
		case VerdictKind::NotPassed:
			return "not_passed";
		case VerdictKind::CleanPassProgress:
			return "clean_pass_progress";
		case VerdictKind::CleanPassAtMaxBpm:
			return "clean_pass_at_max_bpm";
		case VerdictKind::Advanced:
			return "advanced";
		case VerdictKind::CappedByOtherHand:
			return "capped_by_other_hand";
		case VerdictKind::ClosedForDay:
			return "closed_for_day";
	}
	return unknownId;
}

constexpr auto
nextGateId(NextGateKind value) -> std::string_view
{
	switch (value) {
		case NextGateKind::PassDays:
			return "pass_days";
		case NextGateKind::LockedByOtherHand:
			return "locked_by_other_hand";
		case NextGateKind::Mastered:
			return "mastered";
	}
	return unknownId;
}

constexpr auto
gatingId(GatingKind value) -> std::string_view
{
	switch (value) {
		case GatingKind::LeftCapped:
			return "left_capped";
		case GatingKind::RightCapped:
			return "right_capped";
		case GatingKind::LeftPacing:
			return "left_pacing";
		case GatingKind::RightPacing:
			return "right_pacing";
		case GatingKind::BothMastered:
			return "both_mastered";
		case GatingKind::Balanced:
			return "balanced";
	}
	return unknownId;
}

} // namespace Training

#endif
