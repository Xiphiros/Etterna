#include "ClickTrackSynth.h"

#include <bit>
#include <cmath>
#include <limits>

namespace ClickTrackSynth {

namespace {

constexpr double kPi = 3.14159265358979323846;
/* A row's notes are read into a one-byte mask, so the first eight columns are
 * heard; every key mode of the benchmark catalog fits. */
constexpr int kColumns = 8;
constexpr std::int32_t kClipLimit = 32767;
constexpr double kClickPeak = 32000.0;

struct ClickSpec
{
	double pitchHz;
	double loud;
	double lengthSec;
};

constexpr ClickSpec kClickBar{ 2000.0, 0.90, 0.030 };
constexpr ClickSpec kClickBeat{ 1400.0, 0.70, 0.025 };
constexpr ClickSpec kClick8th{ 1000.0, 0.40, 0.018 };
constexpr ClickSpec kClick16th{ 800.0, 0.24, 0.012 };
constexpr ClickSpec kClickPulseBar{ 660.0, 0.28, 0.025 };
constexpr ClickSpec kClickPulseBeat{ 440.0, 0.18, 0.020 };
constexpr ClickSpec kClickNote{ 1320.0, 0.58, 0.020 };
constexpr ClickSpec kClickAccent{ 1760.0, 0.68, 0.024 };

using ClickTable = std::vector<std::int16_t>;

// Cosine burst under an exponential decay with a time constant of a quarter
// of the click length. Index 0 is the cosine's crest, so the loudest sample of
// a click lands on the sample the click is placed at.
auto
buildClickTable(const ClickSpec& spec) -> ClickTable
{
	const auto count = static_cast<std::size_t>(spec.lengthSec * kSampleRate);
	const double decay = spec.lengthSec / 4.0;
	ClickTable table(count);
	for (std::size_t i = 0; i < count; ++i) {
		const double t = static_cast<double>(i) / kSampleRate;
		const double v = spec.loud * std::exp(-t / decay) *
						 std::cos(2 * kPi * spec.pitchHz * t) * kClickPeak;
		table[i] = static_cast<std::int16_t>(v);
	}
	return table;
}

// Adds the click into the track at start, clipping symmetrically so that two
// stacked clicks never wrap around. A click that runs past the end is cut.
auto
mixClick(std::vector<std::int16_t>& samples,
		 std::size_t start,
		 const ClickTable& table) -> void
{
	if (start >= samples.size())
		return;
	std::size_t end = start + table.size();
	if (end > samples.size())
		end = samples.size();
	for (std::size_t i = 0; i < end - start; ++i) {
		std::int32_t sum = static_cast<std::int32_t>(samples[start + i]) +
						   static_cast<std::int32_t>(table[i]);
		if (sum > kClipLimit)
			sum = kClipLimit;
		else if (sum < -kClipLimit)
			sum = -kClipLimit;
		samples[start + i] = static_cast<std::int16_t>(sum);
	}
}

struct Plan
{
	bool valid = false;
	double rowSec = 0.0;
	double seconds = 0.0;
	std::size_t totalSamples = 0;
	std::size_t gridRows = 0;
};

auto
makePlan(const Input& input) -> Plan
{
	Plan plan;
	if (!std::isfinite(input.bpm) || input.bpm <= 0.0)
		return plan;
	if (input.rowsPerBeat <= 0 || input.rowsPerBar <= 0 ||
		input.rowsPerBar % input.rowsPerBeat != 0 || input.tailBeats < 0)
		return plan;

	const auto rowsPerBar = static_cast<std::size_t>(input.rowsPerBar);
	const auto rowsPerBeat = static_cast<std::size_t>(input.rowsPerBeat);
	const auto beatsPerBar = rowsPerBar / rowsPerBeat;
	const auto tailBeats = static_cast<std::size_t>(input.tailBeats);
	const std::size_t bars = (input.rows.size() + rowsPerBar - 1) / rowsPerBar;
	// Both loops visit grid rows, and the metronome visits the tail rows too.
	// A huge tempo keeps the sample count small while the row count grows
	// without limit. The two divisions come first so that the sum below stays
	// far from overflow.
	if (bars > kMaxSamples / rowsPerBar ||
		tailBeats > kMaxSamples / rowsPerBeat ||
		bars * rowsPerBar + tailBeats * rowsPerBeat > kMaxSamples)
		return plan;
	const double beats =
	  static_cast<double>(bars * beatsPerBar) + input.tailBeats;
	const double beatSec = 60.0 / input.bpm;
	const double seconds = beats * beatSec;
	const double exactSamples = std::ceil(seconds * kSampleRate);
	if (!(exactSamples <= static_cast<double>(kMaxSamples)))
		return plan;

	plan.valid = true;
	plan.rowSec = beatSec / input.rowsPerBeat;
	plan.seconds = seconds;
	plan.totalSamples = static_cast<std::size_t>(exactSamples);
	plan.gridRows = (bars * beatsPerBar + tailBeats) * rowsPerBeat;
	return plan;
}

// Each start comes from the row index, not a running sum, so the error stays
// under half a sample anywhere in a chart.
auto
rowStart(std::size_t row, double rowSec) -> std::size_t
{
	return static_cast<std::size_t>(
	  std::round(static_cast<double>(row) * rowSec * kSampleRate));
}

auto
columnMask(const std::string& line) -> std::uint8_t
{
	std::uint8_t mask = 0;
	for (int c = 0; c < kColumns && c < static_cast<int>(line.size()); ++c) {
		if (line[c] == '1' || line[c] == '2')
			mask = static_cast<std::uint8_t>(mask | (1u << c));
	}
	return mask;
}

auto
synthesizePattern(const Input& input,
				  const Plan& plan,
				  std::vector<std::int16_t>& samples) -> void
{
	const ClickTable pulseBar = buildClickTable(kClickPulseBar);
	const ClickTable pulseBeat = buildClickTable(kClickPulseBeat);
	const ClickTable note = buildClickTable(kClickNote);
	const ClickTable accent = buildClickTable(kClickAccent);

	std::uint8_t prevMask = 0;
	for (std::size_t row = 0; row < input.rows.size(); ++row) {
		const std::size_t start = rowStart(row, plan.rowSec);
		if (row % static_cast<std::size_t>(input.rowsPerBar) == 0)
			mixClick(samples, start, pulseBar);
		else if (row % static_cast<std::size_t>(input.rowsPerBeat) == 0)
			mixClick(samples, start, pulseBeat);

		const std::uint8_t mask = columnMask(input.rows[row]);
		if (mask != 0) {
			// A chord or a repeated column is a harder hit than a single
			// new column, so it is heard differently.
			if (std::popcount(mask) >= 2 || (mask & prevMask) != 0)
				mixClick(samples, start, accent);
			else
				mixClick(samples, start, note);
		}
		prevMask = mask;
	}
}

auto
synthesizeMetronome(const Input& input,
					const Plan& plan,
					std::vector<std::int16_t>& samples) -> void
{
	const ClickTable bar = buildClickTable(kClickBar);
	const ClickTable beat = buildClickTable(kClickBeat);
	const ClickTable eighth = buildClickTable(kClick8th);
	const ClickTable sixteenth = buildClickTable(kClick16th);

	// The grid runs through the tail as well, so the metronome keeps ticking
	// after the last row of the chart.
	const auto rowsPerBar = static_cast<std::size_t>(input.rowsPerBar);
	const auto rowsPerBeat = static_cast<std::size_t>(input.rowsPerBeat);
	for (std::size_t row = 0; row < plan.gridRows; ++row) {
		const std::size_t start = rowStart(row, plan.rowSec);
		const std::size_t inBeat = row % rowsPerBeat;
		if (row % rowsPerBar == 0)
			mixClick(samples, start, bar);
		else if (inBeat == 0)
			mixClick(samples, start, beat);
		// Half way through a beat; an odd rowsPerBeat has no such row.
		else if (2 * inBeat % rowsPerBeat == 0)
			mixClick(samples, start, eighth);
		else
			mixClick(samples, start, sixteenth);
	}
}

auto
putU16(std::vector<std::uint8_t>& out, std::uint16_t value) -> void
{
	out.push_back(static_cast<std::uint8_t>(value & 0xff));
	out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
}

auto
putU32(std::vector<std::uint8_t>& out, std::uint32_t value) -> void
{
	putU16(out, static_cast<std::uint16_t>(value & 0xffff));
	putU16(out, static_cast<std::uint16_t>((value >> 16) & 0xffff));
}

auto
putTag(std::vector<std::uint8_t>& out, const char (&tag)[5]) -> void
{
	for (int i = 0; i < 4; ++i)
		out.push_back(static_cast<std::uint8_t>(tag[i]));
}

} // namespace

auto
isValid(const Input& input) -> bool
{
	return makePlan(input).valid;
}

auto
durationSeconds(const Input& input) -> double
{
	const Plan plan = makePlan(input);
	return plan.valid ? plan.seconds : 0.0;
}

auto
sampleCount(const Input& input) -> std::size_t
{
	const Plan plan = makePlan(input);
	return plan.valid ? plan.totalSamples : 0;
}

auto
synthesize(const Input& input, std::vector<std::int16_t>& out) -> void
{
	const Plan plan = makePlan(input);
	if (!plan.valid) {
		out.clear();
		return;
	}

	out.assign(plan.totalSamples, 0);
	if (input.mode == Mode::Metronome)
		synthesizeMetronome(input, plan, out);
	else
		synthesizePattern(input, plan, out);
}

auto
synthesize(const Input& input) -> std::vector<std::int16_t>
{
	std::vector<std::int16_t> samples;
	synthesize(input, samples);
	return samples;
}

auto
encodeWav(const std::vector<std::int16_t>& samples) -> std::vector<std::uint8_t>
{
	constexpr std::size_t kBytesPerSample = 2;
	constexpr std::size_t kHeaderAfterSizeField = kWavHeaderBytes - 8;
	const std::size_t maxDataBytes =
	  std::numeric_limits<std::uint32_t>::max() - kHeaderAfterSizeField;
	if (samples.size() > maxDataBytes / kBytesPerSample)
		return {};

	const auto dataSize =
	  static_cast<std::uint32_t>(samples.size() * kBytesPerSample);
	std::vector<std::uint8_t> out;
	out.reserve(kWavHeaderBytes + samples.size() * kBytesPerSample);

	putTag(out, "RIFF");
	putU32(out, static_cast<std::uint32_t>(kHeaderAfterSizeField) + dataSize);
	putTag(out, "WAVE");
	putTag(out, "fmt ");
	putU32(out, 16);			  // size of the fmt chunk
	putU16(out, 1);				  // PCM
	putU16(out, 1);				  // mono
	putU32(out, kSampleRate);	  // sample rate
	putU32(out, kSampleRate * 2); // bytes per second
	putU16(out, 2);				  // bytes per frame
	putU16(out, 16);			  // bits per sample
	putTag(out, "data");
	putU32(out, dataSize);
	for (const std::int16_t s : samples)
		putU16(out, static_cast<std::uint16_t>(s));
	return out;
}

} // namespace ClickTrackSynth
