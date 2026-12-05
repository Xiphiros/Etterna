// Standalone test of the center key hand value: the two valid texts pass
// through unchanged, and every other text, empty, wrong case, padded with
// white space or very long, reads as the default. Run from the repository root.

#include "Etterna/Models/Training/CenterKeyHand.h"

#include <cstdio>
#include <string>
#include <string_view>

using namespace Training;

namespace {

int failures = 0;

void
check(bool ok, const std::string& what)
{
	if (!ok) {
		++failures;
		std::printf("[FAIL] %s\n", what.c_str());
	}
}

void
expectValue(std::string_view text,
			std::string_view want,
			const std::string& label)
{
	const auto got = validCenterKeyHand(text);
	check(got == want,
		  label + ": got \"" + got + "\", want \"" + std::string(want) + "\"");
}

} // namespace

int
main()
{
	check(centerKeyHandLeft == "left", "the left text is \"left\"");
	check(centerKeyHandRight == "right", "the right text is \"right\"");
	check(defaultCenterKeyHand == "left", "the default is \"left\"");

	expectValue("left", "left", "left passes through");
	expectValue("right", "right", "right passes through");

	const std::string_view dflt = defaultCenterKeyHand;
	expectValue("", dflt, "empty text");
	expectValue("center", dflt, "another word");
	expectValue("both", dflt, "a third word");
	expectValue("l", dflt, "a prefix of left");
	expectValue("leftright", dflt, "both words joined");
	expectValue("Left", dflt, "capitalised left");
	expectValue("RIGHT", dflt, "upper case right");
	expectValue("rIght", dflt, "mixed case right");
	expectValue(" left", dflt, "left with a leading space");
	expectValue("right ", dflt, "right with a trailing space");
	expectValue("\tright\n", dflt, "right between tab and newline");
	expectValue(" ", dflt, "a single space");
	expectValue("0", dflt, "a digit");
	expectValue(std::string_view("left\0", 5), dflt, "left with a NUL byte");
	expectValue(std::string_view("right\0x", 7), dflt, "right with a NUL tail");

	expectValue("right\r", dflt, "right with a carriage return");

	const std::string veryLong(1'000'000, 'x');
	expectValue(veryLong, dflt, "a very long string");
	const std::string longLeft = std::string(100'000, ' ') + "left";
	expectValue(longLeft, dflt, "left after a very long run of spaces");
	const std::string longRight = "right" + std::string(100'000, 'r');
	expectValue(longRight, dflt, "right followed by a very long run");

	// The result is an owned copy: it stays valid after its source is gone.
	std::string kept;
	{
		const std::string source = "right";
		kept = validCenterKeyHand(source);
	}
	check(kept == "right", "the result outlives its source text");

	if (failures != 0) {
		std::printf("%d failed\n", failures);
		return 1;
	}
	std::printf("center key hand: 0 failed\n");
	return 0;
}
