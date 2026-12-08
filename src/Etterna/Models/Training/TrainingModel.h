#ifndef TRAINING_MODEL_H
#define TRAINING_MODEL_H

#include "CenterKeyHand.h"
#include "TrainingTypes.h"

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

/* The rules that turn a player's attempts on the benchmark charts into each
 * hand's working tempo per pillar, the four-key tap rating, the seven-key
 * tap rating, and the separate long note rating per key mode.
 *
 * A hand moves up one step after clean passes on passDaysToAdvance distinct
 * play days at its working tempo, or one very clean play. It moves down on a
 * hard failure or on softFailStreakLimit tension or spread-gap failures in a
 * row. A hard failure moves it down demoteStepsHard steps, and
 * demoteStepsVeryRough steps when the overall score is below
 * demoteVeryRoughWifeMax; a soft-fail streak moves it down
 * demoteStepsSoftStreak step. No move down goes below the lowest tempo. One
 * hand never works more than one step above the other: a move down pulls the
 * other hand down to within one step of the hand that moved.
 *
 * A counted play is an attempt the rules do not ignore: finite metrics, played
 * at the hand's working tempo, completion at or above minCompletionRatio. A
 * miss is a counted play that moves the hand down by its own failure or is a
 * tension or spread-gap failure. Per pillar and hand, only the first miss of a
 * play day counts: it acts as above and closes the hand for the rest of that
 * play day, and every later attempt of the hand that play day changes nothing.
 * A pass or a play that is only not a pass does not close the hand, and a
 * move down caused by the other hand neither closes nor reopens a hand.
 *
 * Every threshold is a named constant below, and the tempo-to-rating mapping
 * and the rank table are data, so tuning them is an edit of one table. The
 * accuracy thresholds come in two sets, and an attempt is held to the set of
 * the ruleset family it was scored with (passThresholdsFor()).
 *
 * This unit includes only the C++ standard library and, through
 * TrainingTypes.h, the ruleset header, which needs nothing beyond the standard
 * library. The evaluation is a pure function of its input: no global state, no
 * locale, no clock. */
namespace Training {

/** A play counts toward the ratchet only when at least this fraction of the
 * chart was played. */
constexpr double minCompletionRatio = 0.75;
// The accuracy numbers of the rules come in two sets, one per way a play is
// scored (ScoreAttempt::scoring); see PassThresholds below. The five constants
// from cleanPassWifeMin to demoteVeryRoughWifeMax are the set of plays scored
// on their presses alone, the tap set.

/** A clean pass needs the overall score and both halves at or above this. */
constexpr double cleanPassWifeMin = 97.0;
/** One play with the overall score and both halves at or above this advances
 * the hand at once. */
constexpr double fastTrackWifeMin = 98.5;
/** A finger spread gap above this fails a play only when one of the two
 * fingers also exceeds cleanSpreadSdCeilingMs. */
constexpr double maxCleanSpreadGapMs = 3.0;
constexpr double cleanSpreadSdCeilingMs = 16.0;
/** A clean pass has a combo-break share below this percent. */
constexpr double maxCleanCbShare = 1.5;
/** A play below the first, or either half below the second, demotes. */
constexpr double demoteOverallWifeMin = 95.5;
constexpr double demoteHalfWifeMin = 95.0;
/** At least this many order swaps demote. */
constexpr int demoteOrderSwapsMin = 2;
/** A combo-break share above this percent demotes. */
constexpr double demoteMaxCbShare = 3.0;
constexpr int passDaysToAdvance = 2;
/** This many tension or spread-gap failures in a row demote. */
constexpr int softFailStreakLimit = 2;
/** Per pillar and hand, this many misses count in one play day: the first
 * closes the hand for the rest of that day. The rules are written for one; the
 * constant names the rule for readers of the rules table. */
constexpr int countedMissesPerDay = 1;
/** A hard failure moves the hand down this many tempo steps. */
constexpr int demoteStepsHard = 2;
/** A hard failure with an overall score below demoteVeryRoughWifeMax moves the
 * hand down this many tempo steps. */
constexpr int demoteStepsVeryRough = 3;
/** A soft-fail streak moves the hand down this many tempo steps. */
constexpr int demoteStepsSoftStreak = 1;
/** An overall score below this percent is very rough. */
constexpr double demoteVeryRoughWifeMax = 90.0;

// A rougher failure never moves a hand down less than a milder one, and a very
// rough play is always a hard failure.
static_assert(demoteStepsSoftStreak >= 1 &&
				demoteStepsHard >= demoteStepsSoftStreak &&
				demoteStepsVeryRough >= demoteStepsHard,
			  "move-down sizes must be at least one step and not shrink with "
			  "the severity of the failure");
static_assert(demoteVeryRoughWifeMax <= demoteOverallWifeMin,
			  "a very rough overall score must also fail hard");
static_assert(countedMissesPerDay == 1,
			  "the replay closes a hand on its first miss of a play day");

/** The set of accuracy numbers of plays scored with timed releases, which the
 * rules use for an attempt whose scoring family is Wife3Ln. A release is a
 * judgment of its own, read from the curve at one and a half times its offset,
 * so the same play scores lower than on presses alone. The clean pass and the
 * overall demotion numbers are a softer start, provisional until play data
 * calibrates them; the fast track, the half demotion and the very rough number
 * keep the tap set's offsets from them: 1.5 above the clean pass, and 0.5 and
 * 5.5 below the overall demotion. */
constexpr double timedReleaseCleanPassWifeMin = 95.0;
constexpr double timedReleaseFastTrackWifeMin = 96.5;
constexpr double timedReleaseDemoteOverallWifeMin = 92.0;
constexpr double timedReleaseDemoteHalfWifeMin = 91.5;
constexpr double timedReleaseVeryRoughWifeMax = 86.5;

static_assert(timedReleaseVeryRoughWifeMax <= timedReleaseDemoteOverallWifeMin,
			  "a very rough overall score must also fail hard");

/** The five accuracy numbers that pass and demote a play, in percent. Overall
 * and both halves at or above cleanPass make a clean pass, and at or above
 * fastTrack advance the hand on one play. An overall score below demoteOverall,
 * or a half below demoteHalf, demotes the hand, and an overall score below
 * veryRough demotes it by the larger step. */
struct PassThresholds
{
	double cleanPass = 0.0;
	double fastTrack = 0.0;
	double demoteOverall = 0.0;
	double demoteHalf = 0.0;
	double veryRough = 0.0;
};

/** The set of plays scored on their presses alone, the constants above. */
constexpr PassThresholds tapPassThresholds = {
	cleanPassWifeMin,  fastTrackWifeMin,	   demoteOverallWifeMin,
	demoteHalfWifeMin, demoteVeryRoughWifeMax,
};

/** The set of plays scored with timed releases, the constants above. */
constexpr PassThresholds timedReleasePassThresholds = {
	timedReleaseCleanPassWifeMin,	  timedReleaseFastTrackWifeMin,
	timedReleaseDemoteOverallWifeMin, timedReleaseDemoteHalfWifeMin,
	timedReleaseVeryRoughWifeMax,
};

/** The set the rules apply to an attempt scored with this ruleset family:
 * timed releases for Wife3Ln, the tap set for every other family. Returned by
 * value so every unit reads the same numbers. */
constexpr auto
passThresholdsFor(RulesetEngine::Family scoring) -> PassThresholds
{
	return scoring == RulesetEngine::Family::Wife3Ln
			 ? timedReleasePassThresholds
			 : tapPassThresholds;
}

/** One point of the tempo-to-rating mapping. Between two points the rating is
 * linear in the tempo; outside the first and last point it is flat. Points are
 * in ascending tempo order. */
struct RatingAnchor
{
	int bpm = 0;
	double rating = 0.0;
};

constexpr std::array<RatingAnchor, 2> ratingAnchors = { {
  { minBpm, 100.0 },
  { maxBpm, 1200.0 },
} };

/** A rank starts at minRating and lasts until the next rank's minRating. Ranks
 * are in strictly ascending order and the first is the floor. The name is a
 * stable lowercase id that a screen translates; it is not display text. */
struct RankTier
{
	std::string_view name;
	double minRating = 0.0;
};

constexpr std::array<RankTier, 10> rankTiers = { {
  { "iron", 100.0 },
  { "bronze", 200.0 },
  { "silver", 300.0 },
  { "gold", 450.0 },
  { "platinum", 600.0 },
  { "diamond", 750.0 },
  { "jade", 900.0 },
  { "master", 1025.0 },
  { "grandmaster", 1125.0 },
  { "celestial", 1200.0 },
} };

// The mapping and the rank code index these tables without further checks, so
// an edit that breaks their shape fails the build instead of a rating.
constexpr auto
ratingAnchorsRise() -> bool
{
	if (ratingAnchors.size() < 2) {
		return false;
	}
	for (std::size_t i = 1; i < ratingAnchors.size(); ++i) {
		if (ratingAnchors[i].bpm <= ratingAnchors[i - 1].bpm) {
			return false;
		}
	}
	return true;
}

constexpr auto
rankTiersAscend() -> bool
{
	for (std::size_t i = 1; i < rankTiers.size(); ++i) {
		if (!(rankTiers[i].minRating > rankTiers[i - 1].minRating)) {
			return false;
		}
	}
	return true;
}

static_assert(ratingAnchorsRise(),
			  "ratingAnchors needs at least two anchors with strictly rising "
			  "tempos");
static_assert(rankTiersAscend(), "rankTiers must ascend strictly");
static_assert(rankTiers.front().minRating == ratingAnchors.front().rating,
			  "the first rank must start at the rating floor");

/** Where a rating sits among the ranks. */
struct RankPosition
{
	int index = 0;
	/** Equal to index at the top rank. */
	int nextIndex = 0;
	double nextRating = 0.0;
	/** Fraction of the way from this rank to the next, 0 to 1; 1 at the top. */
	double progress = 0.0;
};

/** Maps a tempo onto the rating scale through ratingAnchors, clamping to the
 * first and last anchor. NaN stays NaN. */
auto
bpmToRating(double bpm) -> double;

/** The rank a rating falls in; a rating below the first rank is in the first.
 * A NaN rating is in the first rank with a NaN progress. */
auto
rankForRating(double rating) -> RankPosition;

/** The overall rating over the pillar summaries: the harmonic mean of their
 * working tempos, and of their peak tempos, mapped through bpmToRating(). An
 * empty list gives the floor rating at the lowest tempo. */
auto
computeRatingSummary(const std::vector<PillarSummary>& pillars)
  -> RatingSummary;

/** Orders attempts by dateTime, then scoreKey, then hand, all as byte-wise
 * text. Attempts equal on all three keep their input order. */
void
sortAttemptsChronologically(std::vector<ScoreAttempt>& attempts);

/** The view of s without the white space at either end. White space is the
 * Unicode White_Space property in UTF-8, spelled out byte by byte so the
 * result does not depend on the locale. The result points into s's storage,
 * so it is valid only as long as the argument's. The day of
 * ScoreAttempt::dateTime is read from text trimmed this way. */
auto
trimSpace(std::string_view s) -> std::string_view;

/** The hour of the day at which a play day starts unless a profile says
 * otherwise. */
constexpr int defaultDayStartHour = 4;

/** A day-start hour brought into 0..23. */
constexpr auto
clampDayStartHour(int hour) -> int
{
	return hour < 0 ? 0 : hour > 23 ? 23 : hour;
}

/** The play day a date-time text belongs to, as "YYYY-MM-DD", when a day
 * starts at dayStartHour o'clock instead of midnight. dayStartHour is clamped
 * to 0..23; at 0 the play day is the calendar day.
 *
 * The text is trimmed as trimSpace() trims it. A text of the shape
 * "YYYY-MM-DD HH..." with a real calendar date and an hour below dayStartHour
 * belongs to the previous calendar date (month ends, leap years and year ends
 * follow the proleptic Gregorian calendar; the first instant of year 0000 has
 * no earlier date and stays on its own). Any other text, including a date with
 * no time part, belongs to the day of its first ten bytes, or to its whole
 * trimmed text when that is shorter. The date-time is local wall-clock text,
 * so no time zone or clock is consulted. */
auto
playDayOf(std::string_view dateTime, int dayStartHour) -> std::string;

struct EvaluationResult
{
	/** One summary per id in pillarIds, in that order. */
	std::vector<PillarSummary> pillars;
	/** The overall rating over every pillar summary, a pillar without attempts
	 * included at the lowest tempo. */
	RatingSummary rating;
	/** Per pillar id, the attempts of that pillar in evaluation order with
	 * qualifiesPass, triggersDemote and verdict filled in. Every id in
	 * pillarIds is present, possibly with an empty list. Attempts of other
	 * pillars are not here: they are in attemptsByLayout or
	 * attemptsByUnrated, or dropped. */
	std::map<std::string, std::vector<ScoreAttempt>> attemptsByPillar;
	/** One summary per entry of layoutPillarDefs, in that order, always all of
	 * them: an entry without attempts stands at the lowest tempo. Each is the
	 * seven-key attempts of one pillar and center-key hand evaluated as one
	 * left/right pair, with its centerKeyHand set. These entries are kept
	 * apart from pillars and never count toward the four-key rating; the
	 * seven-key rating, layoutRatingSummary(), is computed from them. */
	std::vector<PillarSummary> layoutPillars;
	/** Per entry id (layoutPillarId), the attempts of that entry in evaluation
	 * order with qualifiesPass, triggersDemote and verdict filled in. Every
	 * entry of layoutPillarDefs is present, possibly with an empty list. */
	std::map<std::string, std::vector<ScoreAttempt>> attemptsByLayout;
	/** One summary per entry of unratedPillarDefs, in that order, always all of
	 * them: an entry without attempts stands at the lowest tempo. Each is the
	 * attempts of one long note pillar and center-key hand evaluated as one
	 * left/right pair by the rules of a pillar, with the numbers of each
	 * attempt's scoring family, and its centerKeyHand set. Each keeps its own
	 * workingRating, peakRating and rankIndex on the same tempo line, while
	 * never counting toward result.rating or layoutRatingSummary(); their
	 * separate summary is longNoteRatingSummary(). */
	std::vector<PillarSummary> unratedPillars;
	/** Per entry id (layoutPillarId), the attempts of that entry in evaluation
	 * order with qualifiesPass, triggersDemote and verdict filled in. Every
	 * entry of unratedPillarDefs is present, possibly with an empty list. An
	 * attempt that matches no pillar, no layout entry and no unrated entry is
	 * dropped. */
	std::map<std::string, std::vector<ScoreAttempt>> attemptsByUnrated;
};

/** Replays the attempts of each pillar in time order through the rules.
 * The result depends only on the attempts, never on their order in the input
 * beyond the tie rule of sortAttemptsChronologically(). The list is taken by
 * value so a caller that no longer needs it can move it in.
 *
 * A pass counts for the play day playDayOf(dateTime, dayStartHour) of its
 * attempt, and so does a miss that closes the hand; 0 counts calendar days.
 * An attempt whose play day is empty (a date-time of white space only) neither
 * closes a hand nor is closed. Attempts are ordered by their own dateTime
 * text, not by play day.
 *
 * An attempt of a pillar in pillarIds counts in that pillar. Any other
 * attempt counts in the layout entry whose pillar id and center-key hand equal
 * its pillarId and centerKeyHand, else in the unrated entry that matches the
 * same way, and is dropped when none does. Each layout entry and each unrated
 * entry is replayed through the same rules as a pillar, so its two hands keep
 * their tempos within one step of each other and the play-day rule applies per
 * entry and hand. The four-key pillars, their attempts and the overall rating
 * do not depend on seven-key or unrated attempts. The result never depends on
 * the player's center key setting: every entry is always evaluated. */
auto
evaluateAll(std::vector<ScoreAttempt> attempts, int dayStartHour = 0)
  -> EvaluationResult;

/** The seven-key rating of a result: computeRatingSummary() over the entries
 * of result.layoutPillars that are played under the given center-key hand:
 * the entries of that hand and the entries that name no hand. It reads each
 * entry's unlockedWorkingBpm and peakVerifiedBpm, so it uses the same tempo
 * line as the four-key rating and a result without seven-key attempts gives
 * the floor rating. A hand other than "left" or "right" reads as
 * defaultCenterKeyHand. Switching the hand can change the number, because the
 * two layouts of a one-hand pillar keep their own tempos. The function never
 * reads or changes result.rating, which stays the four-key rating alone. */
auto
layoutRatingSummary(const EvaluationResult& result,
					std::string_view centerKeyHand) -> RatingSummary;

/** The long note rating of a result for one key mode: computeRatingSummary()
 * over the entries of result.unratedPillars whose keyMode matches and that are
 * played under centerKeyHand (entries with an empty centerKeyHand or matching
 * validCenterKeyHand(centerKeyHand)): 28 entries in four keys, 41 in-use
 * entries in seven keys. Kept separate from result.rating and
 * layoutRatingSummary(). An unknown key mode gives the floor rating. */
auto
longNoteRatingSummary(const EvaluationResult& result,
					  std::string_view keyMode,
					  std::string_view centerKeyHand = defaultCenterKeyHand)
  -> RatingSummary;

} // namespace Training

#endif
