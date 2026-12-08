#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MultiKeyCalc {

inline constexpr int kRateCount = 14;
inline constexpr int kAxisCount = 8;
inline constexpr float kMinRate = 0.7f;
inline constexpr float kRateStep = 0.1f;

// 7K Proj7k Spec v0.2.3 axis indices inside RateRatings::axes.
enum class Axis7K : int
{
	Jack = 0,
	Tech = 1,
	Speed = 2,
	Stamina = 3,
	LnGeneral = 4,
	LnTech = 5,
	Inverse = 6,
	Release = 7,
};

// 6K/7K/8K Prism axis indices inside RateRatings::axes.
enum class AxisPrism : int
{
	Chordstream = 0,
	Bracket = 1,
	Jack = 2,
	Tech = 3,
	Delay = 4,
	Ln = 5,
	Stream = 6,
	Chordjack = 7,
};

struct NoteEvent
{
	int32_t col = 0;
	double head_ms = 0.0;
	double tail_ms = 0.0;
	bool is_hold = false;
};

enum class CalcStatus : int32_t
{
	Unsupported = -1,
	Error = 0,
	Valid = 1,
};

struct RateRatings
{
	float overall = 0.0f;
	std::array<float, kAxisCount> axes{};
};

struct Sweep14Result
{
	bool valid = false;
	CalcStatus status = CalcStatus::Error;
	double ln_ratio = 0.0;
	std::array<RateRatings, kRateCount> rates{};
};

struct DanBadge
{
	bool has_value = false;
	double raw_level = 0.0;
	std::string symbol_key;
	std::string display_symbol;
	std::string modifier;
	std::string full_title;
	double clear_floor = 0.0;
};

struct DanEstimate
{
	bool valid = false;
	CalcStatus status = CalcStatus::Error;
	std::string category;
	double ln_ratio = 0.0;
	bool show_ln = false;
	double sunny_sr = 0.0;
	double ln_sr = 0.0;
	DanBadge regular_dan;
	std::optional<DanBadge> ln_dan;
};

int32_t
GetCalcVersion();

double
NormalizeOd(double od);

std::vector<NoteEvent>
SanitizeNotes(int32_t key_count, const std::vector<NoteEvent>& notes);

Sweep14Result
SweepMultiKey14Rates(int32_t key_count,
					 const std::vector<NoteEvent>& notes,
					 double od = -1.0);

std::optional<RateRatings>
EvalMultiKeySSR(int32_t key_count,
				const std::vector<NoteEvent>& notes,
				double rate,
				double od,
				double goal);

DanEstimate
EstimateDan(int32_t key_count,
			const std::vector<NoteEvent>& notes,
			double rate = 1.0,
			double od = -1.0);

} // namespace MultiKeyCalc
