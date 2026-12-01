#include "ClickTrackSynth.h"

#include <bit>
#include <cmath>
#include <limits>

namespace ClickTrackSynth {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kColumns = 4;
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
ClickTable
BuildClickTable(const ClickSpec& spec)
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
void
MixClick(std::vector<std::int16_t>& samples,
		 std::size_t start,
		 const ClickTable& table)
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
	std::size_t bars = 0;
	double beatSec = 0.0;
	double rowSec = 0.0;
	double seconds = 0.0;
	std::size_t totalSamples = 0;
};

Plan
MakePlan(const Input& input)
{
	Plan plan;
	if (!std::isfinite(input.bpm) || input.bpm <= 0.0)
		return plan;
	if (input.rowsPerBeat <= 0 || input.rowsPerBar <= 0 ||
		input.rowsPerBar % input.rowsPerBeat != 0 || input.tailBeats < 0)
		return plan;

	const auto rowsPerBar = static_cast<std::size_t>(input.rowsPerBar);
	const auto beatsPerBar =
	  static_cast<std::size_t>(input.rowsPerBar / input.rowsPerBeat);
	const std::size_t bars = (input.rows.size() + rowsPerBar - 1) / rowsPerBar;
	const double beats =
	  static_cast<double>(bars * beatsPerBar) + input.tailBeats;
	const double beatSec = 60.0 / input.bpm;
	const double seconds = beats * beatSec;
	const double exactSamples = std::ceil(seconds * kSampleRate);
	if (!(exactSamples <= static_cast<double>(kMaxSamples)))
		return plan;

	plan.valid = true;
	plan.bars = bars;
	plan.beatSec = beatSec;
	plan.rowSec = beatSec / input.rowsPerBeat;
	plan.seconds = seconds;
	plan.totalSamples = static_cast<std::size_t>(exactSamples);
	return plan;
}

// Where a row's click starts. Rounding to the nearest sample keeps the error
// per row under half a sample instead of letting it build up over a chart.
std::size_t
RowStart(std::size_t row, double rowSec)
{
	return static_cast<std::size_t>(
	  std::round(static_cast<double>(row) * rowSec * kSampleRate));
}

std::uint8_t
ColumnMask(const std::string& line)
{
	std::uint8_t mask = 0;
	for (int c = 0; c < kColumns && c < static_cast<int>(line.size()); ++c) {
		if (line[c] == '1' || line[c] == '2')
			mask = static_cast<std::uint8_t>(mask | (1u << c));
	}
	return mask;
}

void
SynthesizePattern(const Input& input,
				  const Plan& plan,
				  std::vector<std::int16_t>& samples)
{
	const ClickTable pulseBar = BuildClickTable(kClickPulseBar);
	const ClickTable pulseBeat = BuildClickTable(kClickPulseBeat);
	const ClickTable note = BuildClickTable(kClickNote);
	const ClickTable accent = BuildClickTable(kClickAccent);

	std::uint8_t prevMask = 0;
	for (std::size_t row = 0; row < input.rows.size(); ++row) {
		const std::size_t start = RowStart(row, plan.rowSec);
		if (row % static_cast<std::size_t>(input.rowsPerBar) == 0)
			MixClick(samples, start, pulseBar);
		else if (row % static_cast<std::size_t>(input.rowsPerBeat) == 0)
			MixClick(samples, start, pulseBeat);

		const std::uint8_t mask = ColumnMask(input.rows[row]);
		if (mask != 0) {
			// A chord or a repeated column is a harder hit than a single
			// new column, so it is heard differently.
			if (std::popcount(mask) >= 2 || (mask & prevMask) != 0)
				MixClick(samples, start, accent);
			else
				MixClick(samples, start, note);
		}
		prevMask = mask;
	}
}

void
SynthesizeMetronome(const Input& input,
					const Plan& plan,
					std::vector<std::int16_t>& samples)
{
	const ClickTable bar = BuildClickTable(kClickBar);
	const ClickTable beat = BuildClickTable(kClickBeat);
	const ClickTable eighth = BuildClickTable(kClick8th);
	const ClickTable sixteenth = BuildClickTable(kClick16th);

	// The grid runs through the tail as well, so the metronome keeps ticking
	// after the last row of the chart.
	const auto totalRows = static_cast<std::size_t>(plan.seconds / plan.rowSec);
	for (std::size_t row = 0; row < totalRows; ++row) {
		const std::size_t start = RowStart(row, plan.rowSec);
		if (row % static_cast<std::size_t>(input.rowsPerBar) == 0)
			MixClick(samples, start, bar);
		else if (row % static_cast<std::size_t>(input.rowsPerBeat) == 0)
			MixClick(samples, start, beat);
		else if (row % 2 == 0)
			MixClick(samples, start, eighth);
		else
			MixClick(samples, start, sixteenth);
	}
}

void
PutU16(std::vector<std::uint8_t>& out, std::uint16_t value)
{
	out.push_back(static_cast<std::uint8_t>(value & 0xff));
	out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
}

void
PutU32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
	PutU16(out, static_cast<std::uint16_t>(value & 0xffff));
	PutU16(out, static_cast<std::uint16_t>((value >> 16) & 0xffff));
}

void
PutTag(std::vector<std::uint8_t>& out, const char (&tag)[5])
{
	for (int i = 0; i < 4; ++i)
		out.push_back(static_cast<std::uint8_t>(tag[i]));
}

} // namespace

bool
IsValid(const Input& input)
{
	return MakePlan(input).valid;
}

double
DurationSeconds(const Input& input)
{
	const Plan plan = MakePlan(input);
	return plan.valid ? plan.seconds : 0.0;
}

std::size_t
SampleCount(const Input& input)
{
	const Plan plan = MakePlan(input);
	return plan.valid ? plan.totalSamples : 0;
}

std::vector<std::int16_t>
Synthesize(const Input& input)
{
	const Plan plan = MakePlan(input);
	if (!plan.valid)
		return {};

	std::vector<std::int16_t> samples(plan.totalSamples, 0);
	if (input.mode == Mode::Metronome)
		SynthesizeMetronome(input, plan, samples);
	else
		SynthesizePattern(input, plan, samples);
	return samples;
}

std::vector<std::uint8_t>
EncodeWav(const std::vector<std::int16_t>& samples)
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

	PutTag(out, "RIFF");
	PutU32(out, static_cast<std::uint32_t>(kHeaderAfterSizeField) + dataSize);
	PutTag(out, "WAVE");
	PutTag(out, "fmt ");
	PutU32(out, 16);			  // size of the fmt chunk
	PutU16(out, 1);				  // PCM
	PutU16(out, 1);				  // mono
	PutU32(out, kSampleRate);	  // sample rate
	PutU32(out, kSampleRate * 2); // bytes per second
	PutU16(out, 2);				  // bytes per frame
	PutU16(out, 16);			  // bits per sample
	PutTag(out, "data");
	PutU32(out, dataSize);
	for (const std::int16_t s : samples)
		PutU16(out, static_cast<std::uint16_t>(s));
	return out;
}

} // namespace ClickTrackSynth
