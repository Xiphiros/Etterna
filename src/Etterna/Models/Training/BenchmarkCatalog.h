#ifndef BENCHMARK_CATALOG_H
#define BENCHMARK_CATALOG_H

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
 * This unit includes only the C++ standard library. */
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
};

/** The tempo ladder shared by every family, in beats per minute. */
struct TempoRange
{
	int minBpm = 0;
	int maxBpm = 0;
	int stepBpm = 1;
};

/** A single judgable tap, in engine note rows. */
struct NotePos
{
	int col = 0;
	int noteRow = 0;
	int half = 0;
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
	/** One string of KeyMode::columns characters per chart row; '1' is a tap
	 * and '0' is empty. Whole bars of rowsPerBar rows. */
	std::vector<std::string> rows;
	std::vector<SectionSpan> sections;
	std::vector<NotePos> notes;
};

/** One chart of the catalog. */
struct Chart
{
	std::string pillarId;
	std::string hand;
	std::string title;
	int bpm = 0;
	/** The engine's chart key: "X" plus the lowercase hex digest. */
	std::string chartKey;
	int totalNotes = 0;
	/** The family's key mode id and center-key hand. */
	std::string keyMode{ fourKeyModeId };
	std::string centerKeyHand{};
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
 * to saved scores, so a family is appended, never moved or changed. */
auto
families() -> const std::vector<FamilyDef>&;

auto
tempoRange() -> const TempoRange&;

/** The family of this pillar and hand that a player with the given owner of
 * the center key plays, or null. A family whose centerKeyHand is empty matches
 * any owner; one that names a hand matches only that owner, so an empty owner
 * finds only the families that do not depend on it. */
auto
findFamily(std::string_view pillarId,
		   std::string_view hand,
		   std::string_view centerKeyHand) -> const FamilyDef*;

/** Turns loop notation into rows of `columns` characters (at most 9).
 *
 * Notation: a digit '1'..'<columns>' is a tap in that column, "[...]" is one
 * row with a tap in every listed column (a chord), '.' is an empty row. Any
 * other character is skipped, and so is a digit outside a chord that names no
 * column. An unterminated '[' runs to the end of the text. */
auto
parseLoop(std::string_view text, int columns = columnCount)
  -> std::vector<std::string>;

/** Lays out one family: lead-in, then each section repeating its loop for
 * bars * rowsPerBar rows (the last repetition is cut where the section ends),
 * with restBars empty bars between sections. A section whose loop parses to
 * no rows is filled with empty rows. Rows are as wide as the family's key
 * mode; a family whose key mode is unknown has no rows and no sections. */
auto
buildLayout(const FamilyDef& family) -> Layout;

/** The engine's chart key for a constant-tempo chart. The preimage is, for
 * each row that holds a tap, its characters followed by the tempo as the
 * engine truncates it: int(bpm + 0.374643f). Empty rows add nothing. Rows hold
 * only '0' and '1': the engine writes each note's type number, which equals
 * the character only for a tap. An empty sha1Hex gives an empty key. */
auto
computeChartKey(const std::vector<std::string>& rows,
				int bpm,
				const Sha1HexFn& sha1Hex) -> std::string;

/** "<titleStem> <bpm, three digits> BPM", for example "Left Trill 065 BPM". */
auto
chartTitle(const FamilyDef& family, int bpm) -> std::string;

/** A null layout gives a chart with no key and no notes. */
auto
buildChart(const FamilyDef& family,
		   const std::shared_ptr<const Layout>& layout,
		   int bpm,
		   const Sha1HexFn& sha1Hex) -> Chart;

/** Every chart: families in table order, tempos ascending within a family. */
auto
buildCatalog(const Sha1HexFn& sha1Hex) -> std::vector<Chart>;

/** Indexes charts by chart key. If two charts share a key the first one
 * wins. */
auto
indexCatalog(std::vector<Chart> charts) -> CatalogIndex;

/** The chart with the given key, or null when the catalog has none. The
 * pointer stays valid while the index exists and its charts are not changed. */
auto
findChart(const CatalogIndex& index, const std::string& chartKey)
  -> const Chart*;

/** The chart of this pillar, hand and tempo that a player with the given owner
 * of the center key plays, or null. The first match in catalog order wins; the
 * owner matches as in findFamily(). */
auto
findChartByCenterKey(const CatalogIndex& index,
					 std::string_view pillarId,
					 std::string_view hand,
					 int bpm,
					 std::string_view centerKeyHand) -> const Chart*;

/** A folder name for a four-key chart: "<pillar id>-<hand>-<bpm, three
 * digits>", for example "trill-left-065". It depends only on those three
 * values, never on the title text, and is unique per chart as long as pillar
 * ids and hands are lowercase ASCII letters and digits without hyphens. Charts
 * of other key modes use the overload below. */
auto
chartFolderName(const std::string& pillarId, const std::string& hand, int bpm)
  -> std::string;

/** The folder name of a chart of any key mode. A four-key chart keeps the name
 * above, whatever its center-key hand. Any other key mode starts the name with
 * its id and adds the center-key hand when there is one:
 * "<key mode>-<pillar id>-<hand>[-center-<center-key hand>]-<bpm, three
 * digits>", for example "7k-bracket7k-left-center-right-085" and
 * "7k-twohandbracket7k-both-085". The names stay unique across the catalog
 * while ids, pillar ids and hands are lowercase ASCII letters and digits
 * without hyphens and no four-key pillar id equals a key mode id. */
auto
chartFolderName(const std::string& keyMode,
				const std::string& pillarId,
				const std::string& hand,
				const std::string& centerKeyHand,
				int bpm) -> std::string;

auto
chartFolderName(const Chart& chart) -> std::string;

} // namespace Benchmark

#endif
