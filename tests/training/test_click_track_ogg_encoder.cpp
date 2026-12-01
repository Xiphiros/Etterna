// clang-format off
// sources: src/Etterna/Models/Training/ClickTrackOggEncoder.cpp
// sources: src/Etterna/Models/Training/ClickTrackSynth.cpp
// includes: extern/newvorbis/include extern/newogg/include
// libs: build/extern/newvorbis/libvorbis.a build/extern/newogg/libogg.a
// clang-format on
//
// Checks of the Ogg Vorbis encoding of click tracks: each file is decoded again
// with the bundled library and compared with the input (stream layout, exact
// length, click placement, waveform error), plus size class, determinism,
// chunk-boundary lengths, error handling and concurrent use.

#include "Etterna/Models/Training/ClickTrackOggEncoder.h"
#include "Etterna/Models/Training/ClickTrackSynth.h"

// The bundled vorbisfile.h defines static ov_callbacks tables that this test
// does not use; -Werror would reject them.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif
#include <vorbis/vorbisfile.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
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

using Bytes = std::vector<std::uint8_t>;
using Samples = std::vector<std::int16_t>;

// Read position of an in-memory file for ov_open_callbacks.
struct MemoryFile
{
	const std::uint8_t* data;
	std::size_t size;
	std::size_t pos;
};

std::size_t
MemRead(void* dst, std::size_t size, std::size_t count, void* source)
{
	auto* file = static_cast<MemoryFile*>(source);
	const std::size_t want = size * count;
	const std::size_t have = file->size - file->pos;
	const std::size_t n = std::min(want, have);
	if (n > 0)
		std::memcpy(dst, file->data + file->pos, n);
	file->pos += n;
	return size == 0 ? 0 : n / size;
}

int
MemSeek(void* source, ogg_int64_t offset, int whence)
{
	auto* file = static_cast<MemoryFile*>(source);
	ogg_int64_t base = 0;
	if (whence == SEEK_CUR)
		base = static_cast<ogg_int64_t>(file->pos);
	else if (whence == SEEK_END)
		base = static_cast<ogg_int64_t>(file->size);
	const ogg_int64_t target = base + offset;
	if (target < 0 || target > static_cast<ogg_int64_t>(file->size))
		return -1;
	file->pos = static_cast<std::size_t>(target);
	return 0;
}

long
MemTell(void* source)
{
	return static_cast<long>(static_cast<MemoryFile*>(source)->pos);
}

struct Decoded
{
	bool ok = false;
	int channels = 0;
	long rate = 0;
	long long total = -1;
	int links = 0;
	Samples samples;
};

Decoded
Decode(const Bytes& bytes)
{
	Decoded result;
	MemoryFile file{ bytes.data(), bytes.size(), 0 };
	ov_callbacks callbacks{ MemRead, MemSeek, nullptr, MemTell };
	OggVorbis_File vf;
	if (ov_open_callbacks(&file, &vf, nullptr, 0, callbacks) != 0)
		return result;
	const vorbis_info* info = ov_info(&vf, -1);
	result.channels = info->channels;
	result.rate = info->rate;
	result.total = ov_pcm_total(&vf, -1);
	result.links = static_cast<int>(vf.links);

	std::vector<char> buffer(16384);
	bool readOk = true;
	for (;;) {
		int bitstream = 0;
		const long got = ov_read(&vf,
								 buffer.data(),
								 static_cast<int>(buffer.size()),
								 0,
								 2,
								 1,
								 &bitstream);
		if (got == 0)
			break;
		if (got < 0) {
			readOk = false;
			break;
		}
		const std::size_t count = static_cast<std::size_t>(got) / 2;
		for (std::size_t i = 0; i < count; ++i) {
			std::int16_t value = 0;
			std::memcpy(&value, buffer.data() + i * 2, 2);
			result.samples.push_back(value);
		}
	}
	ov_clear(&vf);
	result.ok = readOk;
	return result;
}

// A chart of the shapes the drills use: jacks, a trill and a chord, repeated.
// Each bar has 16 rows; silent bars are inserted between groups of four.
std::vector<std::string>
BuildRows(int bars)
{
	static const char* const kBars[] = {
		"1000"
		"0000"
		"1000"
		"0000"
		"1000"
		"0000"
		"1000"
		"0000",
		"0100"
		"0010"
		"0100"
		"0010"
		"0100"
		"0010"
		"0100"
		"0010",
		"1001"
		"0000"
		"0110"
		"0000"
		"1001"
		"0000"
		"0110"
		"0000",
		"0001"
		"0001"
		"0001"
		"0001"
		"0001"
		"0001"
		"0001"
		"0001",
	};
	std::vector<std::string> rows;
	for (int bar = 0; bar < bars; ++bar) {
		const bool silent = bar % 5 == 4;
		for (int row = 0; row < 16; ++row) {
			if (silent) {
				rows.emplace_back("0000");
			} else {
				const char* cells = kBars[bar % 4];
				rows.emplace_back(std::string(cells + (row * 4) % 32, 4));
			}
		}
	}
	return rows;
}

ClickTrackSynth::Input
MakeInput(int bars, double bpm, ClickTrackSynth::Mode mode)
{
	ClickTrackSynth::Input input;
	input.bpm = bpm;
	input.rows = BuildRows(bars);
	input.mode = mode;
	return input;
}

Bytes
Encode(const Samples& samples, float quality)
{
	return ClickTrackOggEncoder::EncodeOggVorbis(
	  samples, ClickTrackSynth::kSampleRate, quality);
}

std::size_t
PeakIndex(const Samples& s, std::size_t begin, std::size_t end)
{
	end = std::min(end, s.size());
	std::size_t best = begin;
	int bestValue = -1;
	for (std::size_t i = begin; i < end; ++i) {
		const int value = std::abs(static_cast<int>(s[i]));
		if (value > bestValue) {
			bestValue = value;
			best = i;
		}
	}
	return best;
}

struct Similarity
{
	double correlation = 0.0;
	double relativeRms = 0.0;
};

Similarity
Compare(const Samples& a, const Samples& b)
{
	double ab = 0.0;
	double aa = 0.0;
	double bb = 0.0;
	double err = 0.0;
	const std::size_t n = std::min(a.size(), b.size());
	for (std::size_t i = 0; i < n; ++i) {
		const double x = a[i];
		const double y = b[i];
		ab += x * y;
		aa += x * x;
		bb += y * y;
		err += (x - y) * (x - y);
	}
	Similarity result;
	if (aa > 0.0 && bb > 0.0) {
		result.correlation = ab / std::sqrt(aa * bb);
		result.relativeRms = std::sqrt(err / aa);
	}
	return result;
}

// Decodes and compares one track; prints what it measured. At the default
// quality the measured correlation is about 0.997 and the relative rms error
// about 0.075; the bounds leave roughly a factor of two of margin, and a
// dropped or misplaced block would break both by far more.
void
CheckRoundTrip(const std::string& label,
			   const Samples& samples,
			   const Bytes& bytes,
			   double minCorrelation,
			   double maxRelativeRms)
{
	const Decoded d = Decode(bytes);
	Check(d.ok, label + ": decodes without error");
	CheckEq(d.channels, 1, label + ": mono");
	CheckEq(d.rate, ClickTrackSynth::kSampleRate, label + ": sample rate");
	CheckEq(d.links, 1, label + ": one logical stream");
	CheckEq(d.total,
			static_cast<long long>(samples.size()),
			label + ": ov_pcm_total equals input length");
	CheckEq(d.samples.size(),
			samples.size(),
			label + ": decoded sample count equals input length");
	const Similarity sim = Compare(samples, d.samples);
	std::printf("[INFO] %s: %zu samples, %zu bytes, correlation %.5f, "
				"relative rms error %.4f\n",
				label.c_str(),
				samples.size(),
				bytes.size(),
				sim.correlation,
				sim.relativeRms);
	Check(sim.correlation >= minCorrelation,
		  label + ": correlation with the input");
	Check(sim.relativeRms <= maxRelativeRms,
		  label + ": relative rms error against the input");
}

// The first sample of a click is its loudest, so the decoded peak of an
// isolated click must stay near the original one. A few samples of drift is
// the cost of lossy coding of a sharp onset.
void
CheckPeakPlacement(const std::string& label,
				   const ClickTrackSynth::Input& input,
				   const Samples& original,
				   const Samples& decoded)
{
	const double samplesPerRow =
	  60.0 / input.bpm / input.rowsPerBeat * ClickTrackSynth::kSampleRate;
	int checked = 0;
	for (std::size_t row = 0; row < input.rows.size() && checked < 12; ++row) {
		if (input.rows[row] == "0000")
			continue;
		// Neighbouring rows are further apart than the window, so the window
		// holds the onset of this row's click and no other.
		const auto start = static_cast<std::size_t>(row * samplesPerRow);
		const std::size_t begin = start > 40 ? start - 40 : 0;
		const std::size_t end = start + 1000;
		const std::size_t want = PeakIndex(original, begin, end);
		const std::size_t got = PeakIndex(decoded, begin, end);
		const long long drift =
		  static_cast<long long>(got) - static_cast<long long>(want);
		++checked;
		Check(std::llabs(drift) <= 3,
			  label + ": click peak of row " + std::to_string(row) +
				" moved by " + std::to_string(drift) + " samples");
	}
	Check(checked > 0, label + ": peak check had clicks to look at");
}

void
TestShortTrack()
{
	const auto input = MakeInput(4, 120.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::Synthesize(input);
	Check(!samples.empty(), "short: synth produced samples");
	const Bytes bytes = Encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	Check(bytes.size() > 4, "short: encoder returned bytes");
	Check(bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0,
		  "short: file starts with OggS");
	CheckRoundTrip("short", samples, bytes, 0.99, 0.15);
	const Decoded d = Decode(bytes);
	CheckPeakPlacement("short", input, samples, d.samples);
	std::printf(
	  "[INFO] short: %.1f s, %zu bytes, %.1f kbit/s\n",
	  static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate,
	  bytes.size(),
	  static_cast<double>(bytes.size()) * 8.0 / 1000.0 /
		(static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate));
}

void
TestLongTrack()
{
	// 40 bars of 4 beats at 120 bpm is 80 s, plus the two-beat tail.
	const auto input = MakeInput(40, 120.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::Synthesize(input);
	const double seconds =
	  static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate;
	Check(seconds >= 80.0 && seconds < 82.0, "long: about 80 seconds");

	const auto t0 = std::chrono::steady_clock::now();
	const Bytes bytes = Encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	const auto t1 = std::chrono::steady_clock::now();
	const double encodeMs =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();

	Check(bytes.size() > 4, "long: encoder returned bytes");
	CheckRoundTrip("long", samples, bytes, 0.99, 0.15);
	const Decoded d = Decode(bytes);
	CheckPeakPlacement("long", input, samples, d.samples);

	const double bytesPerSecond = static_cast<double>(bytes.size()) / seconds;
	std::printf("[INFO] long: %.1f s, %zu bytes, %.0f bytes/s, %.1f kbit/s, "
				"encode %.0f ms\n",
				seconds,
				bytes.size(),
				bytesPerSecond,
				bytesPerSecond * 8.0 / 1000.0,
				encodeMs);
	// Same size class as a 50 kbit/s nominal Vorbis track: under 6.25 kB/s,
	// and far below the 44.1 kB/s of the WAV form.
	Check(bytes.size() < static_cast<std::size_t>(6250.0 * seconds),
		  "long: under 50 kbit/s on average");
	Check(bytes.size() > 4096, "long: more than a few headers");
	Check(bytes.size() * 4 < samples.size() * 2,
		  "long: at least four times smaller than the 16-bit samples");

	// The metronome mode puts a click on every row: a denser signal that
	// must still decode to the exact length.
	const auto dense = MakeInput(6, 140.0, ClickTrackSynth::Mode::Metronome);
	const Samples denseSamples = ClickTrackSynth::Synthesize(dense);
	CheckRoundTrip("metronome",
				   denseSamples,
				   Encode(denseSamples, ClickTrackOggEncoder::kDefaultQuality),
				   0.99,
				   0.15);
}

void
TestDeterminism()
{
	const auto a = MakeInput(8, 150.0, ClickTrackSynth::Mode::Pattern);
	const auto b = MakeInput(8, 151.0, ClickTrackSynth::Mode::Pattern);
	const Samples sa = ClickTrackSynth::Synthesize(a);
	const Samples sb = ClickTrackSynth::Synthesize(b);
	const Bytes first = Encode(sa, ClickTrackOggEncoder::kDefaultQuality);
	const Bytes second = Encode(sa, ClickTrackOggEncoder::kDefaultQuality);
	const Bytes other = Encode(sb, ClickTrackOggEncoder::kDefaultQuality);
	Check(!first.empty(), "determinism: first encode produced bytes");
	Check(first == second, "determinism: same input gives identical bytes");
	Check(first != other, "determinism: different inputs give different bytes");
	Check(Encode(sa, 0.4F) != first,
		  "determinism: a different quality gives different bytes");

	// The serial number sits at bytes 14..17 of the first page.
	if (first.size() >= 18) {
		std::uint32_t serial = 0;
		for (int i = 3; i >= 0; --i)
			serial = (serial << 8) | first[14 + i];
		CheckEq(serial,
				static_cast<std::uint32_t>(ClickTrackOggEncoder::kStreamSerial),
				"determinism: fixed stream serial number");
	}
}

void
TestLengthsAroundChunks()
{
	// The encoder feeds 4096 frames at a time; lengths on both sides of the
	// chunk edge, and tiny ones, must all keep their exact length.
	const std::size_t lengths[] = { 1,	  2,	100,  4095, 4096,
									4097, 8191, 8192, 8193, 12289 };
	for (const std::size_t length : lengths) {
		Samples samples(length);
		for (std::size_t i = 0; i < length; ++i)
			samples[i] = static_cast<std::int16_t>(
			  12000.0 * std::sin(static_cast<double>(i) * 0.05));
		const Bytes bytes =
		  Encode(samples, ClickTrackOggEncoder::kDefaultQuality);
		const Decoded d = Decode(bytes);
		const std::string label = "length " + std::to_string(length);
		Check(d.ok && !bytes.empty(), label + ": decodes");
		CheckEq(d.samples.size(), length, label + ": exact decoded length");
		CheckEq(
		  d.total, static_cast<long long>(length), label + ": ov_pcm_total");
	}
}

void
TestEmptyInput()
{
	const Bytes bytes = Encode({}, ClickTrackOggEncoder::kDefaultQuality);
	Check(!bytes.empty(), "empty: a valid file, not an empty vector");
	Check(bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0,
		  "empty: file starts with OggS");
	const Decoded d = Decode(bytes);
	Check(d.ok, "empty: decodes without error");
	CheckEq(d.channels, 1, "empty: mono");
	CheckEq(d.rate, ClickTrackSynth::kSampleRate, "empty: sample rate");
	CheckEq(d.total, 0, "empty: zero samples in the stream");
	CheckEq(d.samples.size(), std::size_t(0), "empty: zero samples decoded");
}

void
TestSilence()
{
	const Samples silence(30000, 0);
	const Bytes bytes = Encode(silence, ClickTrackOggEncoder::kDefaultQuality);
	const Decoded d = Decode(bytes);
	CheckEq(d.samples.size(), silence.size(), "silence: exact decoded length");
	bool allZero = true;
	for (const std::int16_t v : d.samples)
		allZero = allZero && std::abs(v) <= 1;
	Check(allZero, "silence: decodes to silence");
}

void
TestErrors()
{
	const Samples samples(1000, 1000);
	const float good = ClickTrackOggEncoder::kDefaultQuality;
	const auto encodeAt = [&](int rate, float quality) {
		return ClickTrackOggEncoder::EncodeOggVorbis(samples, rate, quality);
	};
	Check(encodeAt(0, good).empty(), "error: sample rate 0");
	Check(encodeAt(-1, good).empty(), "error: negative sample rate");
	Check(encodeAt(std::numeric_limits<int>::min(), good).empty(),
		  "error: most negative sample rate");
	Check(encodeAt(22050, 5.0F).empty(), "error: quality 5");
	Check(encodeAt(22050, -3.0F).empty(), "error: quality -3");
	Check(encodeAt(22050, 1.0001F).empty(), "error: quality just above 1");
	Check(encodeAt(22050, std::numeric_limits<float>::quiet_NaN()).empty(),
		  "error: quality NaN");
	Check(encodeAt(22050, std::numeric_limits<float>::infinity()).empty(),
		  "error: quality infinity");
	Check(encodeAt(std::numeric_limits<int>::max(), good).empty(),
		  "error: absurdly high sample rate");
	Check(!encodeAt(22050, ClickTrackOggEncoder::kMinQuality).empty(),
		  "error: lowest quality is accepted");
	Check(!encodeAt(22050, ClickTrackOggEncoder::kMaxQuality).empty(),
		  "error: highest quality is accepted");
	// A failed call must not poison the next one.
	Check(!encodeAt(22050, good).empty(), "error: encoder works after errors");
}

void
TestConcurrentUse()
{
	const auto input = MakeInput(12, 130.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::Synthesize(input);
	const Bytes reference =
	  Encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	constexpr int kThreads = 4;
	std::vector<Bytes> results(kThreads);
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t)
		threads.emplace_back([&, t] {
			for (int i = 0; i < 3; ++i)
				results[t] =
				  Encode(samples, ClickTrackOggEncoder::kDefaultQuality);
		});
	for (auto& thread : threads)
		thread.join();
	for (int t = 0; t < kThreads; ++t)
		Check(results[t] == reference,
			  "concurrent: thread " + std::to_string(t) +
				" matches the single-thread bytes");
}

} // namespace

int
main()
{
	TestShortTrack();
	TestLongTrack();
	TestDeterminism();
	TestLengthsAroundChunks();
	TestEmptyInput();
	TestSilence();
	TestErrors();
	TestConcurrentUse();

	std::printf(
	  "click track ogg encoder: %d checks, %d failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
