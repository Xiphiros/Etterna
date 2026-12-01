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

auto
check(bool ok, const std::string& what) -> void
{
	++g_checks;
	if (!ok) {
		++g_failures;
		std::printf("[FAIL] %s\n", what.c_str());
	}
}

template<typename A, typename B>
auto
checkEq(const A& got, const B& want, const std::string& what) -> void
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

auto
memRead(void* dst, std::size_t size, std::size_t count, void* source)
  -> std::size_t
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

auto
memSeek(void* source, ogg_int64_t offset, int whence) -> int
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

auto
memTell(void* source) -> long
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

auto
decode(const Bytes& bytes) -> Decoded
{
	Decoded result;
	MemoryFile file{ bytes.data(), bytes.size(), 0 };
	ov_callbacks callbacks{ memRead, memSeek, nullptr, memTell };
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
auto
buildRows(int bars) -> std::vector<std::string>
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

auto
makeInput(int bars, double bpm, ClickTrackSynth::Mode mode)
  -> ClickTrackSynth::Input
{
	ClickTrackSynth::Input input;
	input.bpm = bpm;
	input.rows = buildRows(bars);
	input.mode = mode;
	return input;
}

auto
encode(const Samples& samples, float quality) -> Bytes
{
	return ClickTrackOggEncoder::encodeOggVorbis(
	  samples, ClickTrackSynth::kSampleRate, quality);
}

auto
peakIndex(const Samples& s, std::size_t begin, std::size_t end) -> std::size_t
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

auto
compare(const Samples& a, const Samples& b) -> Similarity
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
auto
checkRoundTrip(const std::string& label,
			   const Samples& samples,
			   const Bytes& bytes,
			   double minCorrelation,
			   double maxRelativeRms) -> void
{
	const Decoded d = decode(bytes);
	check(d.ok, label + ": decodes without error");
	checkEq(d.channels, 1, label + ": mono");
	checkEq(d.rate, ClickTrackSynth::kSampleRate, label + ": sample rate");
	checkEq(d.links, 1, label + ": one logical stream");
	checkEq(d.total,
			static_cast<long long>(samples.size()),
			label + ": ov_pcm_total equals input length");
	checkEq(d.samples.size(),
			samples.size(),
			label + ": decoded sample count equals input length");
	const Similarity sim = compare(samples, d.samples);
	std::printf("[INFO] %s: %zu samples, %zu bytes, correlation %.5f, "
				"relative rms error %.4f\n",
				label.c_str(),
				samples.size(),
				bytes.size(),
				sim.correlation,
				sim.relativeRms);
	check(sim.correlation >= minCorrelation,
		  label + ": correlation with the input");
	check(sim.relativeRms <= maxRelativeRms,
		  label + ": relative rms error against the input");
}

// The first sample of a click is its loudest, so the decoded peak of an
// isolated click must stay near the original one. A few samples of drift is
// the cost of lossy coding of a sharp onset.
auto
checkPeakPlacement(const std::string& label,
				   const ClickTrackSynth::Input& input,
				   const Samples& original,
				   const Samples& decoded) -> void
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
		const std::size_t want = peakIndex(original, begin, end);
		const std::size_t got = peakIndex(decoded, begin, end);
		const long long drift =
		  static_cast<long long>(got) - static_cast<long long>(want);
		++checked;
		check(std::llabs(drift) <= 3,
			  label + ": click peak of row " + std::to_string(row) +
				" moved by " + std::to_string(drift) + " samples");
	}
	check(checked > 0, label + ": peak check had clicks to look at");
}

auto
testShortTrack() -> void
{
	const auto input = makeInput(4, 120.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::synthesize(input);
	check(!samples.empty(), "short: synth produced samples");
	const Bytes bytes = encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	check(bytes.size() > 4, "short: encoder returned bytes");
	check(bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0,
		  "short: file starts with OggS");
	checkRoundTrip("short", samples, bytes, 0.99, 0.15);
	const Decoded d = decode(bytes);
	checkPeakPlacement("short", input, samples, d.samples);
	std::printf(
	  "[INFO] short: %.1f s, %zu bytes, %.1f kbit/s\n",
	  static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate,
	  bytes.size(),
	  static_cast<double>(bytes.size()) * 8.0 / 1000.0 /
		(static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate));
}

auto
testLongTrack() -> void
{
	// 40 bars of 4 beats at 120 bpm is 80 s, plus the two-beat tail.
	const auto input = makeInput(40, 120.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::synthesize(input);
	const double seconds =
	  static_cast<double>(samples.size()) / ClickTrackSynth::kSampleRate;
	check(seconds >= 80.0 && seconds < 82.0, "long: about 80 seconds");

	const auto t0 = std::chrono::steady_clock::now();
	const Bytes bytes = encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	const auto t1 = std::chrono::steady_clock::now();
	const double encodeMs =
	  std::chrono::duration<double, std::milli>(t1 - t0).count();

	check(bytes.size() > 4, "long: encoder returned bytes");
	checkRoundTrip("long", samples, bytes, 0.99, 0.15);
	const Decoded d = decode(bytes);
	checkPeakPlacement("long", input, samples, d.samples);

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
	check(bytes.size() < static_cast<std::size_t>(6250.0 * seconds),
		  "long: under 50 kbit/s on average");
	check(bytes.size() > 4096, "long: more than a few headers");
	check(bytes.size() * 4 < samples.size() * 2,
		  "long: at least four times smaller than the 16-bit samples");

	// The metronome mode puts a click on every row: a denser signal that
	// must still decode to the exact length.
	const auto dense = makeInput(6, 140.0, ClickTrackSynth::Mode::Metronome);
	const Samples denseSamples = ClickTrackSynth::synthesize(dense);
	checkRoundTrip("metronome",
				   denseSamples,
				   encode(denseSamples, ClickTrackOggEncoder::kDefaultQuality),
				   0.99,
				   0.15);
}

auto
testDeterminism() -> void
{
	const auto a = makeInput(8, 150.0, ClickTrackSynth::Mode::Pattern);
	const auto b = makeInput(8, 151.0, ClickTrackSynth::Mode::Pattern);
	const Samples sa = ClickTrackSynth::synthesize(a);
	const Samples sb = ClickTrackSynth::synthesize(b);
	const Bytes first = encode(sa, ClickTrackOggEncoder::kDefaultQuality);
	const Bytes second = encode(sa, ClickTrackOggEncoder::kDefaultQuality);
	const Bytes other = encode(sb, ClickTrackOggEncoder::kDefaultQuality);
	check(!first.empty(), "determinism: first encode produced bytes");
	check(first == second, "determinism: same input gives identical bytes");
	check(first != other, "determinism: different inputs give different bytes");
	check(encode(sa, 0.4F) != first,
		  "determinism: a different quality gives different bytes");

	// The serial number sits at bytes 14..17 of the first page.
	if (first.size() >= 18) {
		std::uint32_t serial = 0;
		for (int i = 3; i >= 0; --i)
			serial = (serial << 8) | first[14 + i];
		checkEq(serial,
				static_cast<std::uint32_t>(ClickTrackOggEncoder::kStreamSerial),
				"determinism: fixed stream serial number");
	}
}

auto
testLengthsAroundChunks() -> void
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
		  encode(samples, ClickTrackOggEncoder::kDefaultQuality);
		const Decoded d = decode(bytes);
		const std::string label = "length " + std::to_string(length);
		check(d.ok && !bytes.empty(), label + ": decodes");
		checkEq(d.samples.size(), length, label + ": exact decoded length");
		checkEq(
		  d.total, static_cast<long long>(length), label + ": ov_pcm_total");
	}
}

auto
testEmptyInput() -> void
{
	const Bytes bytes = encode({}, ClickTrackOggEncoder::kDefaultQuality);
	check(!bytes.empty(), "empty: a valid file, not an empty vector");
	check(bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0,
		  "empty: file starts with OggS");
	const Decoded d = decode(bytes);
	check(d.ok, "empty: decodes without error");
	checkEq(d.channels, 1, "empty: mono");
	checkEq(d.rate, ClickTrackSynth::kSampleRate, "empty: sample rate");
	checkEq(d.total, 0, "empty: zero samples in the stream");
	checkEq(d.samples.size(), std::size_t(0), "empty: zero samples decoded");
}

auto
testSilence() -> void
{
	const Samples silence(30000, 0);
	const Bytes bytes = encode(silence, ClickTrackOggEncoder::kDefaultQuality);
	const Decoded d = decode(bytes);
	checkEq(d.samples.size(), silence.size(), "silence: exact decoded length");
	bool allZero = true;
	for (const std::int16_t v : d.samples)
		allZero = allZero && std::abs(v) <= 1;
	check(allZero, "silence: decodes to silence");
}

auto
testErrors() -> void
{
	const Samples samples(1000, 1000);
	const float good = ClickTrackOggEncoder::kDefaultQuality;
	const auto encodeAt = [&](int rate, float quality) {
		return ClickTrackOggEncoder::encodeOggVorbis(samples, rate, quality);
	};
	check(encodeAt(0, good).empty(), "error: sample rate 0");
	check(encodeAt(-1, good).empty(), "error: negative sample rate");
	check(encodeAt(std::numeric_limits<int>::min(), good).empty(),
		  "error: most negative sample rate");
	check(encodeAt(22050, 5.0F).empty(), "error: quality 5");
	check(encodeAt(22050, -3.0F).empty(), "error: quality -3");
	check(encodeAt(22050, 1.0001F).empty(), "error: quality just above 1");
	check(encodeAt(22050, std::numeric_limits<float>::quiet_NaN()).empty(),
		  "error: quality NaN");
	check(encodeAt(22050, std::numeric_limits<float>::infinity()).empty(),
		  "error: quality infinity");
	check(encodeAt(std::numeric_limits<int>::max(), good).empty(),
		  "error: absurdly high sample rate");
	check(!encodeAt(22050, ClickTrackOggEncoder::kMinQuality).empty(),
		  "error: lowest quality is accepted");
	check(!encodeAt(22050, ClickTrackOggEncoder::kMaxQuality).empty(),
		  "error: highest quality is accepted");
	// A failed call must not poison the next one.
	check(!encodeAt(22050, good).empty(), "error: encoder works after errors");
}

auto
testConcurrentUse() -> void
{
	const auto input = makeInput(12, 130.0, ClickTrackSynth::Mode::Pattern);
	const Samples samples = ClickTrackSynth::synthesize(input);
	const Bytes reference =
	  encode(samples, ClickTrackOggEncoder::kDefaultQuality);
	constexpr int kThreads = 4;
	std::vector<Bytes> results(kThreads);
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t)
		threads.emplace_back([&, t] {
			for (int i = 0; i < 3; ++i)
				results[t] =
				  encode(samples, ClickTrackOggEncoder::kDefaultQuality);
		});
	for (auto& thread : threads)
		thread.join();
	for (int t = 0; t < kThreads; ++t)
		check(results[t] == reference,
			  "concurrent: thread " + std::to_string(t) +
				" matches the single-thread bytes");
}

} // namespace

int
main()
{
	testShortTrack();
	testLongTrack();
	testDeterminism();
	testLengthsAroundChunks();
	testEmptyInput();
	testSilence();
	testErrors();
	testConcurrentUse();

	std::printf(
	  "click track ogg encoder: %d checks, %d failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
