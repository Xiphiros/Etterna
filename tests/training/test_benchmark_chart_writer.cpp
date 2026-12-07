// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/Models/Training/BenchmarkChartWriter.cpp
//
// Standalone test of the benchmark chart writer: the header text, the steps
// type, and the note rows of the 1060 charts of the first catalog that are
// scored on presses alone against tests/training/benchmark_keys.tsv and
// tests/training/benchmark_keys_added.tsv for the 795 four-key charts and
// tests/training/benchmark_keys_7k.tsv for the 265 seven-key ones. The 1431
// charts of the first catalog that hold long notes are written with every head
// paired with its tail and the rows of their layout, and their note rows are
// checked against tests/training/benchmark_keys_long.tsv. The 9275 charts
// appended after those 2491 are checked, tap charts and long note charts, in
// the same way against tests/training/benchmark_keys_appended.tsv. Run from the
// repository root.

#include "Etterna/Models/Training/BenchmarkChartWriter.h"
#include "Etterna/Models/Training/TrainingAttemptEvaluator.h"
#include "sha1_for_tests.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void
check(bool ok, const std::string& what)
{
	if (!ok) {
		++failures;
		std::printf("FAIL: %s\n", what.c_str());
	}
}

template<typename A, typename B>
void
checkEqual(const A& got, const B& want, const std::string& what)
{
	if (!(got == want)) {
		++failures;
		std::ostringstream out;
		out << "FAIL: " << what << ": got [" << got << "] want [" << want
			<< "]";
		std::printf("%s\n", out.str().c_str());
	}
}

using Key = std::tuple<std::string, std::string, int>;

struct FixtureRow
{
	std::string notesSha1;
	int noteLines = 0;
};

auto
loadFixtureFile(const std::string& path, std::map<Key, FixtureRow>& rows)
  -> size_t
{
	const auto before = rows.size();
	std::ifstream in(path);
	check(in.is_open(), "fixture opens: " + path);
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		std::vector<std::string> fields;
		std::istringstream stream(line);
		std::string field;
		while (std::getline(stream, field, '\t')) {
			fields.push_back(field);
		}
		if (fields.size() != 6) {
			check(false, "fixture row has 6 fields: " + line);
			continue;
		}
		FixtureRow row;
		row.notesSha1 = fields[4];
		row.noteLines = std::stoi(fields[5]);
		rows[Key(fields[0], fields[1], std::stoi(fields[2]))] = row;
	}
	return rows.size() - before;
}

/* Reads the seven-key reference file, or the long note one, which ends in the
 * same three columns, into rows keyed by chart key. The center-key hand cell
 * may be empty, so the fields are split on every tab. */
auto
loadSevenKeyFixture(const std::string& path,
					std::map<std::string, FixtureRow>& rows) -> size_t
{
	std::ifstream in(path);
	check(in.is_open(), "fixture opens: " + path);
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		std::vector<std::string> fields;
		size_t from = 0;
		while (true) {
			const auto tab = line.find('\t', from);
			fields.push_back(line.substr(from, tab - from));
			if (tab == std::string::npos) {
				break;
			}
			from = tab + 1;
		}
		if (fields.size() != 8) {
			check(false, "seven-key fixture row has 8 fields: " + line);
			continue;
		}
		FixtureRow row;
		row.notesSha1 = fields[6];
		row.noteLines = std::stoi(fields[7]);
		rows[fields[5]] = row;
	}
	return rows.size();
}

/* Reads the list of the charts appended after the first catalog into rows
 * keyed by chart key: ten tab-separated fields, of which the key, the notes
 * hash and the note lines are read. The center-key hand cell may be empty. */
auto
loadAppendedFixture(const std::string& path,
					std::map<std::string, FixtureRow>& rows) -> size_t
{
	std::ifstream in(path);
	check(in.is_open(), "fixture opens: " + path);
	std::string line;
	size_t listed = 0;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		std::vector<std::string> fields;
		size_t from = 0;
		while (true) {
			const auto tab = line.find('\t', from);
			fields.push_back(line.substr(from, tab - from));
			if (tab == std::string::npos) {
				break;
			}
			from = tab + 1;
		}
		if (fields.size() != 10) {
			check(false, "appended fixture row has 10 fields: " + line);
			continue;
		}
		FixtureRow row;
		row.notesSha1 = fields[6];
		row.noteLines = std::stoi(fields[7]);
		check(rows.emplace(fields[5], row).second,
			  "appended fixture key once: " + fields[5]);
		++listed;
	}
	return listed;
}

auto
splitLines(const std::string& text) -> std::vector<std::string>
{
	std::vector<std::string> lines;
	std::string current;
	for (const auto c : text) {
		if (c == '\n') {
			lines.push_back(current);
			current.clear();
		} else {
			current += c;
		}
	}
	if (!current.empty()) {
		lines.push_back(current);
	}
	return lines;
}

auto
trimmed(const std::string& text) -> std::string
{
	const auto first = text.find_first_not_of(" \t\r");
	if (first == std::string::npos) {
		return "";
	}
	const auto last = text.find_last_not_of(" \t\r");
	return text.substr(first, last - first + 1);
}

/* The note rows of a chart file as the fixture defines them: every line after
 * the five header lines that follow "#NOTES:", up to but not including the
 * closing ";", each trimmed, joined with "\n" and ending in "\n". */
auto
noteRowsText(const std::string& sm, int& lineCount) -> std::string
{
	const auto lines = splitLines(sm);
	size_t start = lines.size();
	for (size_t i = 0; i < lines.size(); ++i) {
		if (trimmed(lines[i]) == "#NOTES:") {
			start = i + 1 + 5;
			break;
		}
	}
	std::string text;
	lineCount = 0;
	for (auto i = start; i < lines.size(); ++i) {
		const auto line = trimmed(lines[i]);
		if (line == ";") {
			return text;
		}
		text += line;
		text += '\n';
		++lineCount;
	}
	check(false, "chart text has a closing semicolon");
	return text;
}

/* The offset line of a chart file. The evaluator places the notes of a play
 * judged with timed releases against the beat-0 offset it assumes
 * (Training::chartBeatZeroOffsetSeconds), so the offset every file is written
 * with has to be that constant; the line is built from it here, so a change of
 * either one alone fails the checks that use it. */
auto
offsetLine() -> std::string
{
	char digits[64];
	std::snprintf(digits,
				  sizeof(digits),
				  "%.6f",
				  Training::chartBeatZeroOffsetSeconds);
	return std::string("#OFFSET:") + digits + ";\n";
}

void
testHeader()
{
	Benchmark::ChartFileOptions options;
	options.artist = "Artist";
	options.credit = "Credit";
	options.musicFile = "click.ogg";
	options.description = "Desc";
	const std::vector<std::string> rows = { "0000", "1000", "0100" };
	const auto text =
	  Benchmark::writeChartFile("Left Trill 065 BPM", 65, rows, options);
	const std::string want = std::string("#TITLE:Left Trill 065 BPM;\n"
										 "#SUBTITLE:;\n"
										 "#ARTIST:Artist;\n"
										 "#CREDIT:Credit;\n"
										 "#MUSIC:click.ogg;\n") +
							 offsetLine() +
							 "#SAMPLESTART:0.000;\n"
							 "#SAMPLELENGTH:10.000;\n"
							 "#SELECTABLE:YES;\n"
							 "#BPMS:0.000=65.000;\n"
							 "#STOPS:;\n"
							 "\n"
							 "#NOTES:\n"
							 "     dance-single:\n"
							 "     Desc:\n"
							 "     Challenge:\n"
							 "     1:\n"
							 "     0.000,0.000,0.000,0.000,0.000:\n"
							 "0000\n"
							 "1000\n"
							 "0100\n"
							 ";\n";
	checkEqual(text, want, "complete chart text");

	options.difficulty = "Hard";
	options.meter = 12;
	const auto other = Benchmark::writeChartFile("T", 300, rows, options);
	check(other.find("     Hard:\n     12:\n") != std::string::npos,
		  "difficulty and meter are parameters");
	check(other.find("#BPMS:0.000=300.000;\n") != std::string::npos,
		  "tempo is written with three decimals");

	Benchmark::ChartFileOptions rough;
	rough.artist = "a;b\nc";
	rough.credit = "x\\";
	rough.description = "#d:e;f";
	const auto escaped = Benchmark::writeChartFile("t:t;t", 60, rows, rough);
	check(escaped.find("#TITLE:t\\:t\\;t;\n") != std::string::npos,
		  "colon and semicolon in a title are escaped");
	check(escaped.find("#ARTIST:a\\;b c;\n") != std::string::npos,
		  "line break in an artist becomes a space");
	check(escaped.find("#CREDIT:x\\\\;\n") != std::string::npos,
		  "a trailing backslash keeps the closing semicolon");
	check(escaped.find("     \\#d\\:e\\;f:\n") != std::string::npos,
		  "hash, colon and semicolon in a description are escaped");
}

void
testStepsType()
{
	Benchmark::ChartFileOptions options;
	options.description = "Desc";
	const std::vector<std::string> wide = { "0000000", "1010101", "0001000" };
	const auto text = Benchmark::writeChartFile(
	  "Two-Hand Bracket 7K 065 BPM", 65, wide, options, "kb7-single");
	check(text.find("#NOTES:\n     kb7-single:\n     Desc:\n") !=
			std::string::npos,
		  "the steps type is a parameter");
	check(text.find("dance-single") == std::string::npos,
		  "a seven-key file does not name the four-key type");
	const std::string tail = "0000000\n1010101\n0001000\n;\n";
	check(text.size() >= tail.size() &&
			text.compare(text.size() - tail.size(), tail.size(), tail) == 0,
		  "seven-character rows are written as given");

	// The four-argument form is the four-key file.
	check(Benchmark::writeChartFile("T", 60, wide, options) ==
			Benchmark::writeChartFile("T", 60, wide, options, "dance-single"),
		  "the default steps type is dance-single");
}

void
testBadInput()
{
	Benchmark::ChartFileOptions options;
	Benchmark::Chart empty;
	const auto text = Benchmark::writeChartFile(empty, options);
	check(text.find("#NOTES:\n") != std::string::npos && text.size() >= 2 &&
			text.substr(text.size() - 2) == ";\n",
		  "a chart without a layout writes a chart without rows");
}

void
testNoteRows()
{
	std::vector<std::string> rows;
	for (auto i = 0; i < 33; ++i) {
		rows.push_back(i % 2 == 0 ? "1000" : "0100");
	}
	const auto text = Benchmark::writeNoteRows(rows);
	const auto lines = splitLines(text);
	// 33 rows, two separators between three bars, closing semicolon.
	checkEqual(lines.size(), size_t(33 + 2 + 1), "line count of three bars");
	if (lines.size() == 36) {
		checkEqual(lines[16], ",", "separator after the first bar");
		checkEqual(lines[33], ",", "separator after the second bar");
		checkEqual(lines[35], ";", "closing line");
	}
	checkEqual(Benchmark::writeNoteRows({}), ";\n", "no rows");

	std::string oneBar;
	for (auto i = 0; i < 16; ++i) {
		oneBar += "0000\n";
	}
	checkEqual(Benchmark::writeNoteRows(std::vector<std::string>(16, "0000")),
			   oneBar + ";\n",
			   "one bar has no separator");
}

// The charts at the lowest tempo are ordinary files: a four-key and a
// seven-key one carry the tempo, the steps type and the same note rows as the
// chart of their family at 60 BPM.
void
testLowestTempoFiles(const std::vector<Benchmark::Chart>& catalog,
					 const Benchmark::ChartFileOptions& options)
{
	const std::vector<std::pair<std::string, std::string>> wanted = {
		{ "4k", "dance-single" },
		{ "7k", "kb7-single" },
	};
	for (const auto& [keyMode, stepsType] : wanted) {
		const Benchmark::Chart* slow = nullptr;
		const Benchmark::Chart* base = nullptr;
		for (const auto& chart : catalog) {
			if (chart.keyMode != keyMode) {
				continue;
			}
			if (slow == nullptr && chart.bpm == 40) {
				slow = &chart;
			}
			if (slow != nullptr && base == nullptr && chart.bpm == 60 &&
				chart.pillarId == slow->pillarId && chart.hand == slow->hand &&
				chart.centerKeyHand == slow->centerKeyHand) {
				base = &chart;
			}
		}
		check(slow != nullptr && base != nullptr,
			  "a chart at 40 and at 60 BPM in " + keyMode);
		if (slow == nullptr || base == nullptr || slow->layout == nullptr) {
			continue;
		}
		const auto sm = Benchmark::writeChartFile(*slow, options);
		check(sm.find("#BPMS:0.000=40.000;\n") != std::string::npos,
			  "tempo tag at 40 BPM in " + keyMode);
		check(sm.find("     " + stepsType + ":\n") != std::string::npos,
			  "steps type at 40 BPM in " + keyMode);
		check(sm.size() > 0 && sm.compare(sm.size() - 3, 3, "\n;\n") == 0,
			  "the file at 40 BPM ends its notes in " + keyMode);
		int slowLines = 0;
		int baseLines = 0;
		const auto slowNotes = noteRowsText(sm, slowLines);
		const auto baseNotes =
		  noteRowsText(Benchmark::writeChartFile(*base, options), baseLines);
		check(!slowNotes.empty() && slowNotes == baseNotes,
			  "the notes at 40 BPM equal those at 60 BPM in " + keyMode);
		checkEqual(slowLines, baseLines, "note lines at 40 BPM in " + keyMode);
		check(slow->chartKey != base->chartKey,
			  "the chart key depends on the tempo in " + keyMode);
	}
}

/* True when, in every column, each '2' is followed by exactly one '3' before
 * any other note in that column, a '3' closes an open '2', and no hold is open
 * at the end: the way the .sm reader pairs heads with tails. */
auto
holdsArePaired(const std::vector<std::string>& rows) -> bool
{
	const auto width = rows.empty() ? size_t(0) : rows.front().size();
	std::vector<bool> open(width, false);
	for (const auto& row : rows) {
		if (row.size() != width) {
			return false;
		}
		for (size_t col = 0; col < width; ++col) {
			const auto cell = row[col];
			if (cell == Benchmark::holdHeadCell) {
				if (open[col]) {
					return false;
				}
				open[col] = true;
			} else if (cell == Benchmark::holdTailCell) {
				if (!open[col]) {
					return false;
				}
				open[col] = false;
			} else if (cell != Benchmark::emptyCell && open[col]) {
				return false;
			}
		}
	}
	return std::none_of(open.begin(), open.end(), [](bool b) { return b; });
}

void
testHoldPairing()
{
	check(!holdsArePaired({ "2000", "0100", "3000", "2010" }),
		  "a hold left open at the end is not paired");
	check(holdsArePaired({ "2000", "0100", "3000", "2010", "3010" }),
		  "a closed hold and a tap on another key are paired");
	check(holdsArePaired({ "2000", "3000", "2000", "3000" }),
		  "a hold may start on the row after a tail");
	check(holdsArePaired({ "1000", "0100" }), "taps only are paired");
	check(holdsArePaired({}), "no rows are paired");
	check(!holdsArePaired({ "3000" }), "a tail without a head");
	check(!holdsArePaired({ "2000", "2000", "3000" }), "a second head");
	check(!holdsArePaired({ "2000", "1000", "3000" }), "a tap inside a hold");
	check(!holdsArePaired({ "2000", "3000", "3000" }), "a second tail");
	check(!holdsArePaired({ "2000", "300" }), "rows of different widths");
}

// The rows of a chart with long notes reach the file as they are, and every
// head has its tail.
void
testLongNoteChartText(const Benchmark::ChartFileOptions& options)
{
	struct Case
	{
		std::string label;
		std::string keyMode;
		std::string loop;
		int bars;
	};
	const std::vector<Case> cases = {
		{ "four keys", "4k", "{1:7}.2.3.2..", 2 },
		{ "four keys, chord", "4k", "{1:4}[34].......", 1 },
		{ "seven keys, center key", "7k", "{4:4}[17].......", 1 },
	};
	for (const auto& c : cases) {
		Benchmark::FamilyDef family;
		family.pillarId = "holdtest";
		family.hand = "both";
		family.titleStem = "Test";
		family.leadInBars = 1;
		family.keyMode = c.keyMode;
		family.sections = { { "a", 1, c.loop, c.bars } };
		const auto chart =
		  Benchmark::buildChart(family,
								std::make_shared<const Benchmark::Layout>(
								  Benchmark::buildLayout(family)),
								90,
								sha1_for_tests::sha1Hex);
		check(chart.layout != nullptr, "layout of " + c.label);
		if (chart.layout == nullptr) {
			continue;
		}
		const auto& rows = chart.layout->rows;
		const auto sm = Benchmark::writeChartFile(chart, options);

		int lineCount = 0;
		std::vector<std::string> fileRows;
		for (const auto& line : splitLines(noteRowsText(sm, lineCount))) {
			if (line != ",") {
				fileRows.push_back(line);
			}
		}
		check(fileRows == rows, "the file holds the rows of " + c.label);
		// One line per row, and a separator between two bars.
		checkEqual(lineCount,
				   static_cast<int>(rows.size()) +
					 static_cast<int>(rows.size()) / Benchmark::rowsPerBar - 1,
				   "note lines of " + c.label);
		check(holdsArePaired(fileRows),
			  "every head has its tail in " + c.label);

		int heads = 0;
		int tails = 0;
		for (const auto& row : fileRows) {
			heads += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdHeadCell));
			tails += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdTailCell));
		}
		check(heads > 0, "the file of " + c.label + " has a long note");
		checkEqual(heads, tails, "heads and tails of " + c.label);
		// The tail is a cell of the file and not a note of the chart.
		int stored = 0;
		for (const auto& row : fileRows) {
			stored += static_cast<int>(
			  row.size() -
			  static_cast<size_t>(
				std::count(row.begin(), row.end(), Benchmark::emptyCell)) -
			  static_cast<size_t>(
				std::count(row.begin(), row.end(), Benchmark::holdTailCell)));
		}
		checkEqual(stored, chart.totalNotes, "notes of the chart " + c.label);
	}
}

} // namespace

int
main()
{
	testHeader();
	testNoteRows();
	testStepsType();
	testBadInput();
	testHoldPairing();

	std::map<Key, FixtureRow> fixture;
	checkEqual(loadFixtureFile("tests/training/benchmark_keys.tsv", fixture),
			   size_t(583),
			   "rows of the first reference file");
	checkEqual(
	  loadFixtureFile("tests/training/benchmark_keys_added.tsv", fixture),
	  size_t(212),
	  "rows of the second reference file");
	checkEqual(fixture.size(), size_t(795), "fixture row count");
	std::map<std::string, FixtureRow> sevenKeyFixture;
	checkEqual(loadSevenKeyFixture("tests/training/benchmark_keys_7k.tsv",
								   sevenKeyFixture),
			   size_t(265),
			   "rows of the seven-key reference file");
	std::map<std::string, FixtureRow> longNoteFixture;
	checkEqual(loadSevenKeyFixture("tests/training/benchmark_keys_long.tsv",
								   longNoteFixture),
			   size_t(1431),
			   "rows of the long note reference file");
	std::map<std::string, FixtureRow> appendedFixture;
	checkEqual(loadAppendedFixture("tests/training/benchmark_keys_appended.tsv",
								   appendedFixture),
			   size_t(9275),
			   "rows of the appended reference file");

	Benchmark::ChartFileOptions options;
	options.artist = "Artist";
	options.credit = "Credit";
	options.musicFile = "click.ogg";
	options.description = "Desc";

	const auto catalog = Benchmark::buildCatalog(sha1_for_tests::sha1Hex);
	// The first 2491 charts have their own key lists; the 9275 after them have
	// the appended one.
	constexpr size_t firstCatalogCharts = 1060 + 1431;
	checkEqual(catalog.size(), firstCatalogCharts + 9275, "catalog size");
	size_t fourKeyFiles = 0;
	size_t sevenKeyFiles = 0;
	size_t longNoteFiles = 0;
	size_t appendedTapFiles = 0;
	size_t appendedLongNoteFiles = 0;
	for (size_t index = 0; index < catalog.size(); ++index) {
		const auto& chart = catalog[index];
		const bool appended = index >= firstCatalogCharts;
		const auto sm = Benchmark::writeChartFile(chart, options);
		check(sm == Benchmark::writeChartFile(chart, options),
			  "deterministic output of " + chart.title);
		check(sm.find("#TITLE:" + chart.title + ";\n") == 0,
			  "title tag of " + chart.title);
		check(sm.find("#BPMS:0.000=" + std::to_string(chart.bpm) + ".000;\n") !=
				std::string::npos,
			  "tempo tag of " + chart.title);
		check(sm.find(offsetLine()) != std::string::npos,
			  "offset tag of " + chart.title);

		int lineCount = 0;
		const auto notes = noteRowsText(sm, lineCount);
		const auto* keyMode = Benchmark::findKeyMode(chart.keyMode);
		check(keyMode != nullptr, "key mode of " + chart.title);
		if (keyMode == nullptr || chart.layout == nullptr) {
			continue;
		}
		// The steps type is the first line after "#NOTES:", and every note row
		// is as wide as the key mode.
		const auto notesHeader =
		  "#NOTES:\n     " + keyMode->stepsType + ":\n     Desc:\n";
		check(sm.find(notesHeader) != std::string::npos,
			  "steps type of " + chart.title);
		for (const auto& row : chart.layout->rows) {
			if (row.size() != static_cast<size_t>(keyMode->columns)) {
				check(false, "row width in " + chart.title);
				break;
			}
		}
		check(holdsArePaired(chart.layout->rows),
			  "holds are paired in " + chart.title);

		if (chart.scoring == RulesetEngine::Family::Wife3Ln) {
			// A chart that holds long notes: the file holds the rows of the
			// layout as they are, with every head paired with its tail, and
			// its key mode's steps type.
			++(appended ? appendedLongNoteFiles : longNoteFiles);
			std::vector<std::string> fileRows;
			for (const auto& line : splitLines(notes)) {
				if (line != ",") {
					fileRows.push_back(line);
				}
			}
			check(fileRows == chart.layout->rows,
				  "the file holds the rows of " + chart.title);
			check(holdsArePaired(fileRows),
				  "every head has its tail in the file of " + chart.title);
			checkEqual(
			  lineCount,
			  static_cast<int>(fileRows.size()) +
				static_cast<int>(fileRows.size()) / Benchmark::rowsPerBar - 1,
			  "note lines of " + chart.title);
			check(notes.find(Benchmark::holdHeadCell) != std::string::npos,
				  "the file of " + chart.title + " has a long note");
			// The key list pins the note rows as the tap lists do, which the
			// chart key does not: it reads no empty row. A missing row is
			// printed whole, ready to be added to the list.
			const auto notesSha1 = sha1_for_tests::sha1Hex(notes);
			const auto& pins = appended ? appendedFixture : longNoteFixture;
			const auto found = pins.find(chart.chartKey);
			if (found == pins.end()) {
				check(false,
					  "no pinned row, add: " + chart.pillarId + "\t" +
						chart.hand + "\t" + chart.keyMode + "\t" +
						chart.centerKeyHand + "\t" + std::to_string(chart.bpm) +
						"\t" + chart.chartKey + "\t" + notesSha1 + "\t" +
						std::to_string(lineCount));
				continue;
			}
			checkEqual(lineCount,
					   found->second.noteLines,
					   "pinned note lines of " + chart.title);
			checkEqual(notesSha1,
					   found->second.notesSha1,
					   "pinned notes sha1 of " + chart.title);
			continue;
		}

		if (chart.keyMode == "4k") {
			++(appended ? appendedTapFiles : fourKeyFiles);
			// The file of a four-key chart is the four-key text, unchanged by
			// the key mode.
			check(sm == Benchmark::writeChartFile(
						  chart.title, chart.bpm, chart.layout->rows, options),
				  "four-key file text of " + chart.title);
			check(sm.find("dance-single") != std::string::npos &&
					sm.find("kb7") == std::string::npos,
				  "four-key steps type of " + chart.title);
			// A chart of the first catalog is pinned by pillar, hand and tempo;
			// two of the later ones share those with a first version.
			const auto found =
			  fixture.find(Key(chart.pillarId, chart.hand, chart.bpm));
			const FixtureRow* pin = nullptr;
			if (appended) {
				const auto listed = appendedFixture.find(chart.chartKey);
				pin = listed == appendedFixture.end() ? nullptr
													  : &listed->second;
			} else {
				pin = found == fixture.end() ? nullptr : &found->second;
			}
			check(pin != nullptr, "fixture row exists for " + chart.title);
			if (pin == nullptr) {
				continue;
			}
			checkEqual(
			  lineCount, pin->noteLines, "note lines of " + chart.title);
			checkEqual(sha1_for_tests::sha1Hex(notes),
					   pin->notesSha1,
					   "notes sha1 of " + chart.title);
		} else {
			++(appended ? appendedTapFiles : sevenKeyFiles);
			check(sm.find("kb7-single") != std::string::npos &&
					sm.find("dance-single") == std::string::npos,
				  "seven-key steps type of " + chart.title);
			const auto& pins = appended ? appendedFixture : sevenKeyFixture;
			const auto found = pins.find(chart.chartKey);
			check(found != pins.end(),
				  "seven-key fixture row exists for " + chart.title);
			if (found == pins.end()) {
				continue;
			}
			checkEqual(lineCount,
					   found->second.noteLines,
					   "note lines of " + chart.title);
			checkEqual(sha1_for_tests::sha1Hex(notes),
					   found->second.notesSha1,
					   "notes sha1 of " + chart.title);
		}
	}
	checkEqual(fourKeyFiles, size_t(795), "four-key files");
	checkEqual(sevenKeyFiles, size_t(265), "seven-key files");
	checkEqual(longNoteFiles, size_t(1431), "long note files");
	checkEqual(appendedTapFiles, size_t(42 * 53), "appended tap files");
	checkEqual(appendedLongNoteFiles, size_t(133 * 53), "appended long files");

	testLowestTempoFiles(catalog, options);
	testLongNoteChartText(options);

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
