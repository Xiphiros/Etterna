// Standalone test of the rules that repair chart rows filed under the wrong
// song: which rows are misfiled, which folder owns a chart, and how the songs
// that are read again are spread across the loader threads. Run from the
// repository root.

#include "Etterna/Models/Songs/SongCacheRepair.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

using namespace SongCacheRepair;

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
checkChartFolder()
{
	check(chartFolder("/Songs/Pack/Song/chart.sm") == "/Songs/Pack/Song/",
		  "folder keeps its closing slash");
	check(chartFolder("/Songs/Pack/Song/") == "/Songs/Pack/Song/",
		  "a folder path is its own folder");
	check(chartFolder("/chart.sm") == "/", "file in the root folder");
	check(chartFolder("chart.sm").empty(), "no slash, no folder");
	check(chartFolder("").empty(), "empty name");
	check(chartFolder("/Songs/Pack/Song/a b/c.ssc") == "/Songs/Pack/Song/a b/",
		  "the last slash wins");
}

void
checkIsMisfiled()
{
	const std::string dir = "/Songs/Pack/Song One/";

	check(!isMisfiled(dir, "/Songs/Pack/Song One/chart.sm"),
		  "a chart in its own folder");
	check(!isMisfiled(dir, "/Songs/Pack/Song One/sub/chart.osu"),
		  "a chart in a subfolder of its song");
	check(isMisfiled(dir, "/Songs/Other/Song Two/chart.sm"),
		  "a chart from another pack");
	check(isMisfiled(dir, "/Songs/Pack/Song Two/chart.sm"),
		  "a chart from a sibling folder");
	check(isMisfiled(dir, "/Songs/Pack/Song One Remix/chart.sm"),
		  "a folder that only shares a name prefix");
	check(isMisfiled(dir, "/Songs/Pack/Song One"),
		  "a file name shorter than the folder");
	check(isMisfiled(dir, "chart.sm"), "a chart without a folder");

	check(!isMisfiled(dir, ""), "an empty chart file is no evidence");
	check(!isMisfiled("", "/Songs/Pack/Song One/chart.sm"),
		  "an empty song folder is no evidence");
	check(!isMisfiled("", ""), "nothing stored on either side");
}

// Position of every original index in `order`.
std::vector<std::size_t>
positionsOf(const std::vector<std::size_t>& order)
{
	std::vector<std::size_t> positions(order.size(), order.size());
	for (std::size_t pos = 0; pos < order.size(); ++pos) {
		positions[order[pos]] = pos;
	}
	return positions;
}

bool
isPermutation(const std::vector<std::size_t>& order)
{
	std::vector<std::size_t> sorted = order;
	std::sort(sorted.begin(), sorted.end());
	for (std::size_t i = 0; i < sorted.size(); ++i) {
		if (sorted[i] != i) {
			return false;
		}
	}
	return true;
}

std::vector<std::size_t>
identity(std::size_t n)
{
	std::vector<std::size_t> v(n);
	for (std::size_t i = 0; i < n; ++i) {
		v[i] = i;
	}
	return v;
}

void
checkSpreadSmallCases()
{
	check(spreadOrder({}).empty(), "no songs");
	check(spreadOrder(std::vector<bool>(5, false)) == identity(5),
		  "no heavy song keeps the order");
	check(spreadOrder(std::vector<bool>(5, true)) == identity(5),
		  "only heavy songs keep the order");
	check(spreadOrder({ true }) == identity(1), "one heavy song");
	check(spreadOrder({ false }) == identity(1), "one light song");

	// Four heavy songs at the front of eight: they take positions 0, 2, 4, 6.
	const std::vector<bool> front = { true,  true,  true,  true,
									  false, false, false, false };
	const std::vector<std::size_t> spread = { 0, 4, 1, 5, 2, 6, 3, 7 };
	check(spreadOrder(front) == spread,
		  "a block of heavy songs is interleaved");

	// One heavy song at the end of five: it takes position 0.
	const std::vector<bool> lastOnly = { false, false, false, false, true };
	const std::vector<std::size_t> lastFirst = { 4, 0, 1, 2, 3 };
	check(spreadOrder(lastOnly) == lastFirst,
		  "a single heavy song takes the first position");

	// Two heavy songs among five: positions floor(0 * 5 / 2) = 0 and
	// floor(1 * 5 / 2) = 2.
	const std::vector<bool> two = { false, true, false, true, false };
	const std::vector<std::size_t> twoSpread = { 1, 0, 3, 2, 4 };
	check(spreadOrder(two) == twoSpread, "two heavy songs of five");
}

// Deterministic pseudo-random flags, so a failure repeats.
std::vector<bool>
flagsFrom(std::size_t n, std::size_t heavyCount, unsigned seed)
{
	std::vector<bool> flags(n, false);
	std::size_t placed = 0;
	unsigned state = seed * 2654435761u + 12345u;
	while (placed < heavyCount) {
		state = state * 1664525u + 1013904223u;
		const std::size_t i = (state >> 8) % n;
		if (!flags[i]) {
			flags[i] = true;
			++placed;
		}
	}
	return flags;
}

// Contiguous blocks: the worst case for the loader, which splits by position.
std::vector<bool>
blockFlags(std::size_t n, std::size_t heavyCount, std::size_t start)
{
	std::vector<bool> flags(n, false);
	for (std::size_t k = 0; k < heavyCount; ++k) {
		flags[(start + k) % n] = true;
	}
	return flags;
}

// Every contiguous window of `order` holds its share of heavy items, to
// within one, and both kinds keep their relative order.
bool
isSpreadWell(const std::vector<bool>& heavy,
			 const std::vector<std::size_t>& order,
			 std::string& why)
{
	const std::size_t n = heavy.size();
	if (order.size() != n || !isPermutation(order)) {
		why = "not a permutation";
		return false;
	}
	std::size_t heavyCount = 0;
	for (const bool h : heavy) {
		heavyCount += h ? 1 : 0;
	}
	if (heavyCount == 0) {
		return order == identity(n);
	}

	std::vector<std::size_t> prefix(n + 1, 0);
	for (std::size_t pos = 0; pos < n; ++pos) {
		prefix[pos + 1] = prefix[pos] + (heavy[order[pos]] ? 1 : 0);
	}
	for (std::size_t from = 0; from < n; ++from) {
		for (std::size_t to = from + 1; to <= n; ++to) {
			const double window = static_cast<double>(to - from);
			const double expected = window * static_cast<double>(heavyCount) /
									static_cast<double>(n);
			const double actual =
			  static_cast<double>(prefix[to] - prefix[from]);
			if (actual - expected > 1.0 || expected - actual > 1.0) {
				why = "window [" + std::to_string(from) + ", " +
					  std::to_string(to) + ") holds " +
					  std::to_string(prefix[to] - prefix[from]) + " of " +
					  std::to_string(heavyCount) + " heavy items";
				return false;
			}
		}
	}

	const auto positions = positionsOf(order);
	std::size_t lastHeavy = 0;
	std::size_t lastLight = 0;
	bool seenHeavy = false;
	bool seenLight = false;
	for (std::size_t i = 0; i < n; ++i) {
		if (heavy[i]) {
			if (seenHeavy && positions[i] < lastHeavy) {
				why = "heavy items changed their relative order";
				return false;
			}
			lastHeavy = positions[i];
			seenHeavy = true;
		} else {
			if (seenLight && positions[i] < lastLight) {
				why = "light items changed their relative order";
				return false;
			}
			lastLight = positions[i];
			seenLight = true;
		}
	}
	return true;
}

void
checkSpreadProperty()
{
	std::string why;
	for (std::size_t n = 1; n <= 40; ++n) {
		for (std::size_t heavyCount = 0; heavyCount <= n; ++heavyCount) {
			for (std::size_t start = 0; start < n; start += 3) {
				const auto flags = blockFlags(n, heavyCount, start);
				check(isSpreadWell(flags, spreadOrder(flags), why),
					  "block of " + std::to_string(heavyCount) + " heavy of " +
						std::to_string(n) + " from " + std::to_string(start) +
						": " + why);
			}
			for (unsigned seed = 0; seed < 3; ++seed) {
				const auto flags = flagsFrom(n, heavyCount, seed);
				check(isSpreadWell(flags, spreadOrder(flags), why),
					  "scattered " + std::to_string(heavyCount) +
						" heavy of " + std::to_string(n) + ", seed " +
						std::to_string(seed) + ": " + why);
			}
		}
	}

	// A cache the size of a real library, with one block of heavy songs the
	// way the loader lists them. The window check is quadratic, so a wider
	// step keeps it quick.
	const std::size_t big = 3000;
	const auto flags = blockFlags(big, 1100, 700);
	const auto order = spreadOrder(flags);
	check(isPermutation(order), "large list is a permutation");
	std::vector<std::size_t> prefix(big + 1, 0);
	for (std::size_t pos = 0; pos < big; ++pos) {
		prefix[pos + 1] = prefix[pos] + (flags[order[pos]] ? 1 : 0);
	}
	bool wide = true;
	for (std::size_t from = 0; from < big; from += 7) {
		for (std::size_t to = from + 1; to <= big; to += 11) {
			const double expected = static_cast<double>(to - from) * 1100.0 /
									static_cast<double>(big);
			const double actual =
			  static_cast<double>(prefix[to] - prefix[from]);
			if (actual - expected > 1.0 || expected - actual > 1.0) {
				wide = false;
			}
		}
	}
	check(wide, "large list: every sampled window holds its share");
}

void
checkMarker()
{
	check(SongCacheRepair::checkVersion >= 1, "the first version is 1");
}

} // namespace

int
main()
{
	checkMarker();
	checkChartFolder();
	checkIsMisfiled();
	checkSpreadSmallCases();
	checkSpreadProperty();

	if (failures != 0) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("all song cache repair checks passed\n");
	return 0;
}
