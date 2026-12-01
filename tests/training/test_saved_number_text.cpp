// Standalone test of the saved-number helpers: for a large deterministic set of
// floats, the double each helper returns is bit-for-bit the double that
// strtod reads from the text snprintf writes with "%f" (six decimals) or
// "%.3f", in the "C" locale. The set holds random bit patterns, uniform
// values, exact rounding ties, values next to ties, rates, signed zeros,
// subnormals and the extremes. Run from the repository root.

#include "Etterna/Models/Training/SavedNumberText.h"

#include <bit>
#include <cfloat>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Training;

namespace {

int failures = 0;
constexpr int maxReportedFailures = 20;

enum class Format
{
	SixDecimals,
	ThreeDecimals,
};

// The reference: the engine's own text and a parse of it.
auto
referenceValue(float value, Format format) -> double
{
	char text[512];
	std::snprintf(text,
				  sizeof text,
				  format == Format::SixDecimals ? "%f" : "%.3f",
				  static_cast<double>(value));
	return std::strtod(text, nullptr);
}

auto
helperValue(float value, Format format) -> double
{
	return format == Format::SixDecimals ? savedSixDecimals(value)
										 : savedThreeDecimals(value);
}

auto
sameDouble(double got, double want) -> bool
{
	if (std::isnan(want)) {
		return std::isnan(got);
	}
	return std::memcmp(&got, &want, sizeof got) == 0;
}

// The float a restart holds for a finite value: both loaders parse the saved
// text with strtof (StringToFloat, std::stof).
auto
floatAfterRestart(float value, Format format) -> float
{
	char text[512];
	std::snprintf(text,
				  sizeof text,
				  format == Format::SixDecimals ? "%f" : "%.3f",
				  static_cast<double>(value));
	return std::strtof(text, nullptr);
}

void
reportMismatch(const char* check,
			   const char* origin,
			   Format format,
			   float value,
			   double got,
			   double want)
{
	++failures;
	if (failures <= maxReportedFailures) {
		std::printf("FAIL: %s: %s: %s float %.9g (bits %08x): got [%.17g] "
					"want [%.17g]\n",
					check,
					origin,
					format == Format::SixDecimals ? "%f" : "%.3f",
					static_cast<double>(value),
					std::bit_cast<std::uint32_t>(value),
					got,
					want);
	}
}

void
checkAgainstReference(float value, const char* origin)
{
	for (const auto format : { Format::SixDecimals, Format::ThreeDecimals }) {
		const auto got = helperValue(value, format);
		const auto want = referenceValue(value, format);
		if (!sameDouble(got, want)) {
			reportMismatch("text reference", origin, format, value, got, want);
		}
		// A value read back from its saved text and saved again gives the same
		// number, so a score measured in memory equals the one after a restart.
		const auto again =
		  helperValue(floatAfterRestart(value, format), format);
		if (!sameDouble(again, got)) {
			reportMismatch(
			  "restart round trip", origin, format, value, again, got);
		}
	}
}

void
checkLiteral(double got, double want, const char* what)
{
	if (!sameDouble(got, want)) {
		++failures;
		std::printf("FAIL: %s: got [%.17g] want [%.17g]\n", what, got, want);
	}
}

// Deterministic xorshift64*, so a run always sees the same floats.
struct Rng
{
	std::uint64_t state = 0x9E3779B97F4A7C15ULL;

	auto next() -> std::uint64_t
	{
		state ^= state >> 12U;
		state ^= state << 25U;
		state ^= state >> 27U;
		return state * 0x2545F4914F6CDD1DULL;
	}

	// Uniform in [0, 1).
	auto unit() -> double
	{
		return static_cast<double>(next() >> 11U) / 9007199254740992.0;
	}
};

// The float and its nearest neighbours on both sides.
void
checkWithNeighbours(float value, const char* origin)
{
	auto below = value;
	auto above = value;
	checkAgainstReference(value, origin);
	for (auto i = 0; i < 3; ++i) {
		below = std::nextafter(below, -std::numeric_limits<float>::infinity());
		above = std::nextafter(above, std::numeric_limits<float>::infinity());
		checkAgainstReference(below, origin);
		checkAgainstReference(above, origin);
	}
}

void
testGoldenLiterals()
{
	// Independent of snprintf: the decimal the text spells, as a double.
	checkLiteral(savedSixDecimals(0.1F), 0.1, "0.1f six decimals");
	checkLiteral(savedSixDecimals(0.975F), 0.975, "0.975f six decimals");
	checkLiteral(savedSixDecimals(0.999F), 0.999, "0.999f six decimals");
	checkLiteral(savedSixDecimals(1.005F), 1.005, "1.005f six decimals");
	checkLiteral(savedSixDecimals(1.F), 1.0, "1.0f six decimals");
	checkLiteral(
	  savedSixDecimals(0.0078125F), 0.007812, "tie 1/128 goes to even");
	checkLiteral(
	  savedSixDecimals(0.0234375F), 0.023438, "tie 3/128 goes to even");
	checkLiteral(savedThreeDecimals(0.999F), 0.999, "0.999f three decimals");
	checkLiteral(savedThreeDecimals(1.0004F), 1.0, "1.0004f three decimals");
	checkLiteral(savedThreeDecimals(1.0006F), 1.001, "1.0006f three decimals");
	checkLiteral(savedThreeDecimals(0.0625F), 0.062, "tie 1/16 goes to even");
	checkLiteral(
	  savedSixDecimals(-1e-9F), -0.0, "tiny negative keeps its sign");
	checkLiteral(savedSixDecimals(123456.789F),
				 123456.789062,
				 "large value keeps its float digits");

	if (!std::isnan(
		  savedSixDecimals(std::numeric_limits<float>::quiet_NaN()))) {
		++failures;
		std::printf("FAIL: NaN stays NaN\n");
	}
	if (savedSixDecimals(std::numeric_limits<float>::infinity()) !=
		  std::numeric_limits<double>::infinity() ||
		savedThreeDecimals(-std::numeric_limits<float>::infinity()) !=
		  -std::numeric_limits<double>::infinity()) {
		++failures;
		std::printf("FAIL: infinities keep their sign\n");
	}
}

void
testSpecialValues()
{
	const float specials[] = {
		0.F,
		-0.F,
		FLT_MIN,
		-FLT_MIN,
		FLT_TRUE_MIN,
		-FLT_TRUE_MIN,
		FLT_MAX,
		-FLT_MAX,
		FLT_EPSILON,
		std::numeric_limits<float>::infinity(),
		-std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::quiet_NaN(),
		-std::numeric_limits<float>::quiet_NaN(),
		-1e-9F,
		1e-7F,
		4.9999996e-7F,
		5e-7F,
		5.0000005e-7F,
		-5e-7F,
		9.9999e-7F,
		1e-6F,
		0.0005F,
		0.0004999F,
		0.0005001F,
		0.999F,
		1.F,
		1.005F,
		0.995F,
		1.0049999F,
		1.0050001F,
		1.5F,
		2.5F,
		8388607.5F,
		8388608.F,
		16777216.F,
		123456.789F,
		-123456.789F,
	};
	for (const auto value : specials) {
		checkWithNeighbours(value, "special");
	}
}

void
testTies()
{
	// A tie at the seventh decimal needs a value of the form odd / 128; a tie
	// at the fourth needs odd / 16. Sweep both, with their neighbours.
	for (std::int64_t odd = 1; odd < 40000; odd += 2) {
		checkWithNeighbours(static_cast<float>(odd) / 128.F, "tie 1/128");
		checkWithNeighbours(-static_cast<float>(odd) / 128.F, "tie -1/128");
		checkWithNeighbours(static_cast<float>(odd) / 16.F, "tie 1/16");
		checkWithNeighbours(-static_cast<float>(odd) / 16.F, "tie -1/16");
	}
	for (std::int64_t odd = 1; odd < 3000000; odd += 977) {
		checkWithNeighbours(static_cast<float>(odd) / 128.F, "tie wide 1/128");
	}
}

void
testNearDecimalTies()
{
	// Values that read like x.xxxxxx5 or x.xxx5, as floats.
	for (auto n = 0; n < 60000; ++n) {
		const auto six = (static_cast<double>(n) + 0.5) / 1e6;
		checkWithNeighbours(static_cast<float>(six), "near x.xxxxxx5");
		checkWithNeighbours(static_cast<float>(1.0 + six), "near 1.xxxxxx5");
		checkWithNeighbours(static_cast<float>(-six), "near -x.xxxxxx5");
		const auto three = (static_cast<double>(n) + 0.5) / 1e3;
		checkWithNeighbours(static_cast<float>(three), "near x.xxx5");
		checkWithNeighbours(static_cast<float>(-three), "near -x.xxx5");
	}
}

void
testRates()
{
	// The rate of a group is its integer key over 10000, as a float.
	for (auto key = 0; key <= 60000; ++key) {
		checkAgainstReference(static_cast<float>(key) / 10000.F, "group rate");
	}
	for (auto thousandths = 0; thousandths <= 3000; ++thousandths) {
		checkWithNeighbours(static_cast<float>(thousandths) / 1000.F,
							"rate in thousandths");
	}
}

void
testRandomBitPatterns()
{
	Rng rng;
	for (auto i = 0; i < 1500000; ++i) {
		const auto bits = static_cast<std::uint32_t>(rng.next() >> 32U);
		checkAgainstReference(std::bit_cast<float>(bits), "random bits");
	}
}

void
testRandomRanges()
{
	Rng rng;
	for (auto i = 0; i < 500000; ++i) {
		checkAgainstReference(static_cast<float>(rng.unit() * 8.0 - 4.0),
							  "uniform -4..4");
		checkAgainstReference(static_cast<float>(rng.unit() * 2e-5 - 1e-5),
							  "uniform tiny");
		checkAgainstReference(static_cast<float>(rng.unit() * 2000.0),
							  "uniform 0..2000");
		checkAgainstReference(static_cast<float>(rng.unit() * 1e9),
							  "uniform large");
		checkAgainstReference(static_cast<float>((rng.unit() - 0.5) * 0.02),
							  "offset seconds");
	}
}

} // namespace

int
main()
{
	std::setlocale(LC_ALL, "C");

	testGoldenLiterals();
	testSpecialValues();
	testTies();
	testNearDecimalTies();
	testRates();
	testRandomBitPatterns();
	testRandomRanges();

	if (failures > 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all checks passed\n");
	return 0;
}
