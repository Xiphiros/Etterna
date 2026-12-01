#include "Etterna/Globals/global.h"
#include "BenchmarkKeySet.h"

#include "BenchmarkCatalog.h"
#include "Etterna/Singletons/CryptManager.h"
#include "RageUtil/Utils/RageUtil.h"

namespace Benchmark {

namespace {

auto
BuildKeySet() -> std::unordered_set<std::string>
{
	// Same hashing as Steps::GenerateChartKey: SHA-1 of the preimage, in
	// lowercase hex. The catalog prepends the "X" itself.
	const Sha1HexFn sha1Hex = [](const std::string& bytes) {
		return BinaryToHex(CryptManager::GetSHA1ForString(bytes));
	};

	const auto charts = buildCatalog(sha1Hex);
	std::unordered_set<std::string> keys;
	keys.reserve(charts.size());
	for (const auto& chart : charts) {
		keys.insert(chart.chartKey);
	}
	return keys;
}

} // namespace

auto
BenchmarkKeys() -> const std::unordered_set<std::string>&
{
	// Initialization of a function-local static is thread-safe; later calls
	// only read an immutable set.
	static const std::unordered_set<std::string> keys = BuildKeySet();
	return keys;
}

auto
BenchmarkKeyCount() -> std::size_t
{
	return BenchmarkKeys().size();
}

auto
IsBenchmarkChart(const std::string& chartKey) -> bool
{
	return BenchmarkKeys().count(chartKey) != 0U;
}

} // namespace Benchmark
