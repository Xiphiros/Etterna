#include "BenchmarkCatalog.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace Benchmark {

namespace {

/* Loop notation names a column with one digit, so a row is at most 9 wide. */
constexpr int maxLoopColumns = 9;

/* A long note's length has at most this many digits, so the number cannot
 * overflow; no loop has rows to spare for more. */
constexpr size_t maxLengthDigits = 4;

/* Around the length of a long note in the text a chart key is hashed from. */
constexpr char holdLengthSeparator = ':';
constexpr char holdLengthTerminator = ';';

auto
loopColumns(int columns) -> int
{
	return std::clamp(columns, 0, maxLoopColumns);
}

auto
emptyRow(int columns) -> std::string
{
	return std::string(static_cast<size_t>(loopColumns(columns)), emptyCell);
}

auto
isColumnDigit(char c, int columns) -> bool
{
	return c >= '1' && c < static_cast<char>('1' + loopColumns(columns));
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

/* A long note named in a loop, waiting for the cell it starts on. */
struct PendingHold
{
	size_t column = 0;
	int length = 0;
};

/* A head written into a row; its tail is placed once every row is known. */
struct PlacedHold
{
	size_t row = 0;
	size_t column = 0;
	int length = 0;
};

struct ParsedLoop
{
	std::vector<std::string> rows;
	LoopError error = LoopError::none;
};

/* Reads "{<key>:<length>}" starting at the '{' at text[open]. On success
 * `open` is the index of the closing '}'. */
auto
readHold(std::string_view text, size_t& open, int columns, PendingHold& hold)
  -> LoopError
{
	auto i = open + 1;
	if (i >= text.size() || !isColumnDigit(text[i], columns)) {
		return LoopError::malformedLongNote;
	}
	hold.column = static_cast<size_t>(text[i] - '1');
	++i;
	if (i >= text.size() || text[i] != ':') {
		return LoopError::malformedLongNote;
	}
	++i;
	const auto firstDigit = i;
	hold.length = 0;
	while (i < text.size() && text[i] >= '0' && text[i] <= '9' &&
		   i - firstDigit < maxLengthDigits) {
		hold.length = hold.length * 10 + (text[i] - '0');
		++i;
	}
	if (i == firstDigit || i >= text.size() || text[i] != '}') {
		return LoopError::malformedLongNote;
	}
	open = i;
	return hold.length >= 1 ? LoopError::none : LoopError::zeroLength;
}

/* A loop with a rule broken has no rows, so a caller cannot lay out half of
 * it. */
auto
parseLoopRows(std::string_view text, int columns) -> ParsedLoop
{
	ParsedLoop parsed;
	std::vector<PendingHold> pending;
	std::vector<PlacedHold> placed;
	const auto fail = [&](LoopError error) {
		parsed.rows.clear();
		parsed.error = error;
		return parsed;
	};
	// Adds a row, putting the heads that wait for a cell on it. A head on a key
	// the cell already uses is rejected, which also rejects two heads on one
	// key.
	const auto addRow = [&](std::string cells) {
		for (const auto& hold : pending) {
			if (cells[hold.column] != emptyCell) {
				return false;
			}
			cells[hold.column] = holdHeadCell;
			placed.push_back({ parsed.rows.size(), hold.column, hold.length });
		}
		pending.clear();
		parsed.rows.push_back(std::move(cells));
		return true;
	};

	for (size_t i = 0; i < text.size(); ++i) {
		const auto c = text[i];
		if (c == '{') {
			PendingHold hold;
			const auto error = readHold(text, i, columns, hold);
			if (error != LoopError::none) {
				return fail(error);
			}
			pending.push_back(hold);
		} else if (c == '[') {
			auto cells = emptyRow(columns);
			auto end = i + 1;
			while (end < text.size() && text[end] != ']') {
				if (text[end] == '{') {
					return fail(LoopError::malformedLongNote);
				}
				if (isColumnDigit(text[end], columns)) {
					cells[static_cast<size_t>(text[end] - '1')] = tapCell;
				}
				++end;
			}
			if (!addRow(std::move(cells))) {
				return fail(LoopError::keyBusy);
			}
			// Resume after the closing bracket; end is text.size() when the
			// chord is unterminated.
			i = end;
		} else if (isColumnDigit(c, columns)) {
			auto cells = emptyRow(columns);
			cells[static_cast<size_t>(c - '1')] = tapCell;
			if (!addRow(std::move(cells))) {
				return fail(LoopError::keyBusy);
			}
		} else if (c == '.') {
			if (!addRow(emptyRow(columns))) {
				return fail(LoopError::keyBusy);
			}
		}
	}
	if (!pending.empty()) {
		return fail(LoopError::malformedLongNote);
	}

	// Heads are all in place, so a note on the key between a head and its tail
	// is seen whichever of the two came first.
	for (const auto& hold : placed) {
		const auto tailRow = hold.row + static_cast<size_t>(hold.length);
		if (tailRow >= parsed.rows.size()) {
			return fail(LoopError::tailOutsideLoop);
		}
		for (auto r = hold.row + 1; r <= tailRow; ++r) {
			if (parsed.rows[r][hold.column] != emptyCell) {
				return fail(LoopError::keyBusy);
			}
		}
		parsed.rows[tailRow][hold.column] = holdTailCell;
	}
	return parsed;
}

auto
hasLongNote(const std::vector<std::string>& rows) -> bool
{
	return std::any_of(rows.begin(), rows.end(), [](const std::string& row) {
		return row.find(holdHeadCell) != std::string::npos;
	});
}

/* The rows of a section's loop, none when the loop or the section is
 * rejected. */
auto
sectionLoop(const SectionDef& section, int columns, LoopError& error)
  -> std::vector<std::string>
{
	auto parsed = parseLoopRows(section.loop, columns);
	error = parsed.error;
	if (error == LoopError::none && hasLongNote(parsed.rows) &&
		(clampedBars(section.bars) * rowsPerBar) %
			static_cast<int>(parsed.rows.size()) !=
		  0) {
		error = LoopError::partialRepetition;
		return {};
	}
	return std::move(parsed.rows);
}

/* Rows from a head to its tail, in the loop's rows; the loop is accepted, so
 * the tail exists. */
auto
holdLength(const std::vector<std::string>& loopRows,
		   size_t headRow,
		   size_t column) -> int
{
	auto row = headRow + 1;
	while (row < loopRows.size() && loopRows[row][column] != holdTailCell) {
		++row;
	}
	return static_cast<int>(row - headRow);
}

/* The sections of a family that plays each of its patterns in both halves: the
 * design in order as half 1, then the same sections in reverse order as half 2.
 * The halves hold the same notes, so the two scores compare like with like. */
auto
inBothHalves(const std::vector<SectionDef>& design) -> std::vector<SectionDef>
{
	std::vector<SectionDef> sections;
	sections.reserve(design.size() * 2);
	for (auto section : design) {
		section.half = 1;
		sections.push_back(section);
	}
	for (auto it = design.rbegin(); it != design.rend(); ++it) {
		auto section = *it;
		section.half = 2;
		sections.push_back(section);
	}
	return sections;
}

} // namespace

auto
keyModes() -> const std::vector<KeyMode>&
{
	// The hands split the columns at the middle; a mode with an odd number of
	// columns keeps the middle one apart as the center column.
	static const std::vector<KeyMode> table = {
		{ std::string(fourKeyModeId),
		  4,
		  "dance-single",
		  { 0, 1 },
		  { 2, 3 },
		  -1 },
		{ std::string(sevenKeyModeId),
		  7,
		  "kb7-single",
		  { 0, 1, 2 },
		  { 4, 5, 6 },
		  3 },
	};
	return table;
}

auto
findKeyMode(std::string_view id) -> const KeyMode*
{
	for (const auto& mode : keyModes()) {
		if (mode.id == id) {
			return &mode;
		}
	}
	return nullptr;
}

auto
families() -> const std::vector<FamilyDef>&
{
	// A family that holds long notes names this scoring, so its plays are
	// judged on their releases as well as their presses.
	constexpr auto timedReleases = RulesetEngine::Family::Wife3Ln;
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
		// Seven-key brackets. The center key (key 4) belongs to one hand, so a
		// hand has one family per owner of it: with the center key owned by the
		// other hand a hand plays keys 1+3 (5+7) against key 2 (6), with it
		// owned by this hand the hand plays two chords, 1+3 against 2+4 (5+7
		// against 4+6).
		{ "bracket7k",
		  "left",
		  "Left Bracket 7K",
		  1,
		  1,
		  { { "Odd keys first", 1, "[13]2", 16 },
			{ "Even keys first", 2, "2[13]", 16 } },
		  std::string(sevenKeyModeId),
		  "right" },
		{ "bracket7k",
		  "left",
		  "Left Bracket 7K Center",
		  1,
		  1,
		  { { "Odd keys first", 1, "[13][24]", 16 },
			{ "Even keys first", 2, "[24][13]", 16 } },
		  std::string(sevenKeyModeId),
		  "left" },
		{ "bracket7k",
		  "right",
		  "Right Bracket 7K",
		  1,
		  1,
		  { { "Odd keys first", 1, "[57]6", 16 },
			{ "Even keys first", 2, "6[57]", 16 } },
		  std::string(sevenKeyModeId),
		  "left" },
		{ "bracket7k",
		  "right",
		  "Right Bracket 7K Center",
		  1,
		  1,
		  { { "Odd keys first", 1, "[57][46]", 16 },
			{ "Even keys first", 2, "[46][57]", 16 } },
		  std::string(sevenKeyModeId),
		  "right" },
		// Both hands at once; the center key is part of the pattern, so the
		// family does not depend on which hand owns it.
		{ "twohandbracket7k",
		  "both",
		  "Two-Hand Bracket 7K",
		  1,
		  1,
		  { { "Odd keys first", 1, "[1357][246]", 16 },
			{ "Even keys first", 2, "[246][1357]", 16 } },
		  std::string(sevenKeyModeId),
		  "" },

		// Long note pillars. Every family below holds long notes, so it is
		// scored with timed releases, and plays each of its patterns once in
		// each half (inBothHalves). A loop fills its section a whole number of
		// times, so no long note is cut at the end of a section, and one rest
		// bar between sections keeps the last release of one half more than
		// twice the reach of a judgment (halvesSeparable()) from the next
		// half's first press, even at the top tempo. A right hand family is its
		// left hand family with every key k replaced by the mode's width + 1 -
		// k; the section names name fingers and stay. Release on Time: one
		// finger holds and lets go on the beat.
		{ "release",
		  "left",
		  "Left Release",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{1:4}........", 8 },
						 { "Index finger", 1, "{2:4}........", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "release",
		  "right",
		  "Right Release",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{4:4}........", 8 },
						 { "Index finger", 1, "{3:4}........", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		// Long Chords: two fingers go down and come up as one.
		{ "longchord",
		  "left",
		  "Left Long Chord",
		  1,
		  1,
		  inBothHalves({ { "Middle and index", 1, "{1:4}{2:4}........", 16 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "longchord",
		  "right",
		  "Right Long Chord",
		  1,
		  1,
		  inBothHalves({ { "Middle and index", 1, "{4:4}{3:4}........", 16 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		// Staggered Release: down together, up one after the other.
		{ "staggeredrelease",
		  "left",
		  "Left Staggered Release",
		  1,
		  1,
		  inBothHalves(
			{ { "Index, then middle", 1, "{1:6}{2:3}........", 8 },
			  { "Middle, then index", 1, "{1:3}{2:6}........", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "staggeredrelease",
		  "right",
		  "Right Staggered Release",
		  1,
		  1,
		  inBothHalves(
			{ { "Index, then middle", 1, "{4:6}{3:3}........", 8 },
			  { "Middle, then index", 1, "{4:3}{3:6}........", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		// Staggered Press: down one after the other, up together.
		{ "staggeredpress",
		  "left",
		  "Left Staggered Press",
		  1,
		  1,
		  inBothHalves({ { "Middle and index", 1, "{1:6}...{2:3}.....", 8 },
						 { "Index and middle", 1, "{2:6}...{1:3}.....", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "staggeredpress",
		  "right",
		  "Right Staggered Press",
		  1,
		  1,
		  inBothHalves({ { "Middle and index", 1, "{4:6}...{3:3}.....", 8 },
						 { "Index and middle", 1, "{3:6}...{4:3}.....", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		// Staggered Ends: both hands hold, one hand lets go first.
		{ "staggeredends",
		  "both",
		  "Staggered Ends",
		  1,
		  1,
		  inBothHalves({ { "Right hand lets go first",
						   1,
						   "{1:8}{2:8}{3:4}{4:4}............",
						   9 },
						 { "Left hand lets go first",
						   1,
						   "{1:4}{2:4}{3:8}{4:8}............",
						   9 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },

		// Seven-key long note pillars. A hand has a family per owner of the
		// center key: with the other hand owning it the hand plays its three
		// keys, with the center key its own it plays four digits and the center
		// key is the thumb. The families of both hands name the owner too,
		// because the hand that owns the center key plays key 4 in the pattern.
		// Release on Time, three fingers.
		{ "release7k",
		  "left",
		  "Left Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:4}........", 6 },
						 { "Middle finger", 1, "{2:4}........", 6 },
						 { "Index finger", 1, "{3:4}........", 6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Release on Time, four digits.
		{ "release7k",
		  "left",
		  "Left Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:4}........", 4 },
						 { "Middle finger", 1, "{2:4}........", 4 },
						 { "Index finger", 1, "{3:4}........", 4 },
						 { "Thumb", 1, "{4:4}........", 4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "release7k",
		  "right",
		  "Right Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:4}........", 6 },
						 { "Middle finger", 1, "{6:4}........", 6 },
						 { "Index finger", 1, "{5:4}........", 6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "release7k",
		  "right",
		  "Right Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:4}........", 4 },
						 { "Middle finger", 1, "{6:4}........", 4 },
						 { "Index finger", 1, "{5:4}........", 4 },
						 { "Thumb", 1, "{4:4}........", 4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Long Chords, three fingers.
		{ "longchord7k",
		  "left",
		  "Left Long Chord 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle", 1, "{1:4}{2:4}........", 4 },
						 { "Middle and index", 1, "{2:4}{3:4}........", 4 },
						 { "Ring and index", 1, "{1:4}{3:4}........", 4 },
						 { "All three", 1, "{1:4}{2:4}{3:4}........", 4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Long Chords, four digits.
		{ "longchord7k",
		  "left",
		  "Left Long Chord 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring and middle, then index and thumb",
				1,
				"{1:4}{2:4}........"
				"{3:4}{4:4}........",
				2 },
			  { "Ring and index, then middle and thumb",
				1,
				"{1:4}{3:4}........"
				"{2:4}{4:4}........",
				2 },
			  { "Ring and thumb, then middle and index",
				1,
				"{1:4}{4:4}........"
				"{2:4}{3:4}........",
				2 },
			  { "Ring, middle and thumb", 1, "{1:4}{2:4}{4:4}........", 2 },
			  { "Ring, index and thumb", 1, "{1:4}{3:4}{4:4}........", 2 },
			  { "Middle, index and thumb", 1, "{2:4}{3:4}{4:4}........", 2 },
			  { "Ring, middle and index", 1, "{1:4}{2:4}{3:4}........", 2 },
			  { "All four", 1, "{1:4}{2:4}{3:4}{4:4}........", 2 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "longchord7k",
		  "right",
		  "Right Long Chord 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle", 1, "{7:4}{6:4}........", 4 },
						 { "Middle and index", 1, "{6:4}{5:4}........", 4 },
						 { "Ring and index", 1, "{7:4}{5:4}........", 4 },
						 { "All three", 1, "{7:4}{6:4}{5:4}........", 4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "longchord7k",
		  "right",
		  "Right Long Chord 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring and middle, then index and thumb",
				1,
				"{7:4}{6:4}........"
				"{5:4}{4:4}........",
				2 },
			  { "Ring and index, then middle and thumb",
				1,
				"{7:4}{5:4}........"
				"{6:4}{4:4}........",
				2 },
			  { "Ring and thumb, then middle and index",
				1,
				"{7:4}{4:4}........"
				"{6:4}{5:4}........",
				2 },
			  { "Ring, middle and thumb", 1, "{7:4}{6:4}{4:4}........", 2 },
			  { "Ring, index and thumb", 1, "{7:4}{5:4}{4:4}........", 2 },
			  { "Middle, index and thumb", 1, "{6:4}{5:4}{4:4}........", 2 },
			  { "Ring, middle and index", 1, "{7:4}{6:4}{5:4}........", 2 },
			  { "All four", 1, "{7:4}{6:4}{5:4}{4:4}........", 2 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Staggered Release, three fingers: two orders of the other two fingers
		// for each finger that lets go first.
		{ "staggeredrelease7k",
		  "left",
		  "Left Staggered Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger lets go first",
						   1,
						   "{1:2}{2:4}{3:6}........"
						   "{1:2}{2:6}{3:4}........",
						   6 },
						 { "Middle finger lets go first",
						   1,
						   "{1:4}{2:2}{3:6}........"
						   "{1:6}{2:2}{3:4}........",
						   6 },
						 { "Index finger lets go first",
						   1,
						   "{1:4}{2:6}{3:2}........"
						   "{1:6}{2:4}{3:2}........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Staggered Release, four digits: all six orders of the three digits
		// that let go after the first. Six groups of ten rows and four rest
		// rows fill four bars exactly once.
		{ "staggeredrelease7k",
		  "left",
		  "Left Staggered Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger lets go first",
						   1,
						   "{1:2}{2:4}{3:6}{4:8}.........."
						   "{1:2}{2:4}{3:8}{4:6}.........."
						   "{1:2}{2:6}{3:4}{4:8}.........."
						   "{1:2}{2:8}{3:4}{4:6}.........."
						   "{1:2}{2:6}{3:8}{4:4}.........."
						   "{1:2}{2:8}{3:6}{4:4}.........."
						   "....",
						   4 },
						 { "Middle finger lets go first",
						   1,
						   "{1:4}{2:2}{3:6}{4:8}.........."
						   "{1:4}{2:2}{3:8}{4:6}.........."
						   "{1:6}{2:2}{3:4}{4:8}.........."
						   "{1:8}{2:2}{3:4}{4:6}.........."
						   "{1:6}{2:2}{3:8}{4:4}.........."
						   "{1:8}{2:2}{3:6}{4:4}.........."
						   "....",
						   4 },
						 { "Index finger lets go first",
						   1,
						   "{1:4}{2:6}{3:2}{4:8}.........."
						   "{1:4}{2:8}{3:2}{4:6}.........."
						   "{1:6}{2:4}{3:2}{4:8}.........."
						   "{1:8}{2:4}{3:2}{4:6}.........."
						   "{1:6}{2:8}{3:2}{4:4}.........."
						   "{1:8}{2:6}{3:2}{4:4}.........."
						   "....",
						   4 },
						 { "Thumb lets go first",
						   1,
						   "{1:4}{2:6}{3:8}{4:2}.........."
						   "{1:4}{2:8}{3:6}{4:2}.........."
						   "{1:6}{2:4}{3:8}{4:2}.........."
						   "{1:8}{2:4}{3:6}{4:2}.........."
						   "{1:6}{2:8}{3:4}{4:2}.........."
						   "{1:8}{2:6}{3:4}{4:2}.........."
						   "....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "staggeredrelease7k",
		  "right",
		  "Right Staggered Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger lets go first",
						   1,
						   "{7:2}{6:4}{5:6}........"
						   "{7:2}{6:6}{5:4}........",
						   6 },
						 { "Middle finger lets go first",
						   1,
						   "{7:4}{6:2}{5:6}........"
						   "{7:6}{6:2}{5:4}........",
						   6 },
						 { "Index finger lets go first",
						   1,
						   "{7:4}{6:6}{5:2}........"
						   "{7:6}{6:4}{5:2}........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "staggeredrelease7k",
		  "right",
		  "Right Staggered Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger lets go first",
						   1,
						   "{7:2}{6:4}{5:6}{4:8}.........."
						   "{7:2}{6:4}{5:8}{4:6}.........."
						   "{7:2}{6:6}{5:4}{4:8}.........."
						   "{7:2}{6:8}{5:4}{4:6}.........."
						   "{7:2}{6:6}{5:8}{4:4}.........."
						   "{7:2}{6:8}{5:6}{4:4}.........."
						   "....",
						   4 },
						 { "Middle finger lets go first",
						   1,
						   "{7:4}{6:2}{5:6}{4:8}.........."
						   "{7:4}{6:2}{5:8}{4:6}.........."
						   "{7:6}{6:2}{5:4}{4:8}.........."
						   "{7:8}{6:2}{5:4}{4:6}.........."
						   "{7:6}{6:2}{5:8}{4:4}.........."
						   "{7:8}{6:2}{5:6}{4:4}.........."
						   "....",
						   4 },
						 { "Index finger lets go first",
						   1,
						   "{7:4}{6:6}{5:2}{4:8}.........."
						   "{7:4}{6:8}{5:2}{4:6}.........."
						   "{7:6}{6:4}{5:2}{4:8}.........."
						   "{7:8}{6:4}{5:2}{4:6}.........."
						   "{7:6}{6:8}{5:2}{4:4}.........."
						   "{7:8}{6:6}{5:2}{4:4}.........."
						   "....",
						   4 },
						 { "Thumb lets go first",
						   1,
						   "{7:4}{6:6}{5:8}{4:2}.........."
						   "{7:4}{6:8}{5:6}{4:2}.........."
						   "{7:6}{6:4}{5:8}{4:2}.........."
						   "{7:8}{6:4}{5:6}{4:2}.........."
						   "{7:6}{6:8}{5:4}{4:2}.........."
						   "{7:8}{6:6}{5:4}{4:2}.........."
						   "....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Staggered Press, three fingers: two orders of the other two fingers
		// for each finger that goes down first.
		{ "staggeredpress7k",
		  "left",
		  "Left Staggered Press 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger goes down first",
						   1,
						   "{1:6}..{2:4}..{3:2}...."
						   "{1:6}..{3:4}..{2:2}....",
						   6 },
						 { "Middle finger goes down first",
						   1,
						   "{2:6}..{1:4}..{3:2}...."
						   "{2:6}..{3:4}..{1:2}....",
						   6 },
						 { "Index finger goes down first",
						   1,
						   "{3:6}..{1:4}..{2:2}...."
						   "{3:6}..{2:4}..{1:2}....",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Staggered Press, four digits: all six orders of the three digits that
		// go down after the first, in four bars like Staggered Release.
		{ "staggeredpress7k",
		  "left",
		  "Left Staggered Press 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger goes down first",
						   1,
						   "{1:8}..{2:6}..{3:4}..{4:2}...."
						   "{1:8}..{2:6}..{4:4}..{3:2}...."
						   "{1:8}..{3:6}..{2:4}..{4:2}...."
						   "{1:8}..{3:6}..{4:4}..{2:2}...."
						   "{1:8}..{4:6}..{2:4}..{3:2}...."
						   "{1:8}..{4:6}..{3:4}..{2:2}...."
						   "....",
						   4 },
						 { "Middle finger goes down first",
						   1,
						   "{2:8}..{1:6}..{3:4}..{4:2}...."
						   "{2:8}..{1:6}..{4:4}..{3:2}...."
						   "{2:8}..{3:6}..{1:4}..{4:2}...."
						   "{2:8}..{3:6}..{4:4}..{1:2}...."
						   "{2:8}..{4:6}..{1:4}..{3:2}...."
						   "{2:8}..{4:6}..{3:4}..{1:2}...."
						   "....",
						   4 },
						 { "Index finger goes down first",
						   1,
						   "{3:8}..{1:6}..{2:4}..{4:2}...."
						   "{3:8}..{1:6}..{4:4}..{2:2}...."
						   "{3:8}..{2:6}..{1:4}..{4:2}...."
						   "{3:8}..{2:6}..{4:4}..{1:2}...."
						   "{3:8}..{4:6}..{1:4}..{2:2}...."
						   "{3:8}..{4:6}..{2:4}..{1:2}...."
						   "....",
						   4 },
						 { "Thumb goes down first",
						   1,
						   "{4:8}..{1:6}..{2:4}..{3:2}...."
						   "{4:8}..{1:6}..{3:4}..{2:2}...."
						   "{4:8}..{2:6}..{1:4}..{3:2}...."
						   "{4:8}..{2:6}..{3:4}..{1:2}...."
						   "{4:8}..{3:6}..{1:4}..{2:2}...."
						   "{4:8}..{3:6}..{2:4}..{1:2}...."
						   "....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "staggeredpress7k",
		  "right",
		  "Right Staggered Press 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger goes down first",
						   1,
						   "{7:6}..{6:4}..{5:2}...."
						   "{7:6}..{5:4}..{6:2}....",
						   6 },
						 { "Middle finger goes down first",
						   1,
						   "{6:6}..{7:4}..{5:2}...."
						   "{6:6}..{5:4}..{7:2}....",
						   6 },
						 { "Index finger goes down first",
						   1,
						   "{5:6}..{7:4}..{6:2}...."
						   "{5:6}..{6:4}..{7:2}....",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "staggeredpress7k",
		  "right",
		  "Right Staggered Press 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger goes down first",
						   1,
						   "{7:8}..{6:6}..{5:4}..{4:2}...."
						   "{7:8}..{6:6}..{4:4}..{5:2}...."
						   "{7:8}..{5:6}..{6:4}..{4:2}...."
						   "{7:8}..{5:6}..{4:4}..{6:2}...."
						   "{7:8}..{4:6}..{6:4}..{5:2}...."
						   "{7:8}..{4:6}..{5:4}..{6:2}...."
						   "....",
						   4 },
						 { "Middle finger goes down first",
						   1,
						   "{6:8}..{7:6}..{5:4}..{4:2}...."
						   "{6:8}..{7:6}..{4:4}..{5:2}...."
						   "{6:8}..{5:6}..{7:4}..{4:2}...."
						   "{6:8}..{5:6}..{4:4}..{7:2}...."
						   "{6:8}..{4:6}..{7:4}..{5:2}...."
						   "{6:8}..{4:6}..{5:4}..{7:2}...."
						   "....",
						   4 },
						 { "Index finger goes down first",
						   1,
						   "{5:8}..{7:6}..{6:4}..{4:2}...."
						   "{5:8}..{7:6}..{4:4}..{6:2}...."
						   "{5:8}..{6:6}..{7:4}..{4:2}...."
						   "{5:8}..{6:6}..{4:4}..{7:2}...."
						   "{5:8}..{4:6}..{7:4}..{6:2}...."
						   "{5:8}..{4:6}..{6:4}..{7:2}...."
						   "....",
						   4 },
						 { "Thumb goes down first",
						   1,
						   "{4:8}..{7:6}..{6:4}..{5:2}...."
						   "{4:8}..{7:6}..{5:4}..{6:2}...."
						   "{4:8}..{6:6}..{7:4}..{5:2}...."
						   "{4:8}..{6:6}..{5:4}..{7:2}...."
						   "{4:8}..{5:6}..{7:4}..{6:2}...."
						   "{4:8}..{5:6}..{6:4}..{7:2}...."
						   "....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		// Staggered Ends: both hands hold and one lets go first. The owner of
		// the center key plays key 4, so the pattern depends on the owner.
		{ "staggeredends7k",
		  "both",
		  "Staggered Ends 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Right hand lets go first",
						   1,
						   "{1:8}{2:8}{3:8}{4:8}{5:4}{6:4}{7:4}............",
						   9 },
						 { "Left hand lets go first",
						   1,
						   "{1:4}{2:4}{3:4}{4:4}{5:8}{6:8}{7:8}............",
						   9 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "staggeredends7k",
		  "both",
		  "Staggered Ends 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Right hand lets go first",
						   1,
						   "{1:8}{2:8}{3:8}{4:4}{5:4}{6:4}{7:4}............",
						   9 },
						 { "Left hand lets go first",
						   1,
						   "{1:4}{2:4}{3:4}{4:8}{5:8}{6:8}{7:8}............",
						   9 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
	};
	return table;
}

auto
isSameFamily(const FamilyDef& a, const FamilyDef& b) -> bool
{
	return a.pillarId == b.pillarId && a.hand == b.hand &&
		   a.keyMode == b.keyMode && a.centerKeyHand == b.centerKeyHand;
}

auto
checkVersions(const std::vector<FamilyDef>& table) -> VersionError
{
	for (size_t i = 0; i < table.size(); ++i) {
		// Each family is checked once, from its first member in the table.
		const auto isFirst =
		  std::none_of(table.begin(),
					   table.begin() + static_cast<std::ptrdiff_t>(i),
					   [&](const FamilyDef& earlier) {
						   return isSameFamily(earlier, table[i]);
					   });
		if (!isFirst) {
			continue;
		}
		std::vector<int> versions;
		for (const auto& family : table) {
			if (isSameFamily(family, table[i])) {
				versions.push_back(family.version);
			}
		}
		std::sort(versions.begin(), versions.end());
		if (std::adjacent_find(versions.begin(), versions.end()) !=
			versions.end()) {
			return VersionError::repeatedVersion;
		}
		for (size_t n = 0; n < versions.size(); ++n) {
			if (versions[n] != static_cast<int>(n) + 1) {
				return VersionError::missingVersion;
			}
		}
	}
	return VersionError::none;
}

auto
isCurrentVersion(const std::vector<FamilyDef>& table, const FamilyDef& family)
  -> bool
{
	return std::none_of(
	  table.begin(), table.end(), [&](const FamilyDef& other) {
		  return isSameFamily(other, family) && other.version > family.version;
	  });
}

auto
findFamily(const std::vector<FamilyDef>& table,
		   std::string_view pillarId,
		   std::string_view hand,
		   std::string_view centerKeyHand) -> const FamilyDef*
{
	const FamilyDef* match = nullptr;
	for (const auto& family : table) {
		if (family.pillarId == pillarId && family.hand == hand &&
			(family.centerKeyHand.empty() ||
			 family.centerKeyHand == centerKeyHand)) {
			match = &family;
			break;
		}
	}
	if (match == nullptr) {
		return nullptr;
	}
	// The versions of a family share the fields the match reads, so each of
	// them matches too; the first one in the table is not necessarily the
	// current one.
	const FamilyDef* current = match;
	for (const auto& family : table) {
		if (isSameFamily(family, *match) && family.version > current->version) {
			current = &family;
		}
	}
	return current;
}

auto
familyOfChart(const std::vector<FamilyDef>& table, const Chart& chart)
  -> const FamilyDef*
{
	for (const auto& family : table) {
		if (family.pillarId == chart.pillarId && family.hand == chart.hand &&
			family.keyMode == chart.keyMode &&
			family.centerKeyHand == chart.centerKeyHand &&
			family.version == chart.version) {
			return &family;
		}
	}
	return nullptr;
}

auto
findFamily(std::string_view pillarId,
		   std::string_view hand,
		   std::string_view centerKeyHand) -> const FamilyDef*
{
	return findFamily(families(), pillarId, hand, centerKeyHand);
}

auto
tempoRange() -> const TempoRange&
{
	// The catalog stands on the standard library alone, so it keeps its own
	// copy of the tempos. The first is Training::lowestChartBpm, below the
	// tempo counted progress starts at; the last and the step are
	// Training::maxBpm and Training::bpmStep. The training model test pins all
	// three.
	static const TempoRange range = { 40, 300, 5 };
	return range;
}

auto
parseLoop(std::string_view text, int columns) -> std::vector<std::string>
{
	return parseLoopRows(text, columns).rows;
}

auto
checkLoop(std::string_view text, int columns) -> LoopError
{
	return parseLoopRows(text, columns).error;
}

auto
checkSection(const SectionDef& section, int columns) -> LoopError
{
	auto error = LoopError::none;
	sectionLoop(section, columns, error);
	return error;
}

auto
buildLayout(const FamilyDef& family) -> Layout
{
	Layout layout;
	const auto* keyMode = findKeyMode(family.keyMode);
	if (keyMode == nullptr) {
		return layout;
	}
	const auto columns = keyMode->columns;
	const auto rest = emptyRow(columns);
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
		auto loopError = LoopError::none;
		const auto loopRows = sectionLoop(section, columns, loopError);

		for (auto n = 0; n < rowCount; ++n) {
			const auto loopIndex = loopRows.empty()
									 ? size_t(0)
									 : static_cast<size_t>(n) % loopRows.size();
			const auto& line = loopRows.empty() ? rest : loopRows[loopIndex];
			const auto noteRow =
			  static_cast<int>(layout.rows.size()) * noteRowsPerLine;
			layout.rows.push_back(line);
			for (auto col = 0; col < columns; ++col) {
				const auto cell = line[static_cast<size_t>(col)];
				// A tail ends a long note that its head already counts.
				if (cell == emptyCell || cell == holdTailCell) {
					continue;
				}
				NotePos note{ col, noteRow, section.half };
				if (cell == holdHeadCell) {
					note.durationNoteRows =
					  holdLength(
						loopRows, loopIndex, static_cast<size_t>(col)) *
					  noteRowsPerLine;
				}
				layout.notes.push_back(note);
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
computeChartKeyFromRows(const std::vector<KeyRow>& rows,
						const Sha1HexFn& sha1Hex) -> std::string
{
	if (!sha1Hex) {
		return {};
	}
	std::string preimage;
	for (const auto& row : rows) {
		const auto hasNote = std::any_of(row.cells.begin(),
										 row.cells.end(),
										 [](char c) { return c != emptyCell; });
		if (!hasNote) {
			continue;
		}
		preimage += row.cells;
		preimage += std::to_string(row.tempo);
		// The fences keep a length from being read as cells or a tempo, and a
		// row without long notes adds nothing to the text of the engine's own
		// key.
		for (const auto length : row.holdLengths) {
			preimage += holdLengthSeparator;
			preimage += std::to_string(length);
			preimage += holdLengthTerminator;
		}
	}
	return "X" + sha1Hex(preimage);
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
	const auto tempo = static_cast<int>(static_cast<float>(bpm) + 0.374643F);

	std::vector<KeyRow> keyRows;
	keyRows.reserve(rows.size());
	for (size_t r = 0; r < rows.size(); ++r) {
		KeyRow keyRow;
		// The engine reads a hold tail into the hold's head, so the column of a
		// tail holds no note of its own and the row may hold none at all.
		keyRow.cells = rows[r];
		std::replace(
		  keyRow.cells.begin(), keyRow.cells.end(), holdTailCell, emptyCell);
		keyRow.tempo = tempo;
		for (size_t col = 0; col < rows[r].size(); ++col) {
			if (rows[r][col] != holdHeadCell) {
				continue;
			}
			// The tail is the next tail cell in the column; a head with none
			// has length 0.
			auto end = r + 1;
			while (end < rows.size() && rows[end][col] != holdTailCell) {
				++end;
			}
			keyRow.holdLengths.push_back(
			  end < rows.size() ? static_cast<int>(end - r) * noteRowsPerLine
								: 0);
		}
		keyRows.push_back(std::move(keyRow));
	}
	return computeChartKeyFromRows(keyRows, sha1Hex);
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
		   const Sha1HexFn& sha1Hex,
		   bool current) -> Chart
{
	Chart chart;
	chart.pillarId = family.pillarId;
	chart.hand = family.hand;
	chart.title = chartTitle(family, bpm);
	chart.bpm = bpm;
	chart.keyMode = family.keyMode;
	chart.centerKeyHand = family.centerKeyHand;
	chart.scoring = family.scoring;
	chart.version = family.version;
	chart.current = current;
	if (layout) {
		chart.chartKey = computeChartKey(layout->rows, bpm, sha1Hex);
		chart.totalNotes = static_cast<int>(layout->notes.size());
	}
	chart.layout = layout;
	return chart;
}

auto
buildCatalog(const std::vector<FamilyDef>& table, const Sha1HexFn& sha1Hex)
  -> std::vector<Chart>
{
	const auto& range = tempoRange();
	std::vector<Chart> charts;
	for (const auto& family : table) {
		const auto layout = std::make_shared<const Layout>(buildLayout(family));
		const auto current = isCurrentVersion(table, family);
		for (auto bpm = range.minBpm; bpm <= range.maxBpm;
			 bpm += std::max(1, range.stepBpm)) {
			charts.push_back(buildChart(family, layout, bpm, sha1Hex, current));
		}
	}
	return charts;
}

auto
buildCatalog(const Sha1HexFn& sha1Hex) -> std::vector<Chart>
{
	return buildCatalog(families(), sha1Hex);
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
findChartByCenterKey(const CatalogIndex& index,
					 std::string_view pillarId,
					 std::string_view hand,
					 int bpm,
					 std::string_view centerKeyHand) -> const Chart*
{
	for (const auto& chart : index.charts) {
		if (chart.current && chart.pillarId == pillarId && chart.hand == hand &&
			chart.bpm == bpm &&
			(chart.centerKeyHand.empty() ||
			 chart.centerKeyHand == centerKeyHand)) {
			return &chart;
		}
	}
	return nullptr;
}

namespace {

/* The part of a folder name that tells the versions of a family apart. The
 * first version has none, so its folder keeps the name it always had. */
auto
versionPart(int version) -> std::string
{
	return version > 1 ? "-v" + std::to_string(version) : std::string();
}

} // namespace

auto
chartFolderName(const std::string& pillarId,
				const std::string& hand,
				int bpm,
				int version) -> std::string
{
	return pillarId + "-" + hand + versionPart(version) + "-" +
		   zeroPadded(bpm, 3);
}

auto
chartFolderName(const std::string& keyMode,
				const std::string& pillarId,
				const std::string& hand,
				const std::string& centerKeyHand,
				int bpm,
				int version) -> std::string
{
	if (keyMode == fourKeyModeId) {
		return chartFolderName(pillarId, hand, bpm, version);
	}
	auto name = keyMode + "-" + pillarId + "-" + hand;
	if (!centerKeyHand.empty()) {
		name += "-center-" + centerKeyHand;
	}
	return name + versionPart(version) + "-" + zeroPadded(bpm, 3);
}

auto
chartFolderName(const Chart& chart) -> std::string
{
	return chartFolderName(chart.keyMode,
						   chart.pillarId,
						   chart.hand,
						   chart.centerKeyHand,
						   chart.bpm,
						   chart.version);
}

} // namespace Benchmark
