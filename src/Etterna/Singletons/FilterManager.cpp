#include "Etterna/Globals/global.h"
#include "FilterManager.h"
#include "GameManager.h"

#include <cctype>

FilterManager* FILTERMAN = nullptr;

FilterManager::FilterManager()
{
	// filter stuff - mina
	FilterUpperBounds.fill(0);
	FilterLowerBounds.fill(0);

	// Register with Lua.
	{
		Lua* L = LUA->Get();
		lua_pushstring(L, "FILTERMAN");
		this->PushSelf(L);
		lua_settable(L, LUA_GLOBALSINDEX);
		LUA->Release(L);
	}
}

FilterManager::~FilterManager()
{
	// Unregister with Lua.
	LUA->UnsetGlobal("FILTERMAN");
}

float
FilterManager::GetFilter(Skillset ss, int bound)
{
	// Bound checking is done within the Lua binding
	if (bound == 0)
		return FilterLowerBounds.at(ss);

	return FilterUpperBounds.at(ss);
}

void
FilterManager::SetFilter(float v, Skillset ss, int bound)
{
	// Bound checking is done within the Lua binding
	if (bound == 0)
		FilterLowerBounds.at(ss) = v;
	else
		FilterUpperBounds.at(ss) = v;
}

// reset button for filters
void
FilterManager::ResetSSFilters()
{
	for (auto& val : FilterLowerBounds) {
		val = 0;
	}
	for (auto& val : FilterUpperBounds) {
		val = 0;
	}
}

void
FilterManager::ResetAllFilters()
{
	ResetSSFilters();
	ExclusiveFilter = false;
	HighestSkillsetsOnly = false;
	HighestDifficultyOnly = false;
	MinFilterRate = 1.F;
	MaxFilterRate = 1.F;
	FilterStepsType = StepsType_Invalid;
}

bool
FilterManager::AnyActiveNumericFilter() const
{
	for (const auto& val : FilterLowerBounds) {
		if (val > 0)
			return true;
	}
	for (const auto& val : FilterUpperBounds) {
		if (val > 0)
			return true;
	}
	return false;
}

// tmp filter stuff - mina
bool
FilterManager::AnyActiveFilter() const
{
	return FilterStepsType != StepsType_Invalid || AnyActiveNumericFilter();
}

// coords garb
// store x/y persistently by name

void
FilterManager::savepos(std::string name, int x, int y)
{
	watte[name].first = x;
	watte[name].second = y;
}

std::pair<int, int>
FilterManager::loadpos(std::string name)
{
	return watte[name];
}

// lua start
#include "Etterna/Models/Lua/LuaBinding.h"

class LunaFilterManager : public Luna<FilterManager>
{
  public:
	DEFINE_METHOD(AnyActiveFilter, AnyActiveFilter())
	static int SetSSFilter(T* p, lua_State* L)
	{
		// float v, Skillset ss, int bound
		int ss = IArg(2) - 1;
		if (ss < 0 || ss >= FilterManager::NUM_FILTERS) {
			luaL_error(
			  L, "Invalid skillset value %d in call to SetSSFilter", ss);
			return 0;
		}
		p->SetFilter(FArg(1), static_cast<Skillset>(IArg(2) - 1), IArg(3));
		return 0;
	}
	static int GetSSFilter(T* p, lua_State* L)
	{
		// Skillset ss, int bound
		int ss = IArg(1) - 1;
		if (ss < 0 || ss >= FilterManager::NUM_FILTERS) {
			luaL_error(
			  L, "Invalid skillset value %d in call to GetSSFilter", ss);
			lua_pushnumber(L, 0);
			return 1;
		}
		float f = p->GetFilter(static_cast<Skillset>(IArg(1) - 1), IArg(2));
		lua_pushnumber(L, f);
		return 1;
	}
	static int ResetSSFilters(T* p, lua_State* L)
	{
		p->ResetSSFilters();
		return 0;
	}
	static int ResetAllFilters(T* p, lua_State* L)
	{
		p->ResetAllFilters();
		return 0;
	}
	static int SetMaxFilterRate(T* p, lua_State* L)
	{
		float mfr = FArg(1);
		CLAMP(mfr, p->MinFilterRate, MAX_MUSIC_RATE);
		p->MaxFilterRate = mfr;
		return 0;
	}
	static int GetMaxFilterRate(T* p, lua_State* L)
	{
		lua_pushnumber(L, p->MaxFilterRate);
		return 1;
	}
	static int SetMinFilterRate(T* p, lua_State* L)
	{
		float mfr = FArg(1);
		CLAMP(mfr, MIN_MUSIC_RATE, p->MaxFilterRate);
		p->MinFilterRate = mfr;
		return 0;
	}
	static int GetMinFilterRate(T* p, lua_State* L)
	{
		lua_pushnumber(L, p->MinFilterRate);
		return 1;
	}
	static int ToggleFilterMode(T* p, lua_State* L)
	{
		p->ExclusiveFilter = !p->ExclusiveFilter;
		return 0;
	}
	static int GetFilterMode(T* p, lua_State* L)
	{
		lua_pushboolean(L, p->ExclusiveFilter);
		return 1;
	}
	static int ToggleHighestSkillsetsOnly(T* p, lua_State* L)
	{
		p->HighestSkillsetsOnly = !p->HighestSkillsetsOnly;
		return 0;
	}
	static int GetHighestSkillsetsOnly(T* p, lua_State* L)
	{
		lua_pushboolean(L, p->HighestSkillsetsOnly);
		return 1;
	}
	static int ToggleHighestDifficultyOnly(T* p, lua_State* L)
	{
		p->HighestDifficultyOnly = !p->HighestDifficultyOnly;
		return 0;
	}
	static int GetHighestDifficultyOnly(T* p, lua_State* L)
	{
		lua_pushboolean(L, p->HighestDifficultyOnly);
		return 1;
	}
	static int HelpImTrappedInAChineseFortuneCodingFactory(T* p, lua_State* L)
	{
		p->galaxycollapsed = BArg(1);
		return 0;
	}
	static int oopsimlazylol(T* p, lua_State* L)
	{
		lua_pushboolean(L, p->galaxycollapsed);
		return 1;
	}
	static int grabposx(T* p, lua_State* L)
	{
		lua_pushnumber(L, p->watte[SArg(1)].first);
		return 1;
	}
	static int grabposy(T* p, lua_State* L)
	{
		lua_pushnumber(L, p->watte[SArg(1)].second);
		return 1;
	}
	static int savepos(T* p, lua_State* L)
	{
		p->watte[SArg(1)].first = IArg(2);
		p->watte[SArg(1)].second = IArg(3);
		return 0;
	}
	static int GetFilteringCommonPacks(T* p, lua_State* L)
	{
		lua_pushboolean(L, p->filteringCommonPacks);
		return 1;
	}
	static int ToggleCommonPackFilter(T* p, lua_State* L)
	{
		p->filteringCommonPacks = !p->filteringCommonPacks;
		lua_pushboolean(L, p->filteringCommonPacks);
		return 1;
	}
	static auto ParseStepsTypeArg(lua_State* L, int idx) -> StepsType
	{
		if (lua_isnoneornil(L, idx)) {
			return StepsType_Invalid;
		}
		if (lua_type(L, idx) == LUA_TNUMBER) {
			const int raw = IArg(idx);
			return (raw >= 0 && raw < NUM_StepsType)
					 ? static_cast<StepsType>(raw)
					 : StepsType_Invalid;
		}
		if (lua_type(L, idx) == LUA_TSTRING) {
			std::string s = SArg(idx);
			if (s.empty() || s == "StepsType_Invalid") {
				return StepsType_Invalid;
			}
			const std::string prefix = "StepsType_";
			if (s.rfind(prefix, 0) == 0) {
				s.erase(0, prefix.size());
			}
			for (char& ch : s) {
				if (ch == '_') {
					ch = '-';
				} else {
					ch = static_cast<char>(
					  std::tolower(static_cast<unsigned char>(ch)));
				}
			}
			return GAMEMAN != nullptr ? GAMEMAN->StringToStepsType(s)
									  : StepsType_Invalid;
		}
		return StepsType_Invalid;
	}
	static int SetFilterStepsType(T* p, lua_State* L)
	{
		p->FilterStepsType = ParseStepsTypeArg(L, 1);
		return 0;
	}
	static int GetFilterStepsType(T* p, lua_State* L)
	{
		if (p->FilterStepsType == StepsType_Invalid) {
			lua_pushnil(L);
		} else {
			LuaHelpers::Push(L, p->FilterStepsType);
		}
		return 1;
	}
	static int SetKeyModeFilter(T* p, lua_State* L)
	{
		p->KeyModeFilter = ParseStepsTypeArg(L, 1);
		return 0;
	}
	static int GetKeyModeFilter(T* p, lua_State* L)
	{
		if (p->KeyModeFilter == StepsType_Invalid) {
			lua_pushnil(L);
		} else {
			LuaHelpers::Push(L, p->KeyModeFilter);
		}
		return 1;
	}

	LunaFilterManager()
	{
		ADD_METHOD(SetSSFilter);
		ADD_METHOD(GetSSFilter);
		ADD_METHOD(ResetSSFilters);
		ADD_METHOD(ResetAllFilters);
		ADD_METHOD(AnyActiveFilter);
		ADD_METHOD(SetMaxFilterRate);
		ADD_METHOD(GetMaxFilterRate);
		ADD_METHOD(SetMinFilterRate);
		ADD_METHOD(GetMinFilterRate);
		ADD_METHOD(ToggleFilterMode);
		ADD_METHOD(GetFilterMode);
		ADD_METHOD(ToggleHighestSkillsetsOnly);
		ADD_METHOD(GetHighestSkillsetsOnly);
		ADD_METHOD(ToggleHighestDifficultyOnly);
		ADD_METHOD(GetHighestDifficultyOnly);
		ADD_METHOD(HelpImTrappedInAChineseFortuneCodingFactory);
		ADD_METHOD(oopsimlazylol);
		ADD_METHOD(grabposx);
		ADD_METHOD(grabposy);
		ADD_METHOD(GetFilteringCommonPacks);
		ADD_METHOD(ToggleCommonPackFilter);
		ADD_METHOD(SetFilterStepsType);
		ADD_METHOD(GetFilterStepsType);
		ADD_METHOD(SetKeyModeFilter);
		ADD_METHOD(GetKeyModeFilter);
	}
};

LUA_REGISTER_CLASS(FilterManager)
// lua end
