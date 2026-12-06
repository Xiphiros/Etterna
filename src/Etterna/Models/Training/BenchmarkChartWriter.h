#ifndef BENCHMARK_CHART_WRITER_H
#define BENCHMARK_CHART_WRITER_H

#include "BenchmarkCatalog.h"

#include <string>
#include <vector>

/* Writes the text of a benchmark chart file (.sm). This unit includes only the
 * C++ standard library and BenchmarkCatalog.h. */
namespace Benchmark {

/** The texts a chart file carries besides its title and notes. Nothing here is
 * defaulted to a name: the caller chooses what players see. */
struct ChartFileOptions
{
	std::string artist;
	std::string credit;
	/** Audio file name, relative to the chart's folder. */
	std::string musicFile;
	/** The description line of the #NOTES block. */
	std::string description;
	/** A difficulty name the engine knows, such as "Challenge". */
	std::string difficulty = "Challenge";
	int meter = 1;
};

/** The note rows of a chart as the .sm notes body: bars of rowsPerBar rows,
 * one row per line, bars separated by a line holding ",", ending with a line
 * holding ";". Lines end with '\n'. Rows are written as given, so the head and
 * tail cells of a long note reach the file as the .sm format has them. */
auto
writeNoteRows(const std::vector<std::string>& rows) -> std::string;

/** The complete .sm text of one constant-tempo chart: header tags and one
 * #NOTES block of type dance-single.
 *
 * Each text gets a '\' before every '\', ':', ';' and '#', so it reads back
 * unchanged; a line break cannot be escaped and is written as a space. A chart
 * without a layout is written with no rows. The output is the same on every
 * platform and locale. */
auto
writeChartFile(const std::string& title,
			   int bpm,
			   const std::vector<std::string>& rows,
			   const ChartFileOptions& options) -> std::string;

/** As above, with the #NOTES block of the given steps type, for example
 * "kb7-single". The rows must be as wide as the steps type has columns. */
auto
writeChartFile(const std::string& title,
			   int bpm,
			   const std::vector<std::string>& rows,
			   const ChartFileOptions& options,
			   const std::string& stepsType) -> std::string;

/** The chart file of a catalog chart, with the steps type of its key mode. The
 * file of a four-key chart is the text of the first overload. */
auto
writeChartFile(const Chart& chart, const ChartFileOptions& options)
  -> std::string;

} // namespace Benchmark

#endif
