#ifndef CLICK_TRACK_OGG_ENCODER_H
#define CLICK_TRACK_OGG_ENCODER_H

#include <cstdint>
#include <vector>

/** @brief Ogg Vorbis encoding of mono click-track samples, in memory.
 *
 * Engine-free: the unit depends on the bundled vorbis and ogg libraries only.
 * It keeps no global state, so concurrent calls on different threads, and
 * decoding of other Vorbis files meanwhile, are safe. Output is deterministic
 * for a given input and build. */
namespace ClickTrackOggEncoder {

/** Fixed serial number of the one logical stream in the file. A constant keeps
 * the bytes identical from run to run. */
constexpr int kStreamSerial = 0x43544B31;

/** Variable-bitrate quality used when the caller has no preference. The range
 * accepted by the encoder is kMinQuality to kMaxQuality. */
constexpr float kDefaultQuality = 0.3F;
constexpr float kMinQuality = -0.1F;
constexpr float kMaxQuality = 1.0F;

/** Lowest sample rate accepted. Below it the bundled libvorbis falls back to
 * a setup whose noise tables are indexed past their end (psy.c,
 * bark_noise_hybridmp). */
constexpr int kMinSampleRate = 8000;

/** Encodes mono 16-bit samples as a complete Ogg Vorbis file with one logical
 * stream: identification, comment and setup headers, then the audio. The only
 * comment is the vendor string written by the library.
 *
 * The decoded length equals samples.size(): the final granule position carries
 * the exact count. An empty sample vector yields a valid file with no audio
 * (zero decoded samples), not an empty vector.
 *
 * Returns an empty vector, and throws nothing, when sampleRate is below
 * kMinSampleRate or is refused by the encoder, when quality is NaN or outside
 * [kMinQuality, kMaxQuality], or when the encoder fails or the output cannot
 * grow. */
auto
encodeOggVorbis(const std::vector<std::int16_t>& samples,
				int sampleRate,
				float quality = kDefaultQuality) -> std::vector<std::uint8_t>;

} // namespace ClickTrackOggEncoder

#endif
