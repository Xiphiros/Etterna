add_library(ruleset_engine STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/RulesetEngine.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/RulesetEngine.cpp"
)
target_include_directories(ruleset_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(ruleset_engine PUBLIC cxx_std_20)
