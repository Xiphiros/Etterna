// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
// sources: src/Etterna/Models/Training/BenchmarkChartWriter.cpp
//
// Standalone test of the benchmark chart writer: the header text, the steps
// type, and the note rows of all 1060 charts against
// tests/training/benchmark_keys.tsv and tests/training/benchmark_keys_added.tsv
// for the 795 four-key charts and tests/training/benchmark_keys_7k.tsv for the
// 265 seven-key ones. Run from the repository root.

#include "Etterna/Models/Training/BenchmarkChartWriter.h"
#include "sha1_for_tests.h"

#include <cstdio>
#include <fstream>
#include <map>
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

/* Reads the seven-key reference file into rows keyed by chart key. The
 * center-key hand cell may be empty, so the fields are split on every tab. */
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
	const std::string want = "#TITLE:Left Trill 065 BPM;\n"
							 "#SUBTITLE:;\n"
							 "#ARTIST:Artist;\n"
							 "#CREDIT:Credit;\n"
							 "#MUSIC:click.ogg;\n"
							 "#OFFSET:0.000000;\n"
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

} // namespace

int
main()
{
	testHeader();
	testNoteRows();
	testStepsType();
	testBadInput();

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

	Benchmark::ChartFileOptions options;
	options.artist = "Artist";
	options.credit = "Credit";
	options.musicFile = "click.ogg";
	options.description = "Desc";

	const auto catalog = Benchmark::buildCatalog(sha1_for_tests::sha1Hex);
	checkEqual(catalog.size(), size_t(1060), "catalog size");
	size_t fourKeyFiles = 0;
	size_t sevenKeyFiles = 0;
	for (const auto& chart : catalog) {
		const auto sm = Benchmark::writeChartFile(chart, options);
		check(sm == Benchmark::writeChartFile(chart, options),
			  "deterministic output of " + chart.title);
		check(sm.find("#TITLE:" + chart.title + ";\n") == 0,
			  "title tag of " + chart.title);
		check(sm.find("#BPMS:0.000=" + std::to_string(chart.bpm) + ".000;\n") !=
				std::string::npos,
			  "tempo tag of " + chart.title);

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

		if (chart.keyMode == "4k") {
			++fourKeyFiles;
			// The file of a four-key chart is the four-key text, unchanged by
			// the key mode.
			check(sm == Benchmark::writeChartFile(
						  chart.title, chart.bpm, chart.layout->rows, options),
				  "four-key file text of " + chart.title);
			check(sm.find("dance-single") != std::string::npos &&
					sm.find("kb7") == std::string::npos,
				  "four-key steps type of " + chart.title);
			const auto found =
			  fixture.find(Key(chart.pillarId, chart.hand, chart.bpm));
			check(found != fixture.end(),
				  "fixture row exists for " + chart.title);
			if (found == fixture.end()) {
				continue;
			}
			checkEqual(lineCount,
					   found->second.noteLines,
					   "note lines of " + chart.title);
			checkEqual(sha1_for_tests::sha1Hex(notes),
					   found->second.notesSha1,
					   "notes sha1 of " + chart.title);
		} else {
			++sevenKeyFiles;
			check(sm.find("kb7-single") != std::string::npos &&
					sm.find("dance-single") == std::string::npos,
				  "seven-key steps type of " + chart.title);
			const auto found = sevenKeyFixture.find(chart.chartKey);
			check(found != sevenKeyFixture.end(),
				  "seven-key fixture row exists for " + chart.title);
			if (found == sevenKeyFixture.end()) {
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

	testLowestTempoFiles(catalog, options);

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
