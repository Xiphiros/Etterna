#ifndef PRIVATE_CHART_ROOT_H
#define PRIVATE_CHART_ROOT_H

#include <string>

namespace Benchmark {

/** The virtual-filesystem directory that holds the built-in benchmark charts,
 * one folder per chart.
 *
 * It is not a songs root: no folder scan visits it, so a chart under it
 * reaches the engine only through SongManager's private-song path, never as a
 * pack. Every chart folder sits directly below it, which keeps at least three
 * path parts in a chart directory, as Song::FinalizeLoading requires. The
 * leading and trailing slashes match the form in which Song stores its
 * directory. */
inline const std::string kPrivateChartRoot = "/Cache/Training/";

} // namespace Benchmark

#endif
