#include "BenchmarkCatalog.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace Benchmark {

namespace {

const char emptyCell = '0';
const char tapCell = '1';

auto
emptyRow() -> std::string
{
	return std::string(columnCount, emptyCell);
}

auto
isColumnDigit(char c) -> bool
{
	return c >= '1' && c < static_cast<char>('1' + columnCount);
}

/* Fixed-width decimal without locale or stream formatting. */
auto
zeroPadded(int value, int width) -> std::string
{
	auto digits = std::to_string(value);
	if (static_cast<int>(digits.size()) < width) {
		digits.insert(0, static_cast<size_t>(width) - digits.size(), '0');
	}
	return digits;
}

auto
clampedBars(int bars) -> int
{
	return std::max(0, bars);
}

} // namespace

auto
families() -> const std::vector<FamilyDef>&
{
	// Sections that make up one half of a chart share a half number; scoring
	// compares half 1 with half 2.
	static const std::vector<FamilyDef> table = {
		{ "trill",
		  "left",
		  "Left Trill",
		  1,
		  1,
		  { { "Index lead", 1, "21", 32 }, { "Middle lead", 2, "12", 32 } } },
		{ "trill",
		  "right",
		  "Right Trill",
		  1,
		  1,
		  { { "Index lead", 1, "34", 32 }, { "Middle lead", 2, "43", 32 } } },
		{ "triples",
		  "left",
		  "Left Triples",
		  1,
		  2,
		  { { "Index lead", 1, "212.", 32 },
			{ "Middle lead", 2, "121.", 32 } } },
		{ "triples",
		  "right",
		  "Right Triples",
		  1,
		  2,
		  { { "Index lead", 1, "343.", 32 },
			{ "Middle lead", 2, "434.", 32 } } },
		{ "double",
		  "left",
		  "Left Double",
		  1,
		  1,
		  { { "Index lead", 1, "2211", 32 },
			{ "Middle lead", 2, "1122", 32 } } },
		{ "double",
		  "right",
		  "Right Double",
		  1,
		  1,
		  { { "Index lead", 1, "3344", 32 },
			{ "Middle lead", 2, "4433", 32 } } },
		{ "paradiddle",
		  "left",
		  "Left Paradiddle",
		  1,
		  1,
		  { { "Index lead", 1, "21221211", 32 },
			{ "Middle lead", 2, "12112122", 32 } } },
		{ "paradiddle",
		  "right",
		  "Right Paradiddle",
		  1,
		  1,
		  { { "Index lead", 1, "34334344", 32 },
			{ "Middle lead", 2, "43443433", 32 } } },
		{ "bracket",
		  "left",
		  "Left Bracket",
		  1,
		  1,
		  { { "Anchored jump-singles", 1, "[12]2[12]1", 16 },
			{ "Rolling brackets", 2, "[12]12[12]21", 16 } } },
		{ "bracket",
		  "right",
		  "Right Bracket",
		  1,
		  1,
		  { { "Anchored jump-singles", 1, "[34]3[34]4", 16 },
			{ "Rolling brackets", 2, "[34]43[34]34", 16 } } },
		{ "handoff",
		  "both",
		  "Handoff Rolls",
		  1,
		  1,
		  { { "Forward roll", 1, "1234", 16 },
			{ "Split forward roll", 1, "1243", 16 },
			{ "Reverse roll", 2, "4321", 16 },
			{ "Split reverse roll", 2, "2134", 16 } } },
		{ "anchor",
		  "left",
		  "Left Anchors",
		  1,
		  0,
		  { { "Key 1 repeats", 1, "12131413", 16 },
			{ "Key 2 repeats", 2, "21232423", 16 } } },
		{ "anchor",
		  "right",
		  "Right Anchors",
		  1,
		  0,
		  { { "Key 4 repeats", 1, "43424142", 16 },
			{ "Key 3 repeats", 2, "34313231", 16 } } },
		{ "jumptrill",
		  "both",
		  "Jumptrills",
		  1,
		  0,
		  { { "Hand against hand", 1, "[12][34]", 16 },
			{ "Split", 1, "[13][24]", 16 },
			{ "Outer against inner", 2, "[14][23]", 16 },
			{ "Hand against hand, right hand first", 2, "[34][12]", 16 } } },
		{ "twohandtrill",
		  "both",
		  "Two-Hand Trills",
		  1,
		  0,
		  { { "Keys 1 and 3", 1, "13", 16 },
			{ "Keys 2 and 4", 1, "24", 16 },
			{ "Keys 4 and 1", 2, "41", 16 },
			{ "Keys 3 and 2", 2, "32", 16 } } },
	};
	return table;
}

auto
tempoRange() -> const TempoRange&
{
	static const TempoRange range = { 60, 300, 5 };
	return range;
}

auto
parseLoop(std::string_view text) -> std::vector<std::string>
{
	std::vector<std::string> rows;
	for (size_t i = 0; i < text.size(); ++i) {
		const auto c = text[i];
		if (c == '[') {
			auto cells = emptyRow();
			auto end = i + 1;
			while (end < text.size() && text[end] != ']') {
				if (isColumnDigit(text[end])) {
					cells[static_cast<size_t>(text[end] - '1')] = tapCell;
				}
				++end;
			}
			rows.push_back(cells);
			// Resume after the closing bracket; end is text.size() when the
			// chord is unterminated.
			i = end;
		} else if (isColumnDigit(c)) {
			auto cells = emptyRow();
			cells[static_cast<size_t>(c - '1')] = tapCell;
			rows.push_back(cells);
		} else if (c == '.') {
			rows.push_back(emptyRow());
		}
	}
	return rows;
}

auto
buildLayout(const FamilyDef& family) -> Layout
{
	Layout layout;
	const auto rest = emptyRow();
	const auto appendRest = [&](int bars) {
		layout.rows.insert(layout.rows.end(),
						   static_cast<size_t>(clampedBars(bars)) * rowsPerBar,
						   rest);
	};

	appendRest(family.leadInBars);
	for (size_t s = 0; s < family.sections.size(); ++s) {
		const auto& section = family.sections[s];
		const auto firstRow = static_cast<int>(layout.rows.size());
		const auto rowCount = clampedBars(section.bars) * rowsPerBar;
		const auto loopRows = parseLoop(section.loop);

		for (auto n = 0; n < rowCount; ++n) {
			const auto& line =
			  loopRows.empty()
				? rest
				: loopRows[static_cast<size_t>(n) % loopRows.size()];
			const auto noteRow =
			  static_cast<int>(layout.rows.size()) * noteRowsPerLine;
			layout.rows.push_back(line);
			for (auto col = 0; col < columnCount; ++col) {
				if (line[static_cast<size_t>(col)] != emptyCell) {
					layout.notes.push_back({ col, noteRow, section.half });
				}
			}
		}

		SectionSpan span;
		span.name = section.name;
		span.half = section.half;
		span.loop = section.loop;
		span.firstRow = firstRow;
		span.rowCount = rowCount;
		span.startNoteRow = firstRow * noteRowsPerLine;
		span.endNoteRow = (firstRow + rowCount) * noteRowsPerLine;
		layout.sections.push_back(span);

		if (s + 1 < family.sections.size()) {
			appendRest(family.restBars);
		}
	}
	return layout;
}

auto
computeChartKey(const std::vector<std::string>& rows,
				int bpm,
				const Sha1HexFn& sha1Hex) -> std::string
{
	if (!sha1Hex) {
		return {};
	}
	// The engine reads the tempo back as a float bps * 60, which can fall just
	// below a whole tempo; its offset absorbs that, so a whole bpm gives the
	// same integer.
	const auto bpmText =
	  std::to_string(static_cast<int>(static_cast<float>(bpm) + 0.374643F));

	std::string preimage;
	for (const auto& row : rows) {
		const auto hasTap = std::any_of(
		  row.begin(), row.end(), [](char c) { return c != emptyCell; });
		if (!hasTap) {
			continue;
		}
		preimage += row;
		preimage += bpmText;
	}
	return "X" + sha1Hex(preimage);
}

auto
chartTitle(const FamilyDef& family, int bpm) -> std::string
{
	return family.titleStem + " " + zeroPadded(bpm, 3) + " BPM";
}

auto
buildChart(const FamilyDef& family,
		   const std::shared_ptr<const Layout>& layout,
		   int bpm,
		   const Sha1HexFn& sha1Hex) -> Chart
{
	Chart chart;
	chart.pillarId = family.pillarId;
	chart.hand = family.hand;
	chart.title = chartTitle(family, bpm);
	chart.bpm = bpm;
	if (layout) {
		chart.chartKey = computeChartKey(layout->rows, bpm, sha1Hex);
		chart.totalNotes = static_cast<int>(layout->notes.size());
	}
	chart.layout = layout;
	return chart;
}

auto
buildCatalog(const Sha1HexFn& sha1Hex) -> std::vector<Chart>
{
	const auto& range = tempoRange();
	std::vector<Chart> charts;
	for (const auto& family : families()) {
		const auto layout = std::make_shared<const Layout>(buildLayout(family));
		for (auto bpm = range.minBpm; bpm <= range.maxBpm;
			 bpm += std::max(1, range.stepBpm)) {
			charts.push_back(buildChart(family, layout, bpm, sha1Hex));
		}
	}
	return charts;
}

auto
indexCatalog(std::vector<Chart> charts) -> CatalogIndex
{
	CatalogIndex index;
	index.charts = std::move(charts);
	index.byKey.reserve(index.charts.size());
	for (std::size_t i = 0; i < index.charts.size(); ++i) {
		// A chart built without a hash function has no key to be found by.
		if (!index.charts[i].chartKey.empty()) {
			index.byKey.emplace(index.charts[i].chartKey, i);
		}
	}
	return index;
}

auto
findChart(const CatalogIndex& index, const std::string& chartKey)
  -> const Chart*
{
	const auto found = index.byKey.find(chartKey);
	if (found == index.byKey.end() || found->second >= index.charts.size()) {
		return nullptr;
	}
	return &index.charts[found->second];
}

auto
chartFolderName(const std::string& pillarId, const std::string& hand, int bpm)
  -> std::string
{
	return pillarId + "-" + hand + "-" + zeroPadded(bpm, 3);
}

auto
chartFolderName(const Chart& chart) -> std::string
{
	return chartFolderName(chart.pillarId, chart.hand, chart.bpm);
}

} // namespace Benchmark
