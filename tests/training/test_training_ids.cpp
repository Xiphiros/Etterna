// Standalone test of the text ids of the training enumerations: every
// enumerator has a distinct, non-empty id made of lowercase letters, digits and
// underscores, and the value after the last enumerator has the id "unknown", so
// an enumerator added without an id and without an update here fails the test.
// Run from the repository root.

#include "Etterna/Models/Training/TrainingIds.h"

#include <cstdio>
#include <set>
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

auto
isStableId(std::string_view id) -> bool
{
	if (id.empty() || id == unknownId) {
		return false;
	}
	for (const char c : id) {
		const bool lower = c >= 'a' && c <= 'z';
		const bool digit = c >= '0' && c <= '9';
		if (!lower && !digit && c != '_') {
			return false;
		}
	}
	return true;
}

template<typename Enum, typename IdFn>
void
checkEnumeration(const std::string& name, int count, IdFn idOf)
{
	std::set<std::string> seen;
	for (int i = 0; i < count; ++i) {
		const auto id = idOf(static_cast<Enum>(i));
		check(isStableId(id), name + " value " + std::to_string(i) + " id");
		check(seen.insert(std::string(id)).second,
			  name + " value " + std::to_string(i) + " id is unique");
	}
	check(idOf(static_cast<Enum>(count)) == unknownId,
		  name + " has " + std::to_string(count) + " values");
	check(idOf(static_cast<Enum>(-1)) == unknownId,
		  name + " value -1 is unknown");
}

} // namespace

int
main()
{
	checkEnumeration<PassCheck>(
	  "PassCheck",
	  static_cast<int>(PassCheck::OrderSwapsDetected) + 1,
	  passCheckId);
	checkEnumeration<EpochCause>(
	  "EpochCause",
	  static_cast<int>(EpochCause::OtherHandDemoted) + 1,
	  epochCauseId);
	checkEnumeration<VerdictKind>(
	  "VerdictKind",
	  static_cast<int>(VerdictKind::ClosedForDay) + 1,
	  verdictKindId);
	checkEnumeration<NextGateKind>(
	  "NextGateKind", static_cast<int>(NextGateKind::Mastered) + 1, nextGateId);
	checkEnumeration<GatingKind>(
	  "GatingKind", static_cast<int>(GatingKind::Balanced) + 1, gatingId);

	check(passCheckId(PassCheck::CleanPass) == "clean_pass", "clean pass id");
	check(verdictKindId(VerdictKind::Advanced) == "advanced", "advanced id");
	check(verdictKindId(VerdictKind::ClosedForDay) == "closed_for_day",
		  "closed for day id");
	check(gatingId(GatingKind::Balanced) == "balanced", "balanced id");

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all training id checks passed\n");
	return 0;
}
