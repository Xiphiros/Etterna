// Standalone C++20 ASan+UBSan test for CheckEnum stack neutrality and
// LunaScoreManager::SortSSRsForGame argument handling against real Lua 5.1.

#include "lua.hpp"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#define GLOBAL_H
#define ENUM_HELPER_H
#define LUA_MANAGER_H
#define RAGE_UTIL_H

#define unlikely(x) __builtin_expect(!!(x), 0)
#define FAIL_M(msg)                                                            \
	do {                                                                       \
		std::fprintf(stderr, "FAIL_M: %s\n", (msg).c_str());                   \
		std::abort();                                                          \
	} while (0)

namespace {

int g_scriptErrors = 0;
std::string g_lastScriptError;

auto
ssprintf(const char* fmt, ...) -> std::string
{
	va_list ap;
	va_start(ap, fmt);
	va_list apCopy;
	va_copy(apCopy, ap);
	const int n = std::vsnprintf(nullptr, 0, fmt, ap);
	va_end(ap);
	std::string out(n > 0 ? static_cast<size_t>(n) : 0, '\0');
	if (n > 0) {
		std::vsnprintf(out.data(), out.size() + 1, fmt, apCopy);
	}
	va_end(apCopy);
	return out;
}

auto
make_lower(const std::string& src) -> std::string
{
	std::string out = src;
	for (char& ch : out) {
		if (ch >= 'A' && ch <= 'Z') {
			ch = static_cast<char>(ch - ('A' - 'a'));
		}
	}
	return out;
}

} // namespace

class LuaReference
{
  public:
	int m_iReference = LUA_NOREF;
	void SetFromStack(lua_State* L)
	{
		m_iReference = luaL_ref(L, LUA_REGISTRYINDEX);
	}
	void PushSelf(lua_State* L) const
	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, m_iReference);
	}
	void Unset(lua_State* L)
	{
		if (m_iReference != LUA_NOREF) {
			luaL_unref(L, LUA_REGISTRYINDEX, m_iReference);
			m_iReference = LUA_NOREF;
		}
	}
};

namespace LuaHelpers {

auto
AbsIndex(lua_State* L, int iPos) -> int
{
	if (iPos < 0 && iPos > LUA_REGISTRYINDEX) {
		iPos = lua_gettop(L) + iPos + 1;
	}
	return iPos;
}

void
Push(lua_State* L, const std::string& s)
{
	lua_pushlstring(L, s.data(), s.size());
}

void
Pop(lua_State* L, std::string& out)
{
	size_t len = 0;
	const char* ptr = lua_tolstring(L, -1, &len);
	out.assign(ptr != nullptr ? ptr : "", ptr != nullptr ? len : 0);
	lua_pop(L, 1);
}

void
ReportScriptError(const std::string& s)
{
	++g_scriptErrors;
	g_lastScriptError = s;
}

void
PushValueFunc(lua_State* L, int iArgs)
{
	lua_pushcclosure(L, [](lua_State*) -> int { return 0; }, iArgs);
}

} // namespace LuaHelpers

namespace Enum {
void
SetMetatable(lua_State* L,
			 LuaReference& EnumTable,
			 LuaReference& EnumIndexTable,
			 const char* szName);
} // namespace Enum

#include "../src/Etterna/Models/Misc/EnumHelper.cpp"

namespace {

int g_failures = 0;

void
Check(bool cond, const std::string& msg)
{
	if (!cond) {
		++g_failures;
		std::fprintf(stderr, "[FAIL] %s\n", msg.c_str());
	}
}

constexpr int kNumSkillsets = 8;
constexpr int kSkillsetInvalid = 8;
const char* kSkillsetNames[kNumSkillsets] = {
	"Overall", "Stream",	"Jumpstream", "Handstream",
	"Stamina", "JackSpeed", "Chordjack",  "Technical",
};

// Mirrors LuaXType(Skillset) table layout in EnumHelper.h.
auto
BuildSkillsetTable(lua_State* L) -> LuaReference
{
	lua_newtable(L);
	for (int i = 0; i < kNumSkillsets; ++i) {
		const std::string name = kSkillsetNames[i];
		lua_pushstring(L, ("Skillset_" + name).c_str());
		lua_pushnumber(L, i);
		lua_rawset(L, -3);

		const std::string lower = make_lower(name);
		lua_pushstring(L, lower.c_str());
		lua_pushnumber(L, i);
		lua_rawset(L, -3);

		lua_pushnumber(L, i);
		lua_rawseti(L, -2, i);
	}
	LuaReference ref;
	ref.SetFromStack(L);
	return ref;
}

} // namespace

namespace {

void
TestCheckEnumStackNeutrality(lua_State* L, LuaReference& table)
{
	auto runCase = [&](const char* input,
					   int expected,
					   bool allowInvalid,
					   bool allowAnything,
					   const char* label) {
		lua_settop(L, 0);
		if (input != nullptr) {
			lua_pushstring(L, input);
		} else {
			lua_pushnil(L);
		}
		const int topBefore = lua_gettop(L);
		const int got = CheckEnum(L,
								  table,
								  1,
								  kSkillsetInvalid,
								  "Skillset",
								  allowInvalid,
								  allowAnything);
		const int topAfter = lua_gettop(L);
		Check(got == expected,
			  ssprintf("%s: expected enum %d, got %d", label, expected, got));
		Check(topAfter == topBefore,
			  ssprintf("%s: CheckEnum leaked %d stack slot(s) "
					   "(before=%d, after=%d, top=%s)",
					   label,
					   topAfter - topBefore,
					   topBefore,
					   topAfter,
					   luaL_typename(L, -1)));
	};

	runCase("Skillset_Overall", 0, false, false, "exact Skillset_Overall");
	runCase("Skillset_Stream", 1, false, false, "exact Skillset_Stream");
	runCase("overall", 0, false, false, "lowercase overall");
	runCase("stream", 1, false, false, "lowercase stream");
	runCase("Overall", 0, false, false, "case-insensitive Overall");
	runCase("Stream", 1, false, false, "case-insensitive Stream");
	runCase("Jumpstream", 2, false, false, "case-insensitive Jumpstream");
	runCase("JackSpeed", 5, false, false, "case-insensitive JackSpeed");
	runCase("OVERALL", 0, false, false, "uppercase OVERALL");
	runCase("StReAm", 1, false, false, "mixed-case StReAm");
	runCase(nullptr, kSkillsetInvalid, true, false, "nil with bAllowInvalid");

	g_scriptErrors = 0;
	runCase("NotASkillset",
			kSkillsetInvalid,
			false,
			true,
			"invalid string with bAllowAnything");
	Check(g_scriptErrors == 1, "invalid string reports one script error");

	// Non-string with bAllowAnything must also preserve stack height.
	lua_settop(L, 0);
	lua_newtable(L);
	const int topBeforeTbl = lua_gettop(L);
	const int gotTbl =
	  CheckEnum(L, table, 1, kSkillsetInvalid, "Skillset", false, true);
	Check(gotTbl == kSkillsetInvalid,
		  "table with bAllowAnything returns invalid");
	Check(lua_gettop(L) == topBeforeTbl,
		  ssprintf("table with bAllowAnything leaked %d slot(s)",
				   lua_gettop(L) - topBeforeTbl));

	// Negative index lookup on case-insensitive input.
	lua_settop(L, 0);
	lua_pushinteger(L, 42);
	lua_pushstring(L, "Overall");
	lua_pushboolean(L, 0);
	const int gotNeg =
	  CheckEnum(L, table, -2, kSkillsetInvalid, "Skillset", false, false);
	Check(gotNeg == 0, "negative index Overall resolves to 0");
	Check(
	  lua_gettop(L) == 3,
	  ssprintf("negative index Overall leaked %d slot(s)", lua_gettop(L) - 3));
	Check(lua_tointeger(L, 1) == 42 && lua_isboolean(L, 3) &&
			lua_toboolean(L, 3) == 0,
		  "negative index Overall preserves surrounding stack slots");
}

} // namespace

namespace {

void
TestCheckEnumBoundedProperty(lua_State* L, LuaReference& table)
{
	std::mt19937 rng(0x0820CAFEu);
	constexpr int kNumRuns = 1000;
	for (int run = 0; run < kNumRuns; ++run) {
		lua_settop(L, 0);
		const int prefix = static_cast<int>(rng() % 5);
		for (int p = 0; p < prefix; ++p) {
			lua_pushinteger(L, 100 + p);
		}
		const int ssIdx = static_cast<int>(rng() % kNumSkillsets);
		const int kind = static_cast<int>(rng() % 5);
		int expected = ssIdx;
		bool allowAnything = false;
		std::string inputDesc;
		if (kind == 0) {
			const std::string exact =
			  std::string("Skillset_") + kSkillsetNames[ssIdx];
			lua_pushstring(L, exact.c_str());
			inputDesc = exact;
		} else if (kind == 1) {
			std::string mutated = kSkillsetNames[ssIdx];
			for (char& ch : mutated) {
				if ((rng() & 1u) != 0u) {
					if (ch >= 'a' && ch <= 'z') {
						ch = static_cast<char>(ch - ('a' - 'A'));
					}
				} else if (ch >= 'A' && ch <= 'Z') {
					ch = static_cast<char>(ch + ('a' - 'A'));
				}
			}
			lua_pushstring(L, mutated.c_str());
			inputDesc = mutated;
		} else if (kind == 2) {
			lua_pushnumber(L, ssIdx);
			inputDesc = ssprintf("num(%d)", ssIdx);
		} else if (kind == 3) {
			lua_pushstring(L, make_lower(kSkillsetNames[ssIdx]).c_str());
			inputDesc = make_lower(kSkillsetNames[ssIdx]);
		} else {
			lua_pushstring(L, "BogusSkillset");
			expected = kSkillsetInvalid;
			allowAnything = true;
			inputDesc = "BogusSkillset";
		}
		const int pos = prefix + 1;
		const int topBefore = lua_gettop(L);
		const int got = CheckEnum(
		  L, table, pos, kSkillsetInvalid, "Skillset", false, allowAnything);
		const int topAfter = lua_gettop(L);
		if (got != expected || topAfter != topBefore) {
			Check(false,
				  ssprintf("property counterexample run=%d prefix=%d input=%s "
						   "got=%d expected=%d topBefore=%d topAfter=%d",
						   run,
						   prefix,
						   inputDesc.c_str(),
						   got,
						   expected,
						   topBefore,
						   topAfter));
			return;
		}
	}
}

} // namespace

namespace {

struct SortCallRecord
{
	int skillset = -1;
	bool isInverse = false;
	int topDelta = 0;
};

LuaReference* g_activeTable = nullptr;
SortCallRecord g_lastCall{};

auto
LuaSortSSRsForGame(lua_State* L) -> int
{
	const int argc = lua_gettop(L);
	const bool isInverse =
	  (argc >= 2) && lua_isboolean(L, 2) && (lua_toboolean(L, 2) != 0);
	const int topBefore = lua_gettop(L);
	const int ss = CheckEnum(
	  L, *g_activeTable, 1, kSkillsetInvalid, "Skillset", false, false);
	const int topAfter = lua_gettop(L);
	g_lastCall = { ss, isInverse, topAfter - topBefore };
	return 0;
}

void
TestSortSSRsForGameBehavior(lua_State* L, LuaReference& table)
{
	g_activeTable = &table;
	lua_pushcfunction(L, LuaSortSSRsForGame);
	lua_setglobal(L, "SortSSRsForGame");

	struct Case
	{
		const char* script;
		int expectedSS;
		bool expectedInverse;
		const char* label;
	};
	const Case cases[] = {
		{ "SortSSRsForGame('Overall')", 0, false, "1-arg Overall" },
		{ "SortSSRsForGame('Stream')", 1, false, "1-arg Stream" },
		{ "SortSSRsForGame('Skillset_Overall')", 0, false, "1-arg exact" },
		{ "SortSSRsForGame('Overall', nil)", 0, false, "2-arg nil" },
		{ "SortSSRsForGame('Overall', false)", 0, false, "2-arg false" },
		{ "SortSSRsForGame('Overall', true)", 0, true, "2-arg true" },
		{ "SortSSRsForGame('Stream', true)", 1, true, "2-arg Stream true" },
		{ "SortSSRsForGame('Overall', {})", 0, false, "2-arg table" },
		{ "SortSSRsForGame('Overall', 'true')", 0, false, "2-arg string" },
		{ "SortSSRsForGame('Overall', 1)", 0, false, "2-arg number" },
	};
	for (const auto& c : cases) {
		lua_settop(L, 0);
		g_lastCall = {};
		const int status = luaL_dostring(L, c.script);
		Check(status == 0,
			  ssprintf("%s: lua error: %s",
					   c.label,
					   status != 0 ? lua_tostring(L, -1) : ""));
		Check(g_lastCall.skillset == c.expectedSS,
			  ssprintf("%s: skillset expected %d got %d",
					   c.label,
					   c.expectedSS,
					   g_lastCall.skillset));
		Check(g_lastCall.isInverse == c.expectedInverse,
			  ssprintf("%s: isInverse expected %d got %d",
					   c.label,
					   static_cast<int>(c.expectedInverse),
					   static_cast<int>(g_lastCall.isInverse)));
		Check(g_lastCall.topDelta == 0,
			  ssprintf("%s: stack delta after CheckEnum=%d (expected 0)",
					   c.label,
					   g_lastCall.topDelta));
		Check(lua_gettop(L) == 0,
			  ssprintf("%s: post-call stack top=%d (expected 0)",
					   c.label,
					   lua_gettop(L)));
	}
	g_activeTable = nullptr;
}

void
TestSortSSRsForGameSourceContract()
{
	std::ifstream in("src/Etterna/Singletons/ScoreManager.cpp");
	std::ostringstream ss;
	ss << in.rdbuf();
	const std::string src = ss.str();
	Check(!src.empty(), "ScoreManager.cpp readable from repo root");
	const auto fnPos = src.find("SortSSRsForGame(T* p, lua_State* L)");
	const auto nextPos = src.find("SortSSRsByPercentForGame(", fnPos);
	Check(fnPos != std::string::npos && nextPos != std::string::npos,
		  "LunaScoreManager::SortSSRsForGame located");
	if (fnPos == std::string::npos || nextPos == std::string::npos) {
		return;
	}
	const std::string body = src.substr(fnPos, nextPos - fnPos);
	const auto boolPos = body.find("lua_isboolean(L, 2)");
	const auto enumPos = body.find("Enum::Check<Skillset>(L, 1)");
	Check(boolPos != std::string::npos,
		  "SortSSRsForGame checks lua_isboolean(L, 2)");
	Check(enumPos != std::string::npos,
		  "SortSSRsForGame calls Enum::Check<Skillset>(L, 1)");
	Check(boolPos != std::string::npos && enumPos != std::string::npos &&
			boolPos < enumPos,
		  "SortSSRsForGame reads arg 2 before Enum::Check<Skillset>(L, 1)");
	Check(
	  body.find("SortTopSSRPtrsForGame(ss, ActiveProfileId(), isInverse)") !=
		std::string::npos,
	  "SortSSRsForGame forwards isInverse to SortTopSSRPtrsForGame");
	Check(body.find("return 0;") != std::string::npos,
		  "SortSSRsForGame returns 0 Lua values");
}

} // namespace

int
main()
{
	lua_State* L = luaL_newstate();
	Check(L != nullptr, "luaL_newstate succeeded");
	if (L != nullptr) {
		LuaReference table = BuildSkillsetTable(L);
		TestCheckEnumStackNeutrality(L, table);
		TestCheckEnumBoundedProperty(L, table);
		TestSortSSRsForGameBehavior(L, table);
		table.Unset(L);
		lua_close(L);
	}
	TestSortSSRsForGameSourceContract();
	if (g_failures != 0) {
		std::fprintf(stderr, "[FAIL] %d check(s) failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("[ OK ] test_enum_check_stack: all checks passed\n");
	return EXIT_SUCCESS;
}
