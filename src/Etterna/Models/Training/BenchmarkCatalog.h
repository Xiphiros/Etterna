#ifndef BENCHMARK_CATALOG_H
#define BENCHMARK_CATALOG_H

#include "Etterna/RulesetEngine/RulesetEngine.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/* Benchmark training charts: short repeated patterns at fixed tempos.
 *
 * Everything a chart is made of lives in the family table (families()). The
 * loop parser, the layout builder and the key function know nothing about any
 * particular family, so adding or changing a family is a data edit only. Each
 * family plays in one key mode (keyModes()), which sets the width of its rows.
 *
 * This unit includes only the C++ standard library and the ruleset header,
 * which needs nothing beyond the standard library; it supplies the type that
 * names how a family's plays are scored. */
namespace Benchmark {

/** Bytes in, lowercase hexadecimal SHA-1 digest out. Injected so the unit does
 * not depend on the engine's hashing. */
using Sha1HexFn = std::function<std::string(const std::string&)>;

/** The width of the four-key mode, for code that is built for four columns
 * only. A family's own width is KeyMode::columns. */
constexpr int columnCount = 4;
constexpr int rowsPerBar = 16;
/** Engine note rows (192 per measure) spanned by one chart row. */
constexpr int noteRowsPerLine = 192 / rowsPerBar;

/** The characters of a chart row, as the .sm format has them. A long note is
 * one head and, later in the same column, one tail. A tail is not a note: the
 * engine stores only the head, with the length. */
constexpr char emptyCell = '0';
constexpr char tapCell = '1';
constexpr char holdHeadCell = '2';
constexpr char holdTailCell = '3';

/** Ids of the key modes in keyModes(). */
constexpr std::string_view fourKeyModeId = "4k";
constexpr std::string_view sevenKeyModeId = "7k";

/** One way of playing: the number of columns, the steps type a chart file
 * names, and which columns each hand plays. Columns are 0-based. */
struct KeyMode
{
	std::string id;
	int columns = 0;
	/** The engine's steps type name, for example "dance-single". */
	std::string stepsType;
	std::vector<int> leftColumns;
	std::vector<int> rightColumns;
	/** The column that belongs to either hand, or -1 when the mode has none. */
	int centerColumn = -1;
};

/** One pattern block of a family. */
struct SectionDef
{
	std::string name;
	/** 1 or 2; scoring compares the two halves of a chart. */
	int half = 1;
	/** Loop notation, see parseLoop(). */
	std::string loop;
	int bars = 0;
};

/** One pillar for one hand or both: the pattern shared by its charts, one per
 * tempo of tempoRange(). */
struct FamilyDef
{
	std::string pillarId;
	/** "left", "right" or "both". */
	std::string hand;
	/** Chart title without the tempo, for example "Left Trill". */
	std::string titleStem;
	/** Empty bars before the first section. */
	int leadInBars = 0;
	/** Empty bars between two consecutive sections. */
	int restBars = 0;
	std::vector<SectionDef> sections;
	/** The id of the key mode the family plays in; a KeyMode::id. */
	std::string keyMode{ fourKeyModeId };
	/** "left" or "right" for a family that exists once per owner of the center
	 * key: the family its hand plays when the center key belongs to that hand.
	 * Empty when the family does not depend on the owner. */
	std::string centerKeyHand{};
	/** The ruleset family a play of this family is scored with. Wife3 judges
	 * the presses only; Wife3Ln also times the release of every long note, so a
	 * family that holds long notes names it. */
	RulesetEngine::Family scoring{ RulesetEngine::Family::Wife3 };
	/** 1 for the first design of a family. Families that share a pillar id, a
	 * hand, a key mode and a center-key hand are versions of one family, and a
	 * changed design is appended with the next number. Only the highest version
	 * is offered to play; an earlier one keeps its charts and keys, so the
	 * saved plays of those charts keep counting. checkVersions() holds the
	 * numbering rule. */
	int version = 1;
};

/** The tempo ladder shared by every family, in beats per minute. */
struct TempoRange
{
	int minBpm = 0;
	int maxBpm = 0;
	int stepBpm = 1;
};

/** A single judgable note, in engine note rows: a tap, or the head of a long
 * note. A tail is not a note and has no entry. */
struct NotePos
{
	int col = 0;
	int noteRow = 0;
	int half = 0;
	/** Engine note rows from the head to the tail of a long note, as the
	 * engine's own hold length; 0 for a tap. */
	int durationNoteRows = 0;
};

/** Where one section sits in the chart. Rows are chart rows; note rows are
 * engine rows over [startNoteRow, endNoteRow). */
struct SectionSpan
{
	std::string name;
	int half = 0;
	std::string loop;
	int firstRow = 0;
	int rowCount = 0;
	int startNoteRow = 0;
	int endNoteRow = 0;
};

/** The tempo-independent rows of a family. */
struct Layout
{
	/** One string of KeyMode::columns characters per chart row: emptyCell,
	 * tapCell, holdHeadCell or holdTailCell. Whole bars of rowsPerBar rows. */
	std::vector<std::string> rows;
	std::vector<SectionSpan> sections;
	/** Taps and long-note heads, each once. */
	std::vector<NotePos> notes;
};

/** One chart of the catalog. */
struct Chart
{
	std::string pillarId;
	std::string hand;
	std::string title;
	int bpm = 0;
	/** The chart's key, computeChartKey() of its layout: "X" plus the lowercase
	 * hex digest. */
	std::string chartKey;
	int totalNotes = 0;
	/** The family's key mode id, center-key hand and scoring family. */
	std::string keyMode{ fourKeyModeId };
	std::string centerKeyHand{};
	RulesetEngine::Family scoring{ RulesetEngine::Family::Wife3 };
	/** The version of the chart's family, and whether it is the highest of its
	 * family. A chart that is not current is still found by its key and its
	 * plays still count; the lookups that choose a chart to play skip it. */
	int version = 1;
	bool current = true;
	/** Shared by the charts of one family. Null in a default-constructed Chart
	 * and in one built from a null layout; writeChartFile then writes no rows.
	 */
	std::shared_ptr<const Layout> layout;
};

/** The built catalog and an index from chart key to its position. */
struct CatalogIndex
{
	std::vector<Chart> charts;
	/** Chart key to the index into charts. */
	std::unordered_map<std::string, std::size_t> byKey;
	/** The chart a player is offered, by key mode, pillar id, hand, center-key
	 * hand and tempo: only charts of a current version, the first in catalog
	 * order where several share those values. Filled by indexCatalog() and read
	 * through findCurrentChart(). */
	std::unordered_map<std::string, std::size_t> byOffer;
};

/** The key modes, four-key first. */
auto
keyModes() -> const std::vector<KeyMode>&;

/** The key mode with this id, or null when there is none. The pointer stays
 * valid for the life of the program. */
auto
findKeyMode(std::string_view id) -> const KeyMode*;

/** The family table: pillar, hand, sections, lengths and lead-in of every
 * benchmark chart. Order is the canonical catalog order. Chart keys are tied
 * to saved scores, so a family is appended, never moved or changed; a changed
 * design is appended as the next version of its family. */
auto
families() -> const std::vector<FamilyDef>&;

auto
tempoRange() -> const TempoRange&;

/** True when both are versions of one family: the same pillar id, hand, key
 * mode and center-key hand. */
auto
isSameFamily(const FamilyDef& a, const FamilyDef& b) -> bool;

/** Why a family table's version numbers are rejected. */
enum class VersionError
{
	none,
	/** Two versions of one family have the same number. */
	repeatedVersion,
	/** The numbers of one family are not 1 to n: one is missing, or one is
	 * below 1. */
	missingVersion,
};

/** VersionError::none when the versions of every family in the table are
 * numbered 1 to n, each once, else the first fault in table order. */
auto
checkVersions(const std::vector<FamilyDef>& table) -> VersionError;

/** True when no family of the table that is a version of the same family as
 * this one has a higher version. */
auto
isCurrentVersion(const std::vector<FamilyDef>& table, const FamilyDef& family)
  -> bool;

/** The family of this pillar and hand that a player with the given owner of
 * the center key plays, or null: the highest version of the first family the
 * table matches. A family whose centerKeyHand is empty matches any owner; one
 * that names a hand matches only that owner, so an empty owner finds only the
 * families that do not depend on it. */
auto
findFamily(const std::vector<FamilyDef>& table,
		   std::string_view pillarId,
		   std::string_view hand,
		   std::string_view centerKeyHand) -> const FamilyDef*;

/** The family the chart was built from: the one in the table with the chart's
 * pillar id, hand, key mode, center-key hand and version, or null when there
 * is none. Unlike findFamily() it gives an earlier version for the chart of an
 * earlier version. */
auto
familyOfChart(const std::vector<FamilyDef>& table, const Chart& chart)
  -> const FamilyDef*;

/** findFamily() over families(). */
auto
findFamily(std::string_view pillarId,
		   std::string_view hand,
		   std::string_view centerKeyHand) -> const FamilyDef*;

/** Why a loop or a section is rejected. */
enum class LoopError
{
	none,
	/** A "{...}" that is not "{<key>:<length>}", names a key outside the row,
	 * sits inside a chord, or has no cell after it. */
	malformedLongNote,
	/** A long note shorter than one row. */
	zeroLength,
	/** The tail row is past the last row of the loop, so the long note would
	 * wrap into the next repetition. */
	tailOutsideLoop,
	/** Another note, or a second head, is on the key of a long note from its
	 * head row through its tail row. */
	keyBusy,
	/** The section's rows are not a whole number of repetitions of a loop that
	 * holds a long note, so its last repetition would cut one in two. */
	partialRepetition,
};

/** Turns loop notation into rows of `columns` characters (at most 9), one per
 * cell of the loop. A row holds emptyCell, tapCell, holdHeadCell or
 * holdTailCell.
 *
 * Notation: a digit '1'..'<columns>' is a tap in that column, "[...]" is one
 * row with a tap in every listed column (a chord), '.' is an empty row. Any
 * other character but '{' is skipped, and so is a digit outside a chord that
 * names no column. An unterminated '[' runs to the end of the text.
 *
 * "{k:n}" before a cell adds a long note on key k to that cell's row: its head
 * is on that row and its tail is n rows later, n >= 1. The cell may be a rest,
 * a tap or a chord, and several "{..}" may precede it. The tail lies in the
 * same repetition of the loop, and from the head row through the tail row
 * nothing else is on key k. A loop that breaks one of these rules parses to no
 * rows; checkLoop() names the rule. */
auto
parseLoop(std::string_view text, int columns = columnCount)
  -> std::vector<std::string>;

/** LoopError::none when parseLoop() accepts the loop, else the first rule it
 * breaks. */
auto
checkLoop(std::string_view text, int columns = columnCount) -> LoopError;

/** As checkLoop() for the loop of a section, and LoopError::partialRepetition
 * when the loop holds a long note and the section's bars * rowsPerBar rows are
 * not a whole number of repetitions. A tap-only loop may be cut where the
 * section ends. */
auto
checkSection(const SectionDef& section, int columns = columnCount) -> LoopError;

/** Lays out one family: lead-in, then each section repeating its loop for
 * bars * rowsPerBar rows (the last repetition is cut where the section ends),
 * with restBars empty bars between sections. A section whose loop parses to
 * no rows, or that checkSection() rejects, is filled with empty rows. Rows
 * are as wide as the family's key mode; a family whose key mode is unknown has
 * no rows and no sections. */
auto
buildLayout(const FamilyDef& family) -> Layout;

/** One row of a chart as its key reads it. */
struct KeyRow
{
	/** One character per column: the type number of the note stored in it,
	 * tapCell or holdHeadCell, or emptyCell. A tail is not a stored note and
	 * reads as emptyCell. */
	std::string cells;
	/** The tempo of the row as the engine truncates it: int(bpm + 0.374643f).
	 */
	int tempo = 0;
	/** The length of each long note that starts on this row, in column order,
	 * in engine note rows (the unit of NotePos::durationNoteRows). */
	std::vector<int> holdLengths;
};

/** The key of a training chart, from the rows it reads. Every chart of the
 * catalog is identified by this key. A key is "X" plus the lowercase hex SHA-1
 * of a text made of, for each row that holds a stored note, in order: the
 * row's cells, the tempo as decimal digits, and for each long note that starts
 * on the row ':', its length as decimal digits and ';'. A row that holds no
 * stored note adds nothing.
 *
 * The text up to the lengths is the engine's own key of a chart
 * (Steps::GenerateChartKey): the type numbers and the tempo of the rows that
 * hold a stored note. The engine's key does not read how long a note is held;
 * this key adds the length of every long note, so two charts that press the
 * same keys on the same rows and hold them for different lengths are different
 * charts. A chart without long notes has the text of the engine's key, byte
 * for byte. ':' and ';' are neither a type number nor a tempo digit, so a
 * length is never read as cells or a tempo. Like the engine's key, the text
 * does not mark where a tempo ends or record empty rows; that no two catalog
 * charts share a key is checked by test. An empty sha1Hex gives an empty
 * key. */
auto
computeChartKeyFromRows(const std::vector<KeyRow>& rows,
						const Sha1HexFn& sha1Hex) -> std::string;

/** The key of a constant-tempo chart laid out as rows of the Layout notation:
 * computeChartKeyFromRows() over the rows with the tempo truncated as the
 * engine does. A tail row of a long note ends it, and the length of the note
 * is the distance from its head to that tail; a head with no tail below it has
 * length 0. */
auto
computeChartKey(const std::vector<std::string>& rows,
				int bpm,
				const Sha1HexFn& sha1Hex) -> std::string;

/** "<titleStem> <bpm, three digits> BPM", for example "Left Trill 065 BPM". */
auto
chartTitle(const FamilyDef& family, int bpm) -> std::string;

/** A null layout gives a chart with no key and no notes. The chart takes the
 * family's version; `current` says whether that version is the highest of its
 * family, which a single family cannot tell (see isCurrentVersion()). */
auto
buildChart(const FamilyDef& family,
		   const std::shared_ptr<const Layout>& layout,
		   int bpm,
		   const Sha1HexFn& sha1Hex,
		   bool current = true) -> Chart;

/** Every chart of the table: families in table order, tempos ascending within
 * a family. Each chart is marked current as isCurrentVersion() says for its
 * family. */
auto
buildCatalog(const std::vector<FamilyDef>& table, const Sha1HexFn& sha1Hex)
  -> std::vector<Chart>;

/** buildCatalog() over families(). */
auto
buildCatalog(const Sha1HexFn& sha1Hex) -> std::vector<Chart>;

/** Indexes charts by chart key, and the charts of a current version by what
 * findCurrentChart() reads. If two charts share a key, or share those values,
 * the first one wins. */
auto
indexCatalog(std::vector<Chart> charts) -> CatalogIndex;

/** The chart with the given key, or null when the catalog has none. The chart
 * is of any version, current or not. The pointer stays valid while the index
 * exists and its charts are not changed. */
auto
findChart(const CatalogIndex& index, const std::string& chartKey)
  -> const Chart*;

/** The chart of this pillar, hand and tempo that a player with the given owner
 * of the center key plays, or null. Only a chart of a current version is
 * found; of those the first match in catalog order wins, and the owner matches
 * as in findFamily(). */
auto
findChartByCenterKey(const CatalogIndex& index,
					 std::string_view pillarId,
					 std::string_view hand,
					 int bpm,
					 std::string_view centerKeyHand) -> const Chart*;

/** The chart a player is offered for this key mode, pillar, hand, owner of the
 * center key and tempo, or null. Unlike findChartByCenterKey() the owner is
 * matched exactly: "left" or "right" does not find a chart that names no
 * owner, and an empty centerKeyHand finds only such a chart. Only a chart of a
 * current version is found, and a lookup costs one hash probe, so a caller may
 * make one per routine step. The pointer stays valid while the index exists
 * and its charts are not changed. */
auto
findCurrentChart(const CatalogIndex& index,
				 std::string_view keyMode,
				 std::string_view pillarId,
				 std::string_view hand,
				 std::string_view centerKeyHand,
				 int bpm) -> const Chart*;

/** A folder name for a four-key chart: "<pillar id>-<hand>[-v<version>]-<bpm,
 * three digits>", for example "trill-left-065" and, for version 2,
 * "trill-left-v2-065". Version 1, and any number below it, adds nothing, so
 * the name of a first version never changes. It depends only on those values,
 * never on the title text, and is unique per chart as long as pillar ids and
 * hands are lowercase ASCII letters and digits without hyphens. Charts of
 * other key modes use the overload below. */
auto
chartFolderName(const std::string& pillarId,
				const std::string& hand,
				int bpm,
				int version = 1) -> std::string;

/** The folder name of a chart of any key mode. A four-key chart keeps the name
 * above, whatever its center-key hand. Any other key mode starts the name with
 * its id and adds the center-key hand when there is one:
 * "<key mode>-<pillar id>-<hand>[-center-<center-key hand>][-v<version>]-<bpm,
 * three digits>", for example "7k-bracket7k-left-center-right-085" and
 * "7k-twohandbracket7k-both-v2-085". The version part is as above. The names
 * stay unique across the catalog while ids, pillar ids and hands are lowercase
 * ASCII letters and digits without hyphens and no four-key pillar id equals a
 * key mode id. */
auto
chartFolderName(const std::string& keyMode,
				const std::string& pillarId,
				const std::string& hand,
				const std::string& centerKeyHand,
				int bpm,
				int version = 1) -> std::string;

auto
chartFolderName(const Chart& chart) -> std::string;

} // namespace Benchmark

#endif
