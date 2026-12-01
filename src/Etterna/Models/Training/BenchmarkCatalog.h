#ifndef BENCHMARK_CATALOG_H
#define BENCHMARK_CATALOG_H

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/* Benchmark practice charts: short pattern drills at fixed tempos.
 *
 * Everything a chart is made of lives in the family table (families()). The
 * loop parser, the layout builder and the key function know nothing about any
 * particular family, so adding or changing a family is a data edit only.
 *
 * This unit includes only the C++ standard library. */
namespace Benchmark {

/** Bytes in, lowercase hexadecimal SHA-1 digest out. Injected so the unit does
 * not depend on the engine's hashing. */
using Sha1HexFn = std::function<std::string(const std::string&)>;

constexpr int columnCount = 4;
constexpr int rowsPerBar = 16;
/** Engine note rows (192 per measure) spanned by one chart row. */
constexpr int noteRowsPerLine = 192 / rowsPerBar;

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
	/** One string of columnCount characters per chart row; '1' is a tap and
	 * '0' is empty. Whole bars of rowsPerBar rows. */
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

/** The family table: pillar, hand, sections, lengths and lead-in of every
 * benchmark chart. Order is the canonical catalog order. */
auto
families() -> const std::vector<FamilyDef>&;

auto
tempoRange() -> const TempoRange&;

/** Turns loop notation into rows of columnCount characters.
 *
 * Notation: a digit '1'..'4' is a tap in that column, "[...]" is one row with
 * a tap in every listed column (a chord), '.' is an empty row. Any other
 * character is skipped, and so is a digit outside a chord that names no
 * column. An unterminated '[' runs to the end of the text. */
auto
parseLoop(std::string_view text) -> std::vector<std::string>;

/** Lays out one family: lead-in, then each section repeating its loop for
 * bars * rowsPerBar rows (the last repetition is cut where the section ends),
 * with restBars empty bars between sections. A section whose loop parses to
 * no rows is filled with empty rows. */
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

/** A folder name for the chart: "<pillar id>-<hand>-<bpm, three digits>", for
 * example "trill-left-065". It depends only on those three values, never on
 * the title text, and is unique per chart as long as pillar ids and hands are
 * lowercase ASCII letters and digits without hyphens. */
auto
chartFolderName(const std::string& pillarId, const std::string& hand, int bpm)
  -> std::string;

auto
chartFolderName(const Chart& chart) -> std::string;

} // namespace Benchmark

#endif
