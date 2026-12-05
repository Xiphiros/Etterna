#include "BenchmarkChartWriter.h"

#include <cstddef>

namespace Benchmark {

namespace {

/* The engine reads .sm text with MsdFile, unescaping on: ':' splits a tag, ';'
 * ends it, a '#' with only blanks before it on its line starts a new tag, and
 * '\' makes the next character literal. A '\' before each keeps the text whole,
 * as the engine's SmEscape does; a line break cannot be escaped, so it becomes
 * a space. */
auto
smEscaped(const std::string& text) -> std::string
{
	std::string out;
	out.reserve(text.size());
	for (const auto c : text) {
		if (c == '\n' || c == '\r') {
			out += ' ';
			continue;
		}
		if (c == '\\' || c == ':' || c == ';' || c == '#') {
			out += '\\';
		}
		out += c;
	}
	return out;
}

} // namespace

auto
writeNoteRows(const std::vector<std::string>& rows) -> std::string
{
	std::string text;
	const auto rowWidth = rows.empty() ? size_t(0) : rows.front().size();
	text.reserve(rows.size() * (rowWidth + 1) + rows.size() / rowsPerBar * 2 +
				 2);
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
	return writeChartFile(title, bpm, rows, options, "dance-single");
}

auto
writeChartFile(const std::string& title,
			   int bpm,
			   const std::vector<std::string>& rows,
			   const ChartFileOptions& options,
			   const std::string& stepsType) -> std::string
{
	std::string text;
	text += "#TITLE:" + smEscaped(title) + ";\n";
	text += "#SUBTITLE:;\n";
	text += "#ARTIST:" + smEscaped(options.artist) + ";\n";
	text += "#CREDIT:" + smEscaped(options.credit) + ";\n";
	text += "#MUSIC:" + smEscaped(options.musicFile) + ";\n";
	text += "#OFFSET:0.000000;\n";
	text += "#SAMPLESTART:0.000;\n";
	text += "#SAMPLELENGTH:10.000;\n";
	text += "#SELECTABLE:YES;\n";
	text += "#BPMS:0.000=" + std::to_string(bpm) + ".000;\n";
	text += "#STOPS:;\n\n";
	text += "#NOTES:\n";
	text += "     " + smEscaped(stepsType) + ":\n";
	text += "     " + smEscaped(options.description) + ":\n";
	text += "     " + smEscaped(options.difficulty) + ":\n";
	text += "     " + std::to_string(options.meter) + ":\n";
	text += "     0.000,0.000,0.000,0.000,0.000:\n";
	text += writeNoteRows(rows);
	return text;
}

auto
writeChartFile(const Chart& chart, const ChartFileOptions& options)
  -> std::string
{
	// The catalog builds no rows for an unknown key mode, so the four-key type
	// written here only names an empty chart.
	const auto* keyMode = findKeyMode(chart.keyMode);
	return writeChartFile(chart.title,
						  chart.bpm,
						  chart.layout ? chart.layout->rows
									   : std::vector<std::string>{},
						  options,
						  keyMode != nullptr ? keyMode->stepsType
											 : std::string("dance-single"));
}

} // namespace Benchmark
