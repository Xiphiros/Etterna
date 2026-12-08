#ifndef TRAINING_TYPES_H
#define TRAINING_TYPES_H

#include "Etterna/RulesetEngine/RulesetEngine.h"
#include "TrainingScoring.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

/* Plain data shared by the training units: what one play of a benchmark chart
 * measured, the tempo state each hand holds per pillar, and the summaries
 * built from them.
 *
 * Text a player reads is never stored here. A reason is an enum plus the
 * numbers it quotes, so the screen code chooses the wording and the language.
 *
 * This unit includes only the C++ standard library and the ruleset header,
 * which needs nothing beyond the standard library; it supplies the type that
 * names how an attempt was scored. */
namespace Training {

/** The tempo ladder of counted progress, in beats per minute. A hand's
 * working tempo is always on this ladder, from minBpm to maxBpm; benchmark
 * charts also exist below it, from lowestChartBpm. */
constexpr int minBpm = 60;
constexpr int maxBpm = 300;
constexpr int bpmStep = 5;

/** The lowest tempo a benchmark chart exists at. Charts are written from here
 * up so that a hand can practise below the ladder, while counted progress
 * starts at minBpm: a play below minBpm is never at a hand's working tempo, so
 * the rules leave it out. Every step from this tempo to minBpm is a whole
 * number of bpmStep, which keeps the charts on the same grid as the ladder. */
constexpr int lowestChartBpm = 40;
static_assert(lowestChartBpm <= minBpm,
			  "charts must exist at every tempo of the ladder");
static_assert((minBpm - lowestChartBpm) % bpmStep == 0,
			  "the chart tempos below the ladder must sit on its grid");

/** Hand names as they appear in attempts and progress. An attempt whose hand
 * is not handRight is evaluated as the left hand. */
constexpr std::string_view handLeft = "left";
constexpr std::string_view handRight = "right";
constexpr std::string_view handBoth = "both";

/** Pillar ids in display order, the order of the benchmark catalog's families.
 * These are the rated four-key pillars; an attempt of any other pillar counts
 * in a layout entry (layoutPillarDefs) or an unrated entry (unratedPillarDefs),
 * or is ignored. The rules treat every pillar alike; a pillar played with one
 * hand per chart and one played with both hands on one chart differ only in how
 * many attempts a play yields. */
constexpr std::string_view pillarTrill = "trill";
constexpr std::string_view pillarTriples = "triples";
constexpr std::string_view pillarDouble = "double";
constexpr std::string_view pillarParadiddle = "paradiddle";
constexpr std::string_view pillarBracket = "bracket";
constexpr std::string_view pillarHandoff = "handoff";
constexpr std::string_view pillarAnchor = "anchor";
constexpr std::string_view pillarJumptrill = "jumptrill";
constexpr std::string_view pillarTwoHandTrill = "twohandtrill";
constexpr std::string_view pillarChordRoll = "chordroll";
constexpr std::string_view pillarChordJack = "chordjack";
constexpr std::array<std::string_view, 11> pillarIds = {
	pillarTrill,		pillarTriples,	 pillarDouble,	  pillarParadiddle,
	pillarBracket,		pillarHandoff,	 pillarAnchor,	  pillarJumptrill,
	pillarTwoHandTrill, pillarChordRoll, pillarChordJack,
};

/** The seven-key pillars. They are not in pillarIds: their attempts count in
 * the layout entries below, which stay out of the overall rating. */
constexpr std::string_view pillarBracket7k = "bracket7k";
constexpr std::string_view pillarTwoHandBracket7k = "twohandbracket7k";
constexpr std::string_view pillarTrill7k = "trill7k";
constexpr std::string_view pillarTwoHandTrill7k = "twohandtrill7k";
constexpr std::string_view pillarSplitJumptrill7k = "splitjumptrill7k";
constexpr std::string_view pillarRotatingAnchor7k = "rotatinganchor7k";
constexpr std::string_view pillarThumbAnchor7k = "thumbanchor7k";
constexpr std::string_view pillarBracketOther7k = "bracketother7k";
constexpr std::string_view pillarJackStays7k = "jackstays7k";
constexpr std::string_view pillarJackPairs7k = "jackpairs7k";
constexpr std::string_view pillarChordLadder7k = "chordladder7k";
constexpr std::string_view pillarThreeKeySlide7k = "threekeyslide7k";
constexpr std::string_view pillarThumbBlocks7k = "thumbblocks7k";
constexpr std::string_view pillarPairsAlone7k = "pairsalone7k";
constexpr std::string_view pillarRoll7k = "roll7k";
constexpr std::string_view pillarRollEveryOther7k = "rolleveryother7k";
constexpr std::string_view pillarFullStair7k = "fullstair7k";
constexpr std::string_view pillarChordRoll7k = "chordroll7k";
constexpr std::string_view pillarJumpHands7k = "jumphands7k";
constexpr std::string_view pillarJumpOuter7k = "jumpouter7k";
constexpr std::string_view pillarJumpStream7k = "jumpstream7k";

/** One progress entry for seven-key attempts: the attempts of one pillar played
 * under one note layout, evaluated as one left/right pair. centerKeyHand is
 * the chart family's value, the player's center key setting under which that
 * family is the one played, or empty for a pillar that does not depend on it.
 * A one-hand pillar has one entry per setting value, so each layout of a hand
 * keeps its own tempo; a left and a right family played under the same value
 * are the pair kept within one step of each other. A pillar played with both
 * hands has one entry per setting value when its charts name the owner of the
 * center key, and one entry with an empty centerKeyHand when they name none. */
struct LayoutPillarDef
{
	std::string_view keyMode;
	std::string_view pillarId;
	std::string_view centerKeyHand;
};

/** The layout entries, in the order of EvaluationResult::layoutPillars: the
 * seven-key pillars in the order of the catalog's families, each with its
 * owner of the center key left before right. */
constexpr std::array<LayoutPillarDef, 31> layoutPillarDefs = { {
  { "7k", pillarBracket7k, "left" },
  { "7k", pillarBracket7k, "right" },
  { "7k", pillarTwoHandBracket7k, "" },
  { "7k", pillarTrill7k, "left" },
  { "7k", pillarTrill7k, "right" },
  { "7k", pillarTwoHandTrill7k, "left" },
  { "7k", pillarTwoHandTrill7k, "right" },
  { "7k", pillarSplitJumptrill7k, "left" },
  { "7k", pillarSplitJumptrill7k, "right" },
  { "7k", pillarRotatingAnchor7k, "left" },
  { "7k", pillarRotatingAnchor7k, "right" },
  { "7k", pillarThumbAnchor7k, "" },
  { "7k", pillarBracketOther7k, "left" },
  { "7k", pillarBracketOther7k, "right" },
  { "7k", pillarJackStays7k, "left" },
  { "7k", pillarJackStays7k, "right" },
  { "7k", pillarJackPairs7k, "left" },
  { "7k", pillarJackPairs7k, "right" },
  { "7k", pillarChordLadder7k, "" },
  { "7k", pillarThreeKeySlide7k, "" },
  { "7k", pillarThumbBlocks7k, "" },
  { "7k", pillarPairsAlone7k, "left" },
  { "7k", pillarPairsAlone7k, "right" },
  { "7k", pillarRoll7k, "" },
  { "7k", pillarRollEveryOther7k, "" },
  { "7k", pillarFullStair7k, "" },
  { "7k", pillarChordRoll7k, "" },
  { "7k", pillarJumpHands7k, "left" },
  { "7k", pillarJumpHands7k, "right" },
  { "7k", pillarJumpOuter7k, "" },
  { "7k", pillarJumpStream7k, "" },
} };

/** The id of a layout entry or an unrated entry: the pillar id alone when
 * centerKeyHand is empty, otherwise the pillar id, "-center-" and the
 * center-key hand. A pillar id never holds a hyphen, so an id with a center-key
 * hand never equals a pillar id. No layout entry id is in pillarIds, and the id
 * of an unrated entry without a center-key hand is a pillar id of its own, none
 * of which is in pillarIds. */
inline auto
layoutPillarId(std::string_view pillarId, std::string_view centerKeyHand)
  -> std::string
{
	std::string id(pillarId);
	if (!centerKeyHand.empty()) {
		id += "-center-";
		id += centerKeyHand;
	}
	return id;
}

/** The pillars of the long note benchmark charts (unratedPillarDefs). They
 * stay out of the tap ratings and feed longNoteRatingSummary() instead. The
 * seven-key ids end in the key mode's name. */
constexpr std::string_view pillarRelease = "release";
constexpr std::string_view pillarLongChord = "longchord";
constexpr std::string_view pillarStaggeredRelease = "staggeredrelease";
constexpr std::string_view pillarStaggeredPress = "staggeredpress";
constexpr std::string_view pillarStaggeredEnds = "staggeredends";
constexpr std::string_view pillarRelease7k = "release7k";
constexpr std::string_view pillarLongChord7k = "longchord7k";
constexpr std::string_view pillarStaggeredRelease7k = "staggeredrelease7k";
constexpr std::string_view pillarStaggeredPress7k = "staggeredpress7k";
constexpr std::string_view pillarStaggeredEnds7k = "staggeredends7k";

/** Four-key long note pillars of hold shapes. */
constexpr std::string_view pillarHoldAndTap = "holdandtap";
constexpr std::string_view pillarChordOneStays = "chordonestays";
constexpr std::string_view pillarHoldInsideHold = "holdinsidehold";
constexpr std::string_view pillarOuterKeysHeld = "outerkeysheld";
constexpr std::string_view pillarOneHandHolds = "onehandholds";
constexpr std::string_view pillarHoldAgain = "holdagain";
constexpr std::string_view pillarTapIntoHold = "tapintohold";
constexpr std::string_view pillarTapAfterHold = "tapafterhold";
constexpr std::string_view pillarHoldHandoff = "holdhandoff";
constexpr std::string_view pillarTapOnRelease = "taponrelease";
constexpr std::string_view pillarOverlap = "overlap";
constexpr std::string_view pillarLineAcross = "lineacross";

/** Four-key long note pillars that invert the pattern of a tap pillar. */
constexpr std::string_view pillarInverseTrill = "invtrill";
constexpr std::string_view pillarInverseTwoHandTrill = "invtwohandtrill";
constexpr std::string_view pillarInverseTriples = "invtriples";
constexpr std::string_view pillarInverseDouble = "invdouble";
constexpr std::string_view pillarInverseParadiddle = "invparadiddle";
constexpr std::string_view pillarInverseAnchor = "invanchor";
constexpr std::string_view pillarInverseBracket = "invbracket";
constexpr std::string_view pillarInverseJumptrill = "invjumptrill";
constexpr std::string_view pillarInverseChordRoll = "invchordroll";
constexpr std::string_view pillarInverseChordJack = "invchordjack";
constexpr std::string_view pillarInverseHandoff = "invhandoff";

/** Seven-key long note pillars of hold shapes. */
constexpr std::string_view pillarHoldAndTap7k = "holdandtap7k";
constexpr std::string_view pillarChordOneStays7k = "chordonestays7k";
constexpr std::string_view pillarHoldOneTrillTwo7k = "holdonetrilltwo7k";
constexpr std::string_view pillarHoldTwoTapOne7k = "holdtwotapone7k";
constexpr std::string_view pillarHoldInsideHold7k = "holdinsidehold7k";
constexpr std::string_view pillarOuterKeysHeld7k = "outerkeysheld7k";
constexpr std::string_view pillarOneHandHolds7k = "onehandholds7k";
constexpr std::string_view pillarHoldAgain7k = "holdagain7k";
constexpr std::string_view pillarTapIntoHold7k = "tapintohold7k";
constexpr std::string_view pillarTapAfterHold7k = "tapafterhold7k";
constexpr std::string_view pillarHoldHandoff7k = "holdhandoff7k";
constexpr std::string_view pillarTapOnRelease7k = "taponrelease7k";
constexpr std::string_view pillarOverlap7k = "overlap7k";
constexpr std::string_view pillarOverlapRoll7k = "overlaproll7k";
constexpr std::string_view pillarLineAcross7k = "lineacross7k";

/** Seven-key long note pillars that invert the pattern of a tap pillar. */
constexpr std::string_view pillarInverseTrill7k = "invtrill7k";
constexpr std::string_view pillarInverseTwoHandTrill7k = "invtwohandtrill7k";
constexpr std::string_view pillarInverseSplitJumptrill7k =
  "invsplitjumptrill7k";
constexpr std::string_view pillarInverseRotatingAnchor7k =
  "invrotatinganchor7k";
constexpr std::string_view pillarInverseThumbAnchor7k = "invthumbanchor7k";
constexpr std::string_view pillarInverseBracket7k = "invbracket7k";
constexpr std::string_view pillarInverseTwoHandBracket7k =
  "invtwohandbracket7k";
constexpr std::string_view pillarInverseBracketOther7k = "invbracketother7k";
constexpr std::string_view pillarInverseJackStays7k = "invjackstays7k";
constexpr std::string_view pillarInverseJackPairs7k = "invjackpairs7k";
constexpr std::string_view pillarInverseChordLadder7k = "invchordladder7k";
constexpr std::string_view pillarInverseThreeKeySlide7k = "invthreekeyslide7k";
constexpr std::string_view pillarInverseThumbBlocks7k = "invthumbblocks7k";
constexpr std::string_view pillarInversePairsAlone7k = "invpairsalone7k";
constexpr std::string_view pillarInverseRoll7k = "invroll7k";
constexpr std::string_view pillarInverseRollEveryOther7k =
  "invrolleveryother7k";
constexpr std::string_view pillarInverseFullStair7k = "invfullstair7k";
constexpr std::string_view pillarInverseChordRoll7k = "invchordroll7k";
constexpr std::string_view pillarInverseJumpHands7k = "invjumphands7k";
constexpr std::string_view pillarInverseJumpOuter7k = "invjumpouter7k";
constexpr std::string_view pillarInverseJumpStream7k = "invjumpstream7k";

/** One long note progress entry (kept separate from tap ratings): the
 * attempts of one long note pillar, evaluated as one left/right pair under
 * the rules a tap pillar follows, with the numbers of the attempts' own
 * scoring family (passThresholdsFor()). The fields mean what they mean in
 * LayoutPillarDef. A four-key pillar has one entry and an empty centerKeyHand.
 * A seven-key pillar has one entry per owner of the center key, as a layout
 * entry has, when its charts name the owner, whether they are one-hand charts
 * or charts of both hands, and one entry with an empty centerKeyHand when they
 * name none. */
using UnratedPillarDef = LayoutPillarDef;

/** The unrated entries, in the order of EvaluationResult::unratedPillars:
 * release to staggeredends of four keys, the same five of seven keys, then
 * the other long note pillars, four keys before seven, each with its owner of
 * the center key left before right. */
constexpr std::array<UnratedPillarDef, 98> unratedPillarDefs = { {
  { "4k", pillarRelease, "" },
  { "4k", pillarLongChord, "" },
  { "4k", pillarStaggeredRelease, "" },
  { "4k", pillarStaggeredPress, "" },
  { "4k", pillarStaggeredEnds, "" },
  { "7k", pillarRelease7k, "left" },
  { "7k", pillarRelease7k, "right" },
  { "7k", pillarLongChord7k, "left" },
  { "7k", pillarLongChord7k, "right" },
  { "7k", pillarStaggeredRelease7k, "left" },
  { "7k", pillarStaggeredRelease7k, "right" },
  { "7k", pillarStaggeredPress7k, "left" },
  { "7k", pillarStaggeredPress7k, "right" },
  { "7k", pillarStaggeredEnds7k, "left" },
  { "7k", pillarStaggeredEnds7k, "right" },
  { "4k", pillarHoldAndTap, "" },
  { "4k", pillarChordOneStays, "" },
  { "4k", pillarHoldInsideHold, "" },
  { "4k", pillarOuterKeysHeld, "" },
  { "4k", pillarOneHandHolds, "" },
  { "4k", pillarHoldAgain, "" },
  { "4k", pillarTapIntoHold, "" },
  { "4k", pillarTapAfterHold, "" },
  { "4k", pillarHoldHandoff, "" },
  { "4k", pillarTapOnRelease, "" },
  { "4k", pillarOverlap, "" },
  { "4k", pillarLineAcross, "" },
  { "4k", pillarInverseTrill, "" },
  { "4k", pillarInverseTwoHandTrill, "" },
  { "4k", pillarInverseTriples, "" },
  { "4k", pillarInverseDouble, "" },
  { "4k", pillarInverseParadiddle, "" },
  { "4k", pillarInverseAnchor, "" },
  { "4k", pillarInverseBracket, "" },
  { "4k", pillarInverseJumptrill, "" },
  { "4k", pillarInverseChordRoll, "" },
  { "4k", pillarInverseChordJack, "" },
  { "4k", pillarInverseHandoff, "" },
  { "7k", pillarHoldAndTap7k, "left" },
  { "7k", pillarHoldAndTap7k, "right" },
  { "7k", pillarChordOneStays7k, "left" },
  { "7k", pillarChordOneStays7k, "right" },
  { "7k", pillarHoldOneTrillTwo7k, "left" },
  { "7k", pillarHoldOneTrillTwo7k, "right" },
  { "7k", pillarHoldTwoTapOne7k, "left" },
  { "7k", pillarHoldTwoTapOne7k, "right" },
  { "7k", pillarHoldInsideHold7k, "left" },
  { "7k", pillarHoldInsideHold7k, "right" },
  { "7k", pillarOuterKeysHeld7k, "left" },
  { "7k", pillarOuterKeysHeld7k, "right" },
  { "7k", pillarOneHandHolds7k, "left" },
  { "7k", pillarOneHandHolds7k, "right" },
  { "7k", pillarHoldAgain7k, "left" },
  { "7k", pillarHoldAgain7k, "right" },
  { "7k", pillarTapIntoHold7k, "left" },
  { "7k", pillarTapIntoHold7k, "right" },
  { "7k", pillarTapAfterHold7k, "left" },
  { "7k", pillarTapAfterHold7k, "right" },
  { "7k", pillarHoldHandoff7k, "left" },
  { "7k", pillarHoldHandoff7k, "right" },
  { "7k", pillarTapOnRelease7k, "left" },
  { "7k", pillarTapOnRelease7k, "right" },
  { "7k", pillarOverlap7k, "left" },
  { "7k", pillarOverlap7k, "right" },
  { "7k", pillarOverlapRoll7k, "left" },
  { "7k", pillarOverlapRoll7k, "right" },
  { "7k", pillarLineAcross7k, "" },
  { "7k", pillarInverseTrill7k, "left" },
  { "7k", pillarInverseTrill7k, "right" },
  { "7k", pillarInverseTwoHandTrill7k, "left" },
  { "7k", pillarInverseTwoHandTrill7k, "right" },
  { "7k", pillarInverseSplitJumptrill7k, "left" },
  { "7k", pillarInverseSplitJumptrill7k, "right" },
  { "7k", pillarInverseRotatingAnchor7k, "left" },
  { "7k", pillarInverseRotatingAnchor7k, "right" },
  { "7k", pillarInverseThumbAnchor7k, "" },
  { "7k", pillarInverseBracket7k, "left" },
  { "7k", pillarInverseBracket7k, "right" },
  { "7k", pillarInverseTwoHandBracket7k, "" },
  { "7k", pillarInverseBracketOther7k, "left" },
  { "7k", pillarInverseBracketOther7k, "right" },
  { "7k", pillarInverseJackStays7k, "left" },
  { "7k", pillarInverseJackStays7k, "right" },
  { "7k", pillarInverseJackPairs7k, "left" },
  { "7k", pillarInverseJackPairs7k, "right" },
  { "7k", pillarInverseChordLadder7k, "" },
  { "7k", pillarInverseThreeKeySlide7k, "" },
  { "7k", pillarInverseThumbBlocks7k, "" },
  { "7k", pillarInversePairsAlone7k, "left" },
  { "7k", pillarInversePairsAlone7k, "right" },
  { "7k", pillarInverseRoll7k, "" },
  { "7k", pillarInverseRollEveryOther7k, "" },
  { "7k", pillarInverseFullStair7k, "" },
  { "7k", pillarInverseChordRoll7k, "" },
  { "7k", pillarInverseJumpHands7k, "left" },
  { "7k", pillarInverseJumpHands7k, "right" },
  { "7k", pillarInverseJumpOuter7k, "" },
  { "7k", pillarInverseJumpStream7k, "" },
} };

/** Accuracy of one half of a chart (half 1 or half 2). */
struct HalfMetric
{
	int half = 0;
	int totalNotes = 0;
	int hits = 0;
	/** The accuracy percent of the half under the attempt's scoring family, 0
	 * to 100. */
	double wifePercent = 0.0;
};

/** Timing of one chart column. In four-key charts the left hand plays columns
 * 0 and 1 and the right hand columns 2 and 3; other key modes list their
 * columns in Benchmark::KeyMode. */
struct ColumnMetric
{
	int col = 0;
	int hits = 0;
	int misses = 0;
	double meanMs = 0.0;
	/** Standard deviation of the hit offsets; meaningful only when hits > 0. */
	double sdMs = 0.0;
	/** Hits later or earlier than the combo-break window. */
	int cbCount = 0;
	/** Percent of the column's notes that broke the combo. */
	double cbShare = 0.0;
};

/** Why a play does not count as a clean pass. CleanPass means it does. The
 * checks run in the order of this list and the first failing one is reported.
 */
enum class PassCheck
{
	CleanPass,
	NonFiniteMetrics,
	FailedGrade,
	InvalidatedScore,
	IncompletePlay,
	TensionFlagged,
	BelowWifeFloor,
	SpreadGapExceeded,
	CbShareExceeded,
	OrderSwapsDetected,
};

/** What moved a hand's working tempo: the first three move it up, the rest
 * move it down. */
enum class EpochCause
{
	FastTrack,
	TwoPassDays,
	/** The other hand advanced and released this hand's cap. */
	OtherHandAdvanced,
	OverallWifeLow,
	Half1WifeLow,
	Half2WifeLow,
	OrderSwaps,
	CbShareHigh,
	SoftFailStreak,
	/** The other hand demoted and this hand was pulled down to stay within one
	 * step of it. */
	OtherHandDemoted,
};

enum class EpochEventType
{
	Advance,
	Demote,
};

/** One change of a hand's working tempo. */
struct EpochEvent
{
	int epochIndex = 0;
	std::string startedAt;
	int fromBpm = 0;
	int toBpm = 0;
	EpochEventType type = EpochEventType::Advance;
	std::string scoreKey;
	EpochCause cause = EpochCause::FastTrack;
	/** The other hand that caused an OtherHandAdvanced or OtherHandDemoted
	 * event and the working tempo it moved to; empty and 0 otherwise. */
	std::string causeHand;
	int causeBpm = 0;
};

/** The outcome of one attempt, as the kind plus the numbers its message
 * quotes. Fields not named for a kind keep their defaults. workingBpm is the
 * working tempo of the hand the attempt was played with, and otherHand and
 * otherHandBpm name the other hand and its working tempo; each kind below says
 * which of them it fills, and a kind that moves a hand reads it after the
 * move. */
enum class VerdictKind
{
	/** Not evaluated. */
	None,
	/** A metric was NaN or infinite; the tempo, pass days and streak are
	 * unchanged. */
	NonFiniteIgnored,
	/** Played at a tempo other than the hand's working tempo; the tempo, pass
	 * days and streak are unchanged. Uses passCheck and workingBpm. */
	OffWorkingBpm,
	/** Completion below the minimum; the tempo, pass days and streak are
	 * unchanged. */
	IncompleteIgnored,
	/** The hand moved down. Uses cause and workingBpm (the new tempo, the
	 * lowest tempo when the hand was already there). Uses otherHand and
	 * otherHandBpm (its tempo after the pull) only when the move also pulled
	 * the other hand down to stay within one step of this one. */
	Demoted,
	/** A tension or spread-gap failure that did not yet demote. Uses
	 * passCheck. */
	SoftFailWarning,
	/** Played at the working tempo without passing. Uses passCheck. */
	NotPassed,
	/** A clean pass that did not yet advance. Uses passDays and workingBpm. */
	CleanPassProgress,
	/** A clean pass at the top of the ladder. */
	CleanPassAtMaxBpm,
	/** The hand moved up. Uses cause and workingBpm (the new tempo). Uses
	 * otherHand and otherHandBpm (its tempo after its move) only when the same
	 * evaluation step released the other hand, which had earned its own step
	 * and waited for this hand. */
	Advanced,
	/** A clean pass that earned an advance the other hand holds back. Uses
	 * workingBpm, otherHand and otherHandBpm. */
	CappedByOtherHand,
	/** The hand's play day was already closed by a miss; the attempt changes
	 * nothing: not the tempo, the pass days, the streak or the other hand. Uses
	 * passCheck and workingBpm (the hand's tempo at that moment). */
	ClosedForDay,
};

struct AttemptVerdict
{
	VerdictKind kind = VerdictKind::None;
	PassCheck passCheck = PassCheck::CleanPass;
	EpochCause cause = EpochCause::FastTrack;
	int workingBpm = 0;
	int passDays = 0;
	std::string otherHand;
	int otherHandBpm = 0;
};

/** One play of a benchmark chart, measured for one hand. The caller fills the
 * measured fields; evaluateAll() fills qualifiesPass, triggersDemote and
 * verdict.
 *
 * Caller obligations:
 * - A chart played by both hands yields one attempt per hand, under the same
 *   scoreKey, with hand "left" and hand "right". The rules treat any hand that
 *   is not "right" as the left hand, so an attempt with hand "both" would count
 *   for the left hand only.
 * - Each (scoreKey, hand) pair appears once. A duplicated attempt counts
 *   twice, so one duplicated soft failure demotes on its own.
 * - rate, judgeScale and xmlWife are carried through and never read by the
 *   rules. */
struct ScoreAttempt
{
	std::string scoreKey;
	std::string chartKey;
	std::string pillarId;
	std::string familyName;
	std::string hand;
	/** The chart family's center-key hand: "left" or "right" for a seven-key
	 * family played under that setting value, empty for a four-key family and
	 * for a seven-key family that does not depend on it. With pillarId it picks
	 * the layout entry or the unrated entry of a seven-key attempt. */
	std::string centerKeyHand;
	/** The ruleset family the percents below were measured under, from the
	 * chart's family. The rules read it to choose the set of pass and demotion
	 * numbers (see PassThresholds in TrainingModel.h). A play that its family
	 * cannot judge carries NaN percents, which the rules ignore. */
	RulesetEngine::Family scoring = RulesetEngine::Family::Wife3;
	int bpm = 0;
	/** "YYYY-MM-DD HH:MM:SS". Attempts are ordered by this text as stored; the
	 * play day is playDayOf() of it, which reads the text after white space is
	 * trimmed from both ends. */
	std::string dateTime;
	double overallWife = 0.0;
	double xmlWife = 0.0;
	double rate = 1.0;
	double judgeScale = 1.0;
	/** Track id matched from judgeScale ("wife3:j4".."wife3:j9"). */
	std::string trackId{ defaultTrackId };
	/** An invalid score never counts as a clean pass. */
	bool etternaValid = false;
	std::string grade;
	/** Fraction of the chart played, 0 to 1. */
	double completion = 0.0;
	/** The per-column and finger fields below are measured only when true. */
	bool hasReplay = false;
	HalfMetric half1;
	HalfMetric half2;
	/** One entry per column of the chart's key mode, indexed by column: four
	 * for a four-key attempt, seven for a seven-key one. A default attempt
	 * holds the four of a four-key chart. */
	std::vector<ColumnMetric> columns = std::vector<ColumnMetric>(4);
	/** Whether the three finger fields below apply to this hand: they are
	 * defined for a hand with exactly two columns, which is every four-key
	 * attempt, and measured only when hasReplay is also true. For any other
	 * hand they keep their neutral value 0. */
	bool hasFingerMeasures = true;
	/** Difference between the timing deviations (standard deviations of the
	 * offsets) of the hand's two fingers, in milliseconds. */
	double fingerSpreadGapMs = 0.0;
	/** Largest combo-break share of the hand's fingers, in percent. */
	double maxFingerCbShare = 0.0;
	int orderSwaps = 0;
	/** Set by the player or a later measurement; nothing sets it yet. */
	bool tensionFlagged = false;

	bool qualifiesPass = false;
	bool triggersDemote = false;
	AttemptVerdict verdict;
};

/** What the progress panel says is needed next. */
enum class NextGateKind
{
	/** Pass days or one very clean play at the working tempo. */
	PassDays,
	/** Waiting for the other hand to reach this hand's working tempo. */
	LockedByOtherHand,
	/** At the top of the ladder. */
	Mastered,
};

/** Tempo state of one hand on one pillar. */
struct HandProgress
{
	std::string hand;
	int workingBpm = minBpm;
	/** The hand earned its next step but may not take it before the other hand
	 * catches up. */
	bool cappedByOtherHand = false;
	int peakVerifiedBpm = minBpm;
	/** Counts demotions; advances do not change it. */
	int currentEpoch = 0;
	/** The dateTime of the attempt that began the current epoch; empty before
	 * the first demotion. */
	std::string epochStartedAt;
	/** Distinct play days with a clean pass at the working tempo, oldest
	 * first. */
	std::vector<std::string> passDaysAtWorking;
	/** The play day of the hand's latest miss, which closes the hand for that
	 * day; empty when the hand was never closed. Only a miss of this hand sets
	 * it: a move down caused by the other hand neither closes nor reopens the
	 * hand. */
	std::string closedDay;
	/** Fraction of the gate to the next step, 0 to 1. */
	double progressToNext = 0.0;
	NextGateKind nextGate = NextGateKind::PassDays;
	double latestHalf1Wife = 0.0;
	double latestHalf2Wife = 0.0;
	double latestSpreadGapMs = 0.0;
	std::vector<EpochEvent> epochs;
};

/** Which hand holds a pillar back, if either. */
enum class GatingKind
{
	LeftCapped,
	RightCapped,
	LeftPacing,
	RightPacing,
	BothMastered,
	Balanced,
};

/** Both hands of one pillar and the numbers derived from them. */
struct PillarSummary
{
	std::string id;
	/** The center-key hand of a layout entry (layoutPillarDefs) or an unrated
	 * entry (unratedPillarDefs); empty for a four-key pillar and for an entry
	 * whose charts name no owner of the center key. */
	std::string centerKeyHand;
	HandProgress left;
	HandProgress right;
	/** The slower hand's working tempo. */
	int unlockedWorkingBpm = minBpm;
	/** The lower of the two hands' highest tempos reached. */
	int peakVerifiedBpm = minBpm;
	double workingRating = 0.0;
	double peakRating = 0.0;
	/** Index into rankTiers of the rank the working rating falls in. */
	int rankIndex = 0;
	GatingKind gating = GatingKind::Balanced;
	int totalAttempts = 0;
};

/** The single overall number over all pillars, and the rank it falls in. */
struct RatingSummary
{
	double workingRating = 0.0;
	double peakRating = 0.0;
	/** Harmonic mean of the pillars' working and peak tempos. */
	double workingHarmonicBpm = 0.0;
	double peakHarmonicBpm = 0.0;
	/** Indexes into rankTiers. At the top rank, nextRankIndex equals
	 * rankIndex. */
	int rankIndex = 0;
	int nextRankIndex = 0;
	double nextRankRating = 0.0;
	/** Fraction of the way from this rank to the next, 0 to 1. */
	double progressToNextRank = 0.0;
};

} // namespace Training

#endif
