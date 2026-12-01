#ifndef CLICK_TRACK_SYNTH_H
#define CLICK_TRACK_SYNTH_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/** @brief Click-track audio for constant-tempo practice charts.
 *
 * Engine-free: the unit turns a tempo and the rows of a chart into 16-bit mono
 * samples, and wraps samples into the bytes of a WAV file. Where the bytes go
 * is the caller's business. Output is deterministic for a given input. */
namespace ClickTrackSynth {

/** Sample rate of every generated track, in Hz. */
constexpr int kSampleRate = 22050;

/** Size of the RIFF/WAVE header that EncodeWav puts before the samples. */
constexpr std::size_t kWavHeaderBytes = 44;

/** Upper bound on the samples of one track (about 3.4 hours). Longer inputs are
 * treated as invalid so that a bad tempo cannot ask for gigabytes. */
constexpr std::size_t kMaxSamples = std::size_t(1) << 28;

enum class Mode
{
	/** A quiet pulse on the bar and beat rows, plus one click per row that has
	 * a note. A row that holds two or more notes, or repeats a column of the
	 * previous row, gets the brighter click. */
	Pattern,
	/** A click on every row of the grid (bar, beat, eighth, sixteenth),
	 * whatever the notes are. */
	Metronome,
};

struct Input
{
	/** Tempo in beats per minute; must be finite and positive. */
	double bpm = 0.0;
	/** One string per chart row, in order. The first four characters are the
	 * columns: '0' is empty, '1' and '2' are notes. Other characters count as
	 * empty. */
	std::vector<std::string> rows;
	/** Rows in one beat. */
	int rowsPerBeat = 4;
	/** Rows in one bar; must be a multiple of rowsPerBeat. A last bar that is
	 * only partly filled still counts as a whole bar. */
	int rowsPerBar = 16;
	/** Silent beats after the last bar, so the final click can ring out. */
	int tailBeats = 2;
	Mode mode = Mode::Pattern;
};

/** True when the input can produce a track: positive finite tempo, positive
 * grid sizes with rowsPerBar a multiple of rowsPerBeat, a non-negative tail,
 * and a sample count within kMaxSamples. */
bool
IsValid(const Input& input);

/** Length of the track in seconds: the bars of the chart plus the tail, at the
 * given tempo. 0 for an invalid input. An empty chart is just the tail. */
double
DurationSeconds(const Input& input);

/** Number of samples Synthesize returns for this input, without making them.
 * 0 for an invalid input. */
std::size_t
SampleCount(const Input& input);

/** Samples at kSampleRate, mono. Sample 0 is the first row of the chart. The
 * first sample of a click is its loudest, so a click peaks on the sample index
 * of its row. Overlapping clicks add and then clip to [-32767, 32767]. Empty
 * for an invalid input. */
std::vector<std::int16_t>
Synthesize(const Input& input);

/** The bytes of a mono 16-bit PCM WAV file at kSampleRate: the 44-byte header,
 * little-endian, then the samples. Empty when the samples would not fit the
 * 32-bit RIFF size field. */
std::vector<std::uint8_t>
EncodeWav(const std::vector<std::int16_t>& samples);

} // namespace ClickTrackSynth

#endif
