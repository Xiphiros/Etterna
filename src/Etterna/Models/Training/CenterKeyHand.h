#ifndef TRAINING_CENTER_KEY_HAND_H
#define TRAINING_CENTER_KEY_HAND_H

#include <string>
#include <string_view>

/* Which hand presses the center key in seven-key play.
 *
 * The center key is the fourth of seven. One thumb presses it, the left or the
 * right one, depending on the player, so a profile records the choice. Training
 * reads it to give the center key's notes of a both-hands chart to that hand and
 * to tell which seven-key layout entries the player uses now.
 *
 * The value is kept as text because the profile file stores it as text. Only
 * the exact texts below are valid; a damaged or unknown text reads as the
 * default.
 *
 * This unit includes only the C++ standard library. */
namespace Training {

/** The text of the value for the left hand. */
inline constexpr std::string_view centerKeyHandLeft = "left";

/** The text of the value for the right hand. */
inline constexpr std::string_view centerKeyHandRight = "right";

/** The value of a profile that never chose a hand. */
inline constexpr std::string_view defaultCenterKeyHand = centerKeyHandLeft;

/** The valid value that text stands for: the text itself when it is exactly
 * "left" or "right", otherwise the default. The text is not trimmed and its
 * case is not folded, so a profile file that was edited or damaged reads as the
 * default instead of as a guess. */
inline auto
validCenterKeyHand(std::string_view text) -> std::string
{
	if (text == centerKeyHandLeft || text == centerKeyHandRight) {
		return std::string(text);
	}
	return std::string(defaultCenterKeyHand);
}

} // namespace Training

#endif
