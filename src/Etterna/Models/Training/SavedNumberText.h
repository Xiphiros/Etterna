#ifndef TRAINING_SAVED_NUMBER_TEXT_H
#define TRAINING_SAVED_NUMBER_TEXT_H

#include <bit>
#include <cmath>
#include <cstdint>

/* What a reader gets back from a number the engine saved as text.
 *
 * The engine keeps its numbers as float and writes them with printf "%f" (six
 * decimals), with std::to_string (the same text) or, for the rate of a score
 * group, with "%.3f". After a restart the game holds the float parsed from that
 * text. The training measurements work on the double parsed from the text, so
 * a number measured in memory right after a play has to take the same trip:
 * float, rounded text, double.
 *
 * The conversion is exact integer arithmetic on the float's bits. It never
 * formats or parses text, so it does not depend on the C locale, and it rounds
 * the exact binary value to the nearest decimal, ties to even, which is what
 * glibc's printf does.
 *
 * This unit includes only the C++ standard library. */
namespace Training {

namespace savedtext_detail {

constexpr std::uint64_t sixDecimalsScale = 1'000'000;
constexpr std::uint64_t threeDecimalsScale = 1'000;

// The float is mantissa * 2^exponent with a 24-bit mantissa, so mantissa *
// scale stays below 2^44 and the shift below fits the 64-bit integer.
inline auto
roundedToScale(float value, std::uint64_t scale) -> double
{
	if (!std::isfinite(value)) {
		return static_cast<double>(value);
	}
	const auto bits = std::bit_cast<std::uint32_t>(value);
	const auto negative = (bits >> 31U) != 0U;
	const auto exponentField = static_cast<int>((bits >> 23U) & 0xFFU);
	std::uint64_t mantissa = bits & 0x7FFFFFU;
	auto exponent = -149;
	if (exponentField != 0) {
		mantissa |= 0x800000U;
		exponent = exponentField - 150;
	}

	double magnitude = 0.0;
	if (exponent >= 0) {
		// A whole number: the text spells it out exactly.
		magnitude = std::fabs(static_cast<double>(value));
	} else {
		const auto shift = -exponent;
		const auto scaled = mantissa * scale;
		std::uint64_t quotient = 0;
		// Past 63 bits the scaled value is below half a unit and rounds to 0.
		if (shift < 64) {
			quotient = scaled >> shift;
			const auto remainder =
			  scaled & ((std::uint64_t{ 1 } << shift) - 1U);
			const auto half = std::uint64_t{ 1 } << (shift - 1);
			if (remainder > half ||
				(remainder == half && (quotient & 1U) != 0U)) {
				++quotient;
			}
		}
		// Both operands are exact in a double, and a division rounds once, so
		// the result is the double nearest to the decimal the text spells.
		magnitude = static_cast<double>(quotient) / static_cast<double>(scale);
	}
	return negative ? -magnitude : magnitude;
}

} // namespace savedtext_detail

/** The double read from the text printf "%f" writes for the float: six
 * decimals, as XNodeStringValue::SetValue(float) and std::to_string(float)
 * write it. A value below 0.0000005 in size gives 0 and keeps its sign, as the
 * text "-0.000000" does.
 *
 * A non-finite value is returned unchanged as a double: NaN stays NaN and an
 * infinity keeps its sign, which is what strtod and std::stof give for
 * printf's "nan" and "inf". The profile loader's StringToFloat gives 0 for
 * them instead, so a caller reading a number of the score XML maps a
 * non-finite value to 0 first. */
inline auto
savedSixDecimals(float value) -> double
{
	return savedtext_detail::roundedToScale(value,
											savedtext_detail::sixDecimalsScale);
}

/** The double read from the text printf "%.3f" writes for the float: three
 * decimals, as the Rate attribute of a score group is written. Non-finite
 * values behave as in savedSixDecimals(). */
inline auto
savedThreeDecimals(float value) -> double
{
	return savedtext_detail::roundedToScale(
	  value, savedtext_detail::threeDecimalsScale);
}

} // namespace Training

#endif
