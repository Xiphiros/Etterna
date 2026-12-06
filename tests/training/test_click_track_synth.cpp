// sources: src/Etterna/Models/Training/ClickTrackSynth.cpp
// sources: src/Etterna/Models/Training/BenchmarkCatalog.cpp
//
// Checks of the click-track synthesis: golden samples from an independent
// implementation of the same recipe, the WAV header field by field, the
// duration, empty and invalid inputs, clipping, click placement, and the
// tracks of the charts at the lowest tempo.

#include "Etterna/Models/Training/BenchmarkCatalog.h"
#include "Etterna/Models/Training/ClickTrackSynth.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void
Check(bool ok, const std::string& what)
{
	++g_checks;
	if (!ok) {
		++g_failures;
		std::printf("[FAIL] %s\n", what.c_str());
	}
}

template<typename A, typename B>
void
CheckEq(const A& got, const B& want, const std::string& what)
{
	++g_checks;
	if (!(got == want)) {
		++g_failures;
		std::printf("[FAIL] %s: got %lld, want %lld\n",
					what.c_str(),
					static_cast<long long>(got),
					static_cast<long long>(want));
	}
}

// Chart rows the way the drills are laid out: a silent lead-in bar, then each
// section as a repeated loop, with silent bars between sections.
struct Section
{
	const char* loop;
	int bars;
};

constexpr int kRowsPerBar = 16;

// "[12]" is a chord of columns 1 and 2, a digit is one column, "." is a rest.
std::vector<std::string>
ExpandLoop(const std::string& text)
{
	std::vector<std::string> rows;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (c == '[') {
			std::string cells = "0000";
			std::size_t end = i + 1;
			while (end < text.size() && text[end] != ']') {
				const int col = text[end] - '1';
				if (col >= 0 && col < 4)
					cells[col] = '1';
				++end;
			}
			rows.push_back(cells);
			i = end;
		} else if (c >= '1' && c <= '4') {
			std::string cells = "0000";
			cells[c - '1'] = '1';
			rows.push_back(cells);
		} else if (c == '.') {
			rows.push_back("0000");
		}
	}
	return rows;
}

std::vector<std::string>
BuildChart(const std::vector<Section>& sections, int restBars)
{
	std::vector<std::string> rows(kRowsPerBar, "0000");
	for (std::size_t s = 0; s < sections.size(); ++s) {
		const std::vector<std::string> loop = ExpandLoop(sections[s].loop);
		const int count = sections[s].bars * kRowsPerBar;
		for (int n = 0; n < count; ++n)
			rows.push_back(loop[static_cast<std::size_t>(n) % loop.size()]);
		if (s + 1 < sections.size())
			for (int r = 0; r < restBars * kRowsPerBar; ++r)
				rows.push_back("0000");
	}
	return rows;
}

std::uint64_t
Fnv1a64(const std::uint8_t* data, std::size_t size)
{
	std::uint64_t h = 14695981039346656037ULL;
	for (std::size_t i = 0; i < size; ++i) {
		h ^= data[i];
		h *= 1099511628211ULL;
	}
	return h;
}

std::uint64_t
SamplesHash(const std::vector<std::int16_t>& samples)
{
	std::uint64_t h = 14695981039346656037ULL;
	for (const std::int16_t s : samples) {
		const auto u = static_cast<std::uint16_t>(s);
		h ^= static_cast<std::uint64_t>(u & 0xff);
		h *= 1099511628211ULL;
		h ^= static_cast<std::uint64_t>(u >> 8);
		h *= 1099511628211ULL;
	}
	return h;
}

struct Probe
{
	std::size_t index;
	int value;
};

struct Golden
{
	const char* name;
	double bpm;
	ClickTrackSynth::Mode mode;
	std::size_t sampleCount;
	std::size_t nonZero;
	std::uint64_t samplesHash;
	std::size_t wavBytes;
	std::uint64_t wavHash;
	std::vector<Probe> probes;
};

const std::vector<Golden>&
Goldens()
{
	static const std::vector<Golden> goldens = {
		{ "trill 65",
		  65.0,
		  ClickTrackSynth::Mode::Metronome,
		  5414124,
		  399720,
		  0xa1ff37eb2486c620ULL,
		  10828292,
		  0x341c4fb1cb941bffULL,
		  { { 0, 28800 },		{ 132408, 3454 },	 { 264971, -1425 },
			{ 402181, 415 },	{ 539414, -3853 },	 { 671977, 2427 },
			{ 809187, -1086 },	{ 941595, -132 },	 { 1078983, -4120 },
			{ 1216193, 2094 },	{ 1348601, 81 },	 { 1485989, 6976 },
			{ 1618507, 274 },	{ 1755607, 714 },	 { 1892995, -11781 },
			{ 2025513, 292 },	{ 2162613, -4411 },	 { 2300001, 19845 },
			{ 2432519, -921 },	{ 2565082, -571 },	 { 2702182, -282 },
			{ 2839525, -1930 }, { 2972088, 972 },	 { 3109188, 952 },
			{ 3246530, 2374 },	{ 3379093, -1651 },	 { 3516194, -2530 },
			{ 3653536, 9898 },	{ 3786099, 2796 },	 { 3918507, 42 },
			{ 4055718, 26 },	{ 4193105, -4722 },	 { 4325513, -470 },
			{ 4462724, 334 },	{ 4600111, 7954 },	 { 4732519, -540 },
			{ 4869730, -1969 }, { 5007117, -13364 }, { 5139525, 1555 },
			{ 5276736, 7369 } } },
		{ "roll 300",
		  300.0,
		  ClickTrackSynth::Mode::Metronome,
		  1208340,
		  411740,
		  0x5159c21108f64008ULL,
		  2416724,
		  0x1f6e4023a70726a3ULL,
		  { { 0, 28800 },		{ 29780, -5884 },	{ 59692, 1915 },
			{ 89472, 404 },		{ 120201, 5004 },	{ 150267, 156 },
			{ 180886, 5887 },	{ 210776, 155 },	{ 240688, -379 },
			{ 271306, 3572 },	{ 301087, 232 },	{ 331263, -487 },
			{ 361882, -2214 },	{ 392500, -13784 }, { 422391, 469 },
			{ 452302, -725 },	{ 482921, 4241 },	{ 512701, -3127 },
			{ 542878, -815 },	{ 573496, -5076 },	{ 603277, -282 },
			{ 634005, -2530 },	{ 663917, -1136 },	{ 693697, 181 },
			{ 723874, -622 },	{ 754492, -34 },	{ 785111, -3560 },
			{ 814891, 334 },	{ 845620, 6690 },	{ 875531, -2125 },
			{ 905312, 81 },		{ 935488, -921 },	{ 966107, 1567 },
			{ 996725, 9759 },	{ 1026506, 1136 },	{ 1056527, 422 },
			{ 1087146, -2617 }, { 1116926, -1324 }, { 1147103, -981 },
			{ 1177721, 3339 } } },
		{ "bracket 150",
		  150.0,
		  ClickTrackSynth::Mode::Pattern,
		  1217160,
		  268228,
		  0xd7fab5225d4b06f7ULL,
		  2434364,
		  0x6094155ca33cd190ULL,
		  { { 0, 8960 },	   { 55174, 12741 },   { 81971, 432 },
			{ 110444, -4998 }, { 138937, 695 },	   { 165734, -811 },
			{ 194207, -3582 }, { 221003, 288 },	   { 249476, 924 },
			{ 277970, 3445 },  { 304767, 529 },	   { 333239, -1246 },
			{ 361712, -4722 }, { 388530, 296 },	   { 417002, -3108 },
			{ 445475, 5039 },  { 472272, 890 },	   { 500744, -1855 },
			{ 529238, 20394 }, { 556035, 973 },	   { 584508, -4273 },
			{ 639682, 1729 },  { 668616, 492 },	   { 699117, 4576 },
			{ 727941, 344 },   { 756766, 719 },	   { 787355, -5460 },
			{ 816091, 303 },   { 844937, -31 },	   { 875526, -208 },
			{ 904351, 1201 },  { 933175, -140 },   { 963676, -7694 },
			{ 992589, 1566 },  { 1021434, -384 },  { 1051935, 6900 },
			{ 1080760, -81 },  { 1111348, -2502 }, { 1140085, 10152 },
			{ 1168910, -1612 } } },
	};
	return goldens;
}

std::vector<std::string>
GoldenRows(std::size_t which)
{
	switch (which) {
		case 0:
			return BuildChart({ { "21", 32 }, { "12", 32 } }, 1);
		case 1:
			return BuildChart({ { "1234", 16 },
								{ "1243", 16 },
								{ "4321", 16 },
								{ "2134", 16 } },
							  1);
		default:
			return BuildChart({ { "[12]2[12]1", 16 }, { "[12]12[12]21", 16 } },
							  1);
	}
}

void
TestGoldens()
{
	for (std::size_t g = 0; g < Goldens().size(); ++g) {
		const Golden& gold = Goldens()[g];
		const std::string name = gold.name;
		ClickTrackSynth::Input input;
		input.bpm = gold.bpm;
		input.rows = GoldenRows(g);
		input.mode = gold.mode;

		CheckEq(ClickTrackSynth::sampleCount(input),
				gold.sampleCount,
				name + ": predicted sample count");
		const std::vector<std::int16_t> samples =
		  ClickTrackSynth::synthesize(input);
		CheckEq(samples.size(), gold.sampleCount, name + ": sample count");

		std::size_t nonZero = 0;
		for (const std::int16_t s : samples)
			if (s != 0)
				++nonZero;
		CheckEq(nonZero, gold.nonZero, name + ": non-zero samples");
		CheckEq(SamplesHash(samples), gold.samplesHash, name + ": checksum");

		int probesOff = 0;
		for (const Probe& p : gold.probes) {
			if (p.index >= samples.size() || samples[p.index] != p.value)
				++probesOff;
		}
		CheckEq(probesOff, 0, name + ": probes differing from the golden");

		const std::vector<std::uint8_t> wav =
		  ClickTrackSynth::encodeWav(samples);
		CheckEq(wav.size(), gold.wavBytes, name + ": wav size");
		CheckEq(Fnv1a64(wav.data(), wav.size()),
				gold.wavHash,
				name + ": wav checksum");
		std::printf("[INFO] %s: %zu samples, %zu wav bytes\n",
					gold.name,
					samples.size(),
					wav.size());
	}
}

std::uint32_t
ReadU32(const std::vector<std::uint8_t>& b, std::size_t at)
{
	return static_cast<std::uint32_t>(b[at]) |
		   (static_cast<std::uint32_t>(b[at + 1]) << 8) |
		   (static_cast<std::uint32_t>(b[at + 2]) << 16) |
		   (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

std::uint32_t
ReadU16(const std::vector<std::uint8_t>& b, std::size_t at)
{
	return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

std::string
Tag(const std::vector<std::uint8_t>& b, std::size_t at)
{
	return std::string(b.begin() + static_cast<std::ptrdiff_t>(at),
					   b.begin() + static_cast<std::ptrdiff_t>(at) + 4);
}

void
TestWavHeader()
{
	const std::vector<std::int16_t> samples = { 0, 1, -2, 32767, -32768, 258 };
	const std::vector<std::uint8_t> wav = ClickTrackSynth::encodeWav(samples);
	CheckEq(wav.size(), std::size_t(44 + 12), "wav: total size");
	if (wav.size() != 56)
		return;
	Check(Tag(wav, 0) == "RIFF", "wav: RIFF tag");
	CheckEq(ReadU32(wav, 4), 36u + 12u, "wav: RIFF size");
	Check(Tag(wav, 8) == "WAVE", "wav: WAVE tag");
	Check(Tag(wav, 12) == "fmt ", "wav: fmt tag");
	CheckEq(ReadU32(wav, 16), 16u, "wav: fmt chunk size");
	CheckEq(ReadU16(wav, 20), 1u, "wav: format is PCM");
	CheckEq(ReadU16(wav, 22), 1u, "wav: channels");
	CheckEq(ReadU32(wav, 24), 22050u, "wav: sample rate");
	CheckEq(ReadU32(wav, 28), 44100u, "wav: byte rate");
	CheckEq(ReadU16(wav, 32), 2u, "wav: block align");
	CheckEq(ReadU16(wav, 34), 16u, "wav: bits per sample");
	Check(Tag(wav, 36) == "data", "wav: data tag");
	CheckEq(ReadU32(wav, 40), 12u, "wav: data size");

	// Little-endian: low byte first, two's complement for negatives.
	const std::uint8_t expected[12] = { 0x00, 0x00, 0x01, 0x00, 0xfe, 0xff,
										0xff, 0x7f, 0x00, 0x80, 0x02, 0x01 };
	bool same = true;
	for (std::size_t i = 0; i < 12; ++i)
		if (wav[44 + i] != expected[i])
			same = false;
	Check(same, "wav: sample bytes are little-endian");

	const std::vector<std::uint8_t> none = ClickTrackSynth::encodeWav({});
	CheckEq(none.size(), std::size_t(44), "wav: header only for no samples");
	if (none.size() == 44) {
		CheckEq(ReadU32(none, 4), 36u, "wav: RIFF size for no samples");
		CheckEq(ReadU32(none, 40), 0u, "wav: data size for no samples");
	}
}

void
TestDuration()
{
	ClickTrackSynth::Input input;
	input.bpm = 120.0;
	input.rows.assign(2 * kRowsPerBar, "0000");
	// 2 bars of 4 beats and a 2-beat tail, at 0.5 s per beat.
	Check(std::fabs(ClickTrackSynth::durationSeconds(input) - 5.0) < 1e-12,
		  "duration: two bars and the tail at 120 BPM");
	CheckEq(ClickTrackSynth::sampleCount(input),
			std::size_t(110250),
			"duration: sample count at 120 BPM");

	// A partly filled last bar still takes a whole bar.
	input.rows.push_back("1000");
	Check(std::fabs(ClickTrackSynth::durationSeconds(input) - 7.0) < 1e-12,
		  "duration: a partial bar counts as a whole bar");

	input.rows.assign(kRowsPerBar, "0000");
	input.tailBeats = 0;
	Check(std::fabs(ClickTrackSynth::durationSeconds(input) - 2.0) < 1e-12,
		  "duration: no tail");

	// The duration of a golden chart agrees with the sample count of the track.
	ClickTrackSynth::Input trill;
	trill.bpm = 65.0;
	trill.rows = GoldenRows(0);
	const double seconds = ClickTrackSynth::durationSeconds(trill);
	Check(std::fabs(seconds - 66 * 4 * 60.0 / 65.0 - 2 * 60.0 / 65.0) < 1e-9,
		  "duration: 66 bars at 65 BPM");
	CheckEq(static_cast<std::size_t>(std::ceil(seconds * 22050)),
			Goldens()[0].sampleCount,
			"duration: matches the golden sample count");
}

void
TestInvalidAndEmpty()
{
	ClickTrackSynth::Input input;
	input.rows.assign(kRowsPerBar, "1000");

	const double badTempos[] = { 0.0, -120.0, std::nan(""), HUGE_VAL, 1e-9 };
	for (const double bpm : badTempos) {
		input.bpm = bpm;
		Check(!ClickTrackSynth::isValid(input), "invalid: tempo");
		CheckEq(
		  ClickTrackSynth::durationSeconds(input), 0, "invalid: duration");
		CheckEq(ClickTrackSynth::sampleCount(input),
				std::size_t(0),
				"invalid: sample count");
		Check(ClickTrackSynth::synthesize(input).empty(), "invalid: samples");
	}

	input.bpm = 120.0;
	Check(ClickTrackSynth::isValid(input), "valid: a plain input");
	input.rowsPerBeat = 0;
	Check(!ClickTrackSynth::isValid(input), "invalid: zero rows per beat");
	input.rowsPerBeat = 4;
	input.rowsPerBar = 10;
	Check(!ClickTrackSynth::isValid(input), "invalid: bar not a beat multiple");
	input.rowsPerBar = 16;
	input.tailBeats = -1;
	Check(!ClickTrackSynth::isValid(input), "invalid: negative tail");

	// A huge tempo keeps the track a few samples long while the metronome
	// would still visit every row of the grid.
	ClickTrackSynth::Input fine;
	fine.bpm = 1e15;
	fine.rowsPerBeat = fine.rowsPerBar = fine.tailBeats = 1 << 30;
	Check(!ClickTrackSynth::isValid(fine), "invalid: billions of grid rows");
	ClickTrackSynth::Input longTail;
	longTail.bpm = 1e15;
	longTail.tailBeats = INT_MAX;
	Check(!ClickTrackSynth::isValid(longTail),
		  "invalid: billions of tail rows");
	ClickTrackSynth::Input widest;
	widest.bpm = 1e15;
	widest.rowsPerBeat = widest.rowsPerBar = INT_MAX;
	widest.tailBeats = INT_MAX;
	widest.rows.assign(3, "1000");
	Check(!ClickTrackSynth::isValid(widest), "invalid: widest grid");
	ClickTrackSynth::Input sum;
	sum.bpm = 1e15;
	sum.rowsPerBeat = sum.rowsPerBar = 1 << 27;
	sum.tailBeats = 2;
	sum.rows.assign(1, "1000");
	Check(!ClickTrackSynth::isValid(sum), "invalid: bars and tail together");

	// An empty chart is only the tail.
	ClickTrackSynth::Input empty;
	empty.bpm = 120.0;
	Check(std::fabs(ClickTrackSynth::durationSeconds(empty) - 1.0) < 1e-12,
		  "empty chart: the tail alone");
	const std::vector<std::int16_t> silent = ClickTrackSynth::synthesize(empty);
	CheckEq(silent.size(), std::size_t(22050), "empty chart: sample count");
	Check(std::all_of(silent.begin(),
					  silent.end(),
					  [](std::int16_t s) { return s == 0; }),
		  "empty chart: pattern mode is silent");

	// The metronome keeps ticking through the tail: row 0 is a bar click and
	// row 4 (0.5 s) a beat click.
	empty.mode = ClickTrackSynth::Mode::Metronome;
	const std::vector<std::int16_t> ticks = ClickTrackSynth::synthesize(empty);
	CheckEq(ticks.size(), std::size_t(22050), "empty chart: metronome count");
	if (ticks.size() == 22050) {
		CheckEq(ticks[0], 28800, "empty chart: bar click on row 0");
		CheckEq(ticks[11025], 22400, "empty chart: beat click on row 4");
	}
}

// The largest magnitude of the click that starts at start, over its first
// 100 samples, and the index where it is reached first.
std::size_t
PeakIndex(const std::vector<std::int16_t>& samples, std::size_t start)
{
	std::size_t best = start;
	int bestAbs = 0;
	for (std::size_t i = start; i < start + 100 && i < samples.size(); ++i) {
		const int a = std::abs(static_cast<int>(samples[i]));
		if (a > bestAbs) {
			bestAbs = a;
			best = i;
		}
	}
	return best;
}

void
TestPlacement()
{
	// 120 BPM: a row lasts 0.125 s, which is 2756.25 samples.
	ClickTrackSynth::Input input;
	input.bpm = 120.0;
	input.rows.assign(kRowsPerBar, "0000");
	input.rows[1] = "1100"; // a chord
	input.rows[2] = "1000"; // repeats column 1 of the chord
	input.rows[3] = "0010"; // a new column
	input.rows[5] = "0100"; // a new column
	input.rows[6] = "0100"; // a jack
	input.rows[8] = "0001"; // a note on a beat row (the pulse lands there too)

	const std::vector<std::int16_t> s = ClickTrackSynth::synthesize(input);

	const std::size_t row1 = 2756;	// round(2756.25)
	const std::size_t row2 = 5513;	// round(5512.5), half away from zero
	const std::size_t row3 = 8269;	// round(8268.75)
	const std::size_t row5 = 13781; // round(13781.25)
	const std::size_t row6 = 16538; // round(16537.5)
	const std::size_t row8 = 22050;

	CheckEq(s.size(), std::size_t(66150), "placement: sample count");
	if (s.size() != 66150)
		return;
	CheckEq(s[0], 8960, "placement: bar pulse on row 0");
	CheckEq(s[row1 - 1], 0, "placement: silence before a click");
	CheckEq(s[row1], 21760, "placement: chord gets the bright click");
	CheckEq(s[row2], 21760, "placement: repeated column gets the bright click");
	CheckEq(s[row3], 18560, "placement: new column gets the plain click");
	CheckEq(s[row5], 18560, "placement: first click of a row on its sample");
	CheckEq(s[row6], 21760, "placement: jack gets the bright click");
	CheckEq(s[row8],
			18560 + 5760,
			"placement: note and beat pulse add on the same sample");

	for (const std::size_t row : { row1, row2, row3, row5, row6, row8 })
		CheckEq(PeakIndex(s, row), row, "placement: click peaks on its row");

	// A '2' counts as a note and a short row string leaves the rest empty.
	ClickTrackSynth::Input holds;
	holds.bpm = 120.0;
	holds.rows.assign(kRowsPerBar, "0000");
	holds.rows[5] = "02";
	holds.rows[6] = "0200";
	holds.rows[7] = "0x00";
	const std::vector<std::int16_t> h = ClickTrackSynth::synthesize(holds);
	CheckEq(h.size(), std::size_t(66150), "placement: hold sample count");
	if (h.size() != 66150)
		return;
	CheckEq(h[row5], 18560, "placement: a hold head is a note");
	CheckEq(h[row6], 21760, "placement: a hold head repeating a column");
	CheckEq(h[19294], 0, "placement: an unknown character is empty");
}

// Keys 5 to 7 of a seven-key row are heard like keys 1 to 4.
void
TestSevenColumnRows()
{
	ClickTrackSynth::Input input;
	input.bpm = 120.0;
	input.mode = ClickTrackSynth::Mode::Pattern;
	input.rows.assign(16, std::string(7, '0'));
	const std::vector<std::int16_t> silent = ClickTrackSynth::synthesize(input);

	input.rows[2] = "0000010";
	Check(ClickTrackSynth::synthesize(input) != silent,
		  "seven columns: a tap on key 6 clicks");
	input.rows[2] = "0000001";
	Check(ClickTrackSynth::synthesize(input) != silent,
		  "seven columns: a tap on key 7 clicks");
	input.rows[2] = "0000101";
	const std::vector<std::int16_t> rightChord =
	  ClickTrackSynth::synthesize(input);
	input.rows[2] = "1010000";
	Check(rightChord == ClickTrackSynth::synthesize(input),
		  "seven columns: keys 5 and 7 click like keys 1 and 3");
}

void
TestClipping()
{
	// Every row is a bar click, 5 ms (110 samples) apart: each click is still
	// ringing at half its level when the next one starts on its crest, so the
	// sum of the stack passes the 16-bit range.
	ClickTrackSynth::Input dense;
	dense.bpm = 12000.0;
	dense.rowsPerBeat = 1;
	dense.rowsPerBar = 1;
	dense.mode = ClickTrackSynth::Mode::Metronome;
	dense.rows.assign(64, "0000");
	const std::vector<std::int16_t> s = ClickTrackSynth::synthesize(dense);
	int lowest = 0;
	int highest = 0;
	for (const std::int16_t v : s) {
		lowest = std::min(lowest, static_cast<int>(v));
		highest = std::max(highest, static_cast<int>(v));
	}
	CheckEq(highest, 32767, "clipping: positive peak is clipped");
	Check(lowest >= -32767, "clipping: the range is symmetric");
	std::printf("[INFO] clipping: lowest %d, highest %d\n", lowest, highest);
}

void
TestDeterminism()
{
	ClickTrackSynth::Input input;
	input.bpm = 175.0;
	input.rows = BuildChart({ { "[12]2[12]1", 4 }, { "212.", 4 } }, 1);
	const std::vector<std::int16_t> a = ClickTrackSynth::synthesize(input);
	const std::vector<std::int16_t> b = ClickTrackSynth::synthesize(input);
	Check(a == b, "determinism: two runs give the same samples");
	CheckEq(a.size(),
			ClickTrackSynth::sampleCount(input),
			"determinism: sample count matches the prediction");

	// A reused buffer gives the same samples, keeps its capacity, and is
	// cleared by an invalid input.
	std::vector<std::int16_t> reused;
	ClickTrackSynth::synthesize(input, reused);
	Check(reused == a, "buffer: same samples as the returning overload");
	input.bpm = 90.0;
	ClickTrackSynth::synthesize(input, reused);
	Check(reused == ClickTrackSynth::synthesize(input),
		  "buffer: a second chart replaces the first");
	// The slower chart is longer; refilling the shorter one keeps its buffer.
	const std::size_t capacity = reused.capacity();
	input.bpm = 175.0;
	ClickTrackSynth::synthesize(input, reused);
	Check(reused == a, "buffer: back to the first chart");
	Check(reused.capacity() == capacity, "buffer: capacity is kept");
	input.bpm = 0.0;
	ClickTrackSynth::synthesize(input, reused);
	Check(reused.empty(), "buffer: invalid input clears the buffer");
}

void
TestMetronomeGrid()
{
	// Rows 2 per beat at 120 BPM: a row is 0.25 s, 5512.5 samples. Row 1 is
	// half way through the beat, an eighth.
	ClickTrackSynth::Input two;
	two.bpm = 120.0;
	two.rowsPerBeat = 2;
	two.rowsPerBar = 8;
	two.tailBeats = 0;
	two.mode = ClickTrackSynth::Mode::Metronome;
	two.rows.assign(8, "0000");
	const std::vector<std::int16_t> a = ClickTrackSynth::synthesize(two);
	CheckEq(a.size(), std::size_t(44100), "grid 2: sample count");
	if (a.size() != 44100)
		return;
	CheckEq(a[0], 28800, "grid 2: bar click");
	CheckEq(a[5513], 12800, "grid 2: half-beat row is an eighth");
	CheckEq(a[11025], 22400, "grid 2: beat click");

	// Rows 3 per beat: no row is half way through a beat, so the two rows
	// between beats are sixteenths. A row is 3675 samples.
	ClickTrackSynth::Input three;
	three.bpm = 120.0;
	three.rowsPerBeat = 3;
	three.rowsPerBar = 6;
	three.tailBeats = 0;
	three.mode = ClickTrackSynth::Mode::Metronome;
	three.rows.assign(6, "0000");
	const std::vector<std::int16_t> b = ClickTrackSynth::synthesize(three);
	CheckEq(b.size(), std::size_t(22050), "grid 3: sample count");
	if (b.size() != 22050)
		return;
	CheckEq(b[3675], 7680, "grid 3: first row after a beat is a sixteenth");
	CheckEq(b[7350], 7680, "grid 3: second row after a beat is a sixteenth");
	CheckEq(b[11025], 22400, "grid 3: beat click");

	// Rows 8 per beat: only row 4 of each beat is an eighth. A row is
	// 1378.125 samples.
	ClickTrackSynth::Input eight;
	eight.bpm = 120.0;
	eight.rowsPerBeat = 8;
	eight.rowsPerBar = 16;
	eight.tailBeats = 0;
	eight.mode = ClickTrackSynth::Mode::Metronome;
	eight.rows.assign(16, "0000");
	const std::vector<std::int16_t> c = ClickTrackSynth::synthesize(eight);
	CheckEq(c.size(), std::size_t(22050), "grid 8: sample count");
	if (c.size() != 22050)
		return;
	CheckEq(c[1378], 7680, "grid 8: row 1 is a sixteenth");
	CheckEq(c[5513], 12800, "grid 8: row 4 is an eighth");
	CheckEq(c[6891], 7680, "grid 8: row 5 is a sixteenth");
	CheckEq(c[2756], 7680, "grid 8: row 2 is a sixteenth");

	// The tail rows tick too: with no chart rows, a one-beat tail still has
	// four grid rows.
	ClickTrackSynth::Input tail;
	tail.bpm = 120.0;
	tail.tailBeats = 1;
	tail.mode = ClickTrackSynth::Mode::Metronome;
	const std::vector<std::int16_t> d = ClickTrackSynth::synthesize(tail);
	CheckEq(d.size(), std::size_t(11025), "grid tail: sample count");
	if (d.size() != 11025)
		return;
	CheckEq(d[0], 28800, "grid tail: bar click");
	CheckEq(d[5513], 12800, "grid tail: the middle row is an eighth");
	CheckEq(d[8269], 7680, "grid tail: the last row ticks");
}

// The first four-key and seven-key families at 40 BPM, the lowest tempo a
// chart exists at, make valid tracks that last 60 / 40 times as long as the
// same rows at 60 BPM.
void
TestLowestTempoTracks()
{
	for (const char* keyMode : { "4k", "7k" }) {
		const Benchmark::FamilyDef* family = nullptr;
		for (const auto& candidate : Benchmark::families()) {
			if (candidate.keyMode == keyMode) {
				family = &candidate;
				break;
			}
		}
		Check(family != nullptr, std::string("a family in ") + keyMode);
		if (family == nullptr) {
			continue;
		}
		const std::string at = std::string(" at 40 BPM in ") + keyMode;
		const Benchmark::Layout layout = Benchmark::buildLayout(*family);
		ClickTrackSynth::Input slow;
		slow.bpm = 40.0;
		slow.rows = layout.rows;
		ClickTrackSynth::Input base = slow;
		base.bpm = 60.0;

		Check(ClickTrackSynth::isValid(slow), "valid track" + at);
		const int bars =
		  static_cast<int>(layout.rows.size()) / Benchmark::rowsPerBar;
		Check(bars > 0 && layout.rows.size() % Benchmark::rowsPerBar == 0,
			  "whole bars" + at);
		const double beats = bars * 4.0 + slow.tailBeats;
		Check(std::fabs(ClickTrackSynth::durationSeconds(slow) -
						beats * 60.0 / 40.0) < 1e-9,
			  "duration" + at);
		Check(std::fabs(ClickTrackSynth::durationSeconds(slow) * 40.0 -
						ClickTrackSynth::durationSeconds(base) * 60.0) < 1e-9,
			  "duration is inverse to the tempo" + at);

		const std::vector<std::int16_t> samples =
		  ClickTrackSynth::synthesize(slow);
		CheckEq(samples.size(),
				ClickTrackSynth::sampleCount(slow),
				"sample count" + at);
		Check(std::any_of(samples.begin(),
						  samples.end(),
						  [](std::int16_t v) { return v != 0; }),
			  "the track is not silent" + at);
		const std::vector<std::uint8_t> wav =
		  ClickTrackSynth::encodeWav(samples);
		CheckEq(wav.size(),
				ClickTrackSynth::kWavHeaderBytes + samples.size() * 2,
				"wav size" + at);
	}
}

} // namespace

int
main()
{
	TestGoldens();
	TestWavHeader();
	TestDuration();
	TestInvalidAndEmpty();
	TestPlacement();
	TestSevenColumnRows();
	TestClipping();
	TestDeterminism();
	TestMetronomeGrid();
	TestLowestTempoTracks();

	std::printf(
	  "click track synth: %d checks, %d failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
