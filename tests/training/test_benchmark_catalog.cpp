// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the benchmark catalog: the key modes, the loop parser, the
// layout, and the chart keys against tests/training/benchmark_keys.tsv,
// tests/training/benchmark_keys_added.tsv and, for the seven-key charts,
// tests/training/benchmark_keys_7k.tsv. The families that hold long notes, and
// their charts, follow the tap families in the catalog and have their own
// checks and the key list tests/training/benchmark_keys_long.tsv. Those 47
// families are the first of the table and their 2491 charts the first of the
// catalog; they stay exactly as they are. The families appended after them are
// checked against tests/training/benchmark_keys_appended.tsv, written by a
// model of the catalog that does not share the engine's code. Run from the
// repository root.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "sha1_for_tests.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

int failures = 0;

// The table starts with the 47 families of the first catalog: the 20 that are
// scored on presses alone, then the 27 that hold long notes. The families
// appended after them are 175; every family has a chart at each of the 53
// tempos.
constexpr size_t tempoCount = 53;
constexpr size_t tapFamilyCount = 20;
constexpr size_t tapChartCount = tapFamilyCount * tempoCount;
constexpr size_t longNoteFamilyCount = 27;
constexpr size_t longNoteChartCount = longNoteFamilyCount * tempoCount;
constexpr size_t builtFamilyCount = tapFamilyCount + longNoteFamilyCount;
constexpr size_t builtChartCount = tapChartCount + longNoteChartCount;
constexpr size_t appendedFamilyCount = 175;
constexpr size_t appendedChartCount = appendedFamilyCount * tempoCount;
constexpr size_t allFamilyCount = builtFamilyCount + appendedFamilyCount;
constexpr size_t allChartCount = builtChartCount + appendedChartCount;
static_assert(allFamilyCount == 222 && allChartCount == 11766,
			  "the catalog holds 222 families and 11766 charts");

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
	std::string chartKey;
	std::string notesSha1;
	int noteLines = 0;
};

/* Reads one reference file into rows and returns how many chart rows it
 * held. The first six pillars live in benchmark_keys.tsv, the pillars added
 * later in benchmark_keys_added.tsv. */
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
		row.chartKey = fields[3];
		row.notesSha1 = fields[4];
		row.noteLines = std::stoi(fields[5]);
		rows[Key(fields[0], fields[1], std::stoi(fields[2]))] = row;
	}
	return rows.size() - before;
}

void
testSha1Helper()
{
	checkEqual(sha1_for_tests::sha1Hex(""),
			   "da39a3ee5e6b4b0d3255bfef95601890afd80709",
			   "sha1 of empty input");
	checkEqual(sha1_for_tests::sha1Hex("abc"),
			   "a9993e364706816aba3e25717850c26c9cd0d89d",
			   "sha1 of abc");
	checkEqual(sha1_for_tests::sha1Hex("abcdbcdecdefdefgefghfghighijhijkijkljkl"
									   "mklmnlmnomnopnopq"),
			   "84983e441c3bd26ebaae4aa1f95129e5e54670f1",
			   "sha1 of the two-block FIPS vector");

	// Lengths around the padding boundaries: 55 fits one block, 56 needs a
	// second, 64 is a whole block, 119 ends the second block's data area.
	const std::map<size_t, std::string> repeatedA = {
		{ 55, "c1c8bbdc22796e28c0e15163d20899b65621d65a" },
		{ 56, "c2db330f6083854c99d4b5bfb6e8f29f201be699" },
		{ 63, "03f09f5b158a7a8cdad920bddc29b81c18a551f5" },
		{ 64, "0098ba824b5c16427bd7a1122a5a442a25ec644d" },
		{ 119, "ee971065aaa017e0632a8ca6c77bb3bf8b1dfc56" },
	};
	for (const auto& [length, digest] : repeatedA) {
		checkEqual(sha1_for_tests::sha1Hex(std::string(length, 'a')),
				   digest,
				   "sha1 of " + std::to_string(length) + " letters a");
	}
}

void
testParseLoop()
{
	using Rows = std::vector<std::string>;
	checkEqual(Benchmark::parseLoop("21").size(), size_t(2), "trill rows");
	check(Benchmark::parseLoop("21") == Rows({ "0100", "1000" }),
		  "single taps map digit n to column n-1");
	check(Benchmark::parseLoop("212.") ==
			Rows({ "0100", "1000", "0100", "0000" }),
		  "a dot is an empty row");
	check(Benchmark::parseLoop("[12]2[12]1") ==
			Rows({ "1100", "0100", "1100", "1000" }),
		  "brackets make one chord row");
	check(Benchmark::parseLoop("[34]") == Rows({ "0011" }),
		  "chord in the right columns");
	check(Benchmark::parseLoop("[]") == Rows({ "0000" }),
		  "an empty chord is an empty row");
	check(Benchmark::parseLoop("[1234]") == Rows({ "1111" }),
		  "a four-column chord");
	check(Benchmark::parseLoop("[1") == Rows({ "1000" }),
		  "an unterminated chord runs to the end");
	check(Benchmark::parseLoop("[1]]") == Rows({ "1000" }),
		  "a stray closing bracket adds no row");
	check(Benchmark::parseLoop("[5 9 0 3]") == Rows({ "0010" }),
		  "characters that name no column inside a chord are skipped");
	check(Benchmark::parseLoop("5 0 9 x") == Rows(),
		  "characters that name no column outside a chord are skipped");
	check(Benchmark::parseLoop("1 2\t3").size() == 3,
		  "whitespace between taps is skipped");
	check(Benchmark::parseLoop("").empty(), "empty text has no rows");
	check(Benchmark::parseLoop("11") == Rows({ "1000", "1000" }),
		  "repeated digits are repeated rows");

	// The width is a parameter; four columns are the default.
	check(Benchmark::parseLoop("[1357][246]", 7) ==
			Rows({ "1010101", "0101010" }),
		  "seven-column chords");
	check(Benchmark::parseLoop("7.1", 7) ==
			Rows({ "0000001", "0000000", "1000000" }),
		  "seven-column singles and an empty row");
	check(Benchmark::parseLoop("7") == Rows(),
		  "key 7 names no column of the default four");
	check(Benchmark::parseLoop("[1357]") == Rows({ "1010" }),
		  "keys beyond the width are skipped in a four-column chord");
	check(Benchmark::parseLoop("[1357]", 4) == Benchmark::parseLoop("[1357]"),
		  "the default width is four");
	check(Benchmark::parseLoop("1.", 3) == Rows({ "100", "000" }),
		  "a three-column row is three characters");
	check(Benchmark::parseLoop("19", 20) == Rows({ "100000000", "000000001" }),
		  "a row is at most nine columns wide");
	check(Benchmark::parseLoop("1", 0).empty(), "a width of zero names no key");
}

void
testKeyModes()
{
	const auto& modes = Benchmark::keyModes();
	checkEqual(modes.size(), size_t(2), "key mode count");
	if (modes.size() != 2) {
		return;
	}
	checkEqual(modes[0].id, "4k", "first key mode id");
	checkEqual(modes[0].columns, 4, "four-key columns");
	checkEqual(modes[0].stepsType, "dance-single", "four-key steps type");
	check(modes[0].leftColumns == std::vector<int>({ 0, 1 }),
		  "four-key left hand");
	check(modes[0].rightColumns == std::vector<int>({ 2, 3 }),
		  "four-key right hand");
	checkEqual(modes[0].centerColumn, -1, "four-key mode has no center column");
	checkEqual(modes[1].id, "7k", "second key mode id");
	checkEqual(modes[1].columns, 7, "seven-key columns");
	checkEqual(modes[1].stepsType, "kb7-single", "seven-key steps type");
	check(modes[1].leftColumns == std::vector<int>({ 0, 1, 2 }),
		  "seven-key left hand");
	check(modes[1].rightColumns == std::vector<int>({ 4, 5, 6 }),
		  "seven-key right hand");
	checkEqual(modes[1].centerColumn, 3, "seven-key center column");
	checkEqual(Benchmark::columnCount,
			   modes[0].columns,
			   "the four-key width constant");

	const auto* four = Benchmark::findKeyMode("4k");
	const auto* seven = Benchmark::findKeyMode("7k");
	check(four == &modes[0], "lookup of the four-key mode");
	check(seven == &modes[1], "lookup of the seven-key mode");
	check(Benchmark::findKeyMode("") == nullptr, "an empty id is no key mode");
	check(Benchmark::findKeyMode("5k") == nullptr, "an unknown id");
	check(Benchmark::findKeyMode("4K") == nullptr, "ids are lowercase");
	checkEqual(Benchmark::fourKeyModeId, "4k", "four-key id constant");
	checkEqual(Benchmark::sevenKeyModeId, "7k", "seven-key id constant");

	// Every column belongs to exactly one hand or is the center column.
	for (const auto& mode : modes) {
		std::vector<int> owners(static_cast<size_t>(mode.columns), 0);
		for (const auto col : mode.leftColumns) {
			check(col >= 0 && col < mode.columns, "left column in " + mode.id);
			if (col >= 0 && col < mode.columns) {
				++owners[static_cast<size_t>(col)];
			}
		}
		for (const auto col : mode.rightColumns) {
			check(col >= 0 && col < mode.columns, "right column in " + mode.id);
			if (col >= 0 && col < mode.columns) {
				++owners[static_cast<size_t>(col)];
			}
		}
		if (mode.centerColumn >= 0 && mode.centerColumn < mode.columns) {
			++owners[static_cast<size_t>(mode.centerColumn)];
		}
		for (size_t col = 0; col < owners.size(); ++col) {
			checkEqual(owners[col],
					   1,
					   "owners of column " + std::to_string(col) + " in " +
						 mode.id);
		}
	}

	// Defaults of the two types: four-key, no center-key dependence.
	const Benchmark::FamilyDef family;
	checkEqual(family.keyMode, "4k", "a family is four-key by default");
	checkEqual(family.centerKeyHand, "", "a family has no center-key hand");
	const Benchmark::Chart chart;
	checkEqual(chart.keyMode, "4k", "a chart is four-key by default");
	checkEqual(chart.centerKeyHand, "", "a chart has no center-key hand");
}

void
testLayoutOfSyntheticFamily()
{
	Benchmark::FamilyDef family;
	family.pillarId = "p";
	family.hand = "left";
	family.titleStem = "Left P";
	family.leadInBars = 2;
	family.restBars = 1;
	family.sections = { { "a", 1, "[12]2.", 1 }, { "b", 2, "1", 1 } };
	const auto layout = Benchmark::buildLayout(family);

	// 2 lead-in bars + 1 + 1 rest + 1 = 5 bars.
	checkEqual(layout.rows.size(), size_t(5 * 16), "synthetic row count");
	checkEqual(layout.sections.size(), size_t(2), "synthetic section count");
	if (layout.sections.size() != 2) {
		return;
	}
	checkEqual(
	  layout.sections[0].firstRow, 32, "first section starts after lead-in");
	checkEqual(layout.sections[0].rowCount, 16, "first section length");
	checkEqual(
	  layout.sections[1].firstRow, 64, "second section starts after rest");
	checkEqual(layout.sections[1].startNoteRow, 64 * 12, "note row start");
	checkEqual(layout.sections[1].endNoteRow, 80 * 12, "note row end");
	// "[12]2." over 16 rows: 5 full repetitions (15 rows) plus one chord row.
	// Taps: 5 * 3 + 2 = 17; the second section adds 16.
	checkEqual(layout.notes.size(), size_t(17 + 16), "synthetic note count");
	checkEqual(layout.rows[32], "1100", "loop starts with its first row");
	checkEqual(
	  layout.rows[32 + 15], "1100", "loop is cut where the section ends");
	checkEqual(layout.rows[32 + 16], "0000", "rest row between sections");

	family.sections = { { "empty", 1, "", 1 } };
	family.leadInBars = 0;
	const auto emptyLoop = Benchmark::buildLayout(family);
	checkEqual(
	  emptyLoop.rows.size(), size_t(16), "empty loop still fills the section");
	checkEqual(emptyLoop.notes.size(), size_t(0), "empty loop has no notes");

	family.sections.clear();
	check(Benchmark::buildLayout(family).rows.empty(),
		  "a family without sections has no rows");

	// A seven-key family has rows of seven characters, and its loop digits run
	// up to 7.
	family.keyMode = "7k";
	family.leadInBars = 1;
	family.restBars = 0;
	family.sections = { { "wide", 1, "[17]4", 1 } };
	const auto wide = Benchmark::buildLayout(family);
	checkEqual(wide.rows.size(), size_t(32), "seven-key synthetic row count");
	if (wide.rows.size() == 32) {
		checkEqual(wide.rows[0], "0000000", "seven-key lead-in row");
		checkEqual(wide.rows[16], "1000001", "seven-key chord row");
		checkEqual(wide.rows[17], "0001000", "seven-key center key");
		checkEqual(wide.rows[30], "1000001", "seven-key last chord row");
		checkEqual(wide.rows[31], "0001000", "seven-key last row");
	}
	// 8 repetitions of a two-tap chord and a single.
	checkEqual(wide.notes.size(), size_t(8 * 2 + 8), "seven-key note count");
	for (const auto& note : wide.notes) {
		check(note.col == 0 || note.col == 3 || note.col == 6,
			  "seven-key note column " + std::to_string(note.col));
	}

	// An unknown key mode has no rows, whatever its sections say.
	family.keyMode = "9k";
	const auto unknown = Benchmark::buildLayout(family);
	check(unknown.rows.empty() && unknown.sections.empty() &&
			unknown.notes.empty(),
		  "an unknown key mode has no layout");
	const auto unknownChart =
	  Benchmark::buildChart(family,
							std::make_shared<const Benchmark::Layout>(unknown),
							60,
							sha1_for_tests::sha1Hex);
	checkEqual(unknownChart.keyMode, "9k", "a chart keeps its family's mode");
}

// A family names the ruleset family its plays are scored with and its charts
// carry it. Of the first 47 families the first twenty score on presses alone
// and the 27 after them, which hold long notes, score with timed releases. Of
// the families after those, the ones that hold a long note score with timed
// releases and the others on presses alone.
void
testScoringFamily()
{
	const auto& families = Benchmark::families();
	for (size_t f = 0; f < families.size(); ++f) {
		auto holdsLongNote = f >= tapFamilyCount;
		if (f >= builtFamilyCount) {
			holdsLongNote = false;
			for (const auto& section : families[f].sections) {
				holdsLongNote =
				  holdsLongNote || section.loop.find('{') != std::string::npos;
			}
		}
		const auto want = holdsLongNote ? RulesetEngine::Family::Wife3Ln
										: RulesetEngine::Family::Wife3;
		check(families[f].scoring == want,
			  "family " + families[f].titleStem + " has its scoring family");
	}
	const auto charts = Benchmark::buildCatalog(Benchmark::Sha1HexFn());
	for (size_t i = 0; i < charts.size(); ++i) {
		auto want = families[i / tempoCount].scoring;
		if (i < builtChartCount) {
			want = i < tapChartCount ? RulesetEngine::Family::Wife3
									 : RulesetEngine::Family::Wife3Ln;
		}
		check(charts[i].scoring == want,
			  "chart " + charts[i].title + " has its scoring family");
	}
	check(Benchmark::FamilyDef{}.scoring == RulesetEngine::Family::Wife3,
		  "a default family is scored as Wife3");
	check(Benchmark::Chart{}.scoring == RulesetEngine::Family::Wife3,
		  "a default chart is scored as Wife3");

	Benchmark::FamilyDef family;
	family.pillarId = "held";
	family.hand = "left";
	family.titleStem = "Held";
	family.leadInBars = 1;
	family.restBars = 1;
	family.sections = { { "holds", 1, "{1:4}2.......", 2 } };
	family.scoring = RulesetEngine::Family::Wife3Ln;
	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	const auto chart =
	  Benchmark::buildChart(family, layout, 120, sha1_for_tests::sha1Hex);
	check(chart.scoring == RulesetEngine::Family::Wife3Ln,
		  "a chart carries the scoring family of its family");
	const auto keyless = Benchmark::buildChart(family, nullptr, 120, {});
	check(keyless.scoring == RulesetEngine::Family::Wife3Ln,
		  "a chart without a layout carries the scoring family too");
}

void
testKeyPreimage()
{
	std::string seen;
	const Benchmark::Sha1HexFn recorder = [&](const std::string& bytes) {
		seen = bytes;
		return std::string("digest");
	};
	const std::vector<std::string> rows = {
		"0000", "1000", "0100", "0000", "1100"
	};
	checkEqual(Benchmark::computeChartKey(rows, 180, recorder),
			   "Xdigest",
			   "key is X plus the digest");
	checkEqual(seen,
			   "100018001001801100180",
			   "preimage is row then tempo, empty rows skipped");

	Benchmark::computeChartKey(rows, 65, recorder);
	checkEqual(seen, "100065010065110065", "preimage at a two-digit tempo");

	Benchmark::computeChartKey({ "1000" }, 300, recorder);
	checkEqual(seen, "1000300", "preimage at a three-digit tempo");

	Benchmark::computeChartKey({ "0000", "0000" }, 120, recorder);
	checkEqual(seen, "", "a chart of empty rows hashes the empty text");

	// Rows are hashed as they are, whatever their width.
	Benchmark::computeChartKey(
	  { "0000000", "1010000", "0001000" }, 65, recorder);
	checkEqual(seen,
			   "101000065"
			   "000100065",
			   "preimage of seven-character rows");
}

void
testBadInput()
{
	const std::vector<std::string> rows = { "1000" };
	checkEqual(Benchmark::computeChartKey(rows, 60, Benchmark::Sha1HexFn()),
			   "",
			   "an empty hash function gives an empty key");

	const auto& family = Benchmark::families().front();
	const auto noLayout =
	  Benchmark::buildChart(family, nullptr, 60, sha1_for_tests::sha1Hex);
	checkEqual(noLayout.chartKey, "", "a chart without a layout has no key");
	checkEqual(noLayout.totalNotes, 0, "a chart without a layout has no notes");
	checkEqual(noLayout.title,
			   "Left Trill 060 BPM",
			   "title of a chart without a layout");

	const auto layout =
	  std::make_shared<const Benchmark::Layout>(Benchmark::buildLayout(family));
	const auto noHash =
	  Benchmark::buildChart(family, layout, 60, Benchmark::Sha1HexFn());
	checkEqual(noHash.chartKey, "", "a chart built without a hash has no key");
	checkEqual(
	  noHash.totalNotes, 1024, "a chart built without a hash keeps its notes");

	const auto keyless =
	  Benchmark::indexCatalog(Benchmark::buildCatalog(Benchmark::Sha1HexFn()));
	checkEqual(
	  keyless.byKey.size(), size_t(0), "charts without keys are not indexed");
	check(Benchmark::findChart(keyless, "") == nullptr,
		  "the empty key finds no chart in a keyless catalog");
}

void
testIndexAndFolders(const std::vector<Benchmark::Chart>& catalog,
					const std::map<Key, FixtureRow>& fixture)
{
	const auto index = Benchmark::indexCatalog(catalog);
	checkEqual(index.charts.size(), catalog.size(), "indexed chart count");
	checkEqual(index.byKey.size(), allChartCount, "indexed key count");

	for (const auto& entry : fixture) {
		const auto* chart = Benchmark::findChart(index, entry.second.chartKey);
		check(chart != nullptr, "key found: " + entry.second.chartKey);
		if (chart == nullptr) {
			continue;
		}
		check(Key(chart->pillarId, chart->hand, chart->bpm) == entry.first,
			  "key maps to pillar, hand and tempo: " + entry.second.chartKey);
	}
	check(Benchmark::findChart(index, "Xnot-a-key") == nullptr, "unknown key");
	check(Benchmark::findChart(index, "") == nullptr, "empty key");
	check(Benchmark::findChart(Benchmark::CatalogIndex(), "X") == nullptr,
		  "lookup in an empty index");

	std::set<std::string> folders;
	for (const auto& chart : catalog) {
		const auto folder = Benchmark::chartFolderName(chart);
		check(folders.insert(folder).second, "duplicate folder " + folder);
		check(!folder.empty(), "folder name is not empty");
		for (const auto c : folder) {
			check((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-',
				  "folder character in " + folder);
		}
		checkEqual(folder,
				   Benchmark::chartFolderName(chart.keyMode,
											  chart.pillarId,
											  chart.hand,
											  chart.centerKeyHand,
											  chart.bpm,
											  chart.version),
				   "folder name depends on its parts");
		if (chart.keyMode == "4k") {
			checkEqual(folder,
					   Benchmark::chartFolderName(
						 chart.pillarId, chart.hand, chart.bpm, chart.version),
					   "four-key folder depends on pillar, hand, tempo and "
					   "version");
		} else {
			check(folder.rfind(chart.keyMode + "-", 0) == 0,
				  "folder starts with the key mode: " + folder);
		}
	}
	checkEqual(folders.size(), allChartCount, "distinct folder names");
	checkEqual(Benchmark::chartFolderName("trill", "left", 65),
			   "trill-left-065",
			   "folder name shape");
	checkEqual(Benchmark::chartFolderName("trill", "left", 40),
			   "trill-left-040",
			   "folder name at the lowest tempo");
	checkEqual(Benchmark::chartFolderName("handoff", "both", 300),
			   "handoff-both-300",
			   "folder name at the top tempo");
	checkEqual(Benchmark::chartFolderName("4k", "trill", "left", "", 65),
			   "trill-left-065",
			   "the four-key folder name keeps its shape");
	checkEqual(Benchmark::chartFolderName("4k", "trill", "left", "right", 65),
			   "trill-left-065",
			   "a four-key folder name ignores the center-key hand");
	checkEqual(
	  Benchmark::chartFolderName("7k", "bracket7k", "left", "right", 85),
	  "7k-bracket7k-left-center-right-085",
	  "folder name of a seven-key family with a center-key hand");
	checkEqual(
	  Benchmark::chartFolderName("7k", "twohandbracket7k", "both", "", 300),
	  "7k-twohandbracket7k-both-300",
	  "folder name of a seven-key family without one");

	// The folder name is independent of the title text.
	auto retitled = catalog.front();
	retitled.title = "Another title";
	checkEqual(Benchmark::chartFolderName(retitled),
			   Benchmark::chartFolderName(catalog.front()),
			   "folder name ignores the title");
}

auto
splitRows(const std::string& text) -> std::vector<std::string>
{
	std::vector<std::string> rows;
	std::istringstream stream(text);
	std::string row;
	while (stream >> row) {
		rows.push_back(row);
	}
	return rows;
}

struct ExpectedSection
{
	std::string name;
	int half;
	/* The first two bars of the section, 32 rows, derived by hand from the
	 * approved loop. Every loop of the section divides 32, so the rest of the
	 * section repeats these rows. */
	std::string firstTwoBars;
};

struct ExpectedFamily
{
	std::string pillarId;
	std::string hand;
	std::string titleStem;
	int notes;
	std::vector<ExpectedSection> sections;
};

// Written by hand from the approved loops, not from the catalog, so a changed
// loop fails here even when its chart keys are re-pinned.
auto
expectedAddedFamilies() -> std::vector<ExpectedFamily>
{
	return {
		// Anchors: 12131413 and 21232423.
		{ "anchor",
		  "left",
		  "Left Anchors",
		  512,
		  { { "Key 1 repeats",
			  1,
			  "1000 0100 1000 0010 1000 0001 1000 0010 "
			  "1000 0100 1000 0010 1000 0001 1000 0010 "
			  "1000 0100 1000 0010 1000 0001 1000 0010 "
			  "1000 0100 1000 0010 1000 0001 1000 0010" },
			{ "Key 2 repeats",
			  2,
			  "0100 1000 0100 0010 0100 0001 0100 0010 "
			  "0100 1000 0100 0010 0100 0001 0100 0010 "
			  "0100 1000 0100 0010 0100 0001 0100 0010 "
			  "0100 1000 0100 0010 0100 0001 0100 0010" } } },
		// Anchors: 43424142 and 34313231.
		{ "anchor",
		  "right",
		  "Right Anchors",
		  512,
		  { { "Key 4 repeats",
			  1,
			  "0001 0010 0001 0100 0001 1000 0001 0100 "
			  "0001 0010 0001 0100 0001 1000 0001 0100 "
			  "0001 0010 0001 0100 0001 1000 0001 0100 "
			  "0001 0010 0001 0100 0001 1000 0001 0100" },
			{ "Key 3 repeats",
			  2,
			  "0010 0001 0010 1000 0010 0100 0010 1000 "
			  "0010 0001 0010 1000 0010 0100 0010 1000 "
			  "0010 0001 0010 1000 0010 0100 0010 1000 "
			  "0010 0001 0010 1000 0010 0100 0010 1000" } } },
		// Jumptrills: [12][34], [13][24], [14][23], [34][12].
		{ "jumptrill",
		  "both",
		  "Jumptrills",
		  2048,
		  { { "Hand against hand",
			  1,
			  "1100 0011 1100 0011 1100 0011 1100 0011 "
			  "1100 0011 1100 0011 1100 0011 1100 0011 "
			  "1100 0011 1100 0011 1100 0011 1100 0011 "
			  "1100 0011 1100 0011 1100 0011 1100 0011" },
			{ "Split",
			  1,
			  "1010 0101 1010 0101 1010 0101 1010 0101 "
			  "1010 0101 1010 0101 1010 0101 1010 0101 "
			  "1010 0101 1010 0101 1010 0101 1010 0101 "
			  "1010 0101 1010 0101 1010 0101 1010 0101" },
			{ "Outer against inner",
			  2,
			  "1001 0110 1001 0110 1001 0110 1001 0110 "
			  "1001 0110 1001 0110 1001 0110 1001 0110 "
			  "1001 0110 1001 0110 1001 0110 1001 0110 "
			  "1001 0110 1001 0110 1001 0110 1001 0110" },
			{ "Hand against hand, right hand first",
			  2,
			  "0011 1100 0011 1100 0011 1100 0011 1100 "
			  "0011 1100 0011 1100 0011 1100 0011 1100 "
			  "0011 1100 0011 1100 0011 1100 0011 1100 "
			  "0011 1100 0011 1100 0011 1100 0011 1100" } } },
		// Two-hand trills: 13, 24, 41, 32.
		{ "twohandtrill",
		  "both",
		  "Two-Hand Trills",
		  1024,
		  { { "Keys 1 and 3",
			  1,
			  "1000 0010 1000 0010 1000 0010 1000 0010 "
			  "1000 0010 1000 0010 1000 0010 1000 0010 "
			  "1000 0010 1000 0010 1000 0010 1000 0010 "
			  "1000 0010 1000 0010 1000 0010 1000 0010" },
			{ "Keys 2 and 4",
			  1,
			  "0100 0001 0100 0001 0100 0001 0100 0001 "
			  "0100 0001 0100 0001 0100 0001 0100 0001 "
			  "0100 0001 0100 0001 0100 0001 0100 0001 "
			  "0100 0001 0100 0001 0100 0001 0100 0001" },
			{ "Keys 4 and 1",
			  2,
			  "0001 1000 0001 1000 0001 1000 0001 1000 "
			  "0001 1000 0001 1000 0001 1000 0001 1000 "
			  "0001 1000 0001 1000 0001 1000 0001 1000 "
			  "0001 1000 0001 1000 0001 1000 0001 1000" },
			{ "Keys 3 and 2",
			  2,
			  "0010 0100 0010 0100 0010 0100 0010 0100 "
			  "0010 0100 0010 0100 0010 0100 0010 0100 "
			  "0010 0100 0010 0100 0010 0100 0010 0100 "
			  "0010 0100 0010 0100 0010 0100 0010 0100" } } },
	};
}

void
testAddedFamilies(const std::vector<Benchmark::Chart>& catalog)
{
	const auto expectedFamilies = expectedAddedFamilies();
	for (const auto& expected : expectedFamilies) {
		const auto label = expected.titleStem;
		// The first version of the family: two of these pillars have a second
		// version after the long note families.
		const Benchmark::FamilyDef* family = nullptr;
		for (const auto& candidate : Benchmark::families()) {
			if (candidate.pillarId == expected.pillarId &&
				candidate.hand == expected.hand && candidate.version == 1) {
				family = &candidate;
			}
		}
		check(family != nullptr, "family exists: " + label);
		if (family == nullptr) {
			continue;
		}
		checkEqual(
		  family->titleStem, expected.titleStem, "title stem of " + label);
		checkEqual(family->leadInBars, 1, "lead-in bars of " + label);
		checkEqual(family->restBars, 0, "rest bars of " + label);
		checkEqual(family->sections.size(),
				   expected.sections.size(),
				   "sections of " + label);

		const auto layout = Benchmark::buildLayout(*family);
		const auto sectionCount = expected.sections.size();
		const auto totalRows = static_cast<size_t>(
		  (1 + 16 * static_cast<int>(sectionCount)) * Benchmark::rowsPerBar);
		checkEqual(layout.rows.size(), totalRows, "row count of " + label);
		checkEqual(layout.sections.size(), sectionCount, "spans of " + label);
		checkEqual(static_cast<int>(layout.notes.size()),
				   expected.notes,
				   "note count of " + label);
		if (layout.sections.size() != sectionCount ||
			layout.rows.size() != totalRows) {
			continue;
		}

		// The lead-in bar is empty.
		for (size_t r = 0; r < 16; ++r) {
			checkEqual(layout.rows[r], "0000", "lead-in row in " + label);
		}

		int notesPerHalf[3] = {};
		for (size_t s = 0; s < sectionCount; ++s) {
			const auto& want = expected.sections[s];
			const auto& span = layout.sections[s];
			const auto where = label + " section " + want.name;
			checkEqual(span.name, want.name, "name of " + where);
			checkEqual(span.half, want.half, "half of " + where);
			checkEqual(span.firstRow,
					   16 + static_cast<int>(s) * 256,
					   "first row of " + where);
			checkEqual(span.rowCount, 256, "row count of " + where);

			// No rest bar between sections: the next section starts on the row
			// right after the last row of this one.
			if (s + 1 < sectionCount) {
				checkEqual(span.firstRow + span.rowCount,
						   layout.sections[s + 1].firstRow,
						   "no gap after " + where);
			} else {
				checkEqual(span.firstRow + span.rowCount,
						   static_cast<int>(layout.rows.size()),
						   "no rest bar after " + where);
			}

			const auto firstTwoBars = splitRows(want.firstTwoBars);
			checkEqual(
			  firstTwoBars.size(), size_t(32), "literal rows of " + where);
			if (firstTwoBars.size() != 32) {
				continue;
			}
			for (size_t n = 0; n < 256; ++n) {
				const auto row =
				  layout.rows[static_cast<size_t>(span.firstRow) + n];
				const auto& literal = firstTwoBars[n % 32];
				if (row != literal) {
					checkEqual(row,
							   literal,
							   "row " + std::to_string(n) + " of " + where);
					break;
				}
			}
		}

		// Notes: each tap row has exactly the columns of its row text, in the
		// section's half, on the engine's row grid.
		std::vector<std::string> fromNotes(layout.rows.size(), "0000");
		for (const auto& note : layout.notes) {
			const auto row = static_cast<size_t>(note.noteRow / 12);
			check(note.noteRow % 12 == 0 && row < fromNotes.size(),
				  "note row grid in " + label);
			if (row >= fromNotes.size()) {
				continue;
			}
			fromNotes[row][static_cast<size_t>(note.col)] = '1';
			if (note.half >= 1 && note.half <= 2) {
				++notesPerHalf[note.half];
			}
		}
		check(fromNotes == layout.rows, "notes rebuild the rows of " + label);
		checkEqual(notesPerHalf[1] + notesPerHalf[2],
				   expected.notes,
				   "notes in both halves of " + label);
		checkEqual(
		  notesPerHalf[1], expected.notes / 2, "notes in half 1 of " + label);
		checkEqual(
		  notesPerHalf[2], expected.notes / 2, "notes in half 2 of " + label);

		// The catalog holds 53 charts of this family, folders named from
		// pillar, hand and tempo.
		int count = 0;
		for (const auto& chart : catalog) {
			if (chart.pillarId == expected.pillarId &&
				chart.hand == expected.hand && chart.version == 1) {
				++count;
				checkEqual(
				  chart.totalNotes, expected.notes, "chart notes of " + label);
			}
		}
		checkEqual(count, 53, "charts of " + label);
	}

	for (const auto& chart : catalog) {
		if (chart.pillarId == "anchor" && chart.hand == "left" &&
			chart.bpm == 65) {
			checkEqual(Benchmark::chartFolderName(chart),
					   "anchor-left-065",
					   "folder of the left anchors at 65");
			checkEqual(
			  chart.title, "Left Anchors 065 BPM", "title of the left anchors");
		}
		if (chart.pillarId == "twohandtrill" && chart.bpm == 300) {
			checkEqual(Benchmark::chartFolderName(chart),
					   chart.version == 1 ? "twohandtrill-both-300"
										  : "twohandtrill-both-v2-300",
					   "folder of the two-hand trills at 300");
		}
		if (chart.pillarId == "jumptrill" && chart.bpm == 60) {
			checkEqual(Benchmark::chartFolderName(chart),
					   chart.version == 1 ? "jumptrill-both-060"
										  : "jumptrill-both-v2-060",
					   "folder of the jumptrills at 60");
		}
	}
}

struct ExpectedSevenKeyFamily
{
	std::string pillarId;
	std::string hand;
	std::string centerKeyHand;
	std::string titleStem;
	int notes;
	/* The rows one repetition of each half's loop makes, written out by hand
	 * from each family's loop notation; the half repeats them for all 256
	 * rows. */
	std::vector<std::string> half1Period;
	std::vector<std::string> half2Period;
};

// Written by hand, not from the catalog, so a changed loop fails here even
// when its chart keys are re-pinned. A hand with the center key owned by the
// other hand plays keys 1+3 against key 2 (5+7 against 6); with the center key
// of its own it plays 1+3 against 2+4 (5+7 against 4+6).
auto
expectedSevenKeyFamilies() -> std::vector<ExpectedSevenKeyFamily>
{
	return {
		{ "bracket7k",
		  "left",
		  "right",
		  "Left Bracket 7K",
		  768,
		  { "1010000", "0100000" },
		  { "0100000", "1010000" } },
		{ "bracket7k",
		  "left",
		  "left",
		  "Left Bracket 7K Center",
		  1024,
		  { "1010000", "0101000" },
		  { "0101000", "1010000" } },
		{ "bracket7k",
		  "right",
		  "left",
		  "Right Bracket 7K",
		  768,
		  { "0000101", "0000010" },
		  { "0000010", "0000101" } },
		{ "bracket7k",
		  "right",
		  "right",
		  "Right Bracket 7K Center",
		  1024,
		  { "0000101", "0001010" },
		  { "0001010", "0000101" } },
		{ "twohandbracket7k",
		  "both",
		  "",
		  "Two-Hand Bracket 7K",
		  1792,
		  { "1010101", "0101010" },
		  { "0101010", "1010101" } },
	};
}

void
testSevenKeyFamilies(const Benchmark::CatalogIndex& index)
{
	const std::string empty(7, '0');
	const auto expectedFamilies = expectedSevenKeyFamilies();
	const auto& families = Benchmark::families();
	check(families.size() >= 15 + expectedFamilies.size(),
		  "the seven-key families follow the fifteen four-key ones");
	if (families.size() < 15 + expectedFamilies.size()) {
		return;
	}

	for (size_t f = 0; f < expectedFamilies.size(); ++f) {
		const auto& expected = expectedFamilies[f];
		const auto label = expected.titleStem;
		const auto& family = families[15 + f];
		checkEqual(family.pillarId, expected.pillarId, "pillar of " + label);
		checkEqual(family.hand, expected.hand, "hand of " + label);
		checkEqual(family.centerKeyHand,
				   expected.centerKeyHand,
				   "center-key hand of " + label);
		checkEqual(family.titleStem, expected.titleStem, "title stem " + label);
		checkEqual(family.keyMode, "7k", "key mode of " + label);
		checkEqual(family.leadInBars, 1, "lead-in bars of " + label);
		checkEqual(family.restBars, 1, "rest bars of " + label);
		checkEqual(family.sections.size(), size_t(2), "sections of " + label);
		if (family.sections.size() != 2) {
			continue;
		}
		checkEqual(
		  family.sections[0].name, "Odd keys first", "half 1 " + label);
		checkEqual(
		  family.sections[1].name, "Even keys first", "half 2 " + label);
		checkEqual(family.sections[0].half, 1, "half number 1 of " + label);
		checkEqual(family.sections[1].half, 2, "half number 2 of " + label);
		checkEqual(family.sections[0].bars, 16, "bars of half 1 of " + label);
		checkEqual(family.sections[1].bars, 16, "bars of half 2 of " + label);

		const auto layout = Benchmark::buildLayout(family);
		// 1 lead-in bar, 16, 1 rest bar, 16.
		checkEqual(
		  layout.rows.size(), size_t(34 * 16), "row count of " + label);
		checkEqual(layout.sections.size(), size_t(2), "spans of " + label);
		if (layout.rows.size() != 34 * 16 || layout.sections.size() != 2) {
			continue;
		}
		for (const auto& row : layout.rows) {
			if (row.size() != 7) {
				checkEqual(row.size(), size_t(7), "row width of " + label);
				break;
			}
		}
		for (size_t r = 0; r < 16; ++r) {
			checkEqual(layout.rows[r], empty, "lead-in row in " + label);
		}
		for (size_t r = 16 + 256; r < 16 + 256 + 16; ++r) {
			checkEqual(layout.rows[r], empty, "rest row in " + label);
		}
		checkEqual(layout.sections[0].firstRow, 16, "first row of half 1");
		checkEqual(layout.sections[0].rowCount, 256, "rows of half 1");
		checkEqual(layout.sections[1].firstRow, 16 + 256 + 16, "first row 2");
		checkEqual(layout.sections[1].rowCount, 256, "rows of half 2");
		checkEqual(layout.sections[0].half, 1, "span half 1 of " + label);
		checkEqual(layout.sections[1].half, 2, "span half 2 of " + label);

		const std::vector<std::string>* periods[2] = { &expected.half1Period,
													   &expected.half2Period };
		for (size_t s = 0; s < 2; ++s) {
			const auto& period = *periods[s];
			for (size_t n = 0; n < 256; ++n) {
				const auto row = layout.rows[static_cast<size_t>(
				  layout.sections[s].firstRow) + n];
				if (row != period[n % period.size()]) {
					checkEqual(row,
							   period[n % period.size()],
							   "row " + std::to_string(n) + " of half " +
								 std::to_string(s + 1) + " of " + label);
					break;
				}
			}
		}

		// Notes: the taps of the rows, on the engine's row grid, half by half.
		checkEqual(static_cast<int>(layout.notes.size()),
				   expected.notes,
				   "note count of " + label);
		std::vector<std::string> fromNotes(layout.rows.size(), empty);
		int notesPerHalf[3] = {};
		for (const auto& note : layout.notes) {
			const auto row = static_cast<size_t>(note.noteRow / 12);
			check(note.noteRow % 12 == 0 && row < fromNotes.size() &&
					note.col >= 0 && note.col < 7,
				  "note position in " + label);
			if (row >= fromNotes.size() || note.col < 0 || note.col >= 7) {
				continue;
			}
			fromNotes[row][static_cast<size_t>(note.col)] = '1';
			if (note.half >= 1 && note.half <= 2) {
				++notesPerHalf[note.half];
			}
		}
		check(fromNotes == layout.rows, "notes rebuild the rows of " + label);
		checkEqual(
		  notesPerHalf[1], expected.notes / 2, "half 1 notes " + label);
		checkEqual(
		  notesPerHalf[2], expected.notes / 2, "half 2 notes " + label);

		// A hand's family plays only its own columns, and the center column
		// when the center key is its own. The both-hands family plays all.
		for (const auto& note : layout.notes) {
			const auto leftPlays =
			  note.col <= 2 ||
			  (note.col == 3 && expected.centerKeyHand == "left");
			const auto rightPlays =
			  note.col >= 4 ||
			  (note.col == 3 && expected.centerKeyHand == "right");
			if (expected.hand == "left") {
				check(leftPlays, "left hand column in " + label);
			} else if (expected.hand == "right") {
				check(rightPlays, "right hand column in " + label);
			}
		}

		int count = 0;
		for (const auto& chart : index.charts) {
			// A title stem is a prefix of another ("Left Bracket 7K" and
			// "Left Bracket 7K Center"), so the whole title is compared.
			if (chart.keyMode != "7k" ||
				chart.title != Benchmark::chartTitle(family, chart.bpm)) {
				continue;
			}
			checkEqual(
			  chart.pillarId, expected.pillarId, "chart pillar " + label);
			checkEqual(chart.hand, expected.hand, "chart hand " + label);
			checkEqual(chart.centerKeyHand,
					   expected.centerKeyHand,
					   "chart center-key hand " + label);
			++count;
			checkEqual(
			  chart.totalNotes, expected.notes, "chart notes " + label);
			check(chart.layout != nullptr && chart.layout->rows == layout.rows,
				  "chart layout of " + chart.title);
		}
		checkEqual(count, 53, "charts of " + label);
	}
}

void
testCenterKeyLookup(const Benchmark::CatalogIndex& index)
{
	struct Query
	{
		std::string pillarId;
		std::string hand;
		std::string centerKeyHand;
		// Title stem of the family found, or empty for none.
		std::string want;
	};
	const std::vector<Query> queries = {
		{ "bracket7k", "left", "right", "Left Bracket 7K" },
		{ "bracket7k", "left", "left", "Left Bracket 7K Center" },
		{ "bracket7k", "right", "left", "Right Bracket 7K" },
		{ "bracket7k", "right", "right", "Right Bracket 7K Center" },
		{ "bracket7k", "left", "", "" },
		{ "bracket7k", "right", "", "" },
		{ "bracket7k", "left", "both", "" },
		{ "bracket7k", "both", "left", "" },
		{ "twohandbracket7k", "both", "left", "Two-Hand Bracket 7K" },
		{ "twohandbracket7k", "both", "right", "Two-Hand Bracket 7K" },
		{ "twohandbracket7k", "both", "", "Two-Hand Bracket 7K" },
		{ "twohandbracket7k", "left", "left", "" },
		{ "trill", "left", "", "Left Trill" },
		{ "trill", "left", "left", "Left Trill" },
		{ "trill", "right", "right", "Right Trill" },
		{ "handoff", "both", "left", "Handoff Rolls" },
		{ "bracket", "left", "right", "Left Bracket" },
		{ "bracket", "right", "", "Right Bracket" },
		{ "trill", "both", "", "" },
		{ "nope", "left", "left", "" },
	};
	for (const auto& q : queries) {
		const auto where =
		  q.pillarId + " " + q.hand + " owner [" + q.centerKeyHand + "]";
		const auto* family =
		  Benchmark::findFamily(q.pillarId, q.hand, q.centerKeyHand);
		if (q.want.empty()) {
			check(family == nullptr, "no family for " + where);
		} else {
			check(family != nullptr, "family for " + where);
			if (family != nullptr) {
				checkEqual(family->titleStem, q.want, "family for " + where);
			}
		}

		for (const auto bpm : { 40, 55, 60, 65, 300, 61, 305, 35, 58 }) {
			const auto* chart = Benchmark::findChartByCenterKey(
			  index, q.pillarId, q.hand, bpm, q.centerKeyHand);
			const auto atBpm = where + " at " + std::to_string(bpm);
			if (q.want.empty() || bpm == 61 || bpm == 305 || bpm == 35 ||
				bpm == 58) {
				check(chart == nullptr, "no chart for " + atBpm);
				continue;
			}
			check(chart != nullptr, "chart for " + atBpm);
			if (chart == nullptr) {
				continue;
			}
			checkEqual(chart->bpm, bpm, "tempo of the chart for " + atBpm);
			if (family != nullptr) {
				checkEqual(chart->title,
						   Benchmark::chartTitle(*family, bpm),
						   "title of the chart for " + atBpm);
			}
			check(Benchmark::findChart(index, chart->chartKey) == chart,
				  "the chart for " + atBpm + " is indexed by its key");
		}
	}
}

void
testSevenKeyFixture(const Benchmark::CatalogIndex& index)
{
	// key_mode, pillar, hand, center_key_hand, bpm, chart_key, notes_sha1,
	// note_lines. The center-key hand cell is empty for a family that does not
	// depend on it.
	std::ifstream in("tests/training/benchmark_keys_7k.tsv");
	check(in.is_open(), "the seven-key fixture opens");
	std::set<std::string> seen;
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
		const auto bpm = std::stoi(fields[4]);
		const auto* chart = Benchmark::findChart(index, fields[5]);
		check(chart != nullptr, "seven-key fixture key found: " + fields[5]);
		check(seen.insert(fields[5]).second, "fixture key once: " + fields[5]);
		if (chart == nullptr) {
			continue;
		}
		checkEqual(chart->keyMode, fields[0], "fixture key mode " + fields[5]);
		checkEqual(chart->pillarId, fields[1], "fixture pillar " + fields[5]);
		checkEqual(chart->hand, fields[2], "fixture hand " + fields[5]);
		checkEqual(
		  chart->centerKeyHand, fields[3], "fixture owner " + fields[5]);
		checkEqual(chart->bpm, bpm, "fixture tempo " + fields[5]);
	}
	checkEqual(seen.size(), size_t(265), "seven-key fixture rows");

	// Every seven-key chart of the first catalog scored on presses alone has
	// its row, and none shares a key with a four-key chart. The seven-key
	// charts that hold long notes have their rows in their own list, and the
	// charts appended later in theirs.
	size_t sevenKeyCharts = 0;
	for (size_t i = 0; i < tapChartCount && i < index.charts.size(); ++i) {
		const auto& chart = index.charts[i];
		if (chart.keyMode == "4k" ||
			chart.scoring != RulesetEngine::Family::Wife3) {
			continue;
		}
		++sevenKeyCharts;
		check(seen.count(chart.chartKey) == 1,
			  "fixture row exists for " + chart.title + " (" +
				chart.centerKeyHand + ")");
	}
	checkEqual(sevenKeyCharts, size_t(265), "seven-key charts in the catalog");
}

// Every family has a chart at each tempo from the lowest to the highest, in
// ascending order. The model test pins these numbers to the progression
// constants.
void
testTempoLadder(const std::vector<Benchmark::Chart>& catalog)
{
	const auto& range = Benchmark::tempoRange();
	checkEqual(range.minBpm, 40, "first tempo of the range");
	checkEqual(range.maxBpm, 300, "last tempo of the range");
	checkEqual(range.stepBpm, 5, "tempo step of the range");

	std::map<std::string, std::vector<int>> tempos;
	for (const auto& chart : catalog) {
		tempos[chart.keyMode + "/" + chart.pillarId + "/" + chart.hand + "/" +
			   chart.centerKeyHand + "/v" + std::to_string(chart.version)]
		  .push_back(chart.bpm);
	}
	checkEqual(tempos.size(), allFamilyCount, "families with charts");
	for (const auto& entry : tempos) {
		std::vector<int> want;
		for (int bpm = 40; bpm <= 300; bpm += 5) {
			want.push_back(bpm);
		}
		check(entry.second == want, "tempo ladder of " + entry.first);
	}
}

using Rows = std::vector<std::string>;
using Benchmark::LoopError;

void
testParseLongNotes()
{
	const auto accepts = [](const std::string& loop,
							const Rows& want,
							int columns = Benchmark::columnCount) {
		check(Benchmark::checkLoop(loop, columns) == LoopError::none,
			  "loop is accepted: " + loop);
		check(Benchmark::parseLoop(loop, columns) == want,
			  "rows of the loop " + loop);
	};
	const auto rejects = [](const std::string& loop,
							LoopError want,
							int columns = Benchmark::columnCount) {
		check(Benchmark::checkLoop(loop, columns) == want,
			  "loop is rejected for the expected reason: " + loop);
		check(Benchmark::parseLoop(loop, columns).empty(),
			  "a rejected loop has no rows: " + loop);
	};

	// A long note beside taps, and a long note pressed with a tap.
	accepts("{1:7}.2.3.2..",
			{ "2000", "0100", "0000", "0010", "0000", "0100", "0000", "3000" });
	accepts("{1:4}2.......",
			{ "2100", "0000", "0000", "0000", "3000", "0000", "0000", "0000" });
	// The head goes on the row of a rest, a tap or a chord, and several heads
	// may precede one cell.
	accepts("{1:7}{4:7}.2.3.2..",
			{ "2002", "0100", "0000", "0010", "0000", "0100", "0000", "3003" });
	accepts("{1:3}.2..", { "2000", "0100", "0000", "3000" });
	accepts("{1:3} .2..", { "2000", "0100", "0000", "3000" });
	accepts("{1:2}.{2:2}...", { "2000", "0200", "3000", "0300" });
	// A mirrored hand: the same shape on the right keys.
	accepts("{4:3}.3..", { "0002", "0010", "0000", "0003" });
	// The center key of the seven-key mode is a key like the others.
	accepts("{4:2}..[17]", { "0002000", "0000000", "1003001" }, 7);
	accepts("{7:3}....", { "0000002", "0000000", "0000000", "0000003" }, 7);
	// The tail may be the last row of the loop, and a length of one is a long
	// note.
	accepts(".{2:1}..", { "0000", "0200", "0300" });
	// A note may precede the head on its key, follow the tail, and the next
	// head may start on the row after a tail.
	accepts("1{1:2}...", { "1000", "2000", "0000", "3000" });
	accepts("{1:1}..1", { "2000", "3000", "1000" });
	accepts("{1:1}..{1:1}..", { "2000", "3000", "2000", "3000" });
	// A stray closing brace is a character that names nothing, like any other.
	accepts("2}1", { "0100", "1000" });

	rejects("{1:0}.2..", LoopError::zeroLength);
	rejects("{1:00}.2..", LoopError::zeroLength);
	rejects("{1:4}.2.", LoopError::tailOutsideLoop);
	rejects("{1:3}.2.", LoopError::tailOutsideLoop);
	rejects("{1:1}.", LoopError::tailOutsideLoop);
	rejects("{1:3}.1..", LoopError::keyBusy);
	rejects("{1:2}..1", LoopError::keyBusy);
	rejects("{1:2}1..", LoopError::keyBusy);
	rejects("{1:2}[12]..", LoopError::keyBusy);
	rejects("{1:2}.[13].", LoopError::keyBusy);
	rejects("{1:3}.{1:1}...", LoopError::keyBusy);
	rejects("{1:2}{1:3}....", LoopError::keyBusy);
	rejects("{1:1}.{1:1}.", LoopError::keyBusy);
	rejects("{1:3", LoopError::malformedLongNote);
	rejects("{1}.", LoopError::malformedLongNote);
	rejects("{1:}.", LoopError::malformedLongNote);
	rejects("{:3}.", LoopError::malformedLongNote);
	rejects("{x:3}.", LoopError::malformedLongNote);
	rejects("{1 :3}.", LoopError::malformedLongNote);
	rejects("{1:-1}.", LoopError::malformedLongNote);
	rejects("{1:2x}.", LoopError::malformedLongNote);
	rejects("{1:12345}.", LoopError::malformedLongNote);
	rejects("{5:3}....", LoopError::malformedLongNote);
	rejects("{8:3}....", LoopError::malformedLongNote, 7);
	rejects("{1:3}", LoopError::malformedLongNote);
	rejects("{1:3}  ", LoopError::malformedLongNote);
	rejects("2.{1:3}", LoopError::malformedLongNote);
	rejects("[{1:2}]", LoopError::malformedLongNote);

	check(Benchmark::parseLoop("{1:2}...", 0).empty(),
		  "a width of zero names no key for a long note");
	const Benchmark::NotePos tap{ 1, 24, 1 };
	checkEqual(tap.durationNoteRows, 0, "a tap has no duration");
}

void
testSectionRules()
{
	const auto check6 = [](int bars) {
		return Benchmark::checkSection({ "s", 1, "{1:2}.2.2..", bars });
	};
	// Six rows per repetition: only a whole number of them fits 16 rows per
	// bar.
	check(check6(3) == LoopError::none, "three bars hold eight repetitions");
	check(check6(0) == LoopError::none, "no bars cut nothing");
	check(check6(-1) == LoopError::none, "negative bars cut nothing");
	check(check6(1) == LoopError::partialRepetition,
		  "one bar would cut a long note");
	check(check6(2) == LoopError::partialRepetition,
		  "two bars would cut a long note");
	check(Benchmark::checkSection({ "s", 1, "{1:3}.2..", 1 }) ==
			LoopError::none,
		  "a loop of four rows fits a bar");
	check(Benchmark::checkSection({ "s", 1, "{1:7}.2.3.2..", 1 }) ==
			LoopError::none,
		  "a loop of eight rows fits a bar");
	// A tap-only loop may be cut where the section ends.
	check(Benchmark::checkSection({ "s", 1, "[12]12[12]21", 1 }) ==
			LoopError::none,
		  "a tap-only loop may be cut");
	check(Benchmark::checkSection({ "s", 1, "", 1 }) == LoopError::none,
		  "an empty loop is no error");
	check(Benchmark::checkSection({ "s", 1, "{1:0}.", 1 }) ==
			LoopError::zeroLength,
		  "a loop error is a section error");
	check(Benchmark::checkSection({ "s", 1, "{4:4}.....", 1 }, 7) ==
			LoopError::partialRepetition,
		  "five rows do not fit a bar in seven keys");
	check(Benchmark::checkSection({ "s", 1, "{4:4}.....", 5 }, 7) ==
			LoopError::none,
		  "five bars hold sixteen repetitions");

	// A family with a rejected section lays that section out as rest rows.
	Benchmark::FamilyDef family;
	family.pillarId = "p";
	family.hand = "left";
	family.titleStem = "Left P";
	family.sections = { { "cut", 1, "{1:2}.2.2..", 1 }, { "ok", 2, "21", 1 } };
	const auto layout = Benchmark::buildLayout(family);
	checkEqual(layout.rows.size(), size_t(32), "rows of a family with a cut");
	checkEqual(
	  layout.sections.size(), size_t(2), "spans of a family with a cut");
	if (layout.rows.size() == 32) {
		check(std::all_of(layout.rows.begin(),
						  layout.rows.begin() + 16,
						  [](const std::string& row) { return row == "0000"; }),
			  "a rejected section is rest rows");
		checkEqual(layout.rows[16], "0100", "the next section is laid out");
	}
	checkEqual(layout.notes.size(), size_t(16), "notes of the other section");
}

/* A long note of one loop repetition: the column, the loop row of its head, and
 * the rows to its tail (0 for a tap). */
struct LoopNote
{
	int col;
	int row;
	int length;
};

struct LongNoteCase
{
	std::string label;
	std::string keyMode;
	std::string hand;
	std::string loopA;
	Rows periodA;
	std::vector<LoopNote> notesA;
	std::string loopB;
	Rows periodB;
	std::vector<LoopNote> notesB;
};

/* The rows of one repetition: `given` by loop row, every other row empty. */
auto
periodOf(size_t length,
		 size_t columns,
		 const std::map<size_t, std::string>& given) -> Rows
{
	Rows rows(length, std::string(columns, '0'));
	for (const auto& [row, cells] : given) {
		rows[row] = cells;
	}
	return rows;
}

auto
longNoteCases() -> std::vector<LongNoteCase>
{
	return {
		{ "left 4k",
		  "4k",
		  "left",
		  "{1:7}.2.2.2..",
		  periodOf(8,
				   4,
				   { { 0, "2000" },
					 { 1, "0100" },
					 { 3, "0100" },
					 { 5, "0100" },
					 { 7, "3000" } }),
		  { { 0, 0, 7 }, { 1, 1, 0 }, { 1, 3, 0 }, { 1, 5, 0 } },
		  "{1:4}2.......",
		  periodOf(8, 4, { { 0, "2100" }, { 4, "3000" } }),
		  { { 0, 0, 4 }, { 1, 0, 0 } } },
		{ "right 4k",
		  "4k",
		  "right",
		  "{3:7}.4.4.4..",
		  periodOf(8,
				   4,
				   { { 0, "0020" },
					 { 1, "0001" },
					 { 3, "0001" },
					 { 5, "0001" },
					 { 7, "0030" } }),
		  { { 2, 0, 7 }, { 3, 1, 0 }, { 3, 3, 0 }, { 3, 5, 0 } },
		  "{3:4}4.......",
		  periodOf(8, 4, { { 0, "0021" }, { 4, "0030" } }),
		  { { 2, 0, 4 }, { 3, 0, 0 } } },
		{ "both 4k",
		  "4k",
		  "both",
		  "{1:7}.2.3.2..",
		  periodOf(8,
				   4,
				   { { 0, "2000" },
					 { 1, "0100" },
					 { 3, "0010" },
					 { 5, "0100" },
					 { 7, "3000" } }),
		  { { 0, 0, 7 }, { 1, 1, 0 }, { 2, 3, 0 }, { 1, 5, 0 } },
		  "{1:4}[34].......",
		  periodOf(8, 4, { { 0, "2011" }, { 4, "3000" } }),
		  { { 0, 0, 4 }, { 2, 0, 0 }, { 3, 0, 0 } } },
		{ "left 7k",
		  "7k",
		  "left",
		  "{1:7}.2.3.2..",
		  periodOf(8,
				   7,
				   { { 0, "2000000" },
					 { 1, "0100000" },
					 { 3, "0010000" },
					 { 5, "0100000" },
					 { 7, "3000000" } }),
		  { { 0, 0, 7 }, { 1, 1, 0 }, { 2, 3, 0 }, { 1, 5, 0 } },
		  "{1:4}2.......",
		  periodOf(8, 7, { { 0, "2100000" }, { 4, "3000000" } }),
		  { { 0, 0, 4 }, { 1, 0, 0 } } },
		{ "right 7k",
		  "7k",
		  "right",
		  "{5:7}.6.7.6..",
		  periodOf(8,
				   7,
				   { { 0, "0000200" },
					 { 1, "0000010" },
					 { 3, "0000001" },
					 { 5, "0000010" },
					 { 7, "0000300" } }),
		  { { 4, 0, 7 }, { 5, 1, 0 }, { 6, 3, 0 }, { 5, 5, 0 } },
		  "{7:4}6.......",
		  periodOf(8, 7, { { 0, "0000012" }, { 4, "0000003" } }),
		  { { 5, 0, 0 }, { 6, 0, 4 } } },
		// The center key holds, and both hands play around it.
		{ "both 7k",
		  "7k",
		  "both",
		  "{4:7}.2.6.2..",
		  periodOf(8,
				   7,
				   { { 0, "0002000" },
					 { 1, "0100000" },
					 { 3, "0000010" },
					 { 5, "0100000" },
					 { 7, "0003000" } }),
		  { { 3, 0, 7 }, { 1, 1, 0 }, { 5, 3, 0 }, { 1, 5, 0 } },
		  "{4:4}[17].......",
		  periodOf(8, 7, { { 0, "1002001" }, { 4, "0003000" } }),
		  { { 0, 0, 0 }, { 3, 0, 4 }, { 6, 0, 0 } } },
	};
}

void
testLongNoteLayout()
{
	for (const auto& c : longNoteCases()) {
		const auto label = "family " + c.label;
		Benchmark::FamilyDef family;
		family.pillarId = "holdtest";
		family.hand = c.hand;
		family.titleStem = "Test " + c.label;
		family.leadInBars = 1;
		family.restBars = 1;
		family.keyMode = c.keyMode;
		family.sections = { { "a", 1, c.loopA, 2 }, { "b", 2, c.loopB, 2 } };
		const auto* keyMode = Benchmark::findKeyMode(c.keyMode);
		check(keyMode != nullptr, "key mode of " + label);
		if (keyMode == nullptr) {
			continue;
		}
		const auto columns = static_cast<size_t>(keyMode->columns);
		const std::string empty(columns, '0');
		for (const auto* loop : { &c.loopA, &c.loopB }) {
			check(Benchmark::checkLoop(*loop, keyMode->columns) ==
					LoopError::none,
				  "loop of " + label + " is accepted");
		}
		for (const auto& section : family.sections) {
			check(Benchmark::checkSection(section, keyMode->columns) ==
					LoopError::none,
				  "section " + section.name + " of " + label + " is accepted");
		}
		check(Benchmark::parseLoop(c.loopA, keyMode->columns) == c.periodA,
			  "rows of the first loop of " + label);
		check(Benchmark::parseLoop(c.loopB, keyMode->columns) == c.periodB,
			  "rows of the second loop of " + label);

		const auto layout = Benchmark::buildLayout(family);
		// 1 lead-in bar, 2, 1 rest bar, 2.
		checkEqual(layout.rows.size(), size_t(6 * 16), "row count of " + label);
		checkEqual(layout.sections.size(), size_t(2), "spans of " + label);
		if (layout.rows.size() != 6 * 16 || layout.sections.size() != 2) {
			continue;
		}
		checkEqual(
		  layout.sections[0].firstRow, 16, "first row of a in " + label);
		checkEqual(layout.sections[0].rowCount, 32, "rows of a in " + label);
		checkEqual(layout.sections[0].startNoteRow,
				   16 * 12,
				   "first note row of a in " + label);
		checkEqual(layout.sections[0].endNoteRow,
				   48 * 12,
				   "end note row of a in " + label);
		checkEqual(
		  layout.sections[1].firstRow, 64, "first row of b in " + label);
		checkEqual(layout.sections[1].rowCount, 32, "rows of b in " + label);
		checkEqual(layout.sections[1].startNoteRow,
				   64 * 12,
				   "first note row of b in " + label);
		checkEqual(layout.sections[1].endNoteRow,
				   96 * 12,
				   "end note row of b in " + label);

		const Rows* periods[2] = { &c.periodA, &c.periodB };
		const std::vector<LoopNote>* loopNotes[2] = { &c.notesA, &c.notesB };
		for (size_t r = 0; r < layout.rows.size(); ++r) {
			const auto inA = r >= 16 && r < 48;
			const auto inB = r >= 64 && r < 96;
			const auto& want = inA	 ? (*periods[0])[(r - 16) % 8]
							   : inB ? (*periods[1])[(r - 64) % 8]
									 : empty;
			if (layout.rows[r] != want) {
				checkEqual(layout.rows[r],
						   want,
						   "row " + std::to_string(r) + " of " + label);
				break;
			}
		}

		// The notes: taps and heads, once each, a head with its length in
		// engine rows, in row then column order.
		std::vector<Benchmark::NotePos> wantNotes;
		int perHalf[3] = {};
		for (size_t s = 0; s < 2; ++s) {
			const auto first = static_cast<int>(layout.sections[s].firstRow);
			for (int rep = 0; rep < 4; ++rep) {
				for (const auto& note : *loopNotes[s]) {
					wantNotes.push_back({ note.col,
										  (first + rep * 8 + note.row) * 12,
										  static_cast<int>(s) + 1,
										  note.length * 12 });
					++perHalf[s + 1];
				}
			}
		}
		checkEqual(
		  layout.notes.size(), wantNotes.size(), "note count " + label);
		if (layout.notes.size() == wantNotes.size()) {
			for (size_t n = 0; n < wantNotes.size(); ++n) {
				const auto& got = layout.notes[n];
				const auto& want = wantNotes[n];
				if (got.col != want.col || got.noteRow != want.noteRow ||
					got.half != want.half ||
					got.durationNoteRows != want.durationNoteRows) {
					check(false,
						  "note " + std::to_string(n) + " of " + label +
							": column " + std::to_string(got.col) + " row " +
							std::to_string(got.noteRow) + " half " +
							std::to_string(got.half) + " length " +
							std::to_string(got.durationNoteRows));
					break;
				}
			}
		}

		// A long note counts once in its half: the heads and taps, not the
		// tails.
		int notesPerHalf[3] = {};
		int heads = 0;
		int tails = 0;
		for (const auto& row : layout.rows) {
			heads += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdHeadCell));
			tails += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdTailCell));
		}
		int longNotes = 0;
		for (const auto& note : layout.notes) {
			++notesPerHalf[note.half];
			if (note.durationNoteRows > 0) {
				++longNotes;
				const auto tailRow =
				  (note.noteRow + note.durationNoteRows) / 12;
				check(note.durationNoteRows % 12 == 0 &&
						layout.rows[static_cast<size_t>(tailRow)]
								   [static_cast<size_t>(note.col)] ==
						  Benchmark::holdTailCell,
					  "the tail of a long note is on its length in " + label);
			}
		}
		checkEqual(notesPerHalf[1], perHalf[1], "notes in half 1 of " + label);
		checkEqual(notesPerHalf[2], perHalf[2], "notes in half 2 of " + label);
		checkEqual(heads, longNotes, "one head per long note in " + label);
		checkEqual(tails, longNotes, "one tail per long note in " + label);
		checkEqual(longNotes, 4 * 2, "long notes of " + label);

		const auto chart = Benchmark::buildChart(
		  family,
		  std::make_shared<const Benchmark::Layout>(layout),
		  120,
		  sha1_for_tests::sha1Hex);
		checkEqual(chart.totalNotes,
				   static_cast<int>(wantNotes.size()),
				   "total notes of " + label);
	}
}

void
testLongNoteChartKey()
{
	std::string seen;
	const Benchmark::Sha1HexFn recorder = [&](const std::string& bytes) {
		seen = bytes;
		return std::string("digest");
	};

	// A tail is not a stored note: it reads as an empty cell, and a row of
	// nothing but tails is no row.
	Benchmark::computeChartKey(
	  { "2000", "0100", "3000", "0000" }, 120, recorder);
	// The head's length is two rows of 12 engine note rows.
	checkEqual(
	  seen,
	  "2000120:24;"
	  "0100120",
	  "a row of only a tail is skipped, a head is a 2 with its length");
	Benchmark::computeChartKey({ "3010" }, 65, recorder);
	checkEqual(seen, "001065", "a tail beside a tap reads as an empty cell");
	Benchmark::computeChartKey({ "3200" }, 65, recorder);
	checkEqual(seen,
			   "020065:0;",
			   "a tail beside a head reads as an empty cell, a head without a "
			   "tail has length 0");
	Benchmark::computeChartKey({ "3000", "0300", "0003" }, 65, recorder);
	checkEqual(seen, "", "rows of only tails hash the empty text");
	Benchmark::computeChartKey({ "0002000", "0003000" }, 300, recorder);
	checkEqual(
	  seen, "0002000300:12;", "a seven-key head and its tail, one row apart");
	// Heads on one row list their lengths in column order, and a tap is no
	// long note.
	Benchmark::computeChartKey(
	  { "2201", "0000", "0300", "0030", "3000" }, 90, recorder);
	checkEqual(
	  seen, "220190:48;:24;", "two heads on a row, lengths in column order");

	// Layouts built from loops: the key of the chart is the hash of the
	// hand-written preimage.
	const auto keyOf = [](const std::string& loop, int bpm) {
		Benchmark::FamilyDef family;
		family.pillarId = "holdtest";
		family.hand = "left";
		family.titleStem = "Test";
		family.sections = { { "a", 1, loop, 1 } };
		const auto layout = std::make_shared<const Benchmark::Layout>(
		  Benchmark::buildLayout(family));
		return Benchmark::buildChart(
				 family, layout, bpm, sha1_for_tests::sha1Hex)
		  .chartKey;
	};
	const auto repeated = [](const std::string& unit, int times) {
		std::string text;
		for (int i = 0; i < times; ++i) {
			text += unit;
		}
		return text;
	};

	// Rows: 2000, 0100, 3000 (a tail only), 0000, four times a bar.
	checkEqual(keyOf("{1:2}.2..", 120),
			   "X" + sha1_for_tests::sha1Hex(repeated("2000120:24;"
													  "0100120",
													  4)),
			   "chart key of a family with a long note");
	// Rows: 2000, 0000, 3010 (a tail and a tap), 0000.
	checkEqual(keyOf("{1:2}..3.", 120),
			   "X" + sha1_for_tests::sha1Hex(repeated("2000120:24;"
													  "0010120",
													  4)),
			   "chart key of a family with a tail beside a tap");
	// A tap-only family's preimage holds only tap and empty cells.
	checkEqual(keyOf("21", 65),
			   "X" + sha1_for_tests::sha1Hex(repeated("010065"
													  "100065",
													  8)),
			   "chart key of a tap-only family");
	check(keyOf("{1:2}.2..", 120) != keyOf("1.2.", 120),
		  "a long note is not a tap in the key");

	// A tap-only family's key is the key of the explicit rows with no lengths,
	// and the lengths of the explicit rows are the whole difference between
	// two charts that press the same keys on the same rows.
	{
		const std::vector<Benchmark::KeyRow> tapRows = { { "0100", 65, {} },
														 { "1000", 65, {} } };
		const auto tapOnly =
		  Benchmark::computeChartKeyFromRows(tapRows, sha1_for_tests::sha1Hex);
		checkEqual(tapOnly,
				   "X" + sha1_for_tests::sha1Hex("010065"
												 "100065"),
				   "explicit rows without lengths are the engine's text");
		checkEqual(Benchmark::computeChartKey(
					 { "0100", "0000", "1000" }, 65, sha1_for_tests::sha1Hex),
				   tapOnly,
				   "a tap-only layout has the key of its explicit rows");
		checkEqual(Benchmark::computeChartKeyFromRows(tapRows, {}),
				   "",
				   "explicit rows without a hash give no key");
		checkEqual(Benchmark::computeChartKeyFromRows(
					 { { "0000", 65, {} }, { "2000", 65, { 24 } } },
					 sha1_for_tests::sha1Hex),
				   "X" + sha1_for_tests::sha1Hex("200065:24;"),
				   "a row with no stored note adds nothing");
	}

	// The same rows with the long note of one length or another are two keys.
	std::vector<Benchmark::KeyRow> fourBars;
	for (int i = 0; i < 4; ++i) {
		fourBars.push_back({ "2000", 120, { 24 } });
		fourBars.push_back({ "0100", 120, {} });
	}
	checkEqual(
	  keyOf("{1:2}.2..", 120),
	  Benchmark::computeChartKeyFromRows(fourBars, sha1_for_tests::sha1Hex),
	  "the explicit rows of a layout give its key");
	check(keyOf("{1:2}.2..", 120) != keyOf("{1:3}.2..", 120),
		  "two charts that differ in one length only have different keys");
	const auto sameRowsOtherLength = [](int length) {
		return Benchmark::computeChartKeyFromRows(
		  { { "2000", 120, { length } }, { "0100", 120, {} } },
		  sha1_for_tests::sha1Hex);
	};
	check(sameRowsOtherLength(24) != sameRowsOtherLength(36),
		  "explicit rows that differ in one length only have different keys");
	check(sameRowsOtherLength(24) == sameRowsOtherLength(24),
		  "the same explicit rows give the same key");
}

// Every loop and section of the shipped catalog is accepted, and the chart of
// a family scored on presses alone holds taps and empty cells only.
void
testShippedLoopsAreValid()
{
	for (const auto& family : Benchmark::families()) {
		const auto* keyMode = Benchmark::findKeyMode(family.keyMode);
		check(keyMode != nullptr, "key mode of " + family.titleStem);
		if (keyMode == nullptr) {
			continue;
		}
		for (const auto& section : family.sections) {
			const auto where = family.titleStem + " " + section.name;
			check(Benchmark::checkLoop(section.loop, keyMode->columns) ==
					LoopError::none,
				  "loop of " + where + " is accepted");
			check(Benchmark::checkSection(section, keyMode->columns) ==
					LoopError::none,
				  "section " + where + " is accepted");
		}
		if (family.scoring != RulesetEngine::Family::Wife3) {
			continue;
		}
		const auto layout = Benchmark::buildLayout(family);
		for (const auto& row : layout.rows) {
			check(row.find_first_not_of("01") == std::string::npos,
				  "a shipped chart holds taps only: " + family.titleStem);
		}
		for (const auto& note : layout.notes) {
			check(note.durationNoteRows == 0,
				  "a shipped note is a tap: " + family.titleStem);
		}
	}
}

// ---- Families that hold long notes
// --------------------------------------------

using Names = std::vector<std::string>;
using Counts = std::vector<int>;

// One family as its design states it, written by hand: a change to a loop's
// length, repetitions, bars or keys fails here even when its chart keys are
// re-pinned. The rows themselves, long notes and rests alike, are pinned by
// the key list: its chart keys hold the lengths and its notes_sha1, which the
// chart writer test checks, every row. testStaggeredPressLayout and
// testSixtyFourRowLoopLayout check two families against rows written by hand.
struct ExpectedLongNoteFamily
{
	std::string pillarId;
	std::string hand;
	std::string centerKeyHand;
	std::string titleStem;
	std::string keyMode;
	// The sections of half 1 in design order; half 2 holds the same sections in
	// reverse order.
	Names names;
	// Rows of the loop and repetitions of it in each of those sections.
	Counts loopRows;
	Counts repetitions;
	int bars;
	// Bars of notes in the whole chart: every section of both halves.
	int barsOfNotes;
	// The columns the family plays, lowest first.
	Counts columns;
};

auto
sameCount(const Names& names, int value) -> Counts
{
	return Counts(names.size(), value);
}

auto
expectedLongNoteFamilies() -> std::vector<ExpectedLongNoteFamily>
{
	const Names fingers = { "Middle finger", "Index finger" };
	const Names chord = { "Middle and index" };
	const Names releaseOrders = { "Index, then middle", "Middle, then index" };
	const Names pressOrders = { "Middle and index", "Index and middle" };
	const Names ends = { "Right hand lets go first",
						 "Left hand lets go first" };
	const Names fingers3 = { "Ring finger", "Middle finger", "Index finger" };
	const Names fingers4 = {
		"Ring finger", "Middle finger", "Index finger", "Thumb"
	};
	const Names chords3 = {
		"Ring and middle", "Middle and index", "Ring and index", "All three"
	};
	const Names chords4 = { "Ring and middle, then index and thumb",
							"Ring and index, then middle and thumb",
							"Ring and thumb, then middle and index",
							"Ring, middle and thumb",
							"Ring, index and thumb",
							"Middle, index and thumb",
							"Ring, middle and index",
							"All four" };
	const Names release3 = { "Ring finger lets go first",
							 "Middle finger lets go first",
							 "Index finger lets go first" };
	const Names release4 = { "Ring finger lets go first",
							 "Middle finger lets go first",
							 "Index finger lets go first",
							 "Thumb lets go first" };
	const Names press3 = { "Ring finger goes down first",
						   "Middle finger goes down first",
						   "Index finger goes down first" };
	const Names press4 = { "Ring finger goes down first",
						   "Middle finger goes down first",
						   "Index finger goes down first",
						   "Thumb goes down first" };

	const Counts leftTwo = { 0, 1 };
	const Counts rightTwo = { 2, 3 };
	const Counts allFour = { 0, 1, 2, 3 };
	const Counts leftThree = { 0, 1, 2 };
	const Counts rightThree = { 4, 5, 6 };
	const Counts leftFour = { 0, 1, 2, 3 };
	const Counts rightFour = { 3, 4, 5, 6 };
	const Counts allSeven = { 0, 1, 2, 3, 4, 5, 6 };
	// Three sections of two chords and five of one fill a bar's worth of rows
	// twice and four times.
	const Counts chordsFourRows = { 16, 16, 16, 8, 8, 8, 8, 8 };
	const Counts chordsFourReps = { 2, 2, 2, 4, 4, 4, 4, 4 };

	return {
		{ "release",
		  "left",
		  "",
		  "Left Release",
		  "4k",
		  fingers,
		  sameCount(fingers, 8),
		  sameCount(fingers, 16),
		  8,
		  32,
		  leftTwo },
		{ "release",
		  "right",
		  "",
		  "Right Release",
		  "4k",
		  fingers,
		  sameCount(fingers, 8),
		  sameCount(fingers, 16),
		  8,
		  32,
		  rightTwo },
		{ "longchord",
		  "left",
		  "",
		  "Left Long Chord",
		  "4k",
		  chord,
		  sameCount(chord, 8),
		  sameCount(chord, 32),
		  16,
		  32,
		  leftTwo },
		{ "longchord",
		  "right",
		  "",
		  "Right Long Chord",
		  "4k",
		  chord,
		  sameCount(chord, 8),
		  sameCount(chord, 32),
		  16,
		  32,
		  rightTwo },
		{ "staggeredrelease",
		  "left",
		  "",
		  "Left Staggered Release",
		  "4k",
		  releaseOrders,
		  sameCount(releaseOrders, 8),
		  sameCount(releaseOrders, 16),
		  8,
		  32,
		  leftTwo },
		{ "staggeredrelease",
		  "right",
		  "",
		  "Right Staggered Release",
		  "4k",
		  releaseOrders,
		  sameCount(releaseOrders, 8),
		  sameCount(releaseOrders, 16),
		  8,
		  32,
		  rightTwo },
		{ "staggeredpress",
		  "left",
		  "",
		  "Left Staggered Press",
		  "4k",
		  pressOrders,
		  sameCount(pressOrders, 8),
		  sameCount(pressOrders, 16),
		  8,
		  32,
		  leftTwo },
		{ "staggeredpress",
		  "right",
		  "",
		  "Right Staggered Press",
		  "4k",
		  pressOrders,
		  sameCount(pressOrders, 8),
		  sameCount(pressOrders, 16),
		  8,
		  32,
		  rightTwo },
		{ "staggeredends",
		  "both",
		  "",
		  "Staggered Ends",
		  "4k",
		  ends,
		  sameCount(ends, 12),
		  sameCount(ends, 12),
		  9,
		  36,
		  allFour },

		{ "release7k",
		  "left",
		  "right",
		  "Left Release 7K",
		  "7k",
		  fingers3,
		  sameCount(fingers3, 8),
		  sameCount(fingers3, 12),
		  6,
		  36,
		  leftThree },
		{ "release7k",
		  "left",
		  "left",
		  "Left Release 7K Center",
		  "7k",
		  fingers4,
		  sameCount(fingers4, 8),
		  sameCount(fingers4, 8),
		  4,
		  32,
		  leftFour },
		{ "release7k",
		  "right",
		  "left",
		  "Right Release 7K",
		  "7k",
		  fingers3,
		  sameCount(fingers3, 8),
		  sameCount(fingers3, 12),
		  6,
		  36,
		  rightThree },
		{ "release7k",
		  "right",
		  "right",
		  "Right Release 7K Center",
		  "7k",
		  fingers4,
		  sameCount(fingers4, 8),
		  sameCount(fingers4, 8),
		  4,
		  32,
		  rightFour },
		{ "longchord7k",
		  "left",
		  "right",
		  "Left Long Chord 7K",
		  "7k",
		  chords3,
		  sameCount(chords3, 8),
		  sameCount(chords3, 8),
		  4,
		  32,
		  leftThree },
		{ "longchord7k",
		  "left",
		  "left",
		  "Left Long Chord 7K Center",
		  "7k",
		  chords4,
		  chordsFourRows,
		  chordsFourReps,
		  2,
		  32,
		  leftFour },
		{ "longchord7k",
		  "right",
		  "left",
		  "Right Long Chord 7K",
		  "7k",
		  chords3,
		  sameCount(chords3, 8),
		  sameCount(chords3, 8),
		  4,
		  32,
		  rightThree },
		{ "longchord7k",
		  "right",
		  "right",
		  "Right Long Chord 7K Center",
		  "7k",
		  chords4,
		  chordsFourRows,
		  chordsFourReps,
		  2,
		  32,
		  rightFour },
		{ "staggeredrelease7k",
		  "left",
		  "right",
		  "Left Staggered Release 7K",
		  "7k",
		  release3,
		  sameCount(release3, 16),
		  sameCount(release3, 6),
		  6,
		  36,
		  leftThree },
		{ "staggeredrelease7k",
		  "left",
		  "left",
		  "Left Staggered Release 7K Center",
		  "7k",
		  release4,
		  sameCount(release4, 64),
		  sameCount(release4, 1),
		  4,
		  32,
		  leftFour },
		{ "staggeredrelease7k",
		  "right",
		  "left",
		  "Right Staggered Release 7K",
		  "7k",
		  release3,
		  sameCount(release3, 16),
		  sameCount(release3, 6),
		  6,
		  36,
		  rightThree },
		{ "staggeredrelease7k",
		  "right",
		  "right",
		  "Right Staggered Release 7K Center",
		  "7k",
		  release4,
		  sameCount(release4, 64),
		  sameCount(release4, 1),
		  4,
		  32,
		  rightFour },
		{ "staggeredpress7k",
		  "left",
		  "right",
		  "Left Staggered Press 7K",
		  "7k",
		  press3,
		  sameCount(press3, 16),
		  sameCount(press3, 6),
		  6,
		  36,
		  leftThree },
		{ "staggeredpress7k",
		  "left",
		  "left",
		  "Left Staggered Press 7K Center",
		  "7k",
		  press4,
		  sameCount(press4, 64),
		  sameCount(press4, 1),
		  4,
		  32,
		  leftFour },
		{ "staggeredpress7k",
		  "right",
		  "left",
		  "Right Staggered Press 7K",
		  "7k",
		  press3,
		  sameCount(press3, 16),
		  sameCount(press3, 6),
		  6,
		  36,
		  rightThree },
		{ "staggeredpress7k",
		  "right",
		  "right",
		  "Right Staggered Press 7K Center",
		  "7k",
		  press4,
		  sameCount(press4, 64),
		  sameCount(press4, 1),
		  4,
		  32,
		  rightFour },
		{ "staggeredends7k",
		  "both",
		  "left",
		  "Staggered Ends 7K Center Left",
		  "7k",
		  ends,
		  sameCount(ends, 12),
		  sameCount(ends, 12),
		  9,
		  36,
		  allSeven },
		{ "staggeredends7k",
		  "both",
		  "right",
		  "Staggered Ends 7K Center Right",
		  "7k",
		  ends,
		  sameCount(ends, 12),
		  sameCount(ends, 12),
		  9,
		  36,
		  allSeven },
	};
}

void
testLongNoteFamilies(const Benchmark::CatalogIndex& index)
{
	const auto expectedFamilies = expectedLongNoteFamilies();
	const auto& families = Benchmark::families();
	checkEqual(expectedFamilies.size(),
			   longNoteFamilyCount,
			   "long note families in the table of expectations");
	// These are the 27 families that follow the first 20 in the table; the
	// families appended after them are checked in testAppendedFamilies.
	checkEqual(tapFamilyCount + expectedFamilies.size(),
			   builtFamilyCount,
			   "the long note families follow the tap families");
	check(families.size() >= builtFamilyCount,
		  "the table keeps its first families");
	if (families.size() < builtFamilyCount) {
		return;
	}

	for (size_t f = 0; f < expectedFamilies.size(); ++f) {
		const auto& expected = expectedFamilies[f];
		const auto& family = families[tapFamilyCount + f];
		const auto label = expected.titleStem;
		checkEqual(family.pillarId, expected.pillarId, "pillar of " + label);
		checkEqual(family.hand, expected.hand, "hand of " + label);
		checkEqual(family.centerKeyHand,
				   expected.centerKeyHand,
				   "center-key hand of " + label);
		checkEqual(family.titleStem, expected.titleStem, "title stem " + label);
		checkEqual(family.keyMode, expected.keyMode, "key mode of " + label);
		checkEqual(family.leadInBars, 1, "lead-in bars of " + label);
		checkEqual(family.restBars, 1, "rest bars of " + label);
		check(family.scoring == RulesetEngine::Family::Wife3Ln,
			  "timed release scoring of " + label);
		// The four-key families come before the seven-key ones.
		checkEqual(family.keyMode == "4k", f < 9, "order of " + label);

		const auto* mode = Benchmark::findKeyMode(family.keyMode);
		check(mode != nullptr, "key mode exists for " + label);
		const auto n = expected.names.size();
		checkEqual(
		  expected.loopRows.size(), n, "loop rows listed for " + label);
		checkEqual(
		  expected.repetitions.size(), n, "repetitions listed for " + label);
		checkEqual(family.sections.size(), 2 * n, "sections of " + label);
		checkEqual(static_cast<int>(2 * n) * expected.bars,
				   expected.barsOfNotes,
				   "bars of notes of " + label);
		if (mode == nullptr || family.sections.size() != 2 * n ||
			expected.loopRows.size() != n || expected.repetitions.size() != n) {
			continue;
		}

		// Half 1 plays the design in order and half 2 plays it in reverse, each
		// section with the loop of its design section.
		for (size_t s = 0; s < 2 * n; ++s) {
			const auto& section = family.sections[s];
			const auto design = s < n ? s : 2 * n - 1 - s;
			const auto where = label + " section " + std::to_string(s);
			checkEqual(
			  section.name, expected.names[design], "name of " + where);
			checkEqual(section.half, s < n ? 1 : 2, "half of " + where);
			checkEqual(section.bars, expected.bars, "bars of " + where);
			checkEqual(section.loop,
					   family.sections[design].loop,
					   "loop of " + where + " is its design section's");
			checkEqual(Benchmark::parseLoop(section.loop, mode->columns).size(),
					   static_cast<size_t>(expected.loopRows[design]),
					   "rows of the loop of " + where);
			checkEqual(section.bars * Benchmark::rowsPerBar,
					   expected.loopRows[design] * expected.repetitions[design],
					   "whole repetitions in " + where);
			check(Benchmark::checkLoop(section.loop, mode->columns) ==
					LoopError::none,
				  "loop of " + where + " is accepted");
			check(Benchmark::checkSection(section, mode->columns) ==
					LoopError::none,
				  "section " + where + " is accepted");
		}

		const auto layout = Benchmark::buildLayout(family);
		const auto restRow =
		  std::string(static_cast<size_t>(mode->columns), '0');
		const auto sectionRows = expected.bars * Benchmark::rowsPerBar;
		const auto totalBars = 1 + static_cast<int>(2 * n) * expected.bars +
							   static_cast<int>(2 * n) - 1;
		checkEqual(layout.rows.size(),
				   static_cast<size_t>(totalBars * Benchmark::rowsPerBar),
				   "row count of " + label);
		checkEqual(layout.sections.size(), 2 * n, "spans of " + label);
		if (layout.sections.size() != 2 * n) {
			continue;
		}
		std::vector<bool> inSection(layout.rows.size(), false);
		for (size_t s = 0; s < 2 * n; ++s) {
			const auto& span = layout.sections[s];
			const auto where = label + " span " + std::to_string(s);
			checkEqual(span.firstRow,
					   Benchmark::rowsPerBar +
						 static_cast<int>(s) *
						   (sectionRows + Benchmark::rowsPerBar),
					   "first row of " + where);
			checkEqual(span.rowCount, sectionRows, "rows of " + where);
			for (auto r = span.firstRow; r < span.firstRow + span.rowCount &&
										 r < static_cast<int>(inSection.size());
				 ++r) {
				inSection[static_cast<size_t>(r)] = true;
			}
		}
		for (size_t r = 0; r < layout.rows.size(); ++r) {
			if (!inSection[r] && layout.rows[r] != restRow) {
				check(false,
					  "row " + std::to_string(r) + " outside the sections of " +
						label + " is empty");
				break;
			}
		}

		// Notes: every one is the head of a long note that ends inside its
		// section, each key that plays in a section holds the same number of
		// long notes there, and the two halves hold the same number of notes.
		std::vector<std::map<int, int>> perSection(2 * n);
		int notesPerHalf[3] = {};
		std::set<int> played;
		for (const auto& note : layout.notes) {
			check(note.durationNoteRows > 0 &&
					note.durationNoteRows % Benchmark::noteRowsPerLine == 0 &&
					note.noteRow % Benchmark::noteRowsPerLine == 0,
				  "every note is a long note on the row grid in " + label);
			const auto headRow = note.noteRow / Benchmark::noteRowsPerLine;
			const auto tailRow = (note.noteRow + note.durationNoteRows) /
								 Benchmark::noteRowsPerLine;
			size_t s = 0;
			while (s < 2 * n &&
				   !(note.noteRow >= layout.sections[s].startNoteRow &&
					 note.noteRow < layout.sections[s].endNoteRow)) {
				++s;
			}
			check(s < 2 * n, "a note is inside a section of " + label);
			if (s == 2 * n || tailRow >= static_cast<int>(layout.rows.size())) {
				continue;
			}
			const auto& span = layout.sections[s];
			check(tailRow < span.firstRow + span.rowCount,
				  "no long note is open at the end of its section in " + label);
			check(layout.rows[static_cast<size_t>(headRow)][static_cast<size_t>(
					note.col)] == Benchmark::holdHeadCell &&
					layout.rows[static_cast<size_t>(tailRow)]
							   [static_cast<size_t>(note.col)] ==
					  Benchmark::holdTailCell,
				  "a long note has a head and a tail in " + label);
			checkEqual(note.half, span.half, "note half in " + label);
			++perSection[s][note.col];
			if (note.half >= 1 && note.half <= 2) {
				++notesPerHalf[note.half];
			}
			played.insert(note.col);
		}
		for (size_t s = 0; s < 2 * n; ++s) {
			const auto where = label + " section " + std::to_string(s);
			check(!perSection[s].empty(), "notes in " + where);
			for (const auto& [col, count] : perSection[s]) {
				checkEqual(count,
						   perSection[s].begin()->second,
						   "long notes on column " + std::to_string(col) +
							 " in " + where);
			}
		}
		check(notesPerHalf[1] > 0, "half 1 holds notes in " + label);
		checkEqual(
		  notesPerHalf[1], notesPerHalf[2], "notes per half of " + label);
		check(played ==
				std::set<int>(expected.columns.begin(), expected.columns.end()),
			  "the columns that play in " + label);

		int heads = 0;
		int tails = 0;
		for (const auto& row : layout.rows) {
			heads += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdHeadCell));
			tails += static_cast<int>(
			  std::count(row.begin(), row.end(), Benchmark::holdTailCell));
			check(row.find(Benchmark::tapCell) == std::string::npos,
				  "no tap in " + label);
		}
		checkEqual(heads,
				   static_cast<int>(layout.notes.size()),
				   "one head per note in " + label);
		checkEqual(tails, heads, "one tail per head in " + label);

		// The catalog holds 53 charts of the family at the tempos of the
		// ladder, on the family's layout.
		int count = 0;
		for (const auto& chart : index.charts) {
			if (chart.pillarId != expected.pillarId ||
				chart.hand != expected.hand ||
				chart.centerKeyHand != expected.centerKeyHand) {
				continue;
			}
			++count;
			checkEqual(chart.title,
					   Benchmark::chartTitle(family, chart.bpm),
					   "chart title of " + label);
			checkEqual(
			  chart.keyMode, expected.keyMode, "chart key mode " + label);
			check(chart.scoring == RulesetEngine::Family::Wife3Ln,
				  "chart scoring of " + label);
			checkEqual(chart.totalNotes,
					   static_cast<int>(layout.notes.size()),
					   "chart notes of " + label);
			check(chart.layout != nullptr && chart.layout->rows == layout.rows,
				  "chart layout of " + chart.title);
		}
		checkEqual(count, 53, "charts of " + label);
	}
}

auto
oppositeOwner(const std::string& owner) -> std::string
{
	return owner == "left" ? "right" : owner == "right" ? "left" : "";
}

// A right-hand family is its left-hand family with every column k replaced by
// the mode's last column minus k, section by section. A plain family (the
// other hand owns the center key) and a family with the center key mirror
// each other, so the partner of an owner is the other owner.
void
testLongNoteMirrors()
{
	using NoteTuple = std::tuple<int, int, int, int>;
	// The notes as (row, column, half, length), column replaced by its mirror
	// image when lastColumn is not negative; sorted, because a mirrored row
	// lists its columns in the opposite order.
	const auto notesOf = [](const Benchmark::Layout& layout, int lastColumn) {
		std::vector<NoteTuple> notes;
		for (const auto& note : layout.notes) {
			notes.emplace_back(note.noteRow,
							   lastColumn < 0 ? note.col
											  : lastColumn - note.col,
							   note.half,
							   note.durationNoteRows);
		}
		std::sort(notes.begin(), notes.end());
		return notes;
	};

	int mirroredBuilt = 0;
	int mirroredAppended = 0;
	const auto& families = Benchmark::families();
	for (size_t f = tapFamilyCount; f < families.size(); ++f) {
		const auto& right = families[f];
		if (right.hand != "right") {
			continue;
		}
		const auto label = right.titleStem;
		const auto* left = Benchmark::findFamily(
		  right.pillarId, "left", oppositeOwner(right.centerKeyHand));
		check(left != nullptr, "a left family mirrors " + label);
		const auto* mode = Benchmark::findKeyMode(right.keyMode);
		if (left == nullptr || mode == nullptr) {
			continue;
		}
		++(f < builtFamilyCount ? mirroredBuilt : mirroredAppended);
		checkEqual(left->keyMode, right.keyMode, "mirror key mode of " + label);
		checkEqual(left->sections.size(),
				   right.sections.size(),
				   "mirror sections of " + label);
		const auto leftLayout = Benchmark::buildLayout(*left);
		const auto rightLayout = Benchmark::buildLayout(right);
		checkEqual(leftLayout.rows.size(),
				   rightLayout.rows.size(),
				   "mirror rows " + label);
		checkEqual(leftLayout.sections.size(),
				   rightLayout.sections.size(),
				   "mirror spans of " + label);
		if (leftLayout.rows.size() != rightLayout.rows.size() ||
			leftLayout.sections.size() != rightLayout.sections.size()) {
			continue;
		}
		for (size_t s = 0; s < leftLayout.sections.size(); ++s) {
			const auto& l = leftLayout.sections[s];
			const auto& r = rightLayout.sections[s];
			check(l.name == r.name && l.half == r.half &&
					l.firstRow == r.firstRow && l.rowCount == r.rowCount,
				  "mirror section " + std::to_string(s) + " of " + label);
		}
		for (size_t r = 0; r < leftLayout.rows.size(); ++r) {
			const auto& row = leftLayout.rows[r];
			if (std::string(row.rbegin(), row.rend()) != rightLayout.rows[r]) {
				check(false,
					  "row " + std::to_string(r) + " mirrors in " + label);
				break;
			}
		}
		check(notesOf(leftLayout, mode->columns - 1) ==
				notesOf(rightLayout, -1),
			  "notes mirror in " + label);
	}
	// Four four-key pillars and four seven-key pillars with two layouts each.
	checkEqual(mirroredBuilt, 4 + 8, "mirrored families of the first catalog");
	// 14 four-key long note pillars, and seven-key pillars with two layouts
	// each: 36 long note ones and 10 tap ones, whose right-hand families are
	// told apart by the owner of the center key.
	checkEqual(mirroredAppended, 14 + 36 + 10, "mirrored appended families");
}

// The key list of the long note charts: pillar, hand, key mode, owner of the
// center key (empty for a four-key family), tempo, chart key, notes_sha1 and
// note_lines, tab separated. The last two are checked against the written
// chart files by the chart writer test.
void
testLongNoteFixture(const Benchmark::CatalogIndex& index)
{
	std::ifstream in("tests/training/benchmark_keys_long.tsv");
	check(in.is_open(), "the long note key list opens");
	std::set<std::string> seen;
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		// Every tab separates a field: the owner is empty for a four-key row.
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
			check(false, "long note key list row has 8 fields: " + line);
			continue;
		}
		const auto* chart = Benchmark::findChart(index, fields[5]);
		check(chart != nullptr, "long note key found: " + fields[5]);
		check(seen.insert(fields[5]).second, "key listed once: " + fields[5]);
		if (chart == nullptr) {
			continue;
		}
		checkEqual(chart->pillarId, fields[0], "listed pillar " + fields[5]);
		checkEqual(chart->hand, fields[1], "listed hand " + fields[5]);
		checkEqual(chart->keyMode, fields[2], "listed key mode " + fields[5]);
		checkEqual(
		  chart->centerKeyHand, fields[3], "listed owner " + fields[5]);
		checkEqual(
		  std::to_string(chart->bpm), fields[4], "listed tempo " + fields[5]);
		check(chart->scoring == RulesetEngine::Family::Wife3Ln,
			  "a listed chart holds long notes: " + fields[5]);
	}
	checkEqual(seen.size(), longNoteChartCount, "long note key list rows");

	// Every long note chart of the first catalog has its row; the long note
	// charts appended later have theirs in their own list.
	size_t charts = 0;
	for (size_t i = tapChartCount;
		 i < builtChartCount && i < index.charts.size();
		 ++i) {
		const auto& chart = index.charts[i];
		if (chart.scoring != RulesetEngine::Family::Wife3Ln) {
			continue;
		}
		++charts;
		check(seen.count(chart.chartKey) == 1,
			  "a row is pinned for " + chart.title);
	}
	checkEqual(charts, longNoteChartCount, "long note charts in the catalog");
}

// A chart is identified by its key, and the key reads the length of every long
// note besides the keys pressed on each row and the tempo. These three pairs of
// families press the same keys on the same rows and hold them for different
// lengths: their rows without the lengths are equal and their keys differ.
void
testSamePressesDifferByLength(const Benchmark::CatalogIndex& index)
{
	// The rows that hold a stored note, with every tail read as an empty cell.
	const auto storedRows = [](const Benchmark::Layout& layout) {
		std::vector<std::string> stored;
		for (auto row : layout.rows) {
			std::replace(row.begin(), row.end(), Benchmark::holdTailCell, '0');
			if (row.find_first_not_of('0') != std::string::npos) {
				stored.push_back(row);
			}
		}
		return stored;
	};
	struct Pair
	{
		const char* pillarA;
		const char* handA;
		const char* ownerA;
		const char* pillarB;
		const char* handB;
		const char* ownerB;
	};
	const Pair pairs[] = {
		{ "longchord", "left", "", "staggeredrelease", "left", "" },
		{ "longchord", "right", "", "staggeredrelease", "right", "" },
		{ "staggeredends7k",
		  "both",
		  "left",
		  "staggeredends7k",
		  "both",
		  "right" },
	};
	for (const auto& pair : pairs) {
		const auto* a = Benchmark::findChartByCenterKey(
		  index, pair.pillarA, pair.handA, 120, pair.ownerA);
		const auto* b = Benchmark::findChartByCenterKey(
		  index, pair.pillarB, pair.handB, 120, pair.ownerB);
		const auto where = std::string(pair.pillarA) + " " + pair.handA + " [" +
						   pair.ownerA + "] and " + pair.pillarB + " " +
						   pair.handB + " [" + pair.ownerB + "]";
		check(a != nullptr && b != nullptr, "charts of " + where);
		if (a == nullptr || b == nullptr) {
			continue;
		}
		if (a->layout == nullptr || b->layout == nullptr) {
			check(false, "layouts of " + where);
			continue;
		}
		const auto rowsA = storedRows(*a->layout);
		check(!rowsA.empty() && rowsA == storedRows(*b->layout),
			  "equal rows without the lengths for " + where);
		check(a->chartKey != b->chartKey, "different keys for " + where);
	}
}

// A family whose long note head sits in the middle of a loop: Left Staggered
// Press plays key 1 for six rows from the first row of each eight-row loop and
// key 2 for three rows from the fourth, so both end on the seventh.
void
testStaggeredPressLayout()
{
	const auto* family = Benchmark::findFamily("staggeredpress", "left", "");
	check(family != nullptr, "the left staggered press family exists");
	if (family == nullptr) {
		return;
	}
	const auto layout = Benchmark::buildLayout(*family);
	// A lead-in bar, four sections of eight bars and three rest bars.
	checkEqual(layout.rows.size(), size_t(36 * 16), "staggered press rows");
	checkEqual(layout.sections.size(), size_t(4), "staggered press spans");
	if (layout.rows.size() != 36 * 16 || layout.sections.size() != 4) {
		return;
	}

	const std::string empty = "0000";
	const Rows middleFirst =
	  periodOf(8, 4, { { 0, "2000" }, { 3, "0200" }, { 6, "3300" } });
	const Rows indexFirst =
	  periodOf(8, 4, { { 0, "0200" }, { 3, "2000" }, { 6, "3300" } });
	struct Expected
	{
		const char* name;
		int half;
		int firstRow;
		const Rows* period;
		// Columns of the long note that starts the loop and of the one that
		// starts on its fourth row.
		int firstCol;
		int secondCol;
	};
	const Expected sections[4] = {
		{ "Middle and index", 1, 16, &middleFirst, 0, 1 },
		{ "Index and middle", 1, 160, &indexFirst, 1, 0 },
		{ "Index and middle", 2, 304, &indexFirst, 1, 0 },
		{ "Middle and index", 2, 448, &middleFirst, 0, 1 },
	};
	std::vector<Benchmark::NotePos> wantNotes;
	for (size_t s = 0; s < 4; ++s) {
		const auto& want = sections[s];
		const auto& span = layout.sections[s];
		const auto where = std::string("staggered press section ") + want.name +
						   " in half " + std::to_string(want.half);
		checkEqual(span.name, std::string(want.name), "name of " + where);
		checkEqual(span.half, want.half, "half of " + where);
		checkEqual(span.firstRow, want.firstRow, "first row of " + where);
		checkEqual(span.rowCount, 128, "rows of " + where);
		checkEqual(span.startNoteRow, want.firstRow * 12, "start of " + where);
		checkEqual(
		  span.endNoteRow, (want.firstRow + 128) * 12, "end of " + where);
		for (int rep = 0; rep < 16; ++rep) {
			const auto top = want.firstRow + 8 * rep;
			wantNotes.push_back({ want.firstCol, top * 12, want.half, 6 * 12 });
			wantNotes.push_back(
			  { want.secondCol, (top + 3) * 12, want.half, 3 * 12 });
		}
	}
	for (size_t r = 0; r < layout.rows.size(); ++r) {
		const Expected* in = nullptr;
		for (const auto& want : sections) {
			if (static_cast<int>(r) >= want.firstRow &&
				static_cast<int>(r) < want.firstRow + 128) {
				in = &want;
			}
		}
		const auto& want =
		  in != nullptr
			? (*in->period)[(r - static_cast<size_t>(in->firstRow)) % 8]
			: empty;
		if (layout.rows[r] != want) {
			checkEqual(
			  layout.rows[r], want, "staggered press row " + std::to_string(r));
			break;
		}
	}

	checkEqual(layout.notes.size(), wantNotes.size(), "staggered press notes");
	if (layout.notes.size() == wantNotes.size()) {
		for (size_t i = 0; i < wantNotes.size(); ++i) {
			const auto& got = layout.notes[i];
			const auto& want = wantNotes[i];
			if (got.col != want.col || got.noteRow != want.noteRow ||
				got.half != want.half ||
				got.durationNoteRows != want.durationNoteRows) {
				check(false,
					  "staggered press note " + std::to_string(i) +
						": column " + std::to_string(got.col) + " row " +
						std::to_string(got.noteRow) + " length " +
						std::to_string(got.durationNoteRows));
				break;
			}
		}
		// The first loop of the chart and the first loop of the third section,
		// by position and length in engine rows: key 1 from row 16 for 72, key
		// 2 from row 19 for 36; then key 2 from row 304 for 72, key 1 from row
		// 307 for 36.
		const std::vector<Benchmark::NotePos> literal = {
			{ 0, 192, 1, 72 }, { 1, 228, 1, 36 },  { 0, 288, 1, 72 },
			{ 1, 324, 1, 36 }, { 1, 3648, 2, 72 }, { 0, 3684, 2, 36 },
		};
		const size_t at[6] = { 0, 1, 2, 3, 64, 65 };
		for (size_t i = 0; i < 6; ++i) {
			const auto& got = layout.notes[at[i]];
			const auto& want = literal[i];
			check(got.col == want.col && got.noteRow == want.noteRow &&
					got.half == want.half &&
					got.durationNoteRows == want.durationNoteRows,
				  "staggered press literal note " + std::to_string(i));
		}
	}
	// Two long notes per eight rows over eight bars per section, four sections.
	checkEqual(layout.notes.size(), size_t(128), "staggered press note count");
}

// A loop of sixty rows: six groups of ten rows, each a head on keys 1 to 4 on
// the group's first row, then four rest rows, so that four bars hold the loop
// once.
void
testSixtyFourRowLoopLayout()
{
	const auto* family =
	  Benchmark::findFamily("staggeredrelease7k", "left", "left");
	check(family != nullptr,
		  "the left staggered release family with the center "
		  "key exists");
	if (family == nullptr) {
		return;
	}
	const auto layout = Benchmark::buildLayout(*family);
	// A lead-in bar, eight sections of four bars and seven rest bars.
	checkEqual(layout.rows.size(), size_t(40 * 16), "sixty-four row rows");
	checkEqual(layout.sections.size(), size_t(8), "sixty-four row spans");
	if (layout.rows.size() != 40 * 16 || layout.sections.size() != 8) {
		return;
	}

	// The length of each key's long note in rows, group by group, for the
	// first and the second section.
	const int firstSection[6][4] = { { 2, 4, 6, 8 }, { 2, 4, 8, 6 },
									 { 2, 6, 4, 8 }, { 2, 8, 4, 6 },
									 { 2, 6, 8, 4 }, { 2, 8, 6, 4 } };
	const int secondFirstGroup[4] = { 4, 2, 6, 8 };

	Rows expected(64, std::string(7, '0'));
	for (int g = 0; g < 6; ++g) {
		expected[static_cast<size_t>(10 * g)] = "2222000";
		for (int c = 0; c < 4; ++c) {
			expected[static_cast<size_t>(10 * g + firstSection[g][c])]
					[static_cast<size_t>(c)] = '3';
		}
	}
	const auto& section = family->sections[0];
	checkEqual(section.name,
			   std::string("Ring finger lets go first"),
			   "sixty-four row section name");
	checkEqual(section.bars, 4, "sixty-four row bars");
	check(Benchmark::checkLoop(section.loop, 7) == LoopError::none,
		  "sixty-four row loop is accepted");
	check(Benchmark::checkSection(section, 7) == LoopError::none,
		  "sixty-four row section is accepted");
	const auto rows = Benchmark::parseLoop(section.loop, 7);
	checkEqual(rows.size(), size_t(64), "sixty-four row loop rows");
	check(rows == expected,
		  "sixty-four row loop rows are six groups and a rest");
	for (size_t r = 60; r < rows.size(); ++r) {
		checkEqual(rows[r], std::string(7, '0'), "trailing rest row");
	}

	// The section fills four bars with the loop once, after the lead-in bar.
	checkEqual(
	  layout.sections[0].firstRow, 16, "first row of the first section");
	checkEqual(layout.sections[0].rowCount, 64, "rows of the first section");
	checkEqual(
	  layout.sections[1].firstRow, 96, "first row of the second section");
	for (size_t r = 0; r < 64; ++r) {
		if (layout.rows[16 + r] != expected[r]) {
			checkEqual(layout.rows[16 + r],
					   expected[r],
					   "row " + std::to_string(r) + " of the first section");
			break;
		}
	}
	for (size_t r = 16 + 60; r < 16 + 64 + 16; ++r) {
		checkEqual(layout.rows[r], std::string(7, '0'), "rest after the loop");
	}

	// Heads by position and length in engine rows.
	std::vector<Benchmark::NotePos> wantNotes;
	for (int g = 0; g < 6; ++g) {
		for (int c = 0; c < 4; ++c) {
			wantNotes.push_back(
			  { c, (16 + 10 * g) * 12, 1, firstSection[g][c] * 12 });
		}
	}
	for (int c = 0; c < 4; ++c) {
		wantNotes.push_back({ c, 96 * 12, 1, secondFirstGroup[c] * 12 });
	}
	if (layout.notes.size() < 24 + 4) {
		check(false, "sixty-four row notes");
		return;
	}
	for (size_t i = 0; i < 24; ++i) {
		const auto& got = layout.notes[i];
		const auto& want = wantNotes[i];
		if (got.col != want.col || got.noteRow != want.noteRow ||
			got.half != want.half ||
			got.durationNoteRows != want.durationNoteRows) {
			check(false, "sixty-four row note " + std::to_string(i));
			break;
		}
	}
	for (size_t i = 0; i < 4; ++i) {
		const auto& got = layout.notes[24 + i];
		const auto& want = wantNotes[24 + i];
		check(got.col == want.col && got.noteRow == want.noteRow &&
				got.half == want.half &&
				got.durationNoteRows == want.durationNoteRows,
			  "sixty-four row note " + std::to_string(24 + i) +
				" of the second section");
	}
	// 24 heads per loop, once per section, eight sections.
	checkEqual(
	  layout.notes.size(), size_t(8 * 24), "sixty-four row note count");
}

// ---------------------------------------------------------------------------
// Versions of a family. The mechanism is checked on a small table of its own;
// the second versions of the shipped table are checked after it.

using FamilyTable = std::vector<Benchmark::FamilyDef>;

auto
versionedFamily(const std::string& pillarId,
				const std::string& hand,
				const std::string& stem,
				const std::string& keyMode,
				const std::string& owner,
				const std::string& firstLoop,
				const std::string& secondLoop,
				int version) -> Benchmark::FamilyDef
{
	Benchmark::FamilyDef family;
	family.pillarId = pillarId;
	family.hand = hand;
	family.titleStem = stem;
	family.leadInBars = 1;
	family.restBars = 1;
	family.sections = { { "First", 1, firstLoop, 2 },
						{ "Second", 2, secondLoop, 2 } };
	family.keyMode = keyMode;
	family.centerKeyHand = owner;
	family.version = version;
	return family;
}

// Indexes 0 and 2 are versions 1 and 2 of one four-key family, with another
// family between them; 3 and 5 are versions 1 and 2 of the seven-key family
// whose center key belongs to the right hand, 4 and 6 of the one whose center
// key belongs to the left hand. Index 1 has one version.
auto
versionedTable() -> FamilyTable
{
	return {
		versionedFamily(
		  "trill", "left", "Test Left Trill", "4k", "", "1212", "2121", 1),
		versionedFamily(
		  "triples", "left", "Test Left Triples", "4k", "", "112", "221", 1),
		versionedFamily(
		  "trill", "left", "Test Left Trill Two", "4k", "", "1221", "2112", 2),
		versionedFamily("bracketx7k",
						"left",
						"Test Bracket 7K Center Right",
						"7k",
						"right",
						"1.2.3.",
						"3.2.1.",
						1),
		versionedFamily("bracketx7k",
						"left",
						"Test Bracket 7K Center Left",
						"7k",
						"left",
						"1.3.2.",
						"2.3.1.",
						1),
		versionedFamily("bracketx7k",
						"left",
						"Test Bracket Two 7K Center Right",
						"7k",
						"right",
						"1.3.2.",
						"3.1.2.",
						2),
		versionedFamily("bracketx7k",
						"left",
						"Test Bracket Two 7K Center Left",
						"7k",
						"left",
						"2.3.1.",
						"1.2.3.",
						2),
	};
}

void
testVersionNumbering(const FamilyTable& table)
{
	using Benchmark::VersionError;
	check(Benchmark::checkVersions(table) == VersionError::none,
		  "the versions of the test table are numbered 1 to n");
	check(Benchmark::checkVersions(FamilyTable()) == VersionError::none,
		  "an empty table has no version fault");

	const bool current[] = { false, true, true, false, false, true, true };
	for (size_t f = 0; f < table.size(); ++f) {
		checkEqual(Benchmark::isCurrentVersion(table, table[f]),
				   current[f],
				   "current version of family " + std::to_string(f));
	}

	auto repeated = table;
	repeated[2].version = 1;
	check(Benchmark::checkVersions(repeated) == VersionError::repeatedVersion,
		  "a repeated version number is a fault");
	auto laterRepeat = table;
	laterRepeat[6].version = 1;
	check(Benchmark::checkVersions(laterRepeat) ==
			VersionError::repeatedVersion,
		  "a repeated number in a later family is a fault");
	auto gap = table;
	gap[2].version = 3;
	check(Benchmark::checkVersions(gap) == VersionError::missingVersion,
		  "a gap in the numbers is a fault");
	auto startsAtTwo = table;
	startsAtTwo.erase(startsAtTwo.begin());
	check(Benchmark::checkVersions(startsAtTwo) == VersionError::missingVersion,
		  "a family without version 1 is a fault");
	auto belowOne = table;
	belowOne[1].version = 0;
	check(Benchmark::checkVersions(belowOne) == VersionError::missingVersion,
		  "a version below 1 is a fault");

	// Families that differ in the center-key hand are not versions of one
	// another.
	check(!Benchmark::isSameFamily(table[3], table[4]),
		  "the two owners of the center key are two families");
	check(Benchmark::isSameFamily(table[3], table[5]),
		  "the versions of one family are the same family");
	check(!Benchmark::isSameFamily(table[0], table[1]),
		  "two pillars are two families");

	// A second version for one owner of the center key leaves the other
	// owner's only version current.
	const FamilyTable oneOwner = { table[3], table[4], table[5] };
	check(Benchmark::checkVersions(oneOwner) == VersionError::none,
		  "one owner in two versions, the other in one");
	check(!Benchmark::isCurrentVersion(oneOwner, oneOwner[0]),
		  "the owner with a second version has its first not current");
	check(Benchmark::isCurrentVersion(oneOwner, oneOwner[1]),
		  "the other owner's only version stays current");
	const auto oneOwnerIndex = Benchmark::indexCatalog(
	  Benchmark::buildCatalog(oneOwner, sha1_for_tests::sha1Hex));
	const auto* leftOwner = Benchmark::findChartByCenterKey(
	  oneOwnerIndex, "bracketx7k", "left", 85, "left");
	check(leftOwner != nullptr && leftOwner->version == 1,
		  "the other owner is offered its only version");
}

void
testVersionedLookups(const FamilyTable& table,
					 const std::vector<Benchmark::Chart>& charts,
					 const Benchmark::CatalogIndex& index)
{
	struct Want
	{
		const char* pillarId;
		const char* hand;
		const char* owner;
		size_t family;
	};
	const Want wants[] = {
		{ "trill", "left", "", 2 },
		{ "triples", "left", "", 1 },
		{ "bracketx7k", "left", "right", 5 },
		{ "bracketx7k", "left", "left", 6 },
	};
	for (const auto& want : wants) {
		const auto where = std::string(want.pillarId) + " " + want.hand +
						   " owner [" + want.owner + "]";
		check(
		  Benchmark::findFamily(table, want.pillarId, want.hand, want.owner) ==
			&table[want.family],
		  "findFamily gives the current version of " + where);
		for (const auto bpm : { 40, 85, 300 }) {
			const auto* chart = Benchmark::findChartByCenterKey(
			  index, want.pillarId, want.hand, bpm, want.owner);
			const auto at = where + " at " + std::to_string(bpm);
			check(chart != nullptr, "a chart for " + at);
			if (chart == nullptr) {
				continue;
			}
			checkEqual(chart->version,
					   table[want.family].version,
					   "version of the chart for " + at);
			check(chart->current, "the chart for " + at + " is current");
			checkEqual(chart->title,
					   Benchmark::chartTitle(table[want.family], bpm),
					   "title of the chart for " + at);
		}
	}
	check(Benchmark::findFamily(table, "bracketx7k", "left", "") == nullptr,
		  "no family for an empty owner when the family names one");
	check(Benchmark::findChartByCenterKey(
			index, "bracketx7k", "left", 85, "") == nullptr,
		  "no chart for an empty owner when the family names one");

	// A chart of an earlier version is found by its key only, and says so.
	const size_t earlier[] = { 0, 3, 4 };
	const size_t later[] = { 2, 5, 6 };
	for (size_t i = 0; i < 3; ++i) {
		const auto& before = charts[earlier[i] * tempoCount + 9];
		const auto& after = charts[later[i] * tempoCount + 9];
		const auto where = before.title + " and " + after.title;
		checkEqual(before.bpm, 85, "tempo of the chart of " + where);
		checkEqual(after.bpm, 85, "tempo of the later chart of " + where);
		const auto* found = Benchmark::findChart(index, before.chartKey);
		check(found == &index.charts[earlier[i] * tempoCount + 9],
			  "the key of the earlier version finds its chart: " + where);
		if (found == nullptr) {
			continue;
		}
		checkEqual(found->version, 1, "version found by key: " + where);
		check(!found->current, "the chart found by key is not current");
		check(found->pillarId == after.pillarId && found->hand == after.hand &&
				found->bpm == after.bpm &&
				found->centerKeyHand == after.centerKeyHand,
			  "both versions count for one pillar, hand and tempo: " + where);
		check(before.chartKey != after.chartKey,
			  "the versions have different keys: " + where);
		check(before.title != after.title,
			  "the versions have different titles: " + where);
		check(Benchmark::chartFolderName(before) !=
				Benchmark::chartFolderName(after),
			  "the versions have different folders: " + where);
	}
	const auto* current =
	  Benchmark::findChart(index, charts[2 * tempoCount + 9].chartKey);
	check(current != nullptr && current->current && current->version == 2,
		  "the key of the current version finds a current chart");
}

void
testVersionedCatalog()
{
	const auto table = versionedTable();
	testVersionNumbering(table);

	const auto charts = Benchmark::buildCatalog(table, sha1_for_tests::sha1Hex);
	checkEqual(charts.size(), table.size() * tempoCount, "versioned catalog");
	if (charts.size() != table.size() * tempoCount) {
		return;
	}
	const auto index = Benchmark::indexCatalog(charts);
	checkEqual(
	  index.byKey.size(), charts.size(), "versioned keys are distinct");

	std::set<std::string> titles;
	std::set<std::string> folders;
	for (size_t i = 0; i < charts.size(); ++i) {
		const auto& chart = charts[i];
		const auto& family = table[i / tempoCount];
		check(titles.insert(chart.title).second,
			  "duplicate versioned title " + chart.title);
		check(folders.insert(Benchmark::chartFolderName(chart)).second,
			  "duplicate versioned folder " +
				Benchmark::chartFolderName(chart));
		checkEqual(chart.version, family.version, "version of " + chart.title);
		checkEqual(chart.current,
				   Benchmark::isCurrentVersion(table, family),
				   "current mark of " + chart.title);
	}

	testVersionedLookups(table, charts, index);

	// A chart is built from the family of its own version.
	for (size_t f = 0; f < table.size(); ++f) {
		check(Benchmark::familyOfChart(table, charts[f * tempoCount + 9]) ==
				&table[f],
			  "the chart of family " + std::to_string(f) + " is built from it");
	}
	auto missing = charts[0];
	missing.version = 3;
	check(Benchmark::familyOfChart(table, missing) == nullptr,
		  "a version the table does not hold has no family");
	check(Benchmark::familyOfChart(table, Benchmark::Chart{}) == nullptr,
		  "a default chart has no family");

	checkEqual(Benchmark::chartFolderName(charts[0]),
			   "trill-left-040",
			   "version 1 keeps its folder name");
	checkEqual(Benchmark::chartFolderName(charts[2 * tempoCount + 9]),
			   "trill-left-v2-085",
			   "version 2 of a four-key family has its own folder name");
	checkEqual(Benchmark::chartFolderName(charts[3 * tempoCount + 9]),
			   "7k-bracketx7k-left-center-right-085",
			   "version 1 of a seven-key family keeps its folder name");
	checkEqual(Benchmark::chartFolderName(charts[5 * tempoCount + 9]),
			   "7k-bracketx7k-left-center-right-v2-085",
			   "version 2 of a seven-key family has its own folder name");
	checkEqual(Benchmark::chartFolderName(charts[6 * tempoCount + 9]),
			   "7k-bracketx7k-left-center-left-v2-085",
			   "version 2 for the other owner has its own folder name");

	checkEqual(Benchmark::chartFolderName("trill", "left", 65, 1),
			   "trill-left-065",
			   "an explicit version 1 adds nothing to the folder name");
	checkEqual(Benchmark::chartFolderName("trill", "left", 65, 0),
			   "trill-left-065",
			   "a version below 1 adds nothing to the folder name");
	checkEqual(Benchmark::chartFolderName("trill", "left", 65, 12),
			   "trill-left-v12-065",
			   "a version of two digits");
	checkEqual(
	  Benchmark::chartFolderName("7k", "twohandbracket7k", "both", "", 300, 3),
	  "7k-twohandbracket7k-both-v3-300",
	  "version 3 of a seven-key family without an owner");

	// A chart built on its own is current unless it is told otherwise.
	const auto layout = std::make_shared<const Benchmark::Layout>(
	  Benchmark::buildLayout(table[0]));
	const auto alone =
	  Benchmark::buildChart(table[0], layout, 120, sha1_for_tests::sha1Hex);
	check(alone.current && alone.version == 1,
		  "a chart built on its own is a current first version");
	const auto marked = Benchmark::buildChart(
	  table[2], layout, 120, sha1_for_tests::sha1Hex, false);
	check(!marked.current && marked.version == 2,
		  "a chart built as not current carries its family's version");
	check(Benchmark::Chart{}.current && Benchmark::Chart{}.version == 1,
		  "a default chart is a current first version");
}

// The tempo as the three digits titles and folder names write.
auto
paddedTempo(int bpm) -> std::string
{
	char padded[16];
	std::snprintf(padded, sizeof padded, "%03d", bpm);
	return padded;
}

auto
chartTitleAt(const std::string& stem, int bpm) -> std::string
{
	return stem + " " + paddedTempo(bpm) + " BPM";
}

// Two families of the shipped table have a second version, written with all
// their sections: Two-Hand Trills and Jumptrills. Every other family is a first
// version and current. The charts of the first versions stay in the catalog
// and are found by their keys; the lookups that choose a chart to play give
// the second version.
void
testShippedVersions(const std::vector<Benchmark::Chart>& catalog,
					const Benchmark::CatalogIndex& index,
					const std::map<Key, FixtureRow>& firstKeys)
{
	const auto& table = Benchmark::families();
	check(Benchmark::checkVersions(table) == Benchmark::VersionError::none,
		  "the shipped families are numbered 1 to n");

	struct Versioned
	{
		const char* pillarId;
		const char* firstStem;
		const char* secondStem;
	};
	const Versioned versioned[] = {
		{ "twohandtrill", "Two-Hand Trills", "Two-Hand Trills V2" },
		{ "jumptrill", "Jumptrills", "Jumptrills V2" },
	};
	const auto versionedPillar =
	  [&](const std::string& pillarId) -> const Versioned* {
		for (const auto& v : versioned) {
			if (pillarId == v.pillarId) {
				return &v;
			}
		}
		return nullptr;
	};

	size_t secondVersions = 0;
	for (size_t f = 0; f < table.size(); ++f) {
		const auto& family = table[f];
		const auto* v = versionedPillar(family.pillarId);
		if (v == nullptr) {
			checkEqual(family.version, 1, "version of " + family.titleStem);
			check(Benchmark::isCurrentVersion(table, family),
				  family.titleStem + " is current");
			continue;
		}
		checkEqual(family.hand, "both", "hand of " + family.titleStem);
		checkEqual(family.keyMode, "4k", "key mode of " + family.titleStem);
		checkEqual(family.centerKeyHand,
				   "",
				   "center-key hand of " + family.titleStem);
		if (family.version == 1) {
			checkEqual(family.titleStem,
					   v->firstStem,
					   "title of the first version of " + family.titleStem);
			check(f < builtFamilyCount,
				  "the first version stays among the first families");
			check(!Benchmark::isCurrentVersion(table, family),
				  family.titleStem + " is not current");
		} else {
			++secondVersions;
			checkEqual(family.version, 2, "version of " + family.titleStem);
			checkEqual(family.titleStem,
					   v->secondStem,
					   "title of the second version of " +
						 std::string(v->firstStem));
			check(f >= builtFamilyCount,
				  "the second version is appended after the first families");
			check(Benchmark::isCurrentVersion(table, family),
				  family.titleStem + " is current");
			// A second version holds every section of its own, in both halves.
			check(!family.sections.empty() &&
					family.sections.front().half == 1 &&
					family.sections.back().half == 2,
				  family.titleStem + " has sections in both halves");
		}
	}
	checkEqual(secondVersions, size_t(2), "families with a second version");

	for (const auto& chart : catalog) {
		const auto* v = versionedPillar(chart.pillarId);
		if (v == nullptr) {
			check(chart.version == 1 && chart.current,
				  chart.title + " is a current first version");
		} else {
			check((chart.version == 1 && !chart.current) ||
					(chart.version == 2 && chart.current),
				  chart.title + " is the current second version or an "
								"earlier first one");
		}
	}

	for (const auto& v : versioned) {
		const auto where = std::string(v.pillarId);
		const auto* family = Benchmark::findFamily(v.pillarId, "both", "");
		check(family != nullptr && family->version == 2 &&
				family->titleStem == v.secondStem,
			  "findFamily gives the second version of " + where);
		for (int bpm = 40; bpm <= 300; bpm += 5) {
			const auto at = where + " at " + std::to_string(bpm);
			// The lookup that chooses a chart to play.
			const auto* playable = Benchmark::findChartByCenterKey(
			  index, v.pillarId, "both", bpm, "");
			check(playable != nullptr, "a chart to play for " + at);
			if (playable == nullptr) {
				continue;
			}
			checkEqual(playable->version, 2, "version to play for " + at);
			check(playable->current, "the chart to play is current: " + at);
			checkEqual(playable->title,
					   chartTitleAt(v.secondStem, bpm),
					   "title to play for " + at);

			// A chart of the first version is found by its saved key, marked
			// not current, and counts for the same pillar and hand.
			const auto saved = firstKeys.find(Key(v.pillarId, "both", bpm));
			check(saved != firstKeys.end(), "a saved key for " + at);
			if (saved == firstKeys.end()) {
				continue;
			}
			const auto* first =
			  Benchmark::findChart(index, saved->second.chartKey);
			check(first != nullptr, "the saved key finds a chart for " + at);
			if (first == nullptr) {
				continue;
			}
			checkEqual(first->version, 1, "version of the saved chart: " + at);
			check(!first->current, "the saved chart is not current: " + at);
			checkEqual(first->title,
					   chartTitleAt(v.firstStem, bpm),
					   "title of the saved chart: " + at);
			check(first->pillarId == playable->pillarId &&
					first->hand == playable->hand &&
					first->bpm == playable->bpm,
				  "both versions count for one pillar, hand and tempo: " + at);
			check(first->chartKey != playable->chartKey,
				  "the versions have different keys: " + at);
			checkEqual(Benchmark::chartFolderName(*first),
					   std::string(v.pillarId) + "-both-" + paddedTempo(bpm),
					   "folder of the first version: " + at);
			checkEqual(Benchmark::chartFolderName(*playable),
					   std::string(v.pillarId) + "-both-v2-" + paddedTempo(bpm),
					   "folder of the second version: " + at);
		}
	}
}

// The families and charts of the first catalog stay as they are: the same 47
// families in the same places, with the same names, and each family's 53 charts
// in ascending tempo order. Their keys are pinned by the key lists. The table
// is written out here, apart from the catalog, so a family that is edited,
// moved or removed fails this check.
void
testFirstCatalogStaysInPlace(const std::vector<Benchmark::Chart>& catalog)
{
	struct Built
	{
		const char* pillarId;
		const char* hand;
		const char* titleStem;
		const char* keyMode;
		const char* centerKeyHand;
	};
	const Built built[] = {
		{ "trill", "left", "Left Trill", "4k", "" },
		{ "trill", "right", "Right Trill", "4k", "" },
		{ "triples", "left", "Left Triples", "4k", "" },
		{ "triples", "right", "Right Triples", "4k", "" },
		{ "double", "left", "Left Double", "4k", "" },
		{ "double", "right", "Right Double", "4k", "" },
		{ "paradiddle", "left", "Left Paradiddle", "4k", "" },
		{ "paradiddle", "right", "Right Paradiddle", "4k", "" },
		{ "bracket", "left", "Left Bracket", "4k", "" },
		{ "bracket", "right", "Right Bracket", "4k", "" },
		{ "handoff", "both", "Handoff Rolls", "4k", "" },
		{ "anchor", "left", "Left Anchors", "4k", "" },
		{ "anchor", "right", "Right Anchors", "4k", "" },
		{ "jumptrill", "both", "Jumptrills", "4k", "" },
		{ "twohandtrill", "both", "Two-Hand Trills", "4k", "" },
		{ "bracket7k", "left", "Left Bracket 7K", "7k", "right" },
		{ "bracket7k", "left", "Left Bracket 7K Center", "7k", "left" },
		{ "bracket7k", "right", "Right Bracket 7K", "7k", "left" },
		{ "bracket7k", "right", "Right Bracket 7K Center", "7k", "right" },
		{ "twohandbracket7k", "both", "Two-Hand Bracket 7K", "7k", "" },
		{ "release", "left", "Left Release", "4k", "" },
		{ "release", "right", "Right Release", "4k", "" },
		{ "longchord", "left", "Left Long Chord", "4k", "" },
		{ "longchord", "right", "Right Long Chord", "4k", "" },
		{ "staggeredrelease", "left", "Left Staggered Release", "4k", "" },
		{ "staggeredrelease", "right", "Right Staggered Release", "4k", "" },
		{ "staggeredpress", "left", "Left Staggered Press", "4k", "" },
		{ "staggeredpress", "right", "Right Staggered Press", "4k", "" },
		{ "staggeredends", "both", "Staggered Ends", "4k", "" },
		{ "release7k", "left", "Left Release 7K", "7k", "right" },
		{ "release7k", "left", "Left Release 7K Center", "7k", "left" },
		{ "release7k", "right", "Right Release 7K", "7k", "left" },
		{ "release7k", "right", "Right Release 7K Center", "7k", "right" },
		{ "longchord7k", "left", "Left Long Chord 7K", "7k", "right" },
		{ "longchord7k", "left", "Left Long Chord 7K Center", "7k", "left" },
		{ "longchord7k", "right", "Right Long Chord 7K", "7k", "left" },
		{ "longchord7k", "right", "Right Long Chord 7K Center", "7k", "right" },
		{ "staggeredrelease7k",
		  "left",
		  "Left Staggered Release 7K",
		  "7k",
		  "right" },
		{ "staggeredrelease7k",
		  "left",
		  "Left Staggered Release 7K Center",
		  "7k",
		  "left" },
		{ "staggeredrelease7k",
		  "right",
		  "Right Staggered Release 7K",
		  "7k",
		  "left" },
		{ "staggeredrelease7k",
		  "right",
		  "Right Staggered Release 7K Center",
		  "7k",
		  "right" },
		{ "staggeredpress7k",
		  "left",
		  "Left Staggered Press 7K",
		  "7k",
		  "right" },
		{ "staggeredpress7k",
		  "left",
		  "Left Staggered Press 7K Center",
		  "7k",
		  "left" },
		{ "staggeredpress7k",
		  "right",
		  "Right Staggered Press 7K",
		  "7k",
		  "left" },
		{ "staggeredpress7k",
		  "right",
		  "Right Staggered Press 7K Center",
		  "7k",
		  "right" },
		{ "staggeredends7k",
		  "both",
		  "Staggered Ends 7K Center Left",
		  "7k",
		  "left" },
		{ "staggeredends7k",
		  "both",
		  "Staggered Ends 7K Center Right",
		  "7k",
		  "right" },
	};
	checkEqual(sizeof built / sizeof built[0],
			   builtFamilyCount,
			   "families written out for the first catalog");

	const auto& families = Benchmark::families();
	const bool keepsFirstEntries = families.size() >= builtFamilyCount &&
								   catalog.size() >= builtChartCount;
	check(keepsFirstEntries,
		  "the table and the catalog keep their first entries");
	if (!keepsFirstEntries) {
		return;
	}
	for (size_t f = 0; f < builtFamilyCount; ++f) {
		const auto& want = built[f];
		const auto& family = families[f];
		const auto where = std::string(want.titleStem);
		checkEqual(family.pillarId, want.pillarId, "pillar of " + where);
		checkEqual(family.hand, want.hand, "hand of " + where);
		checkEqual(family.titleStem, want.titleStem, "title stem of " + where);
		checkEqual(family.keyMode, want.keyMode, "key mode of " + where);
		checkEqual(
		  family.centerKeyHand, want.centerKeyHand, "owner of " + where);
		checkEqual(family.version, 1, "version of " + where);

		for (size_t t = 0; t < tempoCount; ++t) {
			const auto& chart = catalog[f * tempoCount + t];
			const int bpm = 40 + 5 * static_cast<int>(t);
			const auto at = where + " at " + std::to_string(bpm);
			checkEqual(chart.bpm, bpm, "tempo of the chart of " + at);
			checkEqual(chart.title,
					   chartTitleAt(want.titleStem, bpm),
					   "title of the chart of " + at);
			std::string folder = std::string(want.pillarId) + "-" + want.hand +
								 "-" + paddedTempo(bpm);
			if (std::string(want.keyMode) == "7k") {
				folder = "7k-" + std::string(want.pillarId) + "-" + want.hand;
				if (*want.centerKeyHand != '\0') {
					folder += std::string("-center-") + want.centerKeyHand;
				}
				folder += "-" + paddedTempo(bpm);
			}
			checkEqual(Benchmark::chartFolderName(chart),
					   folder,
					   "folder of the chart of " + at);
			checkEqual(chart.keyMode, want.keyMode, "key mode of " + at);
			checkEqual(chart.centerKeyHand,
					   want.centerKeyHand,
					   "owner of the chart of " + at);
			check(chart.version == 1 &&
					(std::string(want.pillarId) == "twohandtrill" ||
					 std::string(want.pillarId) == "jumptrill"
					   ? !chart.current
					   : chart.current),
				  "version marks of the chart of " + at);
		}
	}
}

// The families appended after the first 47: their order in four blocks, their
// pillar ids, and every chart against the key list written by the model that
// does not share the engine's code. The list names, for each chart, its pillar,
// hand, key mode, owner of the center key, tempo, key, notes hash, note lines,
// title and version, in catalog order; the notes hash is checked against the
// written chart files by the chart writer test.
struct AppendedRow
{
	std::string pillarId;
	std::string hand;
	std::string keyMode;
	std::string centerKeyHand;
	int bpm = 0;
	std::string chartKey;
	std::string notesSha1;
	int noteLines = 0;
	std::string title;
	int version = 0;
};

auto
loadAppendedRows(const std::string& path) -> std::vector<AppendedRow>
{
	std::vector<AppendedRow> rows;
	std::ifstream in(path);
	check(in.is_open(), "the appended key list opens");
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		// Every tab separates a field: the owner is empty for a four-key row.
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
			check(false, "appended key list row has 10 fields: " + line);
			continue;
		}
		AppendedRow row;
		row.pillarId = fields[0];
		row.hand = fields[1];
		row.keyMode = fields[2];
		row.centerKeyHand = fields[3];
		row.bpm = std::stoi(fields[4]);
		row.chartKey = fields[5];
		row.notesSha1 = fields[6];
		row.noteLines = std::stoi(fields[7]);
		row.title = fields[8];
		row.version = std::stoi(fields[9]);
		rows.push_back(row);
	}
	return rows;
}

void
testAppendedFamilies(const std::vector<Benchmark::Chart>& catalog,
					 const Benchmark::CatalogIndex& index)
{
	const auto& families = Benchmark::families();
	checkEqual(families.size(), allFamilyCount, "family count");
	checkEqual(catalog.size(), allChartCount, "chart count");
	if (families.size() != allFamilyCount || catalog.size() != allChartCount) {
		return;
	}

	// Four blocks: tap families of four keys, of seven keys, then long note
	// families of four keys, of seven keys.
	const size_t blockEnds[] = { builtFamilyCount + 4,
								 builtFamilyCount + 4 + 38,
								 builtFamilyCount + 4 + 38 + 37,
								 allFamilyCount };
	for (size_t f = builtFamilyCount; f < allFamilyCount; ++f) {
		const size_t block = f < blockEnds[0]	? 0
							 : f < blockEnds[1] ? 1
							 : f < blockEnds[2] ? 2
												: 3;
		const auto& family = families[f];
		checkEqual(family.keyMode == "7k",
				   block == 1 || block == 3,
				   "key mode of appended family " + family.titleStem);
		checkEqual(family.scoring == RulesetEngine::Family::Wife3Ln,
				   block >= 2,
				   "scoring of appended family " + family.titleStem);
	}

	// 80 pillars are new, and a pillar of the first catalog has no family
	// appended to it except the two second versions.
	std::set<std::string> firstPillars;
	for (size_t f = 0; f < builtFamilyCount; ++f) {
		firstPillars.insert(families[f].pillarId);
	}
	std::set<std::string> newPillars;
	size_t laterVersions = 0;
	for (size_t f = builtFamilyCount; f < allFamilyCount; ++f) {
		if (firstPillars.count(families[f].pillarId) == 0) {
			newPillars.insert(families[f].pillarId);
		} else {
			++laterVersions;
			checkEqual(families[f].version, 2, "version of a repeated pillar");
		}
	}
	checkEqual(newPillars.size(), size_t(80), "new pillar ids");
	checkEqual(laterVersions, size_t(2), "second versions among the appended");

	const auto rows =
	  loadAppendedRows("tests/training/benchmark_keys_appended.tsv");
	checkEqual(rows.size(), appendedChartCount, "appended key list rows");
	std::set<std::string> listed;
	for (size_t i = 0; i < rows.size(); ++i) {
		const auto& row = rows[i];
		check(listed.insert(row.chartKey).second,
			  "key listed once: " + row.chartKey);
		const auto* chart = Benchmark::findChart(index, row.chartKey);
		check(chart != nullptr,
			  "the chart of the listed key exists: " + row.title);
		if (chart == nullptr) {
			continue;
		}
		const auto where = "listed chart " + row.title;
		checkEqual(chart->pillarId, row.pillarId, "pillar of " + where);
		checkEqual(chart->hand, row.hand, "hand of " + where);
		checkEqual(chart->keyMode, row.keyMode, "key mode of " + where);
		checkEqual(
		  chart->centerKeyHand, row.centerKeyHand, "owner of " + where);
		checkEqual(chart->bpm, row.bpm, "tempo of " + where);
		checkEqual(chart->chartKey, row.chartKey, "key of " + where);
		checkEqual(chart->title, row.title, "title of " + where);
		checkEqual(chart->version, row.version, "version of " + where);
		check(chart->current, "the appended chart is current: " + row.title);
		check(chart == &index.charts[builtChartCount + i],
			  "the listed chart is at its place in the catalog: " + row.title);
		if (chart->layout != nullptr) {
			// One line per row of the chart and a separator between two bars.
			const auto lines = static_cast<int>(chart->layout->rows.size());
			checkEqual(row.noteLines,
					   lines + lines / Benchmark::rowsPerBar - 1,
					   "note lines of " + where);
		} else {
			check(false, "layout of " + where);
		}
		check(row.notesSha1.size() == 40, "notes hash of " + where);
	}

	// Every chart after the first 2491 is in the list.
	for (size_t i = builtChartCount; i < catalog.size(); ++i) {
		check(listed.count(catalog[i].chartKey) == 1,
			  "a row is listed for " + catalog[i].title);
	}
}

} // namespace

int
main()
{
	testSha1Helper();
	testParseLoop();
	testParseLongNotes();
	testSectionRules();
	testLongNoteLayout();
	testLongNoteChartKey();
	testShippedLoopsAreValid();
	testLayoutOfSyntheticFamily();
	testScoringFamily();
	testKeyPreimage();
	testBadInput();
	testKeyModes();

	std::map<Key, FixtureRow> fixture;
	checkEqual(loadFixtureFile("tests/training/benchmark_keys.tsv", fixture),
			   size_t(583),
			   "rows of the first reference file");
	checkEqual(
	  loadFixtureFile("tests/training/benchmark_keys_added.tsv", fixture),
	  size_t(212),
	  "rows of the second reference file");
	checkEqual(fixture.size(), size_t(795), "fixture row count");

	const auto& families = Benchmark::families();
	checkEqual(families.size(), allFamilyCount, "family count");
	for (const auto& family : families) {
		check(Benchmark::findKeyMode(family.keyMode) != nullptr,
			  "key mode of " + family.titleStem + " exists");
		check(family.centerKeyHand.empty() || family.centerKeyHand == "left" ||
				family.centerKeyHand == "right",
			  "center-key hand of " + family.titleStem);
	}
	// The four-key families come first and keep their order, so their charts
	// keep their place in the catalog.
	for (size_t f = 0; f < tapFamilyCount && f < families.size(); ++f) {
		checkEqual(families[f].keyMode == "4k",
				   f < 15,
				   "key mode of family " + std::to_string(f));
		if (f < 15) {
			checkEqual(families[f].centerKeyHand,
					   "",
					   "four-key family " + std::to_string(f) +
						 " has no owner");
		}
	}
	const auto catalog = Benchmark::buildCatalog(sha1_for_tests::sha1Hex);
	checkEqual(catalog.size(), allChartCount, "catalog size");
	const auto catalogIndex = Benchmark::indexCatalog(catalog);
	testIndexAndFolders(catalog, fixture);
	testAddedFamilies(catalog);
	testSevenKeyFamilies(catalogIndex);
	testCenterKeyLookup(catalogIndex);
	testSevenKeyFixture(catalogIndex);
	testTempoLadder(catalog);
	testLongNoteFamilies(catalogIndex);
	testLongNoteMirrors();
	testLongNoteFixture(catalogIndex);
	testSamePressesDifferByLength(catalogIndex);
	testStaggeredPressLayout();
	testSixtyFourRowLoopLayout();
	testFirstCatalogStaysInPlace(catalog);
	testShippedVersions(catalog, catalogIndex, fixture);
	testAppendedFamilies(catalog, catalogIndex);
	testVersionedCatalog();

	std::map<std::pair<std::string, std::string>, int> perFamily;
	std::set<std::string> keys;
	std::set<std::string> titles;
	std::map<std::string, int> expectedNotes = {
		{ "trill", 1024 },		{ "triples", 768 },	   { "double", 1024 },
		{ "paradiddle", 1024 }, { "bracket", 726 },	   { "handoff", 1024 },
		{ "anchor", 512 },		{ "jumptrill", 2048 }, { "twohandtrill", 1024 }
	};

	size_t fourKeyCharts = 0;
	for (size_t i = 0; i < catalog.size(); ++i) {
		const auto& chart = catalog[i];
		const auto name = chart.title;
		check(keys.insert(chart.chartKey).second, "duplicate key at " + name);
		check(titles.insert(name).second, "duplicate title " + name);
		check(chart.chartKey.size() == 41 && chart.chartKey[0] == 'X',
			  "key shape of " + name);
		check(chart.layout != nullptr, "layout set for " + name);
		if (chart.layout == nullptr) {
			continue;
		}
		const auto& layout = *chart.layout;
		checkEqual(chart.totalNotes,
				   static_cast<int>(layout.notes.size()),
				   "total notes of " + name);
		// The seven-key charts and the charts that hold long notes have their
		// own checks and fixtures, and so have the charts appended after the
		// first 2491.
		if (i >= builtChartCount || chart.keyMode != "4k" ||
			chart.scoring != RulesetEngine::Family::Wife3) {
			continue;
		}
		++fourKeyCharts;
		++perFamily[{ chart.pillarId, chart.hand }];
		checkEqual(chart.totalNotes,
				   expectedNotes[chart.pillarId],
				   "expected notes of " + name);

		const auto found =
		  fixture.find(Key(chart.pillarId, chart.hand, chart.bpm));
		check(found != fixture.end(), "fixture row exists for " + name);
		if (found != fixture.end()) {
			checkEqual(
			  chart.chartKey, found->second.chartKey, "chart key of " + name);
		}
	}

	checkEqual(perFamily.size(), size_t(15), "distinct pillar and hand pairs");
	for (const auto& entry : perFamily) {
		checkEqual(entry.second,
				   53,
				   "tempos of " + entry.first.first + " " + entry.first.second);
	}
	checkEqual(fourKeyCharts, size_t(795), "four-key charts");
	checkEqual(keys.size(), allChartCount, "distinct keys");
	checkEqual(titles.size(), allChartCount, "distinct titles");
	if (catalog.size() == allChartCount) {
		// The charts of the families scored on presses alone come first: the
		// four-key charts, in the order of the families, then the seven-key
		// ones. The charts that hold long notes follow them.
		for (size_t i = 0; i < 795; ++i) {
			check(catalog[i].keyMode == "4k", "four-key chart first at " +
												std::to_string(i));
		}
		for (size_t i = 795; i < tapChartCount; ++i) {
			check(catalog[i].keyMode == "7k", "seven-key chart last at " +
												std::to_string(i));
		}
		checkEqual(catalog.front().title, "Left Trill 040 BPM", "first title");
		checkEqual(
		  catalog[794].title, "Two-Hand Trills 300 BPM", "last four-key title");
		checkEqual(catalog[795].title,
				   "Left Bracket 7K 040 BPM",
				   "first seven-key title");
		checkEqual(catalog[tapChartCount - 1].title,
				   "Two-Hand Bracket 7K 300 BPM",
				   "last title of the tap families");
		checkEqual(catalog.front().bpm, 40, "first tempo");
		checkEqual(catalog[794].bpm, 300, "last four-key tempo");
		checkEqual(catalog[tapChartCount - 1].bpm,
				   300,
				   "last tempo of the tap families");
		checkEqual(catalog[tapChartCount].title,
				   "Left Release 040 BPM",
				   "first title of the long note families");
		checkEqual(catalog[builtChartCount - 1].title,
				   "Staggered Ends 7K Center Right 300 BPM",
				   "last title of the first catalog");
		checkEqual(catalog[builtChartCount - 1].bpm,
				   300,
				   "last tempo of the first catalog");
		checkEqual(catalog[builtChartCount].title,
				   "Two-Hand Trills V2 040 BPM",
				   "first title after the first catalog");
		checkEqual(catalog.back().title,
				   "Inverse Jumpstreams 7K 300 BPM",
				   "last title");
		checkEqual(catalog.back().bpm, 300, "last tempo");
	}

	// Sections: ascending, disjoint, everything outside them empty, notes
	// accounted for once.
	for (const auto& family : families) {
		const auto name = family.titleStem;
		const auto layout = Benchmark::buildLayout(family);
		const auto* keyMode = Benchmark::findKeyMode(family.keyMode);
		if (keyMode == nullptr) {
			continue;
		}
		const auto columns = keyMode->columns;
		const std::string emptyRow(static_cast<size_t>(columns), '0');
		checkEqual(layout.sections.size(),
				   family.sections.size(),
				   "sections of " + name);
		check(layout.rows.size() % Benchmark::rowsPerBar == 0,
			  "whole bars in " + name);
		std::vector<int> owner(layout.rows.size(), -1);
		int previousEnd = 0;
		int noteSum = 0;
		for (size_t s = 0; s < layout.sections.size(); ++s) {
			const auto& span = layout.sections[s];
			check(span.firstRow >= previousEnd, "section order in " + name);
			check(span.firstRow + span.rowCount <=
					static_cast<int>(layout.rows.size()),
				  "section inside chart in " + name);
			checkEqual(span.startNoteRow,
					   span.firstRow * 12,
					   "start note row of " + name);
			checkEqual(span.endNoteRow,
					   (span.firstRow + span.rowCount) * 12,
					   "end note row of " + name);
			checkEqual(span.half, family.sections[s].half, "half of " + name);
			check(span.half == 1 || span.half == 2,
				  "half is 1 or 2 in " + name);
			checkEqual(span.rowCount,
					   family.sections[s].bars * Benchmark::rowsPerBar,
					   "section rows of " + name);
			check(!Benchmark::parseLoop(span.loop, columns).empty(),
				  "section loop has rows in " + name);
			previousEnd = span.firstRow + span.rowCount;
			for (auto r = span.firstRow;
				 r < previousEnd && r < static_cast<int>(owner.size());
				 ++r) {
				owner[static_cast<size_t>(r)] = static_cast<int>(s);
			}
			int inSection = 0;
			for (const auto& note : layout.notes) {
				if (note.noteRow >= span.startNoteRow &&
					note.noteRow < span.endNoteRow) {
					++inSection;
					checkEqual(note.half, span.half, "note half in " + name);
				}
			}
			noteSum += inSection;
		}
		checkEqual(noteSum,
				   static_cast<int>(layout.notes.size()),
				   "notes covered by sections of " + name);
		for (size_t r = 0; r < layout.rows.size(); ++r) {
			if (owner[r] < 0) {
				checkEqual(
				  layout.rows[r], emptyRow, "row outside sections in " + name);
			}
		}
		for (const auto& note : layout.notes) {
			check(note.noteRow % 12 == 0, "note row grid in " + name);
			check(note.col >= 0 && note.col < columns,
				  "note column in " + name);
		}
		for (const auto& row : layout.rows) {
			check(row.size() == static_cast<size_t>(columns),
				  "row width in " + name);
		}
		// Hand columns of the four-key families: left uses 0-1, right 2-3,
		// both uses all four. An anchor chart is named for the hand of its
		// repeated key and plays the other keys too. The seven-key families
		// are checked in testSevenKeyFamilies.
		for (const auto& note : layout.notes) {
			if (family.pillarId == "anchor" || family.keyMode != "4k") {
				continue;
			}
			if (family.hand == "left") {
				check(note.col <= 1, "left hand column in " + name);
			} else if (family.hand == "right") {
				check(note.col >= 2, "right hand column in " + name);
			}
		}
	}

	// Truncated rolling loop: 256 rows of a 6-row, 8-tap loop make 42 whole
	// repetitions and four extra rows, so each active column of half 2 holds
	// 171 taps and each of half 1 holds 192.
	for (const auto& family : families) {
		if (family.pillarId != "bracket") {
			continue;
		}
		const auto layout = Benchmark::buildLayout(family);
		int perCol[3][4] = {};
		for (const auto& note : layout.notes) {
			++perCol[note.half][note.col];
		}
		const auto first = family.hand == "left" ? 0 : 2;
		for (auto col = first; col < first + 2; ++col) {
			checkEqual(perCol[1][col],
					   192,
					   "bracket half 1 taps in " + family.titleStem);
			checkEqual(perCol[2][col],
					   171,
					   "bracket half 2 taps in " + family.titleStem);
		}
	}

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
