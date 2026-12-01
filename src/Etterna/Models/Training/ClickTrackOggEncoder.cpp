#include "ClickTrackOggEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <ogg/ogg.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>

namespace ClickTrackOggEncoder {

namespace {

// Frames handed to the encoder per call. Bounds the analysis buffer, so memory
// stays flat however long the track is.
constexpr std::size_t kChunkFrames = 4096;

constexpr float kInt16ToUnit = 1.0F / 32768.0F;

// Room for the three headers and the end-of-stream page beyond the audio.
constexpr std::size_t kReserveSlackBytes = 8192;

// Owns the libvorbis and libogg state of one encode. Each member is cleared
// only if its init call ran, in the reverse order of initialisation, so every
// early return leaves nothing leaked and nothing freed twice. The structs have
// no shared or static state, which is what makes concurrent encodes safe.
class Encoder
{
  public:
	Encoder() = default;
	Encoder(const Encoder&) = delete;
	Encoder& operator=(const Encoder&) = delete;

	~Encoder()
	{
		if (streamReady)
			ogg_stream_clear(&os);
		if (blockReady)
			vorbis_block_clear(&vb);
		if (dspReady)
			vorbis_dsp_clear(&vd);
		if (commentReady)
			vorbis_comment_clear(&vc);
		if (infoReady)
			vorbis_info_clear(&vi);
	}

	// False when any library call fails.
	auto run(const std::vector<std::int16_t>& samples,
			 int sampleRate,
			 float quality,
			 std::vector<std::uint8_t>& out) -> bool
	{
		vorbis_info_init(&vi);
		infoReady = true;
		if (vorbis_encode_init_vbr(&vi, 1, sampleRate, quality) != 0)
			return false;

		vorbis_comment_init(&vc);
		commentReady = true;
		if (vorbis_analysis_init(&vd, &vi) != 0)
			return false;
		dspReady = true;
		if (vorbis_block_init(&vd, &vb) != 0)
			return false;
		blockReady = true;
		if (ogg_stream_init(&os, kStreamSerial) != 0)
			return false;
		streamReady = true;

		if (!writeHeaders(out))
			return false;

		for (std::size_t pos = 0; pos < samples.size(); pos += kChunkFrames) {
			const std::size_t n = std::min(kChunkFrames, samples.size() - pos);
			float** buffer = vorbis_analysis_buffer(&vd, static_cast<int>(n));
			if (buffer == nullptr)
				return false;
			for (std::size_t i = 0; i < n; ++i)
				buffer[0][i] =
				  static_cast<float>(samples[pos + i]) * kInt16ToUnit;
			if (vorbis_analysis_wrote(&vd, static_cast<int>(n)) != 0)
				return false;
			if (!drainBlocks(out))
				return false;
		}

		// Zero frames mark end of stream. Without this the last block and the
		// end-of-stream page, which fixes the exact length, are never written.
		if (vorbis_analysis_wrote(&vd, 0) != 0)
			return false;
		return drainBlocks(out) && sawEndOfStream;
	}

  private:
	// Flushing after the three header packets ends the header pages, so the
	// first audio packet begins a fresh page, as the Vorbis I specification
	// requires (Appendix A, "Embedding Vorbis into an Ogg stream").
	auto writeHeaders(std::vector<std::uint8_t>& out) -> bool
	{
		ogg_packet ident;
		ogg_packet comment;
		ogg_packet setup;
		if (vorbis_analysis_headerout(&vd, &vc, &ident, &comment, &setup) != 0)
			return false;
		if (ogg_stream_packetin(&os, &ident) != 0 ||
			ogg_stream_packetin(&os, &comment) != 0 ||
			ogg_stream_packetin(&os, &setup) != 0)
			return false;
		ogg_page og;
		while (ogg_stream_flush(&os, &og) != 0)
			appendPage(og, out);
		return true;
	}

	// Moves every block the analysis can complete into packets and pages.
	auto drainBlocks(std::vector<std::uint8_t>& out) -> bool
	{
		for (;;) {
			const int blocks = vorbis_analysis_blockout(&vd, &vb);
			if (blocks < 0)
				return false;
			if (blocks == 0)
				return true;
			if (vorbis_analysis(&vb, nullptr) != 0)
				return false;
			if (vorbis_bitrate_addblock(&vb) != 0)
				return false;
			ogg_packet op;
			for (;;) {
				const int packets = vorbis_bitrate_flushpacket(&vd, &op);
				if (packets < 0)
					return false;
				if (packets == 0)
					break;
				if (ogg_stream_packetin(&os, &op) != 0)
					return false;
				ogg_page og;
				while (ogg_stream_pageout(&os, &og) != 0)
					appendPage(og, out);
			}
		}
	}

	auto appendPage(const ogg_page& og, std::vector<std::uint8_t>& out) -> void
	{
		const auto* header = static_cast<const std::uint8_t*>(og.header);
		const auto* body = static_cast<const std::uint8_t*>(og.body);
		out.insert(out.end(), header, header + og.header_len);
		out.insert(out.end(), body, body + og.body_len);
		if (ogg_page_eos(&og) != 0)
			sawEndOfStream = true;
	}

	vorbis_info vi{};
	vorbis_comment vc{};
	vorbis_dsp_state vd{};
	vorbis_block vb{};
	ogg_stream_state os{};
	bool infoReady = false;
	bool commentReady = false;
	bool dspReady = false;
	bool blockReady = false;
	bool streamReady = false;
	bool sawEndOfStream = false;
};

} // namespace

auto
encodeOggVorbis(const std::vector<std::int16_t>& samples,
				int sampleRate,
				float quality) -> std::vector<std::uint8_t>
{
	// libvorbis clamps a quality above 1 instead of refusing it, which would
	// hide a caller bug behind a different bitrate, and a NaN quality passes
	// its range checks.
	if (sampleRate < kMinSampleRate || !std::isfinite(quality) ||
		quality < kMinQuality || quality > kMaxQuality)
		return {};

	std::vector<std::uint8_t> out;
	try {
		// Typical click tracks encode to about one byte per ten samples, so
		// one byte per eight samples plus the slack avoids regrowth.
		out.reserve(samples.size() / 8 + kReserveSlackBytes);
		Encoder encoder;
		if (!encoder.run(samples, sampleRate, quality, out))
			return {};
	} catch (...) {
		return {};
	}
	return out;
}

} // namespace ClickTrackOggEncoder
