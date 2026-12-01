// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the benchmark catalog: the loop parser, the layout, and
// the chart keys against tests/training/benchmark_keys.tsv and
// tests/training/benchmark_keys_added.tsv. Run from the repository root.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "sha1_for_tests.h"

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
	checkEqual(index.byKey.size(), size_t(735), "indexed key count");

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
		checkEqual(
		  folder,
		  Benchmark::chartFolderName(chart.pillarId, chart.hand, chart.bpm),
		  "folder name depends on pillar, hand and tempo");
	}
	checkEqual(folders.size(), size_t(735), "distinct folder names");
	checkEqual(Benchmark::chartFolderName("trill", "left", 65),
			   "trill-left-065",
			   "folder name shape");
	checkEqual(Benchmark::chartFolderName("handoff", "both", 300),
			   "handoff-both-300",
			   "folder name at the top tempo");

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
		const Benchmark::FamilyDef* family = nullptr;
		for (const auto& candidate : Benchmark::families()) {
			if (candidate.pillarId == expected.pillarId &&
				candidate.hand == expected.hand) {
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

		// The catalog holds 49 charts of this family, folders named from
		// pillar, hand and tempo.
		int count = 0;
		for (const auto& chart : catalog) {
			if (chart.pillarId == expected.pillarId &&
				chart.hand == expected.hand) {
				++count;
				checkEqual(
				  chart.totalNotes, expected.notes, "chart notes of " + label);
			}
		}
		checkEqual(count, 49, "charts of " + label);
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
					   "twohandtrill-both-300",
					   "folder of the two-hand trills at 300");
		}
		if (chart.pillarId == "jumptrill" && chart.bpm == 60) {
			checkEqual(Benchmark::chartFolderName(chart),
					   "jumptrill-both-060",
					   "folder of the jumptrills at 60");
		}
	}
}

} // namespace

int
main()
{
	testSha1Helper();
	testParseLoop();
	testLayoutOfSyntheticFamily();
	testKeyPreimage();
	testBadInput();

	std::map<Key, FixtureRow> fixture;
	checkEqual(loadFixtureFile("tests/training/benchmark_keys.tsv", fixture),
			   size_t(539),
			   "rows of the first reference file");
	checkEqual(
	  loadFixtureFile("tests/training/benchmark_keys_added.tsv", fixture),
	  size_t(196),
	  "rows of the second reference file");
	checkEqual(fixture.size(), size_t(735), "fixture row count");

	const auto& families = Benchmark::families();
	checkEqual(families.size(), size_t(15), "family count");
	const auto catalog = Benchmark::buildCatalog(sha1_for_tests::sha1Hex);
	checkEqual(catalog.size(), size_t(735), "catalog size");
	testIndexAndFolders(catalog, fixture);
	testAddedFamilies(catalog);

	std::map<std::pair<std::string, std::string>, int> perFamily;
	std::set<std::string> keys;
	std::set<std::string> titles;
	std::map<std::string, int> expectedNotes = {
		{ "trill", 1024 },		{ "triples", 768 },	   { "double", 1024 },
		{ "paradiddle", 1024 }, { "bracket", 726 },	   { "handoff", 1024 },
		{ "anchor", 512 },		{ "jumptrill", 2048 }, { "twohandtrill", 1024 }
	};

	for (const auto& chart : catalog) {
		const auto name = chart.title;
		++perFamily[{ chart.pillarId, chart.hand }];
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
				   49,
				   "tempos of " + entry.first.first + " " + entry.first.second);
	}
	checkEqual(keys.size(), size_t(735), "distinct keys");
	if (!catalog.empty()) {
		checkEqual(catalog.front().title, "Left Trill 060 BPM", "first title");
		checkEqual(
		  catalog.back().title, "Two-Hand Trills 300 BPM", "last title");
		checkEqual(catalog.front().bpm, 60, "first tempo");
		checkEqual(catalog.back().bpm, 300, "last tempo");
	}

	// Sections: ascending, disjoint, everything outside them empty, notes
	// accounted for once.
	for (const auto& family : families) {
		const auto name = family.titleStem;
		const auto layout = Benchmark::buildLayout(family);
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
			check(!Benchmark::parseLoop(span.loop).empty(),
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
				  layout.rows[r], "0000", "row outside sections in " + name);
			}
		}
		for (const auto& note : layout.notes) {
			check(note.noteRow % 12 == 0, "note row grid in " + name);
			check(note.col >= 0 && note.col < 4, "note column in " + name);
		}
		for (const auto& row : layout.rows) {
			check(row.size() == 4, "row width in " + name);
		}
		// Hand columns: left uses 0-1, right 2-3, both uses all four. An anchor
		// chart is named for the hand of its repeated key and plays the other
		// keys too.
		for (const auto& note : layout.notes) {
			if (family.pillarId == "anchor") {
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
