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
		// The families after the first 47, in four blocks: tap families of
		// four keys, opening with the second versions of Two-Hand Trills and
		// Jumptrills; tap families of seven keys; long note families of four
		// keys; long note families of seven keys.
		{ "twohandtrill",
		  "both",
		  "Two-Hand Trills V2",
		  1,
		  1,
		  inBothHalves({ { "Keys 1 and 3", 1, "13", 4 },
						 { "Keys 2 and 4", 1, "24", 4 },
						 { "Keys 4 and 1", 1, "41", 4 },
						 { "Keys 3 and 2", 1, "32", 4 },
						 { "Keys 3 and 1", 1, "31", 4 },
						 { "Keys 4 and 2", 1, "42", 4 },
						 { "Keys 1 and 4", 1, "14", 4 },
						 { "Keys 2 and 3", 1, "23", 4 } }),
		  std::string(fourKeyModeId),
		  "",
		  RulesetEngine::Family::Wife3,
		  2 },
		{ "jumptrill",
		  "both",
		  "Jumptrills V2",
		  1,
		  1,
		  inBothHalves({ { "Hand against hand", 1, "[12][34]", 5 },
						 { "Split", 1, "[13][24]", 5 },
						 { "Outer against inner", 1, "[14][23]", 5 },
						 { "Right hand first", 1, "[34][12]", 5 },
						 { "Split, the other chord first", 1, "[24][13]", 5 },
						 { "Outer against inner, the other chord first",
						   1,
						   "[23][14]",
						   5 } }),
		  std::string(fourKeyModeId),
		  "",
		  RulesetEngine::Family::Wife3,
		  2 },
		{ "chordroll",
		  "both",
		  "Chord Rolls",
		  1,
		  1,
		  inBothHalves({ { "Chord Rolls", 1, "[1234]1234[1234]4321", 32 } }) },
		{ "chordjack",
		  "both",
		  "Chordjacks",
		  1,
		  1,
		  inBothHalves({ { "Key 1 stays", 1, "[12][13][14]", 8 },
						 { "Key 2 stays", 1, "[12][23][24]", 8 },
						 { "Key 3 stays", 1, "[13][23][34]", 8 },
						 { "Key 4 stays", 1, "[14][24][34]", 8 } }) },
		{ "trill7k",
		  "left",
		  "Left Trill 7K",
		  1,
		  1,
		  { { "Ring and middle", 1, "12", 10 },
			{ "Middle and index", 1, "23", 10 },
			{ "Ring and index", 1, "13", 10 },
			{ "Ring and middle", 2, "21", 10 },
			{ "Middle and index", 2, "32", 10 },
			{ "Ring and index", 2, "31", 10 } },
		  std::string(sevenKeyModeId),
		  "right" },
		{ "trill7k",
		  "left",
		  "Left Trill 7K Center",
		  1,
		  1,
		  { { "Ring and middle", 1, "12", 5 },
			{ "Middle and index", 1, "23", 5 },
			{ "Ring and index", 1, "13", 5 },
			{ "Index and thumb", 1, "34", 5 },
			{ "Middle and thumb", 1, "24", 5 },
			{ "Ring and thumb", 1, "14", 5 },
			{ "Ring and middle", 2, "21", 5 },
			{ "Middle and index", 2, "32", 5 },
			{ "Ring and index", 2, "31", 5 },
			{ "Index and thumb", 2, "43", 5 },
			{ "Middle and thumb", 2, "42", 5 },
			{ "Ring and thumb", 2, "41", 5 } },
		  std::string(sevenKeyModeId),
		  "left" },
		{ "trill7k",
		  "right",
		  "Right Trill 7K",
		  1,
		  1,
		  { { "Ring and middle", 1, "76", 10 },
			{ "Middle and index", 1, "65", 10 },
			{ "Ring and index", 1, "75", 10 },
			{ "Ring and middle", 2, "67", 10 },
			{ "Middle and index", 2, "56", 10 },
			{ "Ring and index", 2, "57", 10 } },
		  std::string(sevenKeyModeId),
		  "left" },
		{ "trill7k",
		  "right",
		  "Right Trill 7K Center",
		  1,
		  1,
		  { { "Ring and middle", 1, "76", 5 },
			{ "Middle and index", 1, "65", 5 },
			{ "Ring and index", 1, "75", 5 },
			{ "Index and thumb", 1, "54", 5 },
			{ "Middle and thumb", 1, "64", 5 },
			{ "Ring and thumb", 1, "74", 5 },
			{ "Ring and middle", 2, "67", 5 },
			{ "Middle and index", 2, "56", 5 },
			{ "Ring and index", 2, "57", 5 },
			{ "Index and thumb", 2, "45", 5 },
			{ "Middle and thumb", 2, "46", 5 },
			{ "Ring and thumb", 2, "47", 5 } },
		  std::string(sevenKeyModeId),
		  "right" },
		{ "twohandtrill7k",
		  "both",
		  "Two-Hand Trills 7K Center Left",
		  1,
		  1,
		  inBothHalves(
			{ { "Round 1 of 3, left hand first", 1, "1515262645453737", 5 },
			  { "Round 2 of 3, left hand first", 1, "1616272746463535", 5 },
			  { "Round 3 of 3, left hand first", 1, "1717252547473636", 5 },
			  { "Round 1 of 3, right hand first", 1, "5151626254547373", 5 },
			  { "Round 2 of 3, right hand first", 1, "6161727264645353", 5 },
			  { "Round 3 of 3, right hand first", 1, "7171525274746363", 5 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "twohandtrill7k",
		  "both",
		  "Two-Hand Trills 7K Center Right",
		  1,
		  1,
		  inBothHalves(
			{ { "Round 1 of 3, left hand first", 1, "1515262614143737", 5 },
			  { "Round 2 of 3, left hand first", 1, "1616272735352424", 5 },
			  { "Round 3 of 3, left hand first", 1, "1717363625253434", 5 },
			  { "Round 1 of 3, right hand first", 1, "5151626241417373", 5 },
			  { "Round 2 of 3, right hand first", 1, "6161727253534242", 5 },
			  { "Round 3 of 3, right hand first", 1, "7171636352524343", 5 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "splitjumptrill7k",
		  "both",
		  "Split Jumptrills 7K Center Left",
		  1,
		  1,
		  { { "Round 1 of 3, first way round",
			  1,
			  "[15][26][15][26][37][26][37][26][15]"
			  "[37][15][37][46][35][46][35][26][47]"
			  "[26][47][15][47][15][47]",
			  5 },
			{ "Round 2 of 3, first way round",
			  1,
			  "[16][27][16][27][15][36][15][36][25]"
			  "[37][25][37][15][46][15][46][25][47]"
			  "[25][47][36][47][36][47]",
			  5 },
			{ "Round 3 of 3, first way round",
			  1,
			  "[15][27][15][27][36][25][36][25][16]"
			  "[37][16][37][25][46][25][46][35][47]"
			  "[35][47][16][47][16][47]",
			  5 },
			{ "Round 1 of 3, second way round",
			  1,
			  "[16][25][16][25][36][27][36][27][35]"
			  "[17][35][17][36][45][36][45][27][46]"
			  "[27][46][17][45][17][45]",
			  5 },
			{ "Round 2 of 3, second way round",
			  1,
			  "[17][26][17][26][35][27][35][27][16]"
			  "[35][16][35][46][37][46][37][45][27]"
			  "[45][27][16][45][16][45]",
			  5 },
			{ "Round 3 of 3, second way round",
			  1,
			  "[17][25][17][25][17][36][17][36][45]"
			  "[37][45][37][26][35][26][35][26][45]"
			  "[26][45][17][46][17][46]",
			  5 },
			{ "Round 1 of 3, first way round",
			  2,
			  "[26][15][26][15][26][37][26][37][37]"
			  "[15][37][15][35][46][35][46][47][26]"
			  "[47][26][47][15][47][15]",
			  5 },
			{ "Round 2 of 3, first way round",
			  2,
			  "[27][16][27][16][36][15][36][15][37]"
			  "[25][37][25][46][15][46][15][47][25]"
			  "[47][25][47][36][47][36]",
			  5 },
			{ "Round 3 of 3, first way round",
			  2,
			  "[27][15][27][15][25][36][25][36][37]"
			  "[16][37][16][46][25][46][25][47][35]"
			  "[47][35][47][16][47][16]",
			  5 },
			{ "Round 1 of 3, second way round",
			  2,
			  "[25][16][25][16][27][36][27][36][17]"
			  "[35][17][35][45][36][45][36][46][27]"
			  "[46][27][45][17][45][17]",
			  5 },
			{ "Round 2 of 3, second way round",
			  2,
			  "[26][17][26][17][27][35][27][35][35]"
			  "[16][35][16][37][46][37][46][27][45]"
			  "[27][45][45][16][45][16]",
			  5 },
			{ "Round 3 of 3, second way round",
			  2,
			  "[25][17][25][17][36][17][36][17][37]"
			  "[45][37][45][35][26][35][26][45][26]"
			  "[45][26][46][17][46][17]",
			  5 } },
		  std::string(sevenKeyModeId),
		  "left" },
		{ "splitjumptrill7k",
		  "both",
		  "Split Jumptrills 7K Center Right",
		  1,
		  1,
		  { { "Round 1 of 3, first way round",
			  1,
			  "[15][26][15][26][37][26][37][26][15]"
			  "[37][15][37][14][25][14][25][14][37]"
			  "[14][37][24][36][24][36]",
			  5 },
			{ "Round 2 of 3, first way round",
			  1,
			  "[16][27][16][27][15][36][15][36][25]"
			  "[37][25][37][24][35][24][35][14][36]"
			  "[14][36][14][27][14][27]",
			  5 },
			{ "Round 3 of 3, first way round",
			  1,
			  "[15][27][15][27][36][25][36][25][16]"
			  "[37][16][37][14][35][14][35][14][26]"
			  "[14][26][37][24][37][24]",
			  5 },
			{ "Round 1 of 3, second way round",
			  1,
			  "[16][25][16][25][36][27][36][27][35]"
			  "[17][35][17][24][15][24][15][26][34]"
			  "[26][34][17][34][17][34]",
			  5 },
			{ "Round 2 of 3, second way round",
			  1,
			  "[17][26][17][26][35][27][35][27][16]"
			  "[35][16][35][16][34][16][34][25][34]"
			  "[25][34][17][24][17][24]",
			  5 },
			{ "Round 3 of 3, second way round",
			  1,
			  "[17][25][17][25][17][36][17][36][15]"
			  "[34][15][34][26][35][26][35][24][16]"
			  "[24][16][27][34][27][34]",
			  5 },
			{ "Round 1 of 3, first way round",
			  2,
			  "[26][15][26][15][26][37][26][37][37]"
			  "[15][37][15][25][14][25][14][37][14]"
			  "[37][14][36][24][36][24]",
			  5 },
			{ "Round 2 of 3, first way round",
			  2,
			  "[27][16][27][16][36][15][36][15][37]"
			  "[25][37][25][35][24][35][24][36][14]"
			  "[36][14][27][14][27][14]",
			  5 },
			{ "Round 3 of 3, first way round",
			  2,
			  "[27][15][27][15][25][36][25][36][37]"
			  "[16][37][16][35][14][35][14][26][14]"
			  "[26][14][24][37][24][37]",
			  5 },
			{ "Round 1 of 3, second way round",
			  2,
			  "[25][16][25][16][27][36][27][36][17]"
			  "[35][17][35][15][24][15][24][34][26]"
			  "[34][26][34][17][34][17]",
			  5 },
			{ "Round 2 of 3, second way round",
			  2,
			  "[26][17][26][17][27][35][27][35][35]"
			  "[16][35][16][34][16][34][16][34][25]"
			  "[34][25][24][17][24][17]",
			  5 },
			{ "Round 3 of 3, second way round",
			  2,
			  "[25][17][25][17][36][17][36][17][34]"
			  "[15][34][15][35][26][35][26][16][24]"
			  "[16][24][34][27][34][27]",
			  5 } },
		  std::string(sevenKeyModeId),
		  "right" },
		{ "rotatinganchor7k",
		  "left",
		  "Left Rotating Anchor 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "The ring finger keeps coming back", 1, "1213", 10 },
			  { "The middle finger keeps coming back", 1, "2123", 10 },
			  { "The index finger keeps coming back", 1, "3132", 10 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "rotatinganchor7k",
		  "left",
		  "Left Rotating Anchor 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "The ring finger keeps coming back", 1, "121314", 8 },
			  { "The middle finger keeps coming back", 1, "212324", 8 },
			  { "The index finger keeps coming back", 1, "313234", 8 },
			  { "The thumb keeps coming back", 1, "414243", 8 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "rotatinganchor7k",
		  "right",
		  "Right Rotating Anchor 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "The ring finger keeps coming back", 1, "7675", 10 },
			  { "The middle finger keeps coming back", 1, "6765", 10 },
			  { "The index finger keeps coming back", 1, "5756", 10 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "rotatinganchor7k",
		  "right",
		  "Right Rotating Anchor 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "The ring finger keeps coming back", 1, "767574", 8 },
			  { "The middle finger keeps coming back", 1, "676564", 8 },
			  { "The index finger keeps coming back", 1, "575654", 8 },
			  { "The thumb keeps coming back", 1, "474645", 8 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "thumbanchor7k",
		  "both",
		  "Thumb Anchors 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "Round 1 of 3, left finger first", 1, "145424643474", 5 },
			  { "Round 2 of 3, left finger first", 1, "146424743454", 5 },
			  { "Round 3 of 3, left finger first", 1, "147424543464", 5 },
			  { "Round 1 of 3, right finger first", 1, "541464247434", 5 },
			  { "Round 2 of 3, right finger first", 1, "641474245434", 5 },
			  { "Round 3 of 3, right finger first", 1, "741454246434", 5 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "bracketother7k",
		  "left",
		  "Left Bracket Shape 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, then index", 1, "[12]3", 10 },
						 { "Ring and index, then middle", 1, "[13]2", 10 },
						 { "Middle and index, then ring", 1, "[23]1", 10 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "bracketother7k",
		  "left",
		  "Left Bracket Shape 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Round 1 of 3", 1, "[12]3[12]4[13]4[23]4", 4 },
			  { "Round 2 of 3", 1, "[13]2[14]3[24]3[14]2", 4 },
			  { "Round 3 of 3", 1, "[23]1[24]1[34]2[34]1", 4 },
			  { "Ring, middle and index, then thumb", 1, "[123]4", 4 },
			  { "Ring, middle and thumb, then index", 1, "[124]3", 4 },
			  { "Ring, index and thumb, then middle", 1, "[134]2", 4 },
			  { "Middle, index and thumb, then ring", 1, "[234]1", 4 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "bracketother7k",
		  "right",
		  "Right Bracket Shape 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, then index", 1, "[76]5", 10 },
						 { "Ring and index, then middle", 1, "[75]6", 10 },
						 { "Middle and index, then ring", 1, "[65]7", 10 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "bracketother7k",
		  "right",
		  "Right Bracket Shape 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Round 1 of 3", 1, "[76]5[76]4[75]4[65]4", 4 },
			  { "Round 2 of 3", 1, "[75]6[74]5[64]5[74]6", 4 },
			  { "Round 3 of 3", 1, "[65]7[64]7[54]6[54]7", 4 },
			  { "Ring, middle and index, then thumb", 1, "[765]4", 4 },
			  { "Ring, middle and thumb, then index", 1, "[764]5", 4 },
			  { "Ring, index and thumb, then middle", 1, "[754]6", 4 },
			  { "Middle, index and thumb, then ring", 1, "[654]7", 4 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "jackstays7k",
		  "left",
		  "Left Chordjack Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays", 1, "[13][12]", 10 },
						 { "The middle finger stays", 1, "[12][23]", 10 },
						 { "The index finger stays", 1, "[13][23]", 10 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "jackstays7k",
		  "left",
		  "Left Chordjack Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays", 1, "[12][13][14]", 8 },
						 { "The middle finger stays", 1, "[12][23][24]", 8 },
						 { "The index finger stays", 1, "[13][23][34]", 8 },
						 { "The thumb stays", 1, "[14][24][34]", 8 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "jackstays7k",
		  "right",
		  "Right Chordjack Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays", 1, "[75][76]", 10 },
						 { "The middle finger stays", 1, "[76][65]", 10 },
						 { "The index finger stays", 1, "[75][65]", 10 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "jackstays7k",
		  "right",
		  "Right Chordjack Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays", 1, "[76][75][74]", 8 },
						 { "The middle finger stays", 1, "[76][65][64]", 8 },
						 { "The index finger stays", 1, "[75][65][54]", 8 },
						 { "The thumb stays", 1, "[74][64][54]", 8 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "jackpairs7k",
		  "left",
		  "Left Chordjack Pairs 7K",
		  1,
		  1,
		  inBothHalves({ { "Rolling through the pairs", 1, "[13][23][12]", 16 },
						 { "Rolling through the pairs, the other way round",
						   1,
						   "[12][23][13]",
						   16 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "jackpairs7k",
		  "left",
		  "Left Chordjack Pairs 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Rolling through the pairs", 1, "[12][23][34][14]", 10 },
			  { "Rolling through every pair of chords",
				1,
				"[12][13][23][34][13][14][24][34][14]"
				"[12][23][24]",
				10 },
			  { "Rolling through every pair of chords, the other way round",
				1,
				"[24][23][12][14][34][24][14][13][34]"
				"[23][13][12]",
				10 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "jackpairs7k",
		  "right",
		  "Right Chordjack Pairs 7K",
		  1,
		  1,
		  inBothHalves({ { "Rolling through the pairs", 1, "[75][65][76]", 16 },
						 { "Rolling through the pairs, the other way round",
						   1,
						   "[76][65][75]",
						   16 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "jackpairs7k",
		  "right",
		  "Right Chordjack Pairs 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Rolling through the pairs", 1, "[76][65][54][74]", 10 },
			  { "Rolling through every pair of chords",
				1,
				"[76][75][65][54][75][74][64][54][74]"
				"[76][65][64]",
				10 },
			  { "Rolling through every pair of chords, the other way round",
				1,
				"[64][65][76][74][54][64][74][75][54]"
				"[65][75][76]",
				10 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "chordladder7k",
		  "both",
		  "Chord Ladder 7K",
		  1,
		  1,
		  inBothHalves({ { "Up and down the row",
						   1,
						   "[1234][2345][3456][4567][1567][1267]"
						   "[1237]",
						   10 },
						 { "One key walks, from the left",
						   1,
						   "[1235][1236][1367][3467][4567][2457]"
						   "[1245]",
						   10 },
						 { "One key walks, from the right",
						   1,
						   "[3567][2567][1257][1245][1234][1346]"
						   "[3467]",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "threekeyslide7k",
		  "both",
		  "Three-Key Slide 7K",
		  1,
		  1,
		  inBothHalves({ { "Up and down the row",
						   1,
						   "[134][135][235][257][267][467][146]",
						   16 },
						 { "Wider shapes, at both ends",
						   1,
						   "[127][137][136][356][456][245][247]",
						   16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "thumbblocks7k",
		  "both",
		  "Thumb Blocks 7K",
		  1,
		  1,
		  inBothHalves({ { "Right block first", 1, "[4567][1234]", 16 },
						 { "Left block first", 1, "[1234][4567]", 16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "pairsalone7k",
		  "both",
		  "Pairs with One Key Alone 7K Center Left",
		  1,
		  1,
		  inBothHalves(
			{ { "Three pairs of matching fingers",
				1,
				"[17]1[17]7[26]2[26]6[35]3[35]5",
				16 },
			  { "The thumb and its neighbour", 1, "[45]4[45]5", 16 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "pairsalone7k",
		  "both",
		  "Pairs with One Key Alone 7K Center Right",
		  1,
		  1,
		  inBothHalves(
			{ { "Three pairs of matching fingers",
				1,
				"[17]1[17]7[26]2[26]6[35]3[35]5",
				16 },
			  { "The thumb and its neighbour", 1, "[34]4[34]3", 16 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "roll7k",
		  "both",
		  "Rolls 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "Up", 1, "1234567", 16 }, { "Down", 1, "7654321", 16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "rolleveryother7k",
		  "both",
		  "Every-Other-Key Rolls 7K",
		  1,
		  1,
		  inBothHalves({ { "Every other key, up", 1, "1357246", 16 },
						 { "Every other key, down", 1, "6427531", 16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "fullstair7k",
		  "both",
		  "Full Stair 7K",
		  1,
		  1,
		  inBothHalves({ { "The full stair", 1, "123456765432", 32 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "chordroll7k",
		  "both",
		  "Chord Rolls 7K",
		  1,
		  1,
		  inBothHalves({ { "First half", 1, "[1357]1357[1357]7531", 16 },
						 { "Second half", 1, "[246]246[246]642", 16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "jumphands7k",
		  "both",
		  "Jumptrills Hand Against Hand 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Left hand first", 1, "[1234][567]", 16 },
						 { "Right hand first", 1, "[567][1234]", 16 } }),
		  std::string(sevenKeyModeId),
		  "left" },
		{ "jumphands7k",
		  "both",
		  "Jumptrills Hand Against Hand 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Left hand first", 1, "[123][4567]", 16 },
						 { "Right hand first", 1, "[4567][123]", 16 } }),
		  std::string(sevenKeyModeId),
		  "right" },
		{ "jumpouter7k",
		  "both",
		  "Jumptrills Outer Against Inner 7K",
		  1,
		  1,
		  inBothHalves({ { "Outer first", 1, "[1267][345]", 16 },
						 { "Inner first", 1, "[345][1267]", 16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "jumpstream7k",
		  "both",
		  "Jumpstreams 7K",
		  1,
		  1,
		  inBothHalves({ { "Every key takes the single note, from the left",
						   1,
						   "[12]3[24]1[35]2[57]6[13]4[67]5[46]7",
						   16 },
						 { "Every key takes the single note, from the right",
						   1,
						   "[67]5[46]7[35]6[13]2[57]4[12]3[24]1",
						   16 } }),
		  std::string(sevenKeyModeId),
		  "" },
		{ "holdandtap",
		  "left",
		  "Left Hold and Tap",
		  1,
		  1,
		  inBothHalves({ { "Middle held", 1, "{1:7}.2.2.2...", 9 },
						 { "Index held", 1, "{2:7}.1.1.1...", 9 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdandtap",
		  "right",
		  "Right Hold and Tap",
		  1,
		  1,
		  inBothHalves({ { "Middle held", 1, "{4:7}.3.3.3...", 9 },
						 { "Index held", 1, "{3:7}.4.4.4...", 9 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "chordonestays",
		  "left",
		  "Left Chord One Stays",
		  1,
		  1,
		  inBothHalves(
			{ { "Middle stays, index taps", 1, "{1:4}2.......", 8 },
			  { "Index stays, middle taps", 1, "{2:4}1.......", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "chordonestays",
		  "right",
		  "Right Chord One Stays",
		  1,
		  1,
		  inBothHalves(
			{ { "Middle stays, index taps", 1, "{4:4}3.......", 8 },
			  { "Index stays, middle taps", 1, "{3:4}4.......", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdinsidehold",
		  "left",
		  "Left Hold Inside a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle outside", 1, "{1:7}..{2:3}.......", 9 },
						 { "Index outside", 1, "{2:7}..{1:3}.......", 9 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdinsidehold",
		  "right",
		  "Right Hold Inside a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle outside", 1, "{4:7}..{3:3}.......", 9 },
						 { "Index outside", 1, "{3:7}..{4:3}.......", 9 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "outerkeysheld",
		  "both",
		  "Outer Keys Held",
		  1,
		  1,
		  inBothHalves({ { "Left middle finger held, with each right finger",
						   1,
						   "{1:5}{3:5}.2.4...{1:5}{4:5}.2.3...",
						   7 },
						 { "Left index finger held, with each right finger",
						   1,
						   "{2:5}{3:5}.1.4...{2:5}{4:5}.1.3...",
						   7 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "onehandholds",
		  "both",
		  "One Hand Holds",
		  1,
		  1,
		  inBothHalves({ { "Left hand holds",
						   1,
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}.34343434343434.."
						   "{1:15}{2:15}."
						   "34343434343434...........",
						   8 },
						 { "Right hand holds",
						   1,
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}.21212121212121.."
						   "{3:15}{4:15}."
						   "21212121212121...........",
						   8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdagain",
		  "left",
		  "Left Hold Again",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{1:3}.....", 10 },
						 { "Index finger", 1, "{2:3}.....", 10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdagain",
		  "right",
		  "Right Hold Again",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{4:3}.....", 10 },
						 { "Index finger", 1, "{3:3}.....", 10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "tapintohold",
		  "left",
		  "Left Tap into a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "1{1:2}....", 10 },
						 { "Index finger", 1, "2{2:2}....", 10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "tapintohold",
		  "right",
		  "Right Tap into a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "4{4:2}....", 10 },
						 { "Index finger", 1, "3{3:2}....", 10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "tapafterhold",
		  "left",
		  "Left Tap after a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{1:2}...1....", 8 },
						 { "Index finger", 1, "{2:2}...2....", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "tapafterhold",
		  "right",
		  "Right Tap after a Hold",
		  1,
		  1,
		  inBothHalves({ { "Middle finger", 1, "{4:2}...4....", 8 },
						 { "Index finger", 1, "{3:2}...3....", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdhandoff",
		  "left",
		  "Left Hand-Off",
		  1,
		  1,
		  inBothHalves({ { "Middle and index",
						   1,
						   "{1:4}....{2:4}....{1:4}...."
						   "{2:4}........",
						   15 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdhandoff",
		  "right",
		  "Right Hand-Off",
		  1,
		  1,
		  inBothHalves({ { "Middle and index",
						   1,
						   "{4:4}....{3:4}....{4:4}...."
						   "{3:4}........",
						   15 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "taponrelease",
		  "left",
		  "Left Tap on the Release",
		  1,
		  1,
		  inBothHalves(
			{ { "Middle lets go, index taps", 1, "{1:4}....2...", 8 },
			  { "Index lets go, middle taps", 1, "{2:4}....1...", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "taponrelease",
		  "right",
		  "Right Tap on the Release",
		  1,
		  1,
		  inBothHalves(
			{ { "Middle lets go, index taps", 1, "{4:4}....3...", 8 },
			  { "Index lets go, middle taps", 1, "{3:4}....4...", 8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "overlap",
		  "left",
		  "Left Overlap",
		  1,
		  1,
		  inBothHalves({ { "Middle and index",
						   1,
						   "{1:6}....{2:6}....{1:6}...."
						   "{2:6}........",
						   15 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "overlap",
		  "right",
		  "Right Overlap",
		  1,
		  1,
		  inBothHalves({ { "Middle and index",
						   1,
						   "{4:6}....{3:6}....{4:6}...."
						   "{3:6}........",
						   15 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "lineacross",
		  "both",
		  "Line Across the Row",
		  1,
		  1,
		  inBothHalves({ { "Hand-off line",
						   1,
						   "{1:4}....{2:4}....{3:4}....{4:4}...."
						   "{3:4}....{2:4}......{1:4}...."
						   "{2:4}....{3:4}....{4:4}....{3:4}...."
						   "{2:4}......{1:4}....{2:4}...."
						   "{3:4}....{4:4}....{3:4}...."
						   "{2:4}......{1:4}....{2:4}...."
						   "{3:4}....{4:4}....{3:4}...."
						   "{2:4}..............................",
						   8 },
						 { "Overlap line",
						   1,
						   "{1:5}....{2:5}....{3:5}....{4:5}...."
						   "{3:5}....{2:5}.......{1:5}...."
						   "{2:5}....{3:5}....{4:5}....{3:5}...."
						   "{2:5}.......{1:5}....{2:5}...."
						   "{3:5}....{4:5}....{3:5}...."
						   "{2:5}.......{1:5}....{2:5}...."
						   "{3:5}....{4:5}....{3:5}...."
						   "{2:5}...........................",
						   8 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invtrill",
		  "left",
		  "Left Inverse Trill",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
						   "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
						   "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
						   "{1:2}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
						   "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
						   "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
						   "{2:2}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invtrill",
		  "right",
		  "Right Inverse Trill",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
						   "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
						   "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
						   "{4:2}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
						   "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
						   "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
						   "{3:2}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invtwohandtrill",
		  "both",
		  "Inverse Two-Hand Trills",
		  1,
		  1,
		  inBothHalves({ { "Keys 1 and 3",
						   1,
						   "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
						   "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
						   "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
						   "{3:2}..................",
						   3 },
						 { "Keys 2 and 4",
						   1,
						   "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
						   "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
						   "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
						   "{4:2}..................",
						   3 },
						 { "Keys 4 and 1",
						   1,
						   "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
						   "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
						   "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
						   "{1:2}..................",
						   3 },
						 { "Keys 3 and 2",
						   1,
						   "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
						   "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
						   "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
						   "{2:2}..................",
						   3 },
						 { "Keys 3 and 1",
						   1,
						   "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
						   "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
						   "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
						   "{1:2}..................",
						   3 },
						 { "Keys 4 and 2",
						   1,
						   "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
						   "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
						   "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
						   "{2:2}..................",
						   3 },
						 { "Keys 1 and 4",
						   1,
						   "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
						   "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
						   "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
						   "{4:2}..................",
						   3 },
						 { "Keys 2 and 3",
						   1,
						   "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
						   "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
						   "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
						   "{3:2}..................",
						   3 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invtriples",
		  "left",
		  "Left Inverse Triples",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{2:2}..{1:6}..{2:2}....{2:2}.."
						   "{1:6}..{2:2}....{2:2}..{1:6}.."
						   "{2:2}....{2:2}..{1:6}.."
						   "{2:2}............",
						   10 },
						 { "Middle lead",
						   1,
						   "{1:2}..{2:6}..{1:2}....{1:2}.."
						   "{2:6}..{1:2}....{1:2}..{2:6}.."
						   "{1:2}....{1:2}..{2:6}.."
						   "{1:2}............",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invtriples",
		  "right",
		  "Right Inverse Triples",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{3:2}..{4:6}..{3:2}....{3:2}.."
						   "{4:6}..{3:2}....{3:2}..{4:6}.."
						   "{3:2}....{3:2}..{4:6}.."
						   "{3:2}............",
						   10 },
						 { "Middle lead",
						   1,
						   "{4:2}..{3:6}..{4:2}....{4:2}.."
						   "{3:6}..{4:2}....{4:2}..{3:6}.."
						   "{4:2}....{4:2}..{3:6}.."
						   "{4:2}............",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invdouble",
		  "left",
		  "Left Inverse Double",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{2:1}..{2:4}..{1:1}..{1:4}..{2:1}.."
						   "{2:4}..{1:1}..{1:4}..{2:1}..{2:4}.."
						   "{1:1}..{1:4}..{2:1}..{2:4}..{1:1}.."
						   "{1:4}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{1:1}..{1:4}..{2:1}..{2:4}..{1:1}.."
						   "{1:4}..{2:1}..{2:4}..{1:1}..{1:4}.."
						   "{2:1}..{2:4}..{1:1}..{1:4}..{2:1}.."
						   "{2:4}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invdouble",
		  "right",
		  "Right Inverse Double",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{3:1}..{3:4}..{4:1}..{4:4}..{3:1}.."
						   "{3:4}..{4:1}..{4:4}..{3:1}..{3:4}.."
						   "{4:1}..{4:4}..{3:1}..{3:4}..{4:1}.."
						   "{4:4}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{4:1}..{4:4}..{3:1}..{3:4}..{4:1}.."
						   "{4:4}..{3:1}..{3:4}..{4:1}..{4:4}.."
						   "{3:1}..{3:4}..{4:1}..{4:4}..{3:1}.."
						   "{3:4}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invparadiddle",
		  "left",
		  "Left Inverse Paradiddle",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{2:2}..{1:4}..{2:1}..{2:2}..{1:2}.."
						   "{2:4}..{1:1}..{1:2}..{2:2}..{1:4}.."
						   "{2:1}..{2:2}..{1:2}..{2:4}..{1:1}.."
						   "{1:2}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{1:2}..{2:4}..{1:1}..{1:2}..{2:2}.."
						   "{1:4}..{2:1}..{2:2}..{1:2}..{2:4}.."
						   "{1:1}..{1:2}..{2:2}..{1:4}..{2:1}.."
						   "{2:2}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invparadiddle",
		  "right",
		  "Right Inverse Paradiddle",
		  1,
		  1,
		  inBothHalves({ { "Index lead",
						   1,
						   "{3:2}..{4:4}..{3:1}..{3:2}..{4:2}.."
						   "{3:4}..{4:1}..{4:2}..{3:2}..{4:4}.."
						   "{3:1}..{3:2}..{4:2}..{3:4}..{4:1}.."
						   "{4:2}..........",
						   10 },
						 { "Middle lead",
						   1,
						   "{4:2}..{3:4}..{4:1}..{4:2}..{3:2}.."
						   "{4:4}..{3:1}..{3:2}..{4:2}..{3:4}.."
						   "{4:1}..{4:2}..{3:2}..{4:4}..{3:1}.."
						   "{3:2}..........",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invanchor",
		  "both",
		  "Inverse Anchors",
		  1,
		  1,
		  inBothHalves({ { "Key 1 repeats",
						   1,
						   "{1:2}..{2:14}..{1:2}..{3:6}..{1:2}.."
						   "{4:14}..{1:2}..{3:6}..{1:2}.."
						   "{2:14}..{1:2}..{3:6}..{1:2}.."
						   "{4:14}..{1:2}.."
						   "{3:6}..................",
						   3 },
						 { "Key 2 repeats",
						   1,
						   "{2:2}..{1:14}..{2:2}..{3:6}..{2:2}.."
						   "{4:14}..{2:2}..{3:6}..{2:2}.."
						   "{1:14}..{2:2}..{3:6}..{2:2}.."
						   "{4:14}..{2:2}.."
						   "{3:6}..................",
						   3 },
						 { "Key 4 repeats",
						   1,
						   "{4:2}..{3:14}..{4:2}..{2:6}..{4:2}.."
						   "{1:14}..{4:2}..{2:6}..{4:2}.."
						   "{3:14}..{4:2}..{2:6}..{4:2}.."
						   "{1:14}..{4:2}.."
						   "{2:6}..................",
						   3 },
						 { "Key 3 repeats",
						   1,
						   "{3:2}..{4:14}..{3:2}..{1:6}..{3:2}.."
						   "{2:14}..{3:2}..{1:6}..{3:2}.."
						   "{4:14}..{3:2}..{1:6}..{3:2}.."
						   "{2:14}..{3:2}.."
						   "{1:6}..................",
						   3 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invbracket",
		  "left",
		  "Left Inverse Bracket",
		  1,
		  1,
		  inBothHalves({ { "Anchored jump-singles",
						   1,
						   "{1:2}{2:1}..{2:1}..{1:1}{2:2}.."
						   "{1:1}..{1:2}{2:1}..{2:1}.."
						   "{1:1}{2:2}..{1:1}..{1:2}{2:1}.."
						   "{2:1}..{1:1}{2:2}..{1:1}.."
						   "{1:2}{2:1}..{2:1}..{1:1}{2:2}.."
						   "{1:1}..",
						   8 },
						 { "Rolling brackets",
						   1,
						   "{1:1}{2:2}..{1:2}..{2:1}.."
						   "{1:2}{2:1}..{2:2}..{1:1}.."
						   "{1:1}{2:2}..{1:2}..{2:1}.."
						   "{1:2}{2:1}..{2:2}..{1:1}.."
						   "{1:1}{2:2}..{1:2}..{2:1}.."
						   "{1:2}{2:1}..{2:2}..{1:1}......",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invbracket",
		  "right",
		  "Right Inverse Bracket",
		  1,
		  1,
		  inBothHalves({ { "Anchored jump-singles",
						   1,
						   "{4:2}{3:1}..{3:1}..{4:1}{3:2}.."
						   "{4:1}..{4:2}{3:1}..{3:1}.."
						   "{4:1}{3:2}..{4:1}..{4:2}{3:1}.."
						   "{3:1}..{4:1}{3:2}..{4:1}.."
						   "{4:2}{3:1}..{3:1}..{4:1}{3:2}.."
						   "{4:1}..",
						   8 },
						 { "Rolling brackets",
						   1,
						   "{4:1}{3:2}..{4:2}..{3:1}.."
						   "{4:2}{3:1}..{3:2}..{4:1}.."
						   "{4:1}{3:2}..{4:2}..{3:1}.."
						   "{4:2}{3:1}..{3:2}..{4:1}.."
						   "{4:1}{3:2}..{4:2}..{3:1}.."
						   "{4:2}{3:1}..{3:2}..{4:1}......",
						   10 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invjumptrill",
		  "both",
		  "Inverse Jumptrills",
		  1,
		  1,
		  inBothHalves({ { "Hand against hand",
						   1,
						   "{1:2}{2:2}..{3:2}{4:2}..{1:2}{2:2}.."
						   "{3:2}{4:2}..{1:2}{2:2}..{3:2}{4:2}.."
						   "{1:2}{2:2}..{3:2}{4:2}..{1:2}{2:2}.."
						   "{3:2}{4:2}..{1:2}{2:2}..{3:2}{4:2}.."
						   "{1:2}{2:2}..{3:2}{4:2}..{1:2}{2:2}.."
						   "{3:2}{4:2}..................",
						   3 },
						 { "Split",
						   1,
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..................",
						   3 },
						 { "Outer against inner",
						   1,
						   "{1:2}{4:2}..{2:2}{3:2}..{1:2}{4:2}.."
						   "{2:2}{3:2}..{1:2}{4:2}..{2:2}{3:2}.."
						   "{1:2}{4:2}..{2:2}{3:2}..{1:2}{4:2}.."
						   "{2:2}{3:2}..{1:2}{4:2}..{2:2}{3:2}.."
						   "{1:2}{4:2}..{2:2}{3:2}..{1:2}{4:2}.."
						   "{2:2}{3:2}..................",
						   3 },
						 { "Right hand first",
						   1,
						   "{3:2}{4:2}..{1:2}{2:2}..{3:2}{4:2}.."
						   "{1:2}{2:2}..{3:2}{4:2}..{1:2}{2:2}.."
						   "{3:2}{4:2}..{1:2}{2:2}..{3:2}{4:2}.."
						   "{1:2}{2:2}..{3:2}{4:2}..{1:2}{2:2}.."
						   "{3:2}{4:2}..{1:2}{2:2}..{3:2}{4:2}.."
						   "{1:2}{2:2}..................",
						   3 },
						 { "Split, the other chord first",
						   1,
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..................",
						   3 },
						 { "Outer against inner, the other chord first",
						   1,
						   "{2:2}{3:2}..{1:2}{4:2}..{2:2}{3:2}.."
						   "{1:2}{4:2}..{2:2}{3:2}..{1:2}{4:2}.."
						   "{2:2}{3:2}..{1:2}{4:2}..{2:2}{3:2}.."
						   "{1:2}{4:2}..{2:2}{3:2}..{1:2}{4:2}.."
						   "{2:2}{3:2}..{1:2}{4:2}..{2:2}{3:2}.."
						   "{1:2}{4:2}..................",
						   3 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invchordroll",
		  "both",
		  "Inverse Chord Rolls",
		  1,
		  1,
		  inBothHalves({ { "Inverse Chord Rolls",
						   1,
						   "{1:1}{2:2}{3:4}{4:6}..{1:6}..{2:4}.."
						   "{3:2}..{4:1}..{1:6}{2:4}{3:2}{4:1}.."
						   "{4:6}..{3:4}..{2:2}..{1:1}.."
						   "{1:1}{2:2}{3:4}{4:6}..{1:6}..{2:4}.."
						   "{3:2}..{4:1}..{1:6}{2:4}{3:2}{4:1}.."
						   "{4:6}..{3:4}..{2:2}..{1:1}..",
						   15 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invchordjack",
		  "both",
		  "Inverse Chordjacks",
		  1,
		  1,
		  inBothHalves({ { "Key 1 stays",
						   1,
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}.."
						   "{1:1}{4:4}..............",
						   3 },
						 { "Key 2 stays",
						   1,
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}.."
						   "{2:1}{4:4}..............",
						   3 },
						 { "Key 3 stays",
						   1,
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}.."
						   "{3:1}{4:4}..............",
						   3 },
						 { "Key 4 stays",
						   1,
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}.."
						   "{3:4}{4:1}..............",
						   3 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "invhandoff",
		  "both",
		  "Inverse Handoff Rolls",
		  1,
		  1,
		  inBothHalves({ { "Forward roll",
						   1,
						   "{1:6}..{2:6}..{3:6}..{4:6}..{1:6}.."
						   "{2:6}..{3:6}..{4:6}..{1:6}..{2:6}.."
						   "{3:6}..{4:6}..{1:6}..{2:6}..{3:6}.."
						   "{4:6}..................",
						   3 },
						 { "Split forward roll",
						   1,
						   "{1:6}..{2:6}..{4:6}..{3:6}..{1:6}.."
						   "{2:6}..{4:6}..{3:6}..{1:6}..{2:6}.."
						   "{4:6}..{3:6}..{1:6}..{2:6}..{4:6}.."
						   "{3:6}..................",
						   3 },
						 { "Reverse roll",
						   1,
						   "{4:6}..{3:6}..{2:6}..{1:6}..{4:6}.."
						   "{3:6}..{2:6}..{1:6}..{4:6}..{3:6}.."
						   "{2:6}..{1:6}..{4:6}..{3:6}..{2:6}.."
						   "{1:6}..................",
						   3 },
						 { "Split reverse roll",
						   1,
						   "{2:6}..{1:6}..{3:6}..{4:6}..{2:6}.."
						   "{1:6}..{3:6}..{4:6}..{2:6}..{1:6}.."
						   "{3:6}..{4:6}..{2:6}..{1:6}..{3:6}.."
						   "{4:6}..................",
						   3 } }),
		  std::string(fourKeyModeId),
		  "",
		  timedReleases },
		{ "holdandtap7k",
		  "left",
		  "Left Hold and Tap 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{1:7}.2.3.....{1:7}.2.3.....{1:7}.2."
						   "3.....{1:7}.2.3.....{1:7}.2.3....."
						   "{1:7}.2.3.....{1:7}.2.3.....{1:7}.2."
						   "3.....{1:7}.2.3.....{1:7}.2."
						   "3...........",
						   6 },
						 { "Middle held",
						   1,
						   "{2:7}.1.3.....{2:7}.1.3.....{2:7}.1."
						   "3.....{2:7}.1.3.....{2:7}.1.3....."
						   "{2:7}.1.3.....{2:7}.1.3.....{2:7}.1."
						   "3.....{2:7}.1.3.....{2:7}.1."
						   "3...........",
						   6 },
						 { "Index held",
						   1,
						   "{3:7}.1.2.....{3:7}.1.2.....{3:7}.1."
						   "2.....{3:7}.1.2.....{3:7}.1.2....."
						   "{3:7}.1.2.....{3:7}.1.2.....{3:7}.1."
						   "2.....{3:7}.1.2.....{3:7}.1."
						   "2...........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdandtap7k",
		  "left",
		  "Left Hold and Tap 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{1:7}.2.3.4...{1:7}.2.3.4...{1:7}.2."
						   "3.4...{1:7}.2.3.4...{1:7}.2.3.4..."
						   "{1:7}.2.3.4...{1:7}.2.3.4....",
						   4 },
						 { "Middle held",
						   1,
						   "{2:7}.1.3.4...{2:7}.1.3.4...{2:7}.1."
						   "3.4...{2:7}.1.3.4...{2:7}.1.3.4..."
						   "{2:7}.1.3.4...{2:7}.1.3.4....",
						   4 },
						 { "Index held",
						   1,
						   "{3:7}.1.2.4...{3:7}.1.2.4...{3:7}.1."
						   "2.4...{3:7}.1.2.4...{3:7}.1.2.4..."
						   "{3:7}.1.2.4...{3:7}.1.2.4....",
						   4 },
						 { "Thumb held",
						   1,
						   "{4:7}.1.2.3...{4:7}.1.2.3...{4:7}.1."
						   "2.3...{4:7}.1.2.3...{4:7}.1.2.3..."
						   "{4:7}.1.2.3...{4:7}.1.2.3....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdandtap7k",
		  "right",
		  "Right Hold and Tap 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{7:7}.6.5.....{7:7}.6.5.....{7:7}.6."
						   "5.....{7:7}.6.5.....{7:7}.6.5....."
						   "{7:7}.6.5.....{7:7}.6.5.....{7:7}.6."
						   "5.....{7:7}.6.5.....{7:7}.6."
						   "5...........",
						   6 },
						 { "Middle held",
						   1,
						   "{6:7}.7.5.....{6:7}.7.5.....{6:7}.7."
						   "5.....{6:7}.7.5.....{6:7}.7.5....."
						   "{6:7}.7.5.....{6:7}.7.5.....{6:7}.7."
						   "5.....{6:7}.7.5.....{6:7}.7."
						   "5...........",
						   6 },
						 { "Index held",
						   1,
						   "{5:7}.7.6.....{5:7}.7.6.....{5:7}.7."
						   "6.....{5:7}.7.6.....{5:7}.7.6....."
						   "{5:7}.7.6.....{5:7}.7.6.....{5:7}.7."
						   "6.....{5:7}.7.6.....{5:7}.7."
						   "6...........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdandtap7k",
		  "right",
		  "Right Hold and Tap 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{7:7}.6.5.4...{7:7}.6.5.4...{7:7}.6."
						   "5.4...{7:7}.6.5.4...{7:7}.6.5.4..."
						   "{7:7}.6.5.4...{7:7}.6.5.4....",
						   4 },
						 { "Middle held",
						   1,
						   "{6:7}.7.5.4...{6:7}.7.5.4...{6:7}.7."
						   "5.4...{6:7}.7.5.4...{6:7}.7.5.4..."
						   "{6:7}.7.5.4...{6:7}.7.5.4....",
						   4 },
						 { "Index held",
						   1,
						   "{5:7}.7.6.4...{5:7}.7.6.4...{5:7}.7."
						   "6.4...{5:7}.7.6.4...{5:7}.7.6.4..."
						   "{5:7}.7.6.4...{5:7}.7.6.4....",
						   4 },
						 { "Thumb held",
						   1,
						   "{4:7}.7.6.5...{4:7}.7.6.5...{4:7}.7."
						   "6.5...{4:7}.7.6.5...{4:7}.7.6.5..."
						   "{4:7}.7.6.5...{4:7}.7.6.5....",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "chordonestays7k",
		  "left",
		  "Left Chord One Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each staying in turn",
						   1,
						   "{1:4}2.......{2:4}1.......",
						   6 },
						 { "Middle and index, each staying in turn",
						   1,
						   "{2:4}3.......{3:4}2.......",
						   6 },
						 { "Ring and index, each staying in turn",
						   1,
						   "{1:4}3.......{3:4}1.......",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "chordonestays7k",
		  "left",
		  "Left Chord One Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each staying in turn",
						   1,
						   "{1:4}2.......{2:4}1.......",
						   3 },
						 { "Middle and index, each staying in turn",
						   1,
						   "{2:4}3.......{3:4}2.......",
						   3 },
						 { "Ring and index, each staying in turn",
						   1,
						   "{1:4}3.......{3:4}1.......",
						   3 },
						 { "Index and thumb, each staying in turn",
						   1,
						   "{3:4}4.......{4:4}3.......",
						   3 },
						 { "Middle and thumb, each staying in turn",
						   1,
						   "{2:4}4.......{4:4}2.......",
						   3 },
						 { "Ring and thumb, each staying in turn",
						   1,
						   "{1:4}4.......{4:4}1.......",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "chordonestays7k",
		  "right",
		  "Right Chord One Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each staying in turn",
						   1,
						   "{7:4}6.......{6:4}7.......",
						   6 },
						 { "Middle and index, each staying in turn",
						   1,
						   "{6:4}5.......{5:4}6.......",
						   6 },
						 { "Ring and index, each staying in turn",
						   1,
						   "{7:4}5.......{5:4}7.......",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "chordonestays7k",
		  "right",
		  "Right Chord One Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each staying in turn",
						   1,
						   "{7:4}6.......{6:4}7.......",
						   3 },
						 { "Middle and index, each staying in turn",
						   1,
						   "{6:4}5.......{5:4}6.......",
						   3 },
						 { "Ring and index, each staying in turn",
						   1,
						   "{7:4}5.......{5:4}7.......",
						   3 },
						 { "Index and thumb, each staying in turn",
						   1,
						   "{5:4}4.......{4:4}5.......",
						   3 },
						 { "Middle and thumb, each staying in turn",
						   1,
						   "{6:4}4.......{4:4}6.......",
						   3 },
						 { "Ring and thumb, each staying in turn",
						   1,
						   "{7:4}4.......{4:4}7.......",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdonetrilltwo7k",
		  "left",
		  "Left Hold One Trill Two 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{1:15}.23232323232323..{1:15}."
						   "23232323232323..{1:15}."
						   "23232323232323..{1:15}."
						   "23232323232323..{1:15}."
						   "23232323232323.............",
						   6 },
						 { "Middle held",
						   1,
						   "{2:15}.13131313131313..{2:15}."
						   "13131313131313..{2:15}."
						   "13131313131313..{2:15}."
						   "13131313131313..{2:15}."
						   "13131313131313.............",
						   6 },
						 { "Index held",
						   1,
						   "{3:15}.12121212121212..{3:15}."
						   "12121212121212..{3:15}."
						   "12121212121212..{3:15}."
						   "12121212121212..{3:15}."
						   "12121212121212.............",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdonetrilltwo7k",
		  "left",
		  "Left Hold One Trill Two 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring held, a pair trilling",
						   1,
						   "{1:15}.23232323232323..{1:15}."
						   "24242424242424..{1:15}."
						   "34343434343434...............",
						   4 },
						 { "Middle held, a pair trilling",
						   1,
						   "{2:15}.13131313131313..{2:15}."
						   "14141414141414..{2:15}."
						   "34343434343434...............",
						   4 },
						 { "Index held, a pair trilling",
						   1,
						   "{3:15}.12121212121212..{3:15}."
						   "14141414141414..{3:15}."
						   "24242424242424...............",
						   4 },
						 { "Thumb held, a pair trilling",
						   1,
						   "{4:15}.12121212121212..{4:15}."
						   "13131313131313..{4:15}."
						   "23232323232323...............",
						   4 },
						 { "Ring held, three rolling",
						   1,
						   "{1:15}."
						   "234234234234...................",
						   2 },
						 { "Middle held, three rolling",
						   1,
						   "{2:15}."
						   "134134134134...................",
						   2 },
						 { "Index held, three rolling",
						   1,
						   "{3:15}."
						   "124124124124...................",
						   2 },
						 { "Thumb held, three rolling",
						   1,
						   "{4:15}."
						   "123123123123...................",
						   2 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdonetrilltwo7k",
		  "right",
		  "Right Hold One Trill Two 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring held",
						   1,
						   "{7:15}.65656565656565..{7:15}."
						   "65656565656565..{7:15}."
						   "65656565656565..{7:15}."
						   "65656565656565..{7:15}."
						   "65656565656565.............",
						   6 },
						 { "Middle held",
						   1,
						   "{6:15}.75757575757575..{6:15}."
						   "75757575757575..{6:15}."
						   "75757575757575..{6:15}."
						   "75757575757575..{6:15}."
						   "75757575757575.............",
						   6 },
						 { "Index held",
						   1,
						   "{5:15}.76767676767676..{5:15}."
						   "76767676767676..{5:15}."
						   "76767676767676..{5:15}."
						   "76767676767676..{5:15}."
						   "76767676767676.............",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdonetrilltwo7k",
		  "right",
		  "Right Hold One Trill Two 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring held, a pair trilling",
						   1,
						   "{7:15}.65656565656565..{7:15}."
						   "64646464646464..{7:15}."
						   "54545454545454...............",
						   4 },
						 { "Middle held, a pair trilling",
						   1,
						   "{6:15}.75757575757575..{6:15}."
						   "74747474747474..{6:15}."
						   "54545454545454...............",
						   4 },
						 { "Index held, a pair trilling",
						   1,
						   "{5:15}.76767676767676..{5:15}."
						   "74747474747474..{5:15}."
						   "64646464646464...............",
						   4 },
						 { "Thumb held, a pair trilling",
						   1,
						   "{4:15}.76767676767676..{4:15}."
						   "75757575757575..{4:15}."
						   "65656565656565...............",
						   4 },
						 { "Ring held, three rolling",
						   1,
						   "{7:15}."
						   "654654654654...................",
						   2 },
						 { "Middle held, three rolling",
						   1,
						   "{6:15}."
						   "754754754754...................",
						   2 },
						 { "Index held, three rolling",
						   1,
						   "{5:15}."
						   "764764764764...................",
						   2 },
						 { "Thumb held, three rolling",
						   1,
						   "{4:15}."
						   "765765765765...................",
						   2 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdtwotapone7k",
		  "left",
		  "Left Hold Two Tap One 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and index held",
						   1,
						   "{1:7}{3:7}.2.2.2...{1:7}{3:7}.2.2."
						   "2...{1:7}{3:7}.2.2.2...{1:7}{3:7}.2."
						   "2.2...{1:7}{3:7}.2.2.2...{1:7}{3:7}."
						   "2.2.2...{1:7}{3:7}.2.2.2..."
						   "{1:7}{3:7}.2.2.2...{1:7}{3:7}.2.2."
						   "2...{1:7}{3:7}.2.2.2.........",
						   6 },
						 { "Ring and middle held",
						   1,
						   "{1:7}{2:7}.3.3.3...{1:7}{2:7}.3.3."
						   "3...{1:7}{2:7}.3.3.3...{1:7}{2:7}.3."
						   "3.3...{1:7}{2:7}.3.3.3...{1:7}{2:7}."
						   "3.3.3...{1:7}{2:7}.3.3.3..."
						   "{1:7}{2:7}.3.3.3...{1:7}{2:7}.3.3."
						   "3...{1:7}{2:7}.3.3.3.........",
						   6 },
						 { "Middle and index held",
						   1,
						   "{2:7}{3:7}.1.1.1...{2:7}{3:7}.1.1."
						   "1...{2:7}{3:7}.1.1.1...{2:7}{3:7}.1."
						   "1.1...{2:7}{3:7}.1.1.1...{2:7}{3:7}."
						   "1.1.1...{2:7}{3:7}.1.1.1..."
						   "{2:7}{3:7}.1.1.1...{2:7}{3:7}.1.1."
						   "1...{2:7}{3:7}.1.1.1.........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdtwotapone7k",
		  "left",
		  "Left Hold Two Tap One 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and index held",
						   1,
						   "{1:7}{3:7}.2.4.....{1:7}{3:7}.2."
						   "4.....{1:7}{3:7}.2.4.....{1:7}{3:7}."
						   "2.4.....{1:7}{3:7}.2.4........",
						   3 },
						 { "Middle and thumb held",
						   1,
						   "{2:7}{4:7}.1.3.....{2:7}{4:7}.1."
						   "3.....{2:7}{4:7}.1.3.....{2:7}{4:7}."
						   "1.3.....{2:7}{4:7}.1.3........",
						   3 },
						 { "Ring and middle held",
						   1,
						   "{1:7}{2:7}.3.4.....{1:7}{2:7}.3."
						   "4.....{1:7}{2:7}.3.4.....{1:7}{2:7}."
						   "3.4.....{1:7}{2:7}.3.4........",
						   3 },
						 { "Index and thumb held",
						   1,
						   "{3:7}{4:7}.1.2.....{3:7}{4:7}.1."
						   "2.....{3:7}{4:7}.1.2.....{3:7}{4:7}."
						   "1.2.....{3:7}{4:7}.1.2........",
						   3 },
						 { "Ring and thumb held",
						   1,
						   "{1:7}{4:7}.2.3.....{1:7}{4:7}.2."
						   "3.....{1:7}{4:7}.2.3.....{1:7}{4:7}."
						   "2.3.....{1:7}{4:7}.2.3........",
						   3 },
						 { "Middle and index held",
						   1,
						   "{2:7}{3:7}.1.4.....{2:7}{3:7}.1."
						   "4.....{2:7}{3:7}.1.4.....{2:7}{3:7}."
						   "1.4.....{2:7}{3:7}.1.4........",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdtwotapone7k",
		  "right",
		  "Right Hold Two Tap One 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and index held",
						   1,
						   "{7:7}{5:7}.6.6.6...{7:7}{5:7}.6.6."
						   "6...{7:7}{5:7}.6.6.6...{7:7}{5:7}.6."
						   "6.6...{7:7}{5:7}.6.6.6...{7:7}{5:7}."
						   "6.6.6...{7:7}{5:7}.6.6.6..."
						   "{7:7}{5:7}.6.6.6...{7:7}{5:7}.6.6."
						   "6...{7:7}{5:7}.6.6.6.........",
						   6 },
						 { "Ring and middle held",
						   1,
						   "{7:7}{6:7}.5.5.5...{7:7}{6:7}.5.5."
						   "5...{7:7}{6:7}.5.5.5...{7:7}{6:7}.5."
						   "5.5...{7:7}{6:7}.5.5.5...{7:7}{6:7}."
						   "5.5.5...{7:7}{6:7}.5.5.5..."
						   "{7:7}{6:7}.5.5.5...{7:7}{6:7}.5.5."
						   "5...{7:7}{6:7}.5.5.5.........",
						   6 },
						 { "Middle and index held",
						   1,
						   "{6:7}{5:7}.7.7.7...{6:7}{5:7}.7.7."
						   "7...{6:7}{5:7}.7.7.7...{6:7}{5:7}.7."
						   "7.7...{6:7}{5:7}.7.7.7...{6:7}{5:7}."
						   "7.7.7...{6:7}{5:7}.7.7.7..."
						   "{6:7}{5:7}.7.7.7...{6:7}{5:7}.7.7."
						   "7...{6:7}{5:7}.7.7.7.........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdtwotapone7k",
		  "right",
		  "Right Hold Two Tap One 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and index held",
						   1,
						   "{7:7}{5:7}.6.4.....{7:7}{5:7}.6."
						   "4.....{7:7}{5:7}.6.4.....{7:7}{5:7}."
						   "6.4.....{7:7}{5:7}.6.4........",
						   3 },
						 { "Middle and thumb held",
						   1,
						   "{6:7}{4:7}.7.5.....{6:7}{4:7}.7."
						   "5.....{6:7}{4:7}.7.5.....{6:7}{4:7}."
						   "7.5.....{6:7}{4:7}.7.5........",
						   3 },
						 { "Ring and middle held",
						   1,
						   "{7:7}{6:7}.5.4.....{7:7}{6:7}.5."
						   "4.....{7:7}{6:7}.5.4.....{7:7}{6:7}."
						   "5.4.....{7:7}{6:7}.5.4........",
						   3 },
						 { "Index and thumb held",
						   1,
						   "{5:7}{4:7}.7.6.....{5:7}{4:7}.7."
						   "6.....{5:7}{4:7}.7.6.....{5:7}{4:7}."
						   "7.6.....{5:7}{4:7}.7.6........",
						   3 },
						 { "Ring and thumb held",
						   1,
						   "{7:7}{4:7}.6.5.....{7:7}{4:7}.6."
						   "5.....{7:7}{4:7}.6.5.....{7:7}{4:7}."
						   "6.5.....{7:7}{4:7}.6.5........",
						   3 },
						 { "Middle and index held",
						   1,
						   "{6:7}{5:7}.7.4.....{6:7}{5:7}.7."
						   "4.....{6:7}{5:7}.7.4.....{6:7}{5:7}."
						   "7.4.....{6:7}{5:7}.7.4........",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdinsidehold7k",
		  "left",
		  "Left Hold Inside a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring outside",
						   1,
						   "{1:7}..{2:3}.......{1:7}.."
						   "{3:3}.......{1:7}..{2:3}......."
						   "{1:7}..{3:3}.......{1:7}.."
						   "{2:3}.......{1:7}..{3:3}......."
						   "{1:7}..{2:3}.......{1:7}.."
						   "{3:3}.......{1:7}..{2:3}......."
						   "{1:7}..{3:3}.............",
						   6 },
						 { "Middle outside",
						   1,
						   "{2:7}..{1:3}.......{2:7}.."
						   "{3:3}.......{2:7}..{1:3}......."
						   "{2:7}..{3:3}.......{2:7}.."
						   "{1:3}.......{2:7}..{3:3}......."
						   "{2:7}..{1:3}.......{2:7}.."
						   "{3:3}.......{2:7}..{1:3}......."
						   "{2:7}..{3:3}.............",
						   6 },
						 { "Index outside",
						   1,
						   "{3:7}..{1:3}.......{3:7}.."
						   "{2:3}.......{3:7}..{1:3}......."
						   "{3:7}..{2:3}.......{3:7}.."
						   "{1:3}.......{3:7}..{2:3}......."
						   "{3:7}..{1:3}.......{3:7}.."
						   "{2:3}.......{3:7}..{1:3}......."
						   "{3:7}..{2:3}.............",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdinsidehold7k",
		  "left",
		  "Left Hold Inside a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring outside",
						   1,
						   "{1:7}..{2:3}.......{1:7}.."
						   "{3:3}.......{1:7}..{4:3}......."
						   "{1:7}..{2:3}.......{1:7}.."
						   "{3:3}.......{1:7}.."
						   "{4:3}.................",
						   4 },
						 { "Middle outside",
						   1,
						   "{2:7}..{1:3}.......{2:7}.."
						   "{3:3}.......{2:7}..{4:3}......."
						   "{2:7}..{1:3}.......{2:7}.."
						   "{3:3}.......{2:7}.."
						   "{4:3}.................",
						   4 },
						 { "Index outside",
						   1,
						   "{3:7}..{1:3}.......{3:7}.."
						   "{2:3}.......{3:7}..{4:3}......."
						   "{3:7}..{1:3}.......{3:7}.."
						   "{2:3}.......{3:7}.."
						   "{4:3}.................",
						   4 },
						 { "Thumb outside",
						   1,
						   "{4:7}..{1:3}.......{4:7}.."
						   "{2:3}.......{4:7}..{3:3}......."
						   "{4:7}..{1:3}.......{4:7}.."
						   "{2:3}.......{4:7}.."
						   "{3:3}.................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdinsidehold7k",
		  "right",
		  "Right Hold Inside a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring outside",
						   1,
						   "{7:7}..{6:3}.......{7:7}.."
						   "{5:3}.......{7:7}..{6:3}......."
						   "{7:7}..{5:3}.......{7:7}.."
						   "{6:3}.......{7:7}..{5:3}......."
						   "{7:7}..{6:3}.......{7:7}.."
						   "{5:3}.......{7:7}..{6:3}......."
						   "{7:7}..{5:3}.............",
						   6 },
						 { "Middle outside",
						   1,
						   "{6:7}..{7:3}.......{6:7}.."
						   "{5:3}.......{6:7}..{7:3}......."
						   "{6:7}..{5:3}.......{6:7}.."
						   "{7:3}.......{6:7}..{5:3}......."
						   "{6:7}..{7:3}.......{6:7}.."
						   "{5:3}.......{6:7}..{7:3}......."
						   "{6:7}..{5:3}.............",
						   6 },
						 { "Index outside",
						   1,
						   "{5:7}..{7:3}.......{5:7}.."
						   "{6:3}.......{5:7}..{7:3}......."
						   "{5:7}..{6:3}.......{5:7}.."
						   "{7:3}.......{5:7}..{6:3}......."
						   "{5:7}..{7:3}.......{5:7}.."
						   "{6:3}.......{5:7}..{7:3}......."
						   "{5:7}..{6:3}.............",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdinsidehold7k",
		  "right",
		  "Right Hold Inside a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring outside",
						   1,
						   "{7:7}..{6:3}.......{7:7}.."
						   "{5:3}.......{7:7}..{4:3}......."
						   "{7:7}..{6:3}.......{7:7}.."
						   "{5:3}.......{7:7}.."
						   "{4:3}.................",
						   4 },
						 { "Middle outside",
						   1,
						   "{6:7}..{7:3}.......{6:7}.."
						   "{5:3}.......{6:7}..{4:3}......."
						   "{6:7}..{7:3}.......{6:7}.."
						   "{5:3}.......{6:7}.."
						   "{4:3}.................",
						   4 },
						 { "Index outside",
						   1,
						   "{5:7}..{7:3}.......{5:7}.."
						   "{6:3}.......{5:7}..{4:3}......."
						   "{5:7}..{7:3}.......{5:7}.."
						   "{6:3}.......{5:7}.."
						   "{4:3}.................",
						   4 },
						 { "Thumb outside",
						   1,
						   "{4:7}..{7:3}.......{4:7}.."
						   "{6:3}.......{4:7}..{5:3}......."
						   "{4:7}..{7:3}.......{4:7}.."
						   "{6:3}.......{4:7}.."
						   "{5:3}.................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "outerkeysheld7k",
		  "both",
		  "Outer Keys Held 7K Center Left",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring finger held, with each finger of the other hand",
				1,
				"{1:11}{5:11}.2.3.4.6.7..."
				"{1:11}{6:11}.2.3.4.5.7..."
				"{1:11}{7:11}.2.3.4.5.6............",
				3 },
			  { "Middle finger held, with each finger of the other hand",
				1,
				"{2:11}{5:11}.1.3.4.6.7..."
				"{2:11}{6:11}.1.3.4.5.7..."
				"{2:11}{7:11}.1.3.4.5.6............",
				3 },
			  { "Index finger held, with each finger of the other hand",
				1,
				"{3:11}{5:11}.1.2.4.6.7..."
				"{3:11}{6:11}.1.2.4.5.7..."
				"{3:11}{7:11}.1.2.4.5.6............",
				3 },
			  { "Thumb held, with each finger of the other hand",
				1,
				"{4:11}{5:11}.1.2.3.6.7..."
				"{4:11}{6:11}.1.2.3.5.7..."
				"{4:11}{7:11}.1.2.3.5.6............",
				3 },
			  { "The thumb held on its own",
				1,
				"{4:13}.1.2.3.5.6.7...{4:13}.1.2.3.5."
				"6.7...{4:13}.1.2.3.5.6.7...{4:13}.1."
				"2.3.5.6.7.......",
				4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "outerkeysheld7k",
		  "both",
		  "Outer Keys Held 7K Center Right",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring finger held, with each finger of the other hand",
				1,
				"{1:11}{7:11}.2.3.4.5.6..."
				"{2:11}{7:11}.1.3.4.5.6..."
				"{3:11}{7:11}.1.2.4.5.6............",
				3 },
			  { "Middle finger held, with each finger of the other hand",
				1,
				"{1:11}{6:11}.2.3.4.5.7..."
				"{2:11}{6:11}.1.3.4.5.7..."
				"{3:11}{6:11}.1.2.4.5.7............",
				3 },
			  { "Index finger held, with each finger of the other hand",
				1,
				"{1:11}{5:11}.2.3.4.6.7..."
				"{2:11}{5:11}.1.3.4.6.7..."
				"{3:11}{5:11}.1.2.4.6.7............",
				3 },
			  { "Thumb held, with each finger of the other hand",
				1,
				"{1:11}{4:11}.2.3.5.6.7..."
				"{2:11}{4:11}.1.3.5.6.7..."
				"{3:11}{4:11}.1.2.5.6.7............",
				3 },
			  { "The thumb held on its own",
				1,
				"{4:13}.1.2.3.5.6.7...{4:13}.1.2.3.5."
				"6.7...{4:13}.1.2.3.5.6.7...{4:13}.1."
				"2.3.5.6.7.......",
				4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "onehandholds7k",
		  "both",
		  "One Hand Holds 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Left hand holds, the other rolls up",
						   1,
						   "{1:15}{2:15}{3:15}{4:15}."
						   "567567567567...."
						   "{1:15}{2:15}{3:15}{4:15}."
						   "567567567567...."
						   "{1:15}{2:15}{3:15}{4:15}."
						   "567567567567.................",
						   4 },
						 { "Left hand holds, the other rolls down",
						   1,
						   "{1:15}{2:15}{3:15}{4:15}."
						   "765765765765...."
						   "{1:15}{2:15}{3:15}{4:15}."
						   "765765765765...."
						   "{1:15}{2:15}{3:15}{4:15}."
						   "765765765765.................",
						   4 },
						 { "Right hand holds, the other rolls up",
						   1,
						   "{5:15}{6:15}{7:15}.123412341234...."
						   "{5:15}{6:15}{7:15}.123412341234...."
						   "{5:15}{6:15}{7:15}."
						   "123412341234.................",
						   4 },
						 { "Right hand holds, the other rolls down",
						   1,
						   "{5:15}{6:15}{7:15}.432143214321...."
						   "{5:15}{6:15}{7:15}.432143214321...."
						   "{5:15}{6:15}{7:15}."
						   "432143214321.................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "onehandholds7k",
		  "both",
		  "One Hand Holds 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Left hand holds, the other rolls up",
						   1,
						   "{1:15}{2:15}{3:15}.456745674567...."
						   "{1:15}{2:15}{3:15}.456745674567...."
						   "{1:15}{2:15}{3:15}."
						   "456745674567.................",
						   4 },
						 { "Left hand holds, the other rolls down",
						   1,
						   "{1:15}{2:15}{3:15}.765476547654...."
						   "{1:15}{2:15}{3:15}.765476547654...."
						   "{1:15}{2:15}{3:15}."
						   "765476547654.................",
						   4 },
						 { "Right hand holds, the other rolls up",
						   1,
						   "{4:15}{5:15}{6:15}{7:15}."
						   "123123123123...."
						   "{4:15}{5:15}{6:15}{7:15}."
						   "123123123123...."
						   "{4:15}{5:15}{6:15}{7:15}."
						   "123123123123.................",
						   4 },
						 { "Right hand holds, the other rolls down",
						   1,
						   "{4:15}{5:15}{6:15}{7:15}."
						   "321321321321...."
						   "{4:15}{5:15}{6:15}{7:15}."
						   "321321321321...."
						   "{4:15}{5:15}{6:15}{7:15}."
						   "321321321321.................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdagain7k",
		  "left",
		  "Left Hold Again 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:3}.....", 5 },
						 { "Middle finger", 1, "{2:3}.....", 5 },
						 { "Index finger", 1, "{3:3}.....", 5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdagain7k",
		  "left",
		  "Left Hold Again 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:3}.....", 5 },
						 { "Middle finger", 1, "{2:3}.....", 5 },
						 { "Index finger", 1, "{3:3}.....", 5 },
						 { "Thumb", 1, "{4:3}.....", 5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdagain7k",
		  "right",
		  "Right Hold Again 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:3}.....", 5 },
						 { "Middle finger", 1, "{6:3}.....", 5 },
						 { "Index finger", 1, "{5:3}.....", 5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdagain7k",
		  "right",
		  "Right Hold Again 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:3}.....", 5 },
						 { "Middle finger", 1, "{6:3}.....", 5 },
						 { "Index finger", 1, "{5:3}.....", 5 },
						 { "Thumb", 1, "{4:3}.....", 5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "tapintohold7k",
		  "left",
		  "Left Tap into a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "1{1:2}....", 5 },
						 { "Middle finger", 1, "2{2:2}....", 5 },
						 { "Index finger", 1, "3{3:2}....", 5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "tapintohold7k",
		  "left",
		  "Left Tap into a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "1{1:2}....", 5 },
						 { "Middle finger", 1, "2{2:2}....", 5 },
						 { "Index finger", 1, "3{3:2}....", 5 },
						 { "Thumb", 1, "4{4:2}....", 5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "tapintohold7k",
		  "right",
		  "Right Tap into a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "7{7:2}....", 5 },
						 { "Middle finger", 1, "6{6:2}....", 5 },
						 { "Index finger", 1, "5{5:2}....", 5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "tapintohold7k",
		  "right",
		  "Right Tap into a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "7{7:2}....", 5 },
						 { "Middle finger", 1, "6{6:2}....", 5 },
						 { "Index finger", 1, "5{5:2}....", 5 },
						 { "Thumb", 1, "4{4:2}....", 5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "tapafterhold7k",
		  "left",
		  "Left Tap after a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:2}...1....", 6 },
						 { "Middle finger", 1, "{2:2}...2....", 6 },
						 { "Index finger", 1, "{3:2}...3....", 6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "tapafterhold7k",
		  "left",
		  "Left Tap after a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{1:2}...1....", 4 },
						 { "Middle finger", 1, "{2:2}...2....", 4 },
						 { "Index finger", 1, "{3:2}...3....", 4 },
						 { "Thumb", 1, "{4:2}...4....", 4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "tapafterhold7k",
		  "right",
		  "Right Tap after a Hold 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:2}...7....", 6 },
						 { "Middle finger", 1, "{6:2}...6....", 6 },
						 { "Index finger", 1, "{5:2}...5....", 6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "tapafterhold7k",
		  "right",
		  "Right Tap after a Hold 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring finger", 1, "{7:2}...7....", 4 },
						 { "Middle finger", 1, "{6:2}...6....", 4 },
						 { "Index finger", 1, "{5:2}...5....", 4 },
						 { "Thumb", 1, "{4:2}...4....", 4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdhandoff7k",
		  "left",
		  "Left Hand-Off 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{1:4}....{2:4}....{1:4}...."
						   "{2:4}........",
						   5 },
						 { "Middle and index",
						   1,
						   "{2:4}....{3:4}....{2:4}...."
						   "{3:4}........",
						   5 },
						 { "Ring and index",
						   1,
						   "{1:4}....{3:4}....{1:4}...."
						   "{3:4}........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "holdhandoff7k",
		  "left",
		  "Left Hand-Off 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{1:4}....{2:4}....{1:4}...."
						   "{2:4}........{1:4}....{2:4}...."
						   "{1:4}....{2:4}................",
						   3 },
						 { "Middle and index",
						   1,
						   "{2:4}....{3:4}....{2:4}...."
						   "{3:4}........{2:4}....{3:4}...."
						   "{2:4}....{3:4}................",
						   3 },
						 { "Ring and index",
						   1,
						   "{1:4}....{3:4}....{1:4}...."
						   "{3:4}........{1:4}....{3:4}...."
						   "{1:4}....{3:4}................",
						   3 },
						 { "Index and thumb",
						   1,
						   "{3:4}....{4:4}....{3:4}...."
						   "{4:4}........{3:4}....{4:4}...."
						   "{3:4}....{4:4}................",
						   3 },
						 { "Middle and thumb",
						   1,
						   "{2:4}....{4:4}....{2:4}...."
						   "{4:4}........{2:4}....{4:4}...."
						   "{2:4}....{4:4}................",
						   3 },
						 { "Ring and thumb",
						   1,
						   "{1:4}....{4:4}....{1:4}...."
						   "{4:4}........{1:4}....{4:4}...."
						   "{1:4}....{4:4}................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdhandoff7k",
		  "right",
		  "Right Hand-Off 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{7:4}....{6:4}....{7:4}...."
						   "{6:4}........",
						   5 },
						 { "Middle and index",
						   1,
						   "{6:4}....{5:4}....{6:4}...."
						   "{5:4}........",
						   5 },
						 { "Ring and index",
						   1,
						   "{7:4}....{5:4}....{7:4}...."
						   "{5:4}........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "holdhandoff7k",
		  "right",
		  "Right Hand-Off 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{7:4}....{6:4}....{7:4}...."
						   "{6:4}........{7:4}....{6:4}...."
						   "{7:4}....{6:4}................",
						   3 },
						 { "Middle and index",
						   1,
						   "{6:4}....{5:4}....{6:4}...."
						   "{5:4}........{6:4}....{5:4}...."
						   "{6:4}....{5:4}................",
						   3 },
						 { "Ring and index",
						   1,
						   "{7:4}....{5:4}....{7:4}...."
						   "{5:4}........{7:4}....{5:4}...."
						   "{7:4}....{5:4}................",
						   3 },
						 { "Index and thumb",
						   1,
						   "{5:4}....{4:4}....{5:4}...."
						   "{4:4}........{5:4}....{4:4}...."
						   "{5:4}....{4:4}................",
						   3 },
						 { "Middle and thumb",
						   1,
						   "{6:4}....{4:4}....{6:4}...."
						   "{4:4}........{6:4}....{4:4}...."
						   "{6:4}....{4:4}................",
						   3 },
						 { "Ring and thumb",
						   1,
						   "{7:4}....{4:4}....{7:4}...."
						   "{4:4}........{7:4}....{4:4}...."
						   "{7:4}....{4:4}................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "taponrelease7k",
		  "left",
		  "Left Tap on the Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each letting go in turn",
						   1,
						   "{1:4}....2...{2:4}....1...",
						   6 },
						 { "Middle and index, each letting go in turn",
						   1,
						   "{2:4}....3...{3:4}....2...",
						   6 },
						 { "Ring and index, each letting go in turn",
						   1,
						   "{1:4}....3...{3:4}....1...",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "taponrelease7k",
		  "left",
		  "Left Tap on the Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each letting go in turn",
						   1,
						   "{1:4}....2...{2:4}....1...",
						   3 },
						 { "Middle and index, each letting go in turn",
						   1,
						   "{2:4}....3...{3:4}....2...",
						   3 },
						 { "Ring and index, each letting go in turn",
						   1,
						   "{1:4}....3...{3:4}....1...",
						   3 },
						 { "Index and thumb, each letting go in turn",
						   1,
						   "{3:4}....4...{4:4}....3...",
						   3 },
						 { "Middle and thumb, each letting go in turn",
						   1,
						   "{2:4}....4...{4:4}....2...",
						   3 },
						 { "Ring and thumb, each letting go in turn",
						   1,
						   "{1:4}....4...{4:4}....1...",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "taponrelease7k",
		  "right",
		  "Right Tap on the Release 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each letting go in turn",
						   1,
						   "{7:4}....6...{6:4}....7...",
						   6 },
						 { "Middle and index, each letting go in turn",
						   1,
						   "{6:4}....5...{5:4}....6...",
						   6 },
						 { "Ring and index, each letting go in turn",
						   1,
						   "{7:4}....5...{5:4}....7...",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "taponrelease7k",
		  "right",
		  "Right Tap on the Release 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, each letting go in turn",
						   1,
						   "{7:4}....6...{6:4}....7...",
						   3 },
						 { "Middle and index, each letting go in turn",
						   1,
						   "{6:4}....5...{5:4}....6...",
						   3 },
						 { "Ring and index, each letting go in turn",
						   1,
						   "{7:4}....5...{5:4}....7...",
						   3 },
						 { "Index and thumb, each letting go in turn",
						   1,
						   "{5:4}....4...{4:4}....5...",
						   3 },
						 { "Middle and thumb, each letting go in turn",
						   1,
						   "{6:4}....4...{4:4}....6...",
						   3 },
						 { "Ring and thumb, each letting go in turn",
						   1,
						   "{7:4}....4...{4:4}....7...",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "overlap7k",
		  "left",
		  "Left Overlap 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{1:6}....{2:6}....{1:6}...."
						   "{2:6}........",
						   5 },
						 { "Middle and index",
						   1,
						   "{2:6}....{3:6}....{2:6}...."
						   "{3:6}........",
						   5 },
						 { "Ring and index",
						   1,
						   "{1:6}....{3:6}....{1:6}...."
						   "{3:6}........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "overlap7k",
		  "left",
		  "Left Overlap 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{1:6}....{2:6}....{1:6}...."
						   "{2:6}........{1:6}....{2:6}...."
						   "{1:6}....{2:6}................",
						   3 },
						 { "Middle and index",
						   1,
						   "{2:6}....{3:6}....{2:6}...."
						   "{3:6}........{2:6}....{3:6}...."
						   "{2:6}....{3:6}................",
						   3 },
						 { "Ring and index",
						   1,
						   "{1:6}....{3:6}....{1:6}...."
						   "{3:6}........{1:6}....{3:6}...."
						   "{1:6}....{3:6}................",
						   3 },
						 { "Index and thumb",
						   1,
						   "{3:6}....{4:6}....{3:6}...."
						   "{4:6}........{3:6}....{4:6}...."
						   "{3:6}....{4:6}................",
						   3 },
						 { "Middle and thumb",
						   1,
						   "{2:6}....{4:6}....{2:6}...."
						   "{4:6}........{2:6}....{4:6}...."
						   "{2:6}....{4:6}................",
						   3 },
						 { "Ring and thumb",
						   1,
						   "{1:6}....{4:6}....{1:6}...."
						   "{4:6}........{1:6}....{4:6}...."
						   "{1:6}....{4:6}................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "overlap7k",
		  "right",
		  "Right Overlap 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{7:6}....{6:6}....{7:6}...."
						   "{6:6}........",
						   5 },
						 { "Middle and index",
						   1,
						   "{6:6}....{5:6}....{6:6}...."
						   "{5:6}........",
						   5 },
						 { "Ring and index",
						   1,
						   "{7:6}....{5:6}....{7:6}...."
						   "{5:6}........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "overlap7k",
		  "right",
		  "Right Overlap 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle",
						   1,
						   "{7:6}....{6:6}....{7:6}...."
						   "{6:6}........{7:6}....{6:6}...."
						   "{7:6}....{6:6}................",
						   3 },
						 { "Middle and index",
						   1,
						   "{6:6}....{5:6}....{6:6}...."
						   "{5:6}........{6:6}....{5:6}...."
						   "{6:6}....{5:6}................",
						   3 },
						 { "Ring and index",
						   1,
						   "{7:6}....{5:6}....{7:6}...."
						   "{5:6}........{7:6}....{5:6}...."
						   "{7:6}....{5:6}................",
						   3 },
						 { "Index and thumb",
						   1,
						   "{5:6}....{4:6}....{5:6}...."
						   "{4:6}........{5:6}....{4:6}...."
						   "{5:6}....{4:6}................",
						   3 },
						 { "Middle and thumb",
						   1,
						   "{6:6}....{4:6}....{6:6}...."
						   "{4:6}........{6:6}....{4:6}...."
						   "{6:6}....{4:6}................",
						   3 },
						 { "Ring and thumb",
						   1,
						   "{7:6}....{4:6}....{7:6}...."
						   "{4:6}........{7:6}....{4:6}...."
						   "{7:6}....{4:6}................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "overlaproll7k",
		  "left",
		  "Left Overlap Roll 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring to index", 1, "{1:6}....{2:6}....{3:6}........", 8 },
			  { "Index to ring", 1, "{3:6}....{2:6}....{1:6}........", 8 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "overlaproll7k",
		  "left",
		  "Left Overlap Roll 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring to index", 1, "{1:6}....{2:6}....{3:6}........", 3 },
			  { "Index to ring", 1, "{3:6}....{2:6}....{1:6}........", 3 },
			  { "Middle to thumb", 1, "{2:6}....{3:6}....{4:6}........", 3 },
			  { "Thumb to middle", 1, "{4:6}....{3:6}....{2:6}........", 3 },
			  { "Ring to thumb",
				1,
				"{1:6}....{2:6}....{3:6}...."
				"{4:6}........{1:6}....{2:6}...."
				"{3:6}....{4:6}................",
				3 },
			  { "Thumb to ring",
				1,
				"{4:6}....{3:6}....{2:6}...."
				"{1:6}........{4:6}....{3:6}...."
				"{2:6}....{1:6}................",
				3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "overlaproll7k",
		  "right",
		  "Right Overlap Roll 7K",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring to index", 1, "{7:6}....{6:6}....{5:6}........", 8 },
			  { "Index to ring", 1, "{5:6}....{6:6}....{7:6}........", 8 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "overlaproll7k",
		  "right",
		  "Right Overlap Roll 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Ring to index", 1, "{7:6}....{6:6}....{5:6}........", 3 },
			  { "Index to ring", 1, "{5:6}....{6:6}....{7:6}........", 3 },
			  { "Middle to thumb", 1, "{6:6}....{5:6}....{4:6}........", 3 },
			  { "Thumb to middle", 1, "{4:6}....{5:6}....{6:6}........", 3 },
			  { "Ring to thumb",
				1,
				"{7:6}....{6:6}....{5:6}...."
				"{4:6}........{7:6}....{6:6}...."
				"{5:6}....{4:6}................",
				3 },
			  { "Thumb to ring",
				1,
				"{4:6}....{5:6}....{6:6}...."
				"{7:6}........{4:6}....{5:6}...."
				"{6:6}....{7:6}................",
				3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "lineacross7k",
		  "both",
		  "Line Across the Row 7K",
		  1,
		  1,
		  inBothHalves({ { "Hand-off line",
						   1,
						   "{1:4}....{2:4}....{3:4}....{4:4}...."
						   "{5:4}....{6:4}....{7:4}....{6:4}...."
						   "{5:4}....{4:4}....{3:4}...."
						   "{2:4}......{1:4}....{2:4}...."
						   "{3:4}....{4:4}....{5:4}....{6:4}...."
						   "{7:4}....{6:4}....{5:4}....{4:4}...."
						   "{3:4}....{2:4}......................"
						   "............",
						   8 },
						 { "Overlap line",
						   1,
						   "{1:5}....{2:5}....{3:5}....{4:5}...."
						   "{5:5}....{6:5}....{7:5}....{6:5}...."
						   "{5:5}....{4:5}....{3:5}...."
						   "{2:5}.......{1:5}....{2:5}...."
						   "{3:5}....{4:5}....{5:5}....{6:5}...."
						   "{7:5}....{6:5}....{5:5}....{4:5}...."
						   "{3:5}....{2:5}......................"
						   "...........",
						   8 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invtrill7k",
		  "left",
		  "Left Inverse Trill 7K",
		  1,
		  1,
		  { { "Ring and middle",
			  1,
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..........",
			  5 },
			{ "Middle and index",
			  1,
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..........",
			  5 },
			{ "Ring and index",
			  1,
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..........",
			  5 },
			{ "Ring and middle",
			  2,
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..........",
			  5 },
			{ "Middle and index",
			  2,
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..........",
			  5 },
			{ "Ring and index",
			  2,
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..........",
			  5 } },
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invtrill7k",
		  "left",
		  "Left Inverse Trill 7K Center",
		  1,
		  1,
		  { { "Ring and middle",
			  1,
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..................",
			  3 },
			{ "Middle and index",
			  1,
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..................",
			  3 },
			{ "Ring and index",
			  1,
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..................",
			  3 },
			{ "Index and thumb",
			  1,
			  "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
			  "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
			  "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
			  "{4:2}..................",
			  3 },
			{ "Middle and thumb",
			  1,
			  "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
			  "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
			  "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
			  "{4:2}..................",
			  3 },
			{ "Ring and thumb",
			  1,
			  "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
			  "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
			  "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
			  "{4:2}..................",
			  3 },
			{ "Ring and middle",
			  2,
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..{2:2}..{1:2}..{2:2}..{1:2}.."
			  "{2:2}..{1:2}..{2:2}..{1:2}..{2:2}.."
			  "{1:2}..................",
			  3 },
			{ "Middle and index",
			  2,
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..{3:2}..{2:2}..{3:2}..{2:2}.."
			  "{3:2}..{2:2}..{3:2}..{2:2}..{3:2}.."
			  "{2:2}..................",
			  3 },
			{ "Ring and index",
			  2,
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..{3:2}..{1:2}..{3:2}..{1:2}.."
			  "{3:2}..{1:2}..{3:2}..{1:2}..{3:2}.."
			  "{1:2}..................",
			  3 },
			{ "Index and thumb",
			  2,
			  "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
			  "{3:2}..{4:2}..{3:2}..{4:2}..{3:2}.."
			  "{4:2}..{3:2}..{4:2}..{3:2}..{4:2}.."
			  "{3:2}..................",
			  3 },
			{ "Middle and thumb",
			  2,
			  "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
			  "{2:2}..{4:2}..{2:2}..{4:2}..{2:2}.."
			  "{4:2}..{2:2}..{4:2}..{2:2}..{4:2}.."
			  "{2:2}..................",
			  3 },
			{ "Ring and thumb",
			  2,
			  "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
			  "{1:2}..{4:2}..{1:2}..{4:2}..{1:2}.."
			  "{4:2}..{1:2}..{4:2}..{1:2}..{4:2}.."
			  "{1:2}..................",
			  3 } },
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invtrill7k",
		  "right",
		  "Right Inverse Trill 7K",
		  1,
		  1,
		  { { "Ring and middle",
			  1,
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..........",
			  5 },
			{ "Middle and index",
			  1,
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..........",
			  5 },
			{ "Ring and index",
			  1,
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..........",
			  5 },
			{ "Ring and middle",
			  2,
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..........",
			  5 },
			{ "Middle and index",
			  2,
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..........",
			  5 },
			{ "Ring and index",
			  2,
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..........",
			  5 } },
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invtrill7k",
		  "right",
		  "Right Inverse Trill 7K Center",
		  1,
		  1,
		  { { "Ring and middle",
			  1,
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..................",
			  3 },
			{ "Middle and index",
			  1,
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..................",
			  3 },
			{ "Ring and index",
			  1,
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..................",
			  3 },
			{ "Index and thumb",
			  1,
			  "{5:2}..{4:2}..{5:2}..{4:2}..{5:2}.."
			  "{4:2}..{5:2}..{4:2}..{5:2}..{4:2}.."
			  "{5:2}..{4:2}..{5:2}..{4:2}..{5:2}.."
			  "{4:2}..................",
			  3 },
			{ "Middle and thumb",
			  1,
			  "{6:2}..{4:2}..{6:2}..{4:2}..{6:2}.."
			  "{4:2}..{6:2}..{4:2}..{6:2}..{4:2}.."
			  "{6:2}..{4:2}..{6:2}..{4:2}..{6:2}.."
			  "{4:2}..................",
			  3 },
			{ "Ring and thumb",
			  1,
			  "{7:2}..{4:2}..{7:2}..{4:2}..{7:2}.."
			  "{4:2}..{7:2}..{4:2}..{7:2}..{4:2}.."
			  "{7:2}..{4:2}..{7:2}..{4:2}..{7:2}.."
			  "{4:2}..................",
			  3 },
			{ "Ring and middle",
			  2,
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..{6:2}..{7:2}..{6:2}..{7:2}.."
			  "{6:2}..{7:2}..{6:2}..{7:2}..{6:2}.."
			  "{7:2}..................",
			  3 },
			{ "Middle and index",
			  2,
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..{5:2}..{6:2}..{5:2}..{6:2}.."
			  "{5:2}..{6:2}..{5:2}..{6:2}..{5:2}.."
			  "{6:2}..................",
			  3 },
			{ "Ring and index",
			  2,
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..{5:2}..{7:2}..{5:2}..{7:2}.."
			  "{5:2}..{7:2}..{5:2}..{7:2}..{5:2}.."
			  "{7:2}..................",
			  3 },
			{ "Index and thumb",
			  2,
			  "{4:2}..{5:2}..{4:2}..{5:2}..{4:2}.."
			  "{5:2}..{4:2}..{5:2}..{4:2}..{5:2}.."
			  "{4:2}..{5:2}..{4:2}..{5:2}..{4:2}.."
			  "{5:2}..................",
			  3 },
			{ "Middle and thumb",
			  2,
			  "{4:2}..{6:2}..{4:2}..{6:2}..{4:2}.."
			  "{6:2}..{4:2}..{6:2}..{4:2}..{6:2}.."
			  "{4:2}..{6:2}..{4:2}..{6:2}..{4:2}.."
			  "{6:2}..................",
			  3 },
			{ "Ring and thumb",
			  2,
			  "{4:2}..{7:2}..{4:2}..{7:2}..{4:2}.."
			  "{7:2}..{4:2}..{7:2}..{4:2}..{7:2}.."
			  "{4:2}..{7:2}..{4:2}..{7:2}..{4:2}.."
			  "{7:2}..................",
			  3 } },
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invtwohandtrill7k",
		  "both",
		  "Inverse Two-Hand Trills 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Round 1 of 3, left hand first",
						   1,
						   "{1:2}..{5:2}..{1:26}..{5:10}.."
						   "{2:2}..{6:2}..{2:26}..{6:26}.."
						   "{4:2}..{5:2}..{4:26}..{5:10}.."
						   "{3:2}..{7:2}..{3:26}..{7:26}........"
						   "..........................",
						   4 },
						 { "Round 2 of 3, left hand first",
						   1,
						   "{1:2}..{6:2}..{1:26}..{6:10}.."
						   "{2:2}..{7:2}..{2:26}..{7:26}.."
						   "{4:2}..{6:2}..{4:26}..{6:10}.."
						   "{3:2}..{5:2}..{3:26}..{5:26}........"
						   "..........................",
						   4 },
						 { "Round 3 of 3, left hand first",
						   1,
						   "{1:2}..{7:2}..{1:26}..{7:10}.."
						   "{2:2}..{5:2}..{2:26}..{5:26}.."
						   "{4:2}..{7:2}..{4:26}..{7:10}.."
						   "{3:2}..{6:2}..{3:26}..{6:26}........"
						   "..........................",
						   4 },
						 { "Round 1 of 3, right hand first",
						   1,
						   "{5:2}..{1:2}..{5:10}..{1:26}.."
						   "{6:2}..{2:2}..{6:26}..{2:26}.."
						   "{5:2}..{4:2}..{5:10}..{4:26}.."
						   "{7:2}..{3:2}..{7:26}..{3:26}........"
						   "..........................",
						   4 },
						 { "Round 2 of 3, right hand first",
						   1,
						   "{6:2}..{1:2}..{6:10}..{1:26}.."
						   "{7:2}..{2:2}..{7:26}..{2:26}.."
						   "{6:2}..{4:2}..{6:10}..{4:26}.."
						   "{5:2}..{3:2}..{5:26}..{3:26}........"
						   "..........................",
						   4 },
						 { "Round 3 of 3, right hand first",
						   1,
						   "{7:2}..{1:2}..{7:10}..{1:26}.."
						   "{5:2}..{2:2}..{5:26}..{2:26}.."
						   "{7:2}..{4:2}..{7:10}..{4:26}.."
						   "{6:2}..{3:2}..{6:26}..{3:26}........"
						   "..........................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invtwohandtrill7k",
		  "both",
		  "Inverse Two-Hand Trills 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Round 1 of 3, left hand first",
						   1,
						   "{1:2}..{5:2}..{1:10}..{5:26}.."
						   "{2:2}..{6:2}..{2:26}..{6:26}.."
						   "{1:2}..{4:2}..{1:10}..{4:26}.."
						   "{3:2}..{7:2}..{3:26}..{7:26}........"
						   "..........................",
						   4 },
						 { "Round 2 of 3, left hand first",
						   1,
						   "{1:2}..{6:2}..{1:26}..{6:26}.."
						   "{2:2}..{7:2}..{2:10}..{7:26}.."
						   "{3:2}..{5:2}..{3:26}..{5:26}.."
						   "{2:2}..{4:2}..{2:10}..{4:26}........"
						   "..........................",
						   4 },
						 { "Round 3 of 3, left hand first",
						   1,
						   "{1:2}..{7:2}..{1:26}..{7:26}.."
						   "{3:2}..{6:2}..{3:10}..{6:26}.."
						   "{2:2}..{5:2}..{2:26}..{5:26}.."
						   "{3:2}..{4:2}..{3:10}..{4:26}........"
						   "..........................",
						   4 },
						 { "Round 1 of 3, right hand first",
						   1,
						   "{5:2}..{1:2}..{5:26}..{1:10}.."
						   "{6:2}..{2:2}..{6:26}..{2:26}.."
						   "{4:2}..{1:2}..{4:26}..{1:10}.."
						   "{7:2}..{3:2}..{7:26}..{3:26}........"
						   "..........................",
						   4 },
						 { "Round 2 of 3, right hand first",
						   1,
						   "{6:2}..{1:2}..{6:26}..{1:26}.."
						   "{7:2}..{2:2}..{7:26}..{2:10}.."
						   "{5:2}..{3:2}..{5:26}..{3:26}.."
						   "{4:2}..{2:2}..{4:26}..{2:10}........"
						   "..........................",
						   4 },
						 { "Round 3 of 3, right hand first",
						   1,
						   "{7:2}..{1:2}..{7:26}..{1:26}.."
						   "{6:2}..{3:2}..{6:26}..{3:10}.."
						   "{5:2}..{2:2}..{5:26}..{2:26}.."
						   "{4:2}..{3:2}..{4:26}..{3:10}........"
						   "..........................",
						   4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invsplitjumptrill7k",
		  "both",
		  "Inverse Split Jumptrills 7K Center Left",
		  1,
		  1,
		  { { "Round 1 of 3, first way round",
			  1,
			  "{1:2}{5:2}..{2:2}{6:2}.."
			  "{1:10}{5:10}..{2:2}{6:2}.."
			  "{3:2}{7:2}..{2:2}{6:2}..{3:4}{7:4}.."
			  "{2:16}{6:8}..{1:2}{5:2}.."
			  "{3:2}{7:2}..{1:18}{5:4}.."
			  "{3:2}{7:10}..{4:2}{6:2}.."
			  "{3:2}{5:2}..{4:4}{6:2}.."
			  "{3:24}{5:8}..{2:2}{6:2}.."
			  "{4:2}{7:2}..{2:12}{6:12}.."
			  "{4:2}{7:2}..{1:2}{5:2}..{4:2}{7:2}.."
			  "{1:2}{5:2}..{4:24}{7:8}............."
			  ".....................",
			  5 },
			{ "Round 2 of 3, first way round",
			  1,
			  "{1:2}{6:2}..{2:2}{7:2}..{1:2}{6:4}.."
			  "{2:8}{7:10}..{1:2}{5:2}.."
			  "{3:2}{6:2}..{1:10}{5:2}.."
			  "{3:2}{6:10}..{2:2}{5:2}.."
			  "{3:2}{7:2}..{2:10}{5:2}.."
			  "{3:16}{7:10}..{1:2}{5:2}.."
			  "{4:2}{6:2}..{1:18}{5:2}.."
			  "{4:2}{6:8}..{2:2}{5:2}..{4:2}{7:2}.."
			  "{2:12}{5:18}..{4:2}{7:2}.."
			  "{3:2}{6:2}..{4:2}{7:2}.."
			  "{3:12}{6:2}..{4:26}{7:2}............"
			  "......................",
			  5 },
			{ "Round 3 of 3, first way round",
			  1,
			  "{1:2}{5:2}..{2:2}{7:2}.."
			  "{1:10}{5:4}..{2:2}{7:10}.."
			  "{3:2}{6:2}..{2:2}{5:2}..{3:4}{6:2}.."
			  "{2:8}{5:8}..{1:2}{6:2}..{3:2}{7:2}.."
			  "{1:18}{6:4}..{3:8}{7:10}.."
			  "{2:2}{5:2}..{4:2}{6:2}.."
			  "{2:20}{5:2}..{4:2}{6:8}.."
			  "{3:2}{5:2}..{4:2}{7:2}.."
			  "{3:18}{5:10}..{4:2}{7:2}.."
			  "{1:2}{6:2}..{4:2}{7:2}.."
			  "{1:2}{6:10}..{4:26}{7:2}............"
			  "......................",
			  5 },
			{ "Round 1 of 3, second way round",
			  1,
			  "{1:2}{6:2}..{2:2}{5:2}.."
			  "{1:12}{6:2}..{2:2}{5:8}.."
			  "{3:2}{6:2}..{2:2}{7:2}.."
			  "{3:2}{6:10}..{2:16}{7:2}.."
			  "{3:2}{5:2}..{1:2}{7:2}..{3:2}{5:4}.."
			  "{1:16}{7:8}..{3:2}{6:2}.."
			  "{4:2}{5:2}..{3:26}{6:4}.."
			  "{4:2}{5:10}..{2:2}{7:2}.."
			  "{4:2}{6:2}..{2:12}{7:2}.."
			  "{4:2}{6:8}..{1:2}{7:2}..{4:2}{5:2}.."
			  "{1:2}{7:12}..{4:26}{5:2}............"
			  "......................",
			  5 },
			{ "Round 2 of 3, second way round",
			  1,
			  "{1:2}{7:2}..{2:2}{6:2}.."
			  "{1:10}{7:4}..{2:2}{6:8}.."
			  "{3:2}{5:2}..{2:2}{7:2}..{3:4}{5:4}.."
			  "{2:18}{7:10}..{1:2}{6:2}.."
			  "{3:2}{5:2}..{1:18}{6:2}.."
			  "{3:2}{5:8}..{4:2}{6:2}..{3:2}{7:2}.."
			  "{4:2}{6:10}..{3:24}{7:2}.."
			  "{4:2}{5:2}..{2:2}{7:2}..{4:4}{5:4}.."
			  "{2:10}{7:8}..{1:2}{6:2}.."
			  "{4:2}{5:2}..{1:2}{6:4}..{4:24}{5:8}."
			  ".................................",
			  5 },
			{ "Round 3 of 3, second way round",
			  1,
			  "{1:2}{7:2}..{2:2}{5:2}..{1:2}{7:2}.."
			  "{2:16}{5:8}..{1:2}{7:2}.."
			  "{3:2}{6:2}..{1:26}{7:4}.."
			  "{3:2}{6:8}..{4:2}{5:2}..{3:2}{7:2}.."
			  "{4:12}{5:4}..{3:2}{7:16}.."
			  "{2:2}{6:2}..{3:2}{5:2}..{2:2}{6:2}.."
			  "{3:26}{5:2}..{2:2}{6:2}.."
			  "{4:2}{5:2}..{2:12}{6:4}.."
			  "{4:2}{5:10}..{1:2}{7:2}.."
			  "{4:2}{6:2}..{1:2}{7:2}.."
			  "{4:16}{6:10}..................",
			  4 },
			{ "Round 1 of 3, first way round",
			  2,
			  "{2:2}{6:2}..{1:2}{5:2}..{2:2}{6:2}.."
			  "{1:10}{5:10}..{2:2}{6:2}.."
			  "{3:2}{7:2}..{2:20}{6:12}.."
			  "{3:1}{7:1}..{3:2}{7:2}..{1:2}{5:2}.."
			  "{3:2}{7:10}..{1:18}{5:1}.."
			  "{3:2}{5:2}..{4:2}{6:2}.."
			  "{3:28}{5:12}..{4:1}{6:2}.."
			  "{4:2}{7:2}..{2:2}{6:2}..{4:2}{7:2}.."
			  "{2:8}{6:8}..{4:2}{7:2}..{1:2}{5:2}.."
			  "{4:28}{7:12}..{1:2}{5:2}............"
			  "......................",
			  5 },
			{ "Round 2 of 3, first way round",
			  2,
			  "{2:2}{7:2}..{1:2}{6:2}.."
			  "{2:12}{7:10}..{1:2}{6:1}.."
			  "{3:2}{6:2}..{1:2}{5:2}.."
			  "{3:2}{6:10}..{1:10}{5:2}.."
			  "{3:2}{7:2}..{2:2}{5:2}.."
			  "{3:20}{7:10}..{2:10}{5:2}.."
			  "{4:2}{6:2}..{1:2}{5:2}.."
			  "{4:2}{6:12}..{1:18}{5:2}.."
			  "{4:2}{7:2}..{2:2}{5:2}..{4:2}{7:2}.."
			  "{2:8}{5:18}..{4:2}{7:2}.."
			  "{3:2}{6:2}..{4:26}{7:2}..{3:8}{6:2}."
			  ".................................",
			  5 },
			{ "Round 3 of 3, first way round",
			  2,
			  "{2:2}{7:2}..{1:2}{5:2}.."
			  "{2:2}{7:10}..{1:10}{5:1}.."
			  "{2:2}{5:2}..{3:2}{6:2}.."
			  "{2:12}{5:12}..{3:1}{6:2}.."
			  "{3:2}{7:2}..{1:2}{6:2}.."
			  "{3:12}{7:10}..{1:18}{6:1}.."
			  "{4:2}{6:2}..{2:2}{5:2}.."
			  "{4:2}{6:12}..{2:16}{5:2}.."
			  "{4:2}{7:2}..{3:2}{5:2}..{4:2}{7:2}.."
			  "{3:18}{5:10}..{4:2}{7:2}.."
			  "{1:2}{6:2}..{4:26}{7:2}..{1:2}{6:10}"
			  "..................................",
			  5 },
			{ "Round 1 of 3, second way round",
			  2,
			  "{2:2}{5:2}..{1:2}{6:2}.."
			  "{2:2}{5:12}..{1:8}{6:2}.."
			  "{2:2}{7:2}..{3:2}{6:2}.."
			  "{2:20}{7:2}..{3:2}{6:10}.."
			  "{1:2}{7:2}..{3:2}{5:2}.."
			  "{1:20}{7:12}..{3:2}{5:1}.."
			  "{4:2}{5:2}..{3:2}{6:2}.."
			  "{4:2}{5:10}..{3:26}{6:1}.."
			  "{4:2}{6:2}..{2:2}{7:2}.."
			  "{4:2}{6:12}..{2:8}{7:2}.."
			  "{4:2}{5:2}..{1:2}{7:2}.."
			  "{4:26}{5:2}..{1:2}{7:8}............."
			  ".....................",
			  5 },
			{ "Round 2 of 3, second way round",
			  2,
			  "{2:2}{6:2}..{1:2}{7:2}.."
			  "{2:2}{6:12}..{1:10}{7:1}.."
			  "{2:2}{7:2}..{3:2}{5:2}.."
			  "{2:18}{7:10}..{3:1}{5:1}.."
			  "{3:2}{5:2}..{1:2}{6:2}.."
			  "{3:2}{5:12}..{1:18}{6:2}.."
			  "{3:2}{7:2}..{4:2}{6:2}.."
			  "{3:28}{7:2}..{4:2}{6:10}.."
			  "{2:2}{7:2}..{4:2}{5:2}.."
			  "{2:10}{7:12}..{4:1}{5:1}.."
			  "{4:2}{5:2}..{1:2}{6:2}.."
			  "{4:28}{5:12}..{1:2}{6:1}............"
			  "......................",
			  5 },
			{ "Round 3 of 3, second way round",
			  2,
			  "{2:2}{5:2}..{1:2}{7:2}.."
			  "{2:20}{5:12}..{1:2}{7:2}.."
			  "{3:2}{6:2}..{1:2}{7:2}.."
			  "{3:2}{6:12}..{1:26}{7:1}.."
			  "{3:2}{7:2}..{4:2}{5:2}.."
			  "{3:2}{7:20}..{4:8}{5:1}.."
			  "{3:2}{5:2}..{2:2}{6:2}.."
			  "{3:26}{5:2}..{2:2}{6:2}.."
			  "{4:2}{5:2}..{2:2}{6:2}.."
			  "{4:2}{5:10}..{2:8}{6:1}.."
			  "{4:2}{6:2}..{1:2}{7:2}.."
			  "{4:20}{6:10}..{1:2}{7:2}............"
			  "......................",
			  5 } },
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invsplitjumptrill7k",
		  "both",
		  "Inverse Split Jumptrills 7K Center Right",
		  1,
		  1,
		  { { "Round 1 of 3, first way round",
			  1,
			  "{1:2}{5:2}..{2:2}{6:2}.."
			  "{1:10}{5:10}..{2:2}{6:2}.."
			  "{3:2}{7:2}..{2:2}{6:2}..{3:4}{7:4}.."
			  "{2:10}{6:26}..{1:2}{5:2}.."
			  "{3:2}{7:2}..{1:2}{5:4}.."
			  "{3:10}{7:10}..{1:2}{4:2}.."
			  "{2:2}{5:2}..{1:2}{4:2}.."
			  "{2:8}{5:16}..{1:2}{4:2}.."
			  "{3:2}{7:2}..{1:10}{4:2}.."
			  "{3:2}{7:16}..{2:2}{4:2}.."
			  "{3:2}{6:2}..{2:4}{4:26}..{3:8}{6:2}."
			  ".................................",
			  5 },
			{ "Round 2 of 3, first way round",
			  1,
			  "{1:2}{6:2}..{2:2}{7:2}..{1:2}{6:4}.."
			  "{2:8}{7:10}..{1:2}{5:2}.."
			  "{3:2}{6:2}..{1:18}{5:2}.."
			  "{3:2}{6:18}..{2:2}{5:2}.."
			  "{3:2}{7:2}..{2:2}{5:4}.."
			  "{3:2}{7:18}..{2:2}{4:2}.."
			  "{3:2}{5:2}..{2:12}{4:2}.."
			  "{3:2}{5:24}..{1:2}{4:2}.."
			  "{3:2}{6:2}..{1:2}{4:2}.."
			  "{3:18}{6:8}..{1:2}{4:2}.."
			  "{2:2}{7:2}..{1:2}{4:26}..{2:2}{7:2}."
			  ".................................",
			  5 },
			{ "Round 3 of 3, first way round",
			  1,
			  "{1:2}{5:2}..{2:2}{7:2}.."
			  "{1:10}{5:4}..{2:2}{7:10}.."
			  "{3:2}{6:2}..{2:2}{5:2}..{3:4}{6:2}.."
			  "{2:18}{5:10}..{1:2}{6:2}.."
			  "{3:2}{7:2}..{1:2}{6:12}.."
			  "{3:2}{7:16}..{1:2}{4:2}.."
			  "{3:2}{5:2}..{1:2}{4:2}.."
			  "{3:8}{5:16}..{1:2}{4:2}.."
			  "{2:2}{6:2}..{1:10}{4:4}.."
			  "{2:2}{6:16}..{3:2}{7:2}.."
			  "{2:2}{4:2}..{3:10}{7:4}..{2:2}{4:24}"
			  "..................................",
			  5 },
			{ "Round 1 of 3, second way round",
			  1,
			  "{1:2}{6:2}..{2:2}{5:2}.."
			  "{1:12}{6:2}..{2:2}{5:8}.."
			  "{3:2}{6:2}..{2:2}{7:2}.."
			  "{3:2}{6:18}..{2:8}{7:2}.."
			  "{3:2}{5:2}..{1:2}{7:2}.."
			  "{3:12}{5:4}..{1:2}{7:16}.."
			  "{2:2}{4:2}..{1:2}{5:2}..{2:2}{4:4}.."
			  "{1:8}{5:18}..{2:2}{6:2}.."
			  "{3:2}{4:2}..{2:12}{6:10}.."
			  "{3:2}{4:2}..{1:2}{7:2}..{3:2}{4:2}.."
			  "{1:2}{7:12}..{3:8}{4:24}............"
			  "......................",
			  5 },
			{ "Round 2 of 3, second way round",
			  1,
			  "{1:2}{7:2}..{2:2}{6:2}.."
			  "{1:10}{7:4}..{2:2}{6:8}.."
			  "{3:2}{5:2}..{2:2}{7:2}..{3:4}{5:4}.."
			  "{2:16}{7:24}..{1:2}{6:2}.."
			  "{3:2}{5:2}..{1:2}{6:2}..{3:2}{5:8}.."
			  "{1:2}{6:2}..{3:2}{4:2}.."
			  "{1:10}{6:20}..{3:2}{4:2}.."
			  "{2:2}{5:2}..{3:2}{4:2}.."
			  "{2:4}{5:18}..{3:16}{4:2}.."
			  "{1:2}{7:2}..{2:2}{4:2}..{1:2}{7:2}.."
			  "{2:2}{4:26}........................."
			  ".........",
			  5 },
			{ "Round 3 of 3, second way round",
			  1,
			  "{1:2}{7:2}..{2:2}{5:2}..{1:2}{7:2}.."
			  "{2:16}{5:8}..{1:2}{7:2}.."
			  "{3:2}{6:2}..{1:2}{7:26}.."
			  "{3:2}{6:8}..{1:2}{5:2}..{3:2}{4:2}.."
			  "{1:12}{5:4}..{3:2}{4:8}.."
			  "{2:2}{6:2}..{3:2}{5:2}..{2:2}{6:4}.."
			  "{3:10}{5:18}..{2:2}{4:2}.."
			  "{1:2}{6:2}..{2:2}{4:4}.."
			  "{1:8}{6:18}..{2:2}{7:2}.."
			  "{3:2}{4:2}..{2:4}{7:2}..{3:10}{4:18}"
			  "..................................",
			  5 },
			{ "Round 1 of 3, first way round",
			  2,
			  "{2:2}{6:2}..{1:2}{5:2}..{2:2}{6:2}.."
			  "{1:10}{5:10}..{2:2}{6:2}.."
			  "{3:2}{7:2}..{2:10}{6:26}.."
			  "{3:1}{7:1}..{3:2}{7:2}..{1:2}{5:2}.."
			  "{3:10}{7:10}..{1:2}{5:1}.."
			  "{2:2}{5:2}..{1:2}{4:2}.."
			  "{2:12}{5:20}..{1:2}{4:2}.."
			  "{3:2}{7:2}..{1:2}{4:2}.."
			  "{3:2}{7:20}..{1:10}{4:2}.."
			  "{3:2}{6:2}..{2:2}{4:2}.."
			  "{3:12}{6:2}..{2:1}{4:26}............"
			  "......................",
			  5 },
			{ "Round 2 of 3, first way round",
			  2,
			  "{2:2}{7:2}..{1:2}{6:2}.."
			  "{2:12}{7:10}..{1:2}{6:1}.."
			  "{3:2}{6:2}..{1:2}{5:2}.."
			  "{3:2}{6:18}..{1:18}{5:2}.."
			  "{3:2}{7:2}..{2:2}{5:2}.."
			  "{3:2}{7:18}..{2:2}{5:1}.."
			  "{3:2}{5:2}..{2:2}{4:2}.."
			  "{3:2}{5:28}..{2:8}{4:2}.."
			  "{3:2}{6:2}..{1:2}{4:2}.."
			  "{3:18}{6:12}..{1:2}{4:2}.."
			  "{2:2}{7:2}..{1:2}{4:2}..{2:2}{7:2}.."
			  "{1:2}{4:26}........................."
			  ".........",
			  5 },
			{ "Round 3 of 3, first way round",
			  2,
			  "{2:2}{7:2}..{1:2}{5:2}.."
			  "{2:2}{7:10}..{1:10}{5:1}.."
			  "{2:2}{5:2}..{3:2}{6:2}.."
			  "{2:18}{5:10}..{3:1}{6:2}.."
			  "{3:2}{7:2}..{1:2}{6:2}.."
			  "{3:2}{7:20}..{1:2}{6:8}.."
			  "{3:2}{5:2}..{1:2}{4:2}.."
			  "{3:12}{5:20}..{1:2}{4:2}.."
			  "{2:2}{6:2}..{1:2}{4:2}.."
			  "{2:2}{6:20}..{1:10}{4:1}.."
			  "{2:2}{4:2}..{3:2}{7:2}.."
			  "{2:2}{4:28}..{3:10}{7:1}............"
			  "......................",
			  5 },
			{ "Round 1 of 3, second way round",
			  2,
			  "{2:2}{5:2}..{1:2}{6:2}.."
			  "{2:2}{5:12}..{1:8}{6:2}.."
			  "{2:2}{7:2}..{3:2}{6:2}.."
			  "{2:12}{7:2}..{3:2}{6:18}.."
			  "{1:2}{7:2}..{3:2}{5:2}.."
			  "{1:2}{7:20}..{3:8}{5:1}.."
			  "{1:2}{5:2}..{2:2}{4:2}.."
			  "{1:12}{5:18}..{2:2}{4:1}.."
			  "{3:2}{4:2}..{2:2}{6:2}..{3:2}{4:2}.."
			  "{2:8}{6:10}..{3:2}{4:2}.."
			  "{1:2}{7:2}..{3:12}{4:28}..{1:2}{7:8}"
			  "..................................",
			  5 },
			{ "Round 2 of 3, second way round",
			  2,
			  "{2:2}{6:2}..{1:2}{7:2}.."
			  "{2:2}{6:12}..{1:10}{7:1}.."
			  "{2:2}{7:2}..{3:2}{5:2}.."
			  "{2:20}{7:28}..{3:1}{5:1}.."
			  "{3:2}{5:2}..{1:2}{6:2}.."
			  "{3:2}{5:12}..{1:2}{6:2}.."
			  "{3:2}{4:2}..{1:2}{6:2}..{3:2}{4:2}.."
			  "{1:10}{6:16}..{3:2}{4:2}.."
			  "{2:2}{5:2}..{3:20}{4:2}.."
			  "{2:1}{5:18}..{2:2}{4:2}.."
			  "{1:2}{7:2}..{2:2}{4:26}..{1:2}{7:2}."
			  ".................................",
			  5 },
			{ "Round 3 of 3, second way round",
			  2,
			  "{2:2}{5:2}..{1:2}{7:2}.."
			  "{2:20}{5:12}..{1:2}{7:2}.."
			  "{3:2}{6:2}..{1:2}{7:2}.."
			  "{3:2}{6:12}..{1:2}{7:26}.."
			  "{3:2}{4:2}..{1:2}{5:2}.."
			  "{3:2}{4:12}..{1:8}{5:1}.."
			  "{3:2}{5:2}..{2:2}{6:2}.."
			  "{3:10}{5:18}..{2:2}{6:1}.."
			  "{1:2}{6:2}..{2:2}{4:2}.."
			  "{1:12}{6:18}..{2:2}{4:1}.."
			  "{3:2}{4:2}..{2:2}{7:2}.."
			  "{3:10}{4:18}.."
			  "{2:1}{7:2}..................",
			  4 } },
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invrotatinganchor7k",
		  "left",
		  "Left Inverse Rotating Anchor 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger keeps coming back",
						   1,
						   "{1:2}..{2:6}..{1:2}..{3:6}..{1:2}.."
						   "{2:6}..{1:2}..{3:6}..{1:2}..{2:6}.."
						   "{1:2}..{3:6}..{1:2}..{2:6}..{1:2}.."
						   "{3:6}..........",
						   5 },
						 { "The middle finger keeps coming back",
						   1,
						   "{2:2}..{1:6}..{2:2}..{3:6}..{2:2}.."
						   "{1:6}..{2:2}..{3:6}..{2:2}..{1:6}.."
						   "{2:2}..{3:6}..{2:2}..{1:6}..{2:2}.."
						   "{3:6}..........",
						   5 },
						 { "The index finger keeps coming back",
						   1,
						   "{3:2}..{1:6}..{3:2}..{2:6}..{3:2}.."
						   "{1:6}..{3:2}..{2:6}..{3:2}..{1:6}.."
						   "{3:2}..{2:6}..{3:2}..{1:6}..{3:2}.."
						   "{2:6}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invrotatinganchor7k",
		  "left",
		  "Left Inverse Rotating Anchor 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger keeps coming back",
						   1,
						   "{1:2}..{2:10}..{1:2}..{3:10}.."
						   "{1:2}..{4:10}..{1:2}..{2:10}.."
						   "{1:2}..{3:10}..{1:2}..{4:10}.."
						   "{1:2}..{2:10}..{1:2}..{3:10}.."
						   "{1:2}..{4:10}..............",
						   3 },
						 { "The middle finger keeps coming back",
						   1,
						   "{2:2}..{1:10}..{2:2}..{3:10}.."
						   "{2:2}..{4:10}..{2:2}..{1:10}.."
						   "{2:2}..{3:10}..{2:2}..{4:10}.."
						   "{2:2}..{1:10}..{2:2}..{3:10}.."
						   "{2:2}..{4:10}..............",
						   3 },
						 { "The index finger keeps coming back",
						   1,
						   "{3:2}..{1:10}..{3:2}..{2:10}.."
						   "{3:2}..{4:10}..{3:2}..{1:10}.."
						   "{3:2}..{2:10}..{3:2}..{4:10}.."
						   "{3:2}..{1:10}..{3:2}..{2:10}.."
						   "{3:2}..{4:10}..............",
						   3 },
						 { "The thumb keeps coming back",
						   1,
						   "{4:2}..{1:10}..{4:2}..{2:10}.."
						   "{4:2}..{3:10}..{4:2}..{1:10}.."
						   "{4:2}..{2:10}..{4:2}..{3:10}.."
						   "{4:2}..{1:10}..{4:2}..{2:10}.."
						   "{4:2}..{3:10}..............",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invrotatinganchor7k",
		  "right",
		  "Right Inverse Rotating Anchor 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger keeps coming back",
						   1,
						   "{7:2}..{6:6}..{7:2}..{5:6}..{7:2}.."
						   "{6:6}..{7:2}..{5:6}..{7:2}..{6:6}.."
						   "{7:2}..{5:6}..{7:2}..{6:6}..{7:2}.."
						   "{5:6}..........",
						   5 },
						 { "The middle finger keeps coming back",
						   1,
						   "{6:2}..{7:6}..{6:2}..{5:6}..{6:2}.."
						   "{7:6}..{6:2}..{5:6}..{6:2}..{7:6}.."
						   "{6:2}..{5:6}..{6:2}..{7:6}..{6:2}.."
						   "{5:6}..........",
						   5 },
						 { "The index finger keeps coming back",
						   1,
						   "{5:2}..{7:6}..{5:2}..{6:6}..{5:2}.."
						   "{7:6}..{5:2}..{6:6}..{5:2}..{7:6}.."
						   "{5:2}..{6:6}..{5:2}..{7:6}..{5:2}.."
						   "{6:6}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invrotatinganchor7k",
		  "right",
		  "Right Inverse Rotating Anchor 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger keeps coming back",
						   1,
						   "{7:2}..{6:10}..{7:2}..{5:10}.."
						   "{7:2}..{4:10}..{7:2}..{6:10}.."
						   "{7:2}..{5:10}..{7:2}..{4:10}.."
						   "{7:2}..{6:10}..{7:2}..{5:10}.."
						   "{7:2}..{4:10}..............",
						   3 },
						 { "The middle finger keeps coming back",
						   1,
						   "{6:2}..{7:10}..{6:2}..{5:10}.."
						   "{6:2}..{4:10}..{6:2}..{7:10}.."
						   "{6:2}..{5:10}..{6:2}..{4:10}.."
						   "{6:2}..{7:10}..{6:2}..{5:10}.."
						   "{6:2}..{4:10}..............",
						   3 },
						 { "The index finger keeps coming back",
						   1,
						   "{5:2}..{7:10}..{5:2}..{6:10}.."
						   "{5:2}..{4:10}..{5:2}..{7:10}.."
						   "{5:2}..{6:10}..{5:2}..{4:10}.."
						   "{5:2}..{7:10}..{5:2}..{6:10}.."
						   "{5:2}..{4:10}..............",
						   3 },
						 { "The thumb keeps coming back",
						   1,
						   "{4:2}..{7:10}..{4:2}..{6:10}.."
						   "{4:2}..{5:10}..{4:2}..{7:10}.."
						   "{4:2}..{6:10}..{4:2}..{5:10}.."
						   "{4:2}..{7:10}..{4:2}..{6:10}.."
						   "{4:2}..{5:10}..............",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invthumbanchor7k",
		  "both",
		  "Inverse Thumb Anchors 7K",
		  1,
		  1,
		  inBothHalves({ { "Round 1 of 3, left finger first",
						   1,
						   "{1:22}..{4:2}..{5:22}..{4:2}.."
						   "{2:22}..{4:2}..{6:22}..{4:2}.."
						   "{3:22}..{4:2}..{7:22}..{4:2}.."
						   "{1:22}..{4:2}..{5:22}..{4:2}.."
						   "{2:22}..{4:2}..{6:22}..{4:2}.."
						   "{3:22}..{4:2}..{7:22}..{4:2}........"
						   "..........................",
						   5 },
						 { "Round 2 of 3, left finger first",
						   1,
						   "{1:22}..{4:2}..{6:22}..{4:2}.."
						   "{2:22}..{4:2}..{7:22}..{4:2}.."
						   "{3:22}..{4:2}..{5:22}..{4:2}.."
						   "{1:22}..{4:2}..{6:22}..{4:2}.."
						   "{2:22}..{4:2}..{7:22}..{4:2}.."
						   "{3:22}..{4:2}..{5:22}..{4:2}........"
						   "..........................",
						   5 },
						 { "Round 3 of 3, left finger first",
						   1,
						   "{1:22}..{4:2}..{7:22}..{4:2}.."
						   "{2:22}..{4:2}..{5:22}..{4:2}.."
						   "{3:22}..{4:2}..{6:22}..{4:2}.."
						   "{1:22}..{4:2}..{7:22}..{4:2}.."
						   "{2:22}..{4:2}..{5:22}..{4:2}.."
						   "{3:22}..{4:2}..{6:22}..{4:2}........"
						   "..........................",
						   5 },
						 { "Round 1 of 3, right finger first",
						   1,
						   "{5:22}..{4:2}..{1:22}..{4:2}.."
						   "{6:22}..{4:2}..{2:22}..{4:2}.."
						   "{7:22}..{4:2}..{3:22}..{4:2}.."
						   "{5:22}..{4:2}..{1:22}..{4:2}.."
						   "{6:22}..{4:2}..{2:22}..{4:2}.."
						   "{7:22}..{4:2}..{3:22}..{4:2}........"
						   "..........................",
						   5 },
						 { "Round 2 of 3, right finger first",
						   1,
						   "{6:22}..{4:2}..{1:22}..{4:2}.."
						   "{7:22}..{4:2}..{2:22}..{4:2}.."
						   "{5:22}..{4:2}..{3:22}..{4:2}.."
						   "{6:22}..{4:2}..{1:22}..{4:2}.."
						   "{7:22}..{4:2}..{2:22}..{4:2}.."
						   "{5:22}..{4:2}..{3:22}..{4:2}........"
						   "..........................",
						   5 },
						 { "Round 3 of 3, right finger first",
						   1,
						   "{7:22}..{4:2}..{1:22}..{4:2}.."
						   "{5:22}..{4:2}..{2:22}..{4:2}.."
						   "{6:22}..{4:2}..{3:22}..{4:2}.."
						   "{7:22}..{4:2}..{1:22}..{4:2}.."
						   "{5:22}..{4:2}..{2:22}..{4:2}.."
						   "{6:22}..{4:2}..{3:22}..{4:2}........"
						   "..........................",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invbracket7k",
		  "left",
		  "Left Inverse Bracket 7K",
		  1,
		  1,
		  inBothHalves({ { "Odd keys first",
						   1,
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..........",
						   10 },
						 { "Even keys first",
						   1,
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invbracket7k",
		  "left",
		  "Left Inverse Bracket 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Odd keys first",
						   1,
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..........",
						   10 },
						 { "Even keys first",
						   1,
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..{2:2}{4:2}..{1:2}{3:2}.."
						   "{2:2}{4:2}..{1:2}{3:2}..{2:2}{4:2}.."
						   "{1:2}{3:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invbracket7k",
		  "right",
		  "Right Inverse Bracket 7K",
		  1,
		  1,
		  inBothHalves({ { "Odd keys first",
						   1,
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..........",
						   10 },
						 { "Even keys first",
						   1,
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invbracket7k",
		  "right",
		  "Right Inverse Bracket 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Odd keys first",
						   1,
						   "{7:2}{5:2}..{6:2}{4:2}..{7:2}{5:2}.."
						   "{6:2}{4:2}..{7:2}{5:2}..{6:2}{4:2}.."
						   "{7:2}{5:2}..{6:2}{4:2}..{7:2}{5:2}.."
						   "{6:2}{4:2}..{7:2}{5:2}..{6:2}{4:2}.."
						   "{7:2}{5:2}..{6:2}{4:2}..{7:2}{5:2}.."
						   "{6:2}{4:2}..........",
						   10 },
						 { "Even keys first",
						   1,
						   "{6:2}{4:2}..{7:2}{5:2}..{6:2}{4:2}.."
						   "{7:2}{5:2}..{6:2}{4:2}..{7:2}{5:2}.."
						   "{6:2}{4:2}..{7:2}{5:2}..{6:2}{4:2}.."
						   "{7:2}{5:2}..{6:2}{4:2}..{7:2}{5:2}.."
						   "{6:2}{4:2}..{7:2}{5:2}..{6:2}{4:2}.."
						   "{7:2}{5:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invtwohandbracket7k",
		  "both",
		  "Inverse Two-Hand Bracket 7K",
		  1,
		  1,
		  inBothHalves({ { "Odd keys first",
						   1,
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}..........",
						   10 },
						 { "Even keys first",
						   1,
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}.."
						   "{2:2}{4:2}{6:2}.."
						   "{1:2}{3:2}{5:2}{7:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invbracketother7k",
		  "left",
		  "Left Inverse Bracket Shape 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, then index",
						   1,
						   "{1:2}{2:2}..{3:2}..{1:2}{2:2}.."
						   "{3:2}..{1:2}{2:2}..{3:2}.."
						   "{1:2}{2:2}..{3:2}..{1:2}{2:2}.."
						   "{3:2}..{1:2}{2:2}..{3:2}.."
						   "{1:2}{2:2}..{3:2}..{1:2}{2:2}.."
						   "{3:2}..........",
						   5 },
						 { "Ring and index, then middle",
						   1,
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..{1:2}{3:2}..{2:2}.."
						   "{1:2}{3:2}..{2:2}..{1:2}{3:2}.."
						   "{2:2}..........",
						   5 },
						 { "Middle and index, then ring",
						   1,
						   "{2:2}{3:2}..{1:2}..{2:2}{3:2}.."
						   "{1:2}..{2:2}{3:2}..{1:2}.."
						   "{2:2}{3:2}..{1:2}..{2:2}{3:2}.."
						   "{1:2}..{2:2}{3:2}..{1:2}.."
						   "{2:2}{3:2}..{1:2}..{2:2}{3:2}.."
						   "{1:2}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invbracketother7k",
		  "left",
		  "Left Inverse Bracket Shape 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Round 1 of 3",
						   1,
						   "{1:2}{2:2}..{3:4}..{1:2}{2:6}.."
						   "{4:2}..{1:6}{3:2}..{4:2}.."
						   "{2:2}{3:4}..{4:6}..{1:2}{2:2}.."
						   "{3:4}..{1:2}{2:6}..{4:2}.."
						   "{1:6}{3:2}..{4:2}..{2:2}{3:4}.."
						   "{4:6}..................",
						   3 },
						 { "Round 2 of 3",
						   1,
						   "{1:2}{3:4}..{2:4}..{1:6}{4:2}.."
						   "{3:2}..{2:4}{4:2}..{3:4}.."
						   "{1:2}{4:6}..{2:2}..{1:2}{3:4}.."
						   "{2:4}..{1:6}{4:2}..{3:2}.."
						   "{2:4}{4:2}..{3:4}..{1:2}{4:6}.."
						   "{2:2}..................",
						   3 },
						 { "Round 3 of 3",
						   1,
						   "{2:2}{3:6}..{1:2}..{2:4}{4:2}.."
						   "{1:6}..{3:2}{4:2}..{2:4}.."
						   "{3:2}{4:6}..{1:2}..{2:2}{3:6}.."
						   "{1:2}..{2:4}{4:2}..{1:6}.."
						   "{3:2}{4:2}..{2:4}..{3:2}{4:6}.."
						   "{1:2}..................",
						   3 },
						 { "Ring, middle and index, then thumb",
						   1,
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}..{4:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}..................",
						   3 },
						 { "Ring, middle and thumb, then index",
						   1,
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}..{3:2}.."
						   "{1:2}{2:2}{4:2}.."
						   "{3:2}..................",
						   3 },
						 { "Ring, index and thumb, then middle",
						   1,
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}..{2:2}.."
						   "{1:2}{3:2}{4:2}.."
						   "{2:2}..................",
						   3 },
						 { "Middle, index and thumb, then ring",
						   1,
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}..{1:2}.."
						   "{2:2}{3:2}{4:2}.."
						   "{1:2}..................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invbracketother7k",
		  "right",
		  "Right Inverse Bracket Shape 7K",
		  1,
		  1,
		  inBothHalves({ { "Ring and middle, then index",
						   1,
						   "{7:2}{6:2}..{5:2}..{7:2}{6:2}.."
						   "{5:2}..{7:2}{6:2}..{5:2}.."
						   "{7:2}{6:2}..{5:2}..{7:2}{6:2}.."
						   "{5:2}..{7:2}{6:2}..{5:2}.."
						   "{7:2}{6:2}..{5:2}..{7:2}{6:2}.."
						   "{5:2}..........",
						   5 },
						 { "Ring and index, then middle",
						   1,
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..{7:2}{5:2}..{6:2}.."
						   "{7:2}{5:2}..{6:2}..{7:2}{5:2}.."
						   "{6:2}..........",
						   5 },
						 { "Middle and index, then ring",
						   1,
						   "{6:2}{5:2}..{7:2}..{6:2}{5:2}.."
						   "{7:2}..{6:2}{5:2}..{7:2}.."
						   "{6:2}{5:2}..{7:2}..{6:2}{5:2}.."
						   "{7:2}..{6:2}{5:2}..{7:2}.."
						   "{6:2}{5:2}..{7:2}..{6:2}{5:2}.."
						   "{7:2}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invbracketother7k",
		  "right",
		  "Right Inverse Bracket Shape 7K Center",
		  1,
		  1,
		  inBothHalves({ { "Round 1 of 3",
						   1,
						   "{7:2}{6:2}..{5:4}..{7:2}{6:6}.."
						   "{4:2}..{7:6}{5:2}..{4:2}.."
						   "{6:2}{5:4}..{4:6}..{7:2}{6:2}.."
						   "{5:4}..{7:2}{6:6}..{4:2}.."
						   "{7:6}{5:2}..{4:2}..{6:2}{5:4}.."
						   "{4:6}..................",
						   3 },
						 { "Round 2 of 3",
						   1,
						   "{7:2}{5:4}..{6:4}..{7:6}{4:2}.."
						   "{5:2}..{6:4}{4:2}..{5:4}.."
						   "{7:2}{4:6}..{6:2}..{7:2}{5:4}.."
						   "{6:4}..{7:6}{4:2}..{5:2}.."
						   "{6:4}{4:2}..{5:4}..{7:2}{4:6}.."
						   "{6:2}..................",
						   3 },
						 { "Round 3 of 3",
						   1,
						   "{6:2}{5:6}..{7:2}..{6:4}{4:2}.."
						   "{7:6}..{5:2}{4:2}..{6:4}.."
						   "{5:2}{4:6}..{7:2}..{6:2}{5:6}.."
						   "{7:2}..{6:4}{4:2}..{7:6}.."
						   "{5:2}{4:2}..{6:4}..{5:2}{4:6}.."
						   "{7:2}..................",
						   3 },
						 { "Ring, middle and index, then thumb",
						   1,
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}..{4:2}.."
						   "{7:2}{6:2}{5:2}.."
						   "{4:2}..................",
						   3 },
						 { "Ring, middle and thumb, then index",
						   1,
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}..{5:2}.."
						   "{7:2}{6:2}{4:2}.."
						   "{5:2}..................",
						   3 },
						 { "Ring, index and thumb, then middle",
						   1,
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}..{6:2}.."
						   "{7:2}{5:2}{4:2}.."
						   "{6:2}..................",
						   3 },
						 { "Middle, index and thumb, then ring",
						   1,
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}..{7:2}.."
						   "{6:2}{5:2}{4:2}.."
						   "{7:2}..................",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invjackstays7k",
		  "left",
		  "Left Inverse Chordjack Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays",
						   1,
						   "{1:1}{3:2}..{1:1}{2:2}..{1:1}{3:2}.."
						   "{1:1}{2:2}..{1:1}{3:2}..{1:1}{2:2}.."
						   "{1:1}{3:2}..{1:1}{2:2}..{1:1}{3:2}.."
						   "{1:1}{2:2}..{1:1}{3:2}..{1:1}{2:2}.."
						   "{1:1}{3:2}..{1:1}{2:2}..{1:1}{3:2}.."
						   "{1:1}{2:2}..........",
						   5 },
						 { "The middle finger stays",
						   1,
						   "{1:2}{2:1}..{2:1}{3:2}..{1:2}{2:1}.."
						   "{2:1}{3:2}..{1:2}{2:1}..{2:1}{3:2}.."
						   "{1:2}{2:1}..{2:1}{3:2}..{1:2}{2:1}.."
						   "{2:1}{3:2}..{1:2}{2:1}..{2:1}{3:2}.."
						   "{1:2}{2:1}..{2:1}{3:2}..{1:2}{2:1}.."
						   "{2:1}{3:2}..........",
						   5 },
						 { "The index finger stays",
						   1,
						   "{1:2}{3:1}..{2:2}{3:1}..{1:2}{3:1}.."
						   "{2:2}{3:1}..{1:2}{3:1}..{2:2}{3:1}.."
						   "{1:2}{3:1}..{2:2}{3:1}..{1:2}{3:1}.."
						   "{2:2}{3:1}..{1:2}{3:1}..{2:2}{3:1}.."
						   "{1:2}{3:1}..{2:2}{3:1}..{1:2}{3:1}.."
						   "{2:2}{3:1}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invjackstays7k",
		  "left",
		  "Left Inverse Chordjack Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays",
						   1,
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}..{1:1}{4:4}.."
						   "{1:1}{2:4}..{1:1}{3:4}.."
						   "{1:1}{4:4}..............",
						   3 },
						 { "The middle finger stays",
						   1,
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:4}.."
						   "{1:4}{2:1}..{2:1}{3:4}.."
						   "{2:1}{4:4}..............",
						   3 },
						 { "The index finger stays",
						   1,
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}..{3:1}{4:4}.."
						   "{1:4}{3:1}..{2:4}{3:1}.."
						   "{3:1}{4:4}..............",
						   3 },
						 { "The thumb stays",
						   1,
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}..{3:4}{4:1}.."
						   "{1:4}{4:1}..{2:4}{4:1}.."
						   "{3:4}{4:1}..............",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invjackstays7k",
		  "right",
		  "Right Inverse Chordjack Stays 7K",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays",
						   1,
						   "{7:1}{5:2}..{7:1}{6:2}..{7:1}{5:2}.."
						   "{7:1}{6:2}..{7:1}{5:2}..{7:1}{6:2}.."
						   "{7:1}{5:2}..{7:1}{6:2}..{7:1}{5:2}.."
						   "{7:1}{6:2}..{7:1}{5:2}..{7:1}{6:2}.."
						   "{7:1}{5:2}..{7:1}{6:2}..{7:1}{5:2}.."
						   "{7:1}{6:2}..........",
						   5 },
						 { "The middle finger stays",
						   1,
						   "{7:2}{6:1}..{6:1}{5:2}..{7:2}{6:1}.."
						   "{6:1}{5:2}..{7:2}{6:1}..{6:1}{5:2}.."
						   "{7:2}{6:1}..{6:1}{5:2}..{7:2}{6:1}.."
						   "{6:1}{5:2}..{7:2}{6:1}..{6:1}{5:2}.."
						   "{7:2}{6:1}..{6:1}{5:2}..{7:2}{6:1}.."
						   "{6:1}{5:2}..........",
						   5 },
						 { "The index finger stays",
						   1,
						   "{7:2}{5:1}..{6:2}{5:1}..{7:2}{5:1}.."
						   "{6:2}{5:1}..{7:2}{5:1}..{6:2}{5:1}.."
						   "{7:2}{5:1}..{6:2}{5:1}..{7:2}{5:1}.."
						   "{6:2}{5:1}..{7:2}{5:1}..{6:2}{5:1}.."
						   "{7:2}{5:1}..{6:2}{5:1}..{7:2}{5:1}.."
						   "{6:2}{5:1}..........",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invjackstays7k",
		  "right",
		  "Right Inverse Chordjack Stays 7K Center",
		  1,
		  1,
		  inBothHalves({ { "The ring finger stays",
						   1,
						   "{7:1}{6:4}..{7:1}{5:4}..{7:1}{4:4}.."
						   "{7:1}{6:4}..{7:1}{5:4}..{7:1}{4:4}.."
						   "{7:1}{6:4}..{7:1}{5:4}..{7:1}{4:4}.."
						   "{7:1}{6:4}..{7:1}{5:4}..{7:1}{4:4}.."
						   "{7:1}{6:4}..{7:1}{5:4}..{7:1}{4:4}.."
						   "{7:1}{6:4}..{7:1}{5:4}.."
						   "{7:1}{4:4}..............",
						   3 },
						 { "The middle finger stays",
						   1,
						   "{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:4}.."
						   "{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:4}.."
						   "{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:4}.."
						   "{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:4}.."
						   "{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:4}.."
						   "{7:4}{6:1}..{6:1}{5:4}.."
						   "{6:1}{4:4}..............",
						   3 },
						 { "The index finger stays",
						   1,
						   "{7:4}{5:1}..{6:4}{5:1}..{5:1}{4:4}.."
						   "{7:4}{5:1}..{6:4}{5:1}..{5:1}{4:4}.."
						   "{7:4}{5:1}..{6:4}{5:1}..{5:1}{4:4}.."
						   "{7:4}{5:1}..{6:4}{5:1}..{5:1}{4:4}.."
						   "{7:4}{5:1}..{6:4}{5:1}..{5:1}{4:4}.."
						   "{7:4}{5:1}..{6:4}{5:1}.."
						   "{5:1}{4:4}..............",
						   3 },
						 { "The thumb stays",
						   1,
						   "{7:4}{4:1}..{6:4}{4:1}..{5:4}{4:1}.."
						   "{7:4}{4:1}..{6:4}{4:1}..{5:4}{4:1}.."
						   "{7:4}{4:1}..{6:4}{4:1}..{5:4}{4:1}.."
						   "{7:4}{4:1}..{6:4}{4:1}..{5:4}{4:1}.."
						   "{7:4}{4:1}..{6:4}{4:1}..{5:4}{4:1}.."
						   "{7:4}{4:1}..{6:4}{4:1}.."
						   "{5:4}{4:1}..............",
						   3 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invjackpairs7k",
		  "left",
		  "Left Inverse Chordjack Pairs 7K",
		  1,
		  1,
		  inBothHalves({ { "Rolling through the pairs",
						   1,
						   "{1:2}{3:1}..{2:1}{3:2}..{1:1}{2:2}.."
						   "{1:2}{3:1}..{2:1}{3:2}..{1:1}{2:2}.."
						   "{1:2}{3:1}..{2:1}{3:2}..{1:1}{2:2}.."
						   "{1:2}{3:1}..{2:1}{3:2}..{1:1}{2:2}.."
						   "{1:2}{3:1}..{2:1}{3:2}..{1:1}{2:2}.."
						   "{1:2}{3:1}..{2:1}{3:2}.."
						   "{1:1}{2:2}......",
						   10 },
						 { "Rolling through the pairs, the other way round",
						   1,
						   "{1:2}{2:1}..{2:2}{3:1}..{1:1}{3:2}.."
						   "{1:2}{2:1}..{2:2}{3:1}..{1:1}{3:2}.."
						   "{1:2}{2:1}..{2:2}{3:1}..{1:1}{3:2}.."
						   "{1:2}{2:1}..{2:2}{3:1}..{1:1}{3:2}.."
						   "{1:2}{2:1}..{2:2}{3:1}..{1:1}{3:2}.."
						   "{1:2}{2:1}..{2:2}{3:1}.."
						   "{1:1}{3:2}......",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invjackpairs7k",
		  "left",
		  "Left Inverse Chordjack Pairs 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Rolling through the pairs",
				1,
				"{1:4}{2:1}..{2:4}{3:1}..{3:4}{4:1}.."
				"{1:1}{4:4}..{1:4}{2:1}..{2:4}{3:1}.."
				"{3:4}{4:1}..{1:1}{4:4}..{1:4}{2:1}.."
				"{2:4}{3:1}..{3:4}{4:1}..{1:1}{4:4}.."
				"{1:4}{2:1}..{2:4}{3:1}..{3:4}{4:1}.."
				"{1:1}{4:4}..........",
				5 },
			  { "Rolling through every pair of chords",
				1,
				"{1:1}{2:2}..{1:4}{3:1}..{2:6}{3:1}.."
				"{3:1}{4:2}..{1:1}{3:4}..{1:4}{4:1}.."
				"{2:4}{4:1}..{3:4}{4:1}..{1:1}{4:4}.."
				"{1:4}{2:1}..{2:1}{3:4}..{2:1}{4:6}.."
				"{1:1}{2:2}..{1:4}{3:1}..{2:6}{3:1}.."
				"{3:1}{4:2}..{1:1}{3:4}..{1:4}{4:1}.."
				"{2:4}{4:1}..{3:4}{4:1}..{1:1}{4:4}.."
				"{1:4}{2:1}..{2:1}{3:4}.."
				"{2:1}{4:6}..................",
				4 },
			  { "Rolling through every pair of chords, the other way round",
				1,
				"{2:1}{4:4}..{2:1}{3:4}..{1:1}{2:4}.."
				"{1:4}{4:1}..{3:4}{4:1}..{2:6}{4:1}.."
				"{1:1}{4:2}..{1:4}{3:1}..{3:1}{4:6}.."
				"{2:2}{3:1}..{1:1}{3:4}..{1:4}{2:1}.."
				"{2:1}{4:4}..{2:1}{3:4}..{1:1}{2:4}.."
				"{1:4}{4:1}..{3:4}{4:1}..{2:6}{4:1}.."
				"{1:1}{4:2}..{1:4}{3:1}..{3:1}{4:6}.."
				"{2:2}{3:1}..{1:1}{3:4}.."
				"{1:4}{2:1}..................",
				4 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invjackpairs7k",
		  "right",
		  "Right Inverse Chordjack Pairs 7K",
		  1,
		  1,
		  inBothHalves({ { "Rolling through the pairs",
						   1,
						   "{7:2}{5:1}..{6:1}{5:2}..{7:1}{6:2}.."
						   "{7:2}{5:1}..{6:1}{5:2}..{7:1}{6:2}.."
						   "{7:2}{5:1}..{6:1}{5:2}..{7:1}{6:2}.."
						   "{7:2}{5:1}..{6:1}{5:2}..{7:1}{6:2}.."
						   "{7:2}{5:1}..{6:1}{5:2}..{7:1}{6:2}.."
						   "{7:2}{5:1}..{6:1}{5:2}.."
						   "{7:1}{6:2}......",
						   10 },
						 { "Rolling through the pairs, the other way round",
						   1,
						   "{7:2}{6:1}..{6:2}{5:1}..{7:1}{5:2}.."
						   "{7:2}{6:1}..{6:2}{5:1}..{7:1}{5:2}.."
						   "{7:2}{6:1}..{6:2}{5:1}..{7:1}{5:2}.."
						   "{7:2}{6:1}..{6:2}{5:1}..{7:1}{5:2}.."
						   "{7:2}{6:1}..{6:2}{5:1}..{7:1}{5:2}.."
						   "{7:2}{6:1}..{6:2}{5:1}.."
						   "{7:1}{5:2}......",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invjackpairs7k",
		  "right",
		  "Right Inverse Chordjack Pairs 7K Center",
		  1,
		  1,
		  inBothHalves(
			{ { "Rolling through the pairs",
				1,
				"{7:4}{6:1}..{6:4}{5:1}..{5:4}{4:1}.."
				"{7:1}{4:4}..{7:4}{6:1}..{6:4}{5:1}.."
				"{5:4}{4:1}..{7:1}{4:4}..{7:4}{6:1}.."
				"{6:4}{5:1}..{5:4}{4:1}..{7:1}{4:4}.."
				"{7:4}{6:1}..{6:4}{5:1}..{5:4}{4:1}.."
				"{7:1}{4:4}..........",
				5 },
			  { "Rolling through every pair of chords",
				1,
				"{7:1}{6:2}..{7:4}{5:1}..{6:6}{5:1}.."
				"{5:1}{4:2}..{7:1}{5:4}..{7:4}{4:1}.."
				"{6:4}{4:1}..{5:4}{4:1}..{7:1}{4:4}.."
				"{7:4}{6:1}..{6:1}{5:4}..{6:1}{4:6}.."
				"{7:1}{6:2}..{7:4}{5:1}..{6:6}{5:1}.."
				"{5:1}{4:2}..{7:1}{5:4}..{7:4}{4:1}.."
				"{6:4}{4:1}..{5:4}{4:1}..{7:1}{4:4}.."
				"{7:4}{6:1}..{6:1}{5:4}.."
				"{6:1}{4:6}..................",
				4 },
			  { "Rolling through every pair of chords, the other way round",
				1,
				"{6:1}{4:4}..{6:1}{5:4}..{7:1}{6:4}.."
				"{7:4}{4:1}..{5:4}{4:1}..{6:6}{4:1}.."
				"{7:1}{4:2}..{7:4}{5:1}..{5:1}{4:6}.."
				"{6:2}{5:1}..{7:1}{5:4}..{7:4}{6:1}.."
				"{6:1}{4:4}..{6:1}{5:4}..{7:1}{6:4}.."
				"{7:4}{4:1}..{5:4}{4:1}..{6:6}{4:1}.."
				"{7:1}{4:2}..{7:4}{5:1}..{5:1}{4:6}.."
				"{6:2}{5:1}..{7:1}{5:4}.."
				"{7:4}{6:1}..................",
				4 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invchordladder7k",
		  "both",
		  "Inverse Chord Ladder 7K",
		  1,
		  1,
		  inBothHalves({ { "Up and down the row",
						   1,
						   "{1:6}{2:1}{3:1}{4:1}.."
						   "{2:6}{3:1}{4:1}{5:1}.."
						   "{3:6}{4:1}{5:1}{6:1}.."
						   "{4:6}{5:1}{6:1}{7:1}.."
						   "{1:1}{5:6}{6:1}{7:1}.."
						   "{1:1}{2:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{3:1}{7:6}.."
						   "{1:6}{2:1}{3:1}{4:1}.."
						   "{2:6}{3:1}{4:1}{5:1}.."
						   "{3:6}{4:1}{5:1}{6:1}.."
						   "{4:6}{5:1}{6:1}{7:1}.."
						   "{1:1}{5:6}{6:1}{7:1}.."
						   "{1:1}{2:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{3:1}{7:6}.."
						   "{1:6}{2:1}{3:1}{4:1}.."
						   "{2:6}{3:1}{4:1}{5:1}.."
						   "{3:6}{4:1}{5:1}{6:1}.."
						   "{4:6}{5:1}{6:1}{7:1}.."
						   "{1:1}{5:6}{6:1}{7:1}.."
						   "{1:1}{2:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{3:1}{7:6}........",
						   6 },
						 { "One key walks, from the left",
						   1,
						   "{1:1}{2:1}{3:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{6:1}.."
						   "{1:6}{3:1}{6:1}{7:1}.."
						   "{3:6}{4:1}{6:1}{7:1}.."
						   "{4:1}{5:1}{6:6}{7:1}.."
						   "{2:1}{4:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:6}{5:1}.."
						   "{1:1}{2:1}{3:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{6:1}.."
						   "{1:6}{3:1}{6:1}{7:1}.."
						   "{3:6}{4:1}{6:1}{7:1}.."
						   "{4:1}{5:1}{6:6}{7:1}.."
						   "{2:1}{4:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:6}{5:1}.."
						   "{1:1}{2:1}{3:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{6:1}.."
						   "{1:6}{3:1}{6:1}{7:1}.."
						   "{3:6}{4:1}{6:1}{7:1}.."
						   "{4:1}{5:1}{6:6}{7:1}.."
						   "{2:1}{4:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:6}{5:1}........",
						   6 },
						 { "One key walks, from the right",
						   1,
						   "{3:6}{5:1}{6:1}{7:1}.."
						   "{2:1}{5:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{4:1}.."
						   "{1:6}{3:1}{4:1}{6:1}.."
						   "{3:1}{4:6}{6:1}{7:1}.."
						   "{3:6}{5:1}{6:1}{7:1}.."
						   "{2:1}{5:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{4:1}.."
						   "{1:6}{3:1}{4:1}{6:1}.."
						   "{3:1}{4:6}{6:1}{7:1}.."
						   "{3:6}{5:1}{6:1}{7:1}.."
						   "{2:1}{5:1}{6:6}{7:1}.."
						   "{1:1}{2:1}{5:1}{7:6}.."
						   "{1:1}{2:1}{4:1}{5:6}.."
						   "{1:1}{2:6}{3:1}{4:1}.."
						   "{1:6}{3:1}{4:1}{6:1}.."
						   "{3:1}{4:6}{6:1}{7:1}........",
						   6 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invthreekeyslide7k",
		  "both",
		  "Inverse Three-Key Slide 7K",
		  1,
		  1,
		  inBothHalves({ { "Up and down the row",
						   1,
						   "{1:1}{3:1}{4:8}..{1:8}{3:1}{5:1}.."
						   "{2:1}{3:8}{5:1}..{2:1}{5:8}{7:1}.."
						   "{2:8}{6:1}{7:1}..{4:1}{6:1}{7:8}.."
						   "{1:1}{4:1}{6:8}..{1:1}{3:1}{4:8}.."
						   "{1:8}{3:1}{5:1}..{2:1}{3:8}{5:1}.."
						   "{2:1}{5:8}{7:1}..{2:8}{6:1}{7:1}.."
						   "{4:1}{6:1}{7:8}..{1:1}{4:1}{6:8}.."
						   "{1:1}{3:1}{4:8}..{1:8}{3:1}{5:1}.."
						   "{2:1}{3:8}{5:1}..{2:1}{5:8}{7:1}.."
						   "{2:8}{6:1}{7:1}..{4:1}{6:1}{7:8}.."
						   "{1:1}{4:1}{6:8}................",
						   7 },
						 { "Wider shapes, at both ends",
						   1,
						   "{1:1}{2:8}{7:1}..{1:1}{3:1}{7:8}.."
						   "{1:8}{3:1}{6:1}..{3:8}{5:1}{6:1}.."
						   "{4:1}{5:1}{6:8}..{2:1}{4:1}{5:8}.."
						   "{2:1}{4:8}{7:1}..{1:1}{2:8}{7:1}.."
						   "{1:1}{3:1}{7:8}..{1:8}{3:1}{6:1}.."
						   "{3:8}{5:1}{6:1}..{4:1}{5:1}{6:8}.."
						   "{2:1}{4:1}{5:8}..{2:1}{4:8}{7:1}.."
						   "{1:1}{2:8}{7:1}..{1:1}{3:1}{7:8}.."
						   "{1:8}{3:1}{6:1}..{3:8}{5:1}{6:1}.."
						   "{4:1}{5:1}{6:8}..{2:1}{4:1}{5:8}.."
						   "{2:1}{4:8}{7:1}................",
						   7 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invthumbblocks7k",
		  "both",
		  "Inverse Thumb Blocks 7K",
		  1,
		  1,
		  inBothHalves({ { "Right block first",
						   1,
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}..........",
						   10 },
						 { "Left block first",
						   1,
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:1}.."
						   "{4:1}{5:2}{6:2}{7:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invpairsalone7k",
		  "both",
		  "Inverse Pairs with One Key Alone 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Three pairs of matching fingers",
						   1,
						   "{1:1}{7:2}..{1:1}..{1:18}{7:1}.."
						   "{7:16}..{2:1}{6:2}..{2:1}.."
						   "{2:18}{6:1}..{6:16}..{3:1}{5:2}.."
						   "{3:1}..{3:18}{5:1}..{5:16}.."
						   "{1:1}{7:2}..{1:1}..{1:18}{7:1}.."
						   "{7:16}..{2:1}{6:2}..{2:1}.."
						   "{2:18}{6:1}..{6:16}..{3:1}{5:2}.."
						   "{3:1}..{3:18}{5:1}.."
						   "{5:16}..................",
						   8 },
						 { "The thumb and its neighbour",
						   1,
						   "{4:1}{5:2}..{4:1}..{4:2}{5:1}.."
						   "{5:1}..{4:1}{5:2}..{4:1}.."
						   "{4:2}{5:1}..{5:1}..{4:1}{5:2}.."
						   "{4:1}..{4:2}{5:1}..{5:1}.."
						   "{4:1}{5:2}..{4:1}..{4:2}{5:1}.."
						   "{5:1}..",
						   8 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invpairsalone7k",
		  "both",
		  "Inverse Pairs with One Key Alone 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Three pairs of matching fingers",
						   1,
						   "{1:1}{7:2}..{1:1}..{1:18}{7:1}.."
						   "{7:16}..{2:1}{6:2}..{2:1}.."
						   "{2:18}{6:1}..{6:16}..{3:1}{5:2}.."
						   "{3:1}..{3:18}{5:1}..{5:16}.."
						   "{1:1}{7:2}..{1:1}..{1:18}{7:1}.."
						   "{7:16}..{2:1}{6:2}..{2:1}.."
						   "{2:18}{6:1}..{6:16}..{3:1}{5:2}.."
						   "{3:1}..{3:18}{5:1}.."
						   "{5:16}..................",
						   8 },
						 { "The thumb and its neighbour",
						   1,
						   "{3:2}{4:1}..{4:1}..{3:1}{4:2}.."
						   "{3:1}..{3:2}{4:1}..{4:1}.."
						   "{3:1}{4:2}..{3:1}..{3:2}{4:1}.."
						   "{4:1}..{3:1}{4:2}..{3:1}.."
						   "{3:2}{4:1}..{4:1}..{3:1}{4:2}.."
						   "{3:1}..",
						   8 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invroll7k",
		  "both",
		  "Inverse Rolls 7K",
		  1,
		  1,
		  inBothHalves({ { "Up",
						   1,
						   "{1:12}..{2:12}..{3:12}..{4:12}.."
						   "{5:12}..{6:12}..{7:12}..{1:12}.."
						   "{2:12}..{3:12}..{4:12}..{5:12}.."
						   "{6:12}..{7:12}..{1:12}..{2:12}.."
						   "{3:12}..{4:12}..{5:12}..{6:12}.."
						   "{7:12}................",
						   7 },
						 { "Down",
						   1,
						   "{7:12}..{6:12}..{5:12}..{4:12}.."
						   "{3:12}..{2:12}..{1:12}..{7:12}.."
						   "{6:12}..{5:12}..{4:12}..{3:12}.."
						   "{2:12}..{1:12}..{7:12}..{6:12}.."
						   "{5:12}..{4:12}..{3:12}..{2:12}.."
						   "{1:12}................",
						   7 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invrolleveryother7k",
		  "both",
		  "Inverse Every-Other-Key Rolls 7K",
		  1,
		  1,
		  inBothHalves({ { "Every other key, up",
						   1,
						   "{1:12}..{3:12}..{5:12}..{7:12}.."
						   "{2:12}..{4:12}..{6:12}..{1:12}.."
						   "{3:12}..{5:12}..{7:12}..{2:12}.."
						   "{4:12}..{6:12}..{1:12}..{3:12}.."
						   "{5:12}..{7:12}..{2:12}..{4:12}.."
						   "{6:12}................",
						   7 },
						 { "Every other key, down",
						   1,
						   "{6:12}..{4:12}..{2:12}..{7:12}.."
						   "{5:12}..{3:12}..{1:12}..{6:12}.."
						   "{4:12}..{2:12}..{7:12}..{5:12}.."
						   "{3:12}..{1:12}..{6:12}..{4:12}.."
						   "{2:12}..{7:12}..{5:12}..{3:12}.."
						   "{1:12}................",
						   7 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invfullstair7k",
		  "both",
		  "Inverse Full Stair 7K",
		  1,
		  1,
		  inBothHalves({ { "The full stair",
						   1,
						   "{1:22}..{2:18}..{3:14}..{4:10}.."
						   "{5:6}..{6:2}..{7:22}..{6:18}.."
						   "{5:14}..{4:10}..{3:6}..{2:2}.."
						   "{1:22}..{2:18}..{3:14}..{4:10}.."
						   "{5:6}..{6:2}..{7:22}..{6:18}.."
						   "{5:14}..{4:10}..{3:6}.."
						   "{2:2}..................",
						   16 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invchordroll7k",
		  "both",
		  "Inverse Chord Rolls 7K",
		  1,
		  1,
		  inBothHalves({ { "First half",
						   1,
						   "{1:1}{3:2}{5:4}{7:6}..{1:6}..{3:4}.."
						   "{5:2}..{7:1}..{1:6}{3:4}{5:2}{7:1}.."
						   "{7:6}..{5:4}..{3:2}..{1:1}.."
						   "{1:1}{3:2}{5:4}{7:6}..{1:6}..{3:4}.."
						   "{5:2}..{7:1}..{1:6}{3:4}{5:2}{7:1}.."
						   "{7:6}..{5:4}..{3:2}..{1:1}..",
						   10 },
						 { "Second half",
						   1,
						   "{2:1}{4:2}{6:4}..{2:4}..{4:2}.."
						   "{6:1}..{2:4}{4:2}{6:1}..{6:4}.."
						   "{4:2}..{2:1}..{2:1}{4:2}{6:4}.."
						   "{2:4}..{4:2}..{6:1}.."
						   "{2:4}{4:2}{6:1}..{6:4}..{4:2}.."
						   "{2:1}..",
						   8 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invjumphands7k",
		  "both",
		  "Inverse Jumptrills Hand Against Hand 7K Center Left",
		  1,
		  1,
		  inBothHalves({ { "Left hand first",
						   1,
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}..........",
						   10 },
						 { "Right hand first",
						   1,
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}.."
						   "{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}{4:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "left",
		  timedReleases },
		{ "invjumphands7k",
		  "both",
		  "Inverse Jumptrills Hand Against Hand 7K Center Right",
		  1,
		  1,
		  inBothHalves({ { "Left hand first",
						   1,
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}..........",
						   10 },
						 { "Right hand first",
						   1,
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}.."
						   "{4:2}{5:2}{6:2}{7:2}.."
						   "{1:2}{2:2}{3:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "right",
		  timedReleases },
		{ "invjumpouter7k",
		  "both",
		  "Inverse Jumptrills Outer Against Inner 7K",
		  1,
		  1,
		  inBothHalves({ { "Outer first",
						   1,
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}..........",
						   10 },
						 { "Inner first",
						   1,
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}.."
						   "{3:2}{4:2}{5:2}.."
						   "{1:2}{2:2}{6:2}{7:2}..........",
						   10 } }),
		  std::string(sevenKeyModeId),
		  "",
		  timedReleases },
		{ "invjumpstream7k",
		  "both",
		  "Inverse Jumpstreams 7K",
		  1,
		  1,
		  inBothHalves({ { "Every key takes the single note, from the left",
						   1,
						   "{1:4}{2:2}..{3:4}..{2:4}{4:12}.."
						   "{1:8}..{3:6}{5:2}..{2:16}.."
						   "{5:8}{7:6}..{6:4}..{1:10}{3:12}.."
						   "{4:4}..{6:2}{7:4}..{5:12}.."
						   "{4:6}{6:16}..{7:12}..{1:4}{2:2}.."
						   "{3:4}..{2:4}{4:12}..{1:8}.."
						   "{3:6}{5:2}..{2:16}..{5:8}{7:6}.."
						   "{6:4}..{1:10}{3:12}..{4:4}.."
						   "{6:2}{7:4}..{5:12}..{4:6}{6:16}.."
						   "{7:12}..........................",
						   5 },
						 { "Every key takes the single note, from the right",
						   1,
						   "{6:2}{7:4}..{5:4}..{4:12}{6:4}.."
						   "{7:8}..{3:2}{5:6}..{6:16}.."
						   "{1:6}{3:8}..{2:4}..{5:12}{7:10}.."
						   "{4:4}..{1:4}{2:2}..{3:12}.."
						   "{2:16}{4:6}..{1:12}..{6:2}{7:4}.."
						   "{5:4}..{4:12}{6:4}..{7:8}.."
						   "{3:2}{5:6}..{6:16}..{1:6}{3:8}.."
						   "{2:4}..{5:12}{7:10}..{4:4}.."
						   "{1:4}{2:2}..{3:12}..{2:16}{4:6}.."
						   "{1:12}..........................",
						   5 } }),
		  std::string(sevenKeyModeId),
		  "",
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

namespace {

// The text findCurrentChart() probes with. A separator that no id or hand
// holds keeps two different tuples from sharing a text.
auto
offerKey(std::string_view keyMode,
		 std::string_view pillarId,
		 std::string_view hand,
		 std::string_view centerKeyHand,
		 int bpm) -> std::string
{
	std::string key;
	key.reserve(keyMode.size() + pillarId.size() + hand.size() +
				centerKeyHand.size() + 8);
	key.append(keyMode).push_back('/');
	key.append(pillarId).push_back('/');
	key.append(hand).push_back('/');
	key.append(centerKeyHand).push_back('/');
	key += std::to_string(bpm);
	return key;
}

} // namespace

auto
indexCatalog(std::vector<Chart> charts) -> CatalogIndex
{
	CatalogIndex index;
	index.charts = std::move(charts);
	index.byKey.reserve(index.charts.size());
	for (std::size_t i = 0; i < index.charts.size(); ++i) {
		const Chart& chart = index.charts[i];
		// A chart built without a hash function has no key to be found by.
		if (!chart.chartKey.empty()) {
			index.byKey.emplace(chart.chartKey, i);
		}
		if (chart.current) {
			index.byOffer.emplace(offerKey(chart.keyMode,
										   chart.pillarId,
										   chart.hand,
										   chart.centerKeyHand,
										   chart.bpm),
								  i);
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

auto
findCurrentChart(const CatalogIndex& index,
				 std::string_view keyMode,
				 std::string_view pillarId,
				 std::string_view hand,
				 std::string_view centerKeyHand,
				 int bpm) -> const Chart*
{
	const auto found =
	  index.byOffer.find(offerKey(keyMode, pillarId, hand, centerKeyHand, bpm));
	if (found == index.byOffer.end() || found->second >= index.charts.size()) {
		return nullptr;
	}
	return &index.charts[found->second];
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
