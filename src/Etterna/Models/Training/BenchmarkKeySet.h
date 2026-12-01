#ifndef BENCHMARK_KEY_SET_H
#define BENCHMARK_KEY_SET_H

#include <cstddef>
#include <string>
#include <unordered_set>

namespace Benchmark {

/** The chart keys of every benchmark practice chart.
 *
 * The set is built on first use from the catalog with the engine's own chart
 * key hashing, and is immutable afterwards. Every function here may be called
 * from any thread. */
auto
BenchmarkKeys() -> const std::unordered_set<std::string>&;

auto
BenchmarkKeyCount() -> std::size_t;

/** True when chartKey is the key of a benchmark chart. Average O(1) and
 * lock-free once the set exists. A chart is a benchmark chart by its key alone,
 * never by the folder or pack it sits in. */
auto
IsBenchmarkChart(const std::string& chartKey) -> bool;

} // namespace Benchmark

#endif
