// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Standalone test of the benchmark catalog: the loop parser, the layout, and
// the chart keys against tests/training/benchmark_keys.tsv. Run from the
// repository root.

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

auto
loadFixture() -> std::map<Key, FixtureRow>
{
	std::map<Key, FixtureRow> rows;
	std::ifstream in("tests/training/benchmark_keys.tsv");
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
	return rows;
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
	checkEqual(index.byKey.size(), size_t(539), "indexed key count");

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
	checkEqual(folders.size(), size_t(539), "distinct folder names");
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

} // namespace

int
main()
{
	testSha1Helper();
	testParseLoop();
	testLayoutOfSyntheticFamily();
	testKeyPreimage();
	testBadInput();

	const auto fixture = loadFixture();
	checkEqual(fixture.size(), size_t(539), "fixture row count");

	const auto& families = Benchmark::families();
	checkEqual(families.size(), size_t(11), "family count");
	const auto catalog = Benchmark::buildCatalog(sha1_for_tests::sha1Hex);
	checkEqual(catalog.size(), size_t(539), "catalog size");
	testIndexAndFolders(catalog, fixture);

	std::map<std::pair<std::string, std::string>, int> perFamily;
	std::set<std::string> keys;
	std::set<std::string> titles;
	std::map<std::string, int> expectedNotes = {
		{ "trill", 1024 },		{ "triples", 768 }, { "double", 1024 },
		{ "paradiddle", 1024 }, { "bracket", 726 }, { "handoff", 1024 }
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

	checkEqual(perFamily.size(), size_t(11), "distinct pillar and hand pairs");
	for (const auto& entry : perFamily) {
		checkEqual(entry.second,
				   49,
				   "tempos of " + entry.first.first + " " + entry.first.second);
	}
	checkEqual(keys.size(), size_t(539), "distinct keys");
	if (!catalog.empty()) {
		checkEqual(catalog.front().title, "Left Trill 060 BPM", "first title");
		checkEqual(catalog.back().title, "Handoff Rolls 300 BPM", "last title");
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
		// Hand columns: left uses 0-1, right 2-3, both uses all four.
		for (const auto& note : layout.notes) {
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
