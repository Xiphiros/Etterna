#include "BenchmarkChartWriter.h"

#include <algorithm>
#include <cstddef>

namespace Benchmark {

namespace {

auto
replacedWithSpaces(std::string text, bool alsoColon) -> std::string
{
	std::replace_if(
	  text.begin(),
	  text.end(),
	  [alsoColon](char c) {
		  return c == ';' || c == '\n' || c == '\r' || (alsoColon && c == ':');
	  },
	  ' ');
	return text;
}

auto
tagValue(const std::string& text) -> std::string
{
	return replacedWithSpaces(text, false);
}

auto
notesField(const std::string& text) -> std::string
{
	return replacedWithSpaces(text, true);
}

} // namespace

auto
writeNoteRows(const std::vector<std::string>& rows) -> std::string
{
	std::string text;
	text.reserve(rows.size() * (columnCount + 1) +
				 rows.size() / rowsPerBar * 2 + 2);
	for (size_t i = 0; i < rows.size(); ++i) {
		if (i > 0 && i % rowsPerBar == 0) {
			text += ",\n";
		}
		text += rows[i];
		text += '\n';
	}
	text += ";\n";
	return text;
}

auto
writeChartFile(const std::string& title,
			   int bpm,
			   const std::vector<std::string>& rows,
			   const ChartFileOptions& options) -> std::string
{
	std::string text;
	text += "#TITLE:" + tagValue(title) + ";\n";
	text += "#SUBTITLE:;\n";
	text += "#ARTIST:" + tagValue(options.artist) + ";\n";
	text += "#CREDIT:" + tagValue(options.credit) + ";\n";
	text += "#MUSIC:" + tagValue(options.musicFile) + ";\n";
	text += "#OFFSET:0.000000;\n";
	text += "#SAMPLESTART:0.000;\n";
	text += "#SAMPLELENGTH:10.000;\n";
	text += "#SELECTABLE:YES;\n";
	text += "#BPMS:0.000=" + std::to_string(bpm) + ".000;\n";
	text += "#STOPS:;\n\n";
	text += "#NOTES:\n";
	text += "     dance-single:\n";
	text += "     " + notesField(options.description) + ":\n";
	text += "     " + notesField(options.difficulty) + ":\n";
	text += "     " + std::to_string(options.meter) + ":\n";
	text += "     0.000,0.000,0.000,0.000,0.000:\n";
	text += writeNoteRows(rows);
	return text;
}

auto
writeChartFile(const Chart& chart, const ChartFileOptions& options)
  -> std::string
{
	return writeChartFile(chart.title, chart.bpm, chart.layout->rows, options);
}

} // namespace Benchmark
