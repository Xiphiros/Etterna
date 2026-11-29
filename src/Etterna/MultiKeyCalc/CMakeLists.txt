find_program(CARGO_EXECUTABLE cargo REQUIRED)

set(MULTIKEY_RUST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/rust")
set(MULTIKEY_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/multikey_rust")
set(MULTIKEY_ETT_NATIVE_DIR
    "${MULTIKEY_RUST_DIR}/crates/leoblack-ett/native")

if(MSVC)
    set(MULTIKEY_FFI_LIB "${MULTIKEY_RUST_TARGET_DIR}/release/multikey_ffi.lib")
else()
    set(MULTIKEY_FFI_LIB "${MULTIKEY_RUST_TARGET_DIR}/release/libmultikey_ffi.a")
endif()

file(GLOB_RECURSE MULTIKEY_RUST_SOURCES CONFIGURE_DEPENDS
    "${MULTIKEY_RUST_DIR}/Cargo.toml"
    "${MULTIKEY_RUST_DIR}/Cargo.lock"
    "${MULTIKEY_RUST_DIR}/crates/*/Cargo.toml"
    "${MULTIKEY_RUST_DIR}/crates/*/src/*.rs"
)

add_custom_command(
    OUTPUT "${MULTIKEY_FFI_LIB}"
    COMMAND "${CARGO_EXECUTABLE}" build --release --locked --offline
        --manifest-path "${MULTIKEY_RUST_DIR}/Cargo.toml"
        --target-dir "${MULTIKEY_RUST_TARGET_DIR}"
        -p multikey_ffi
    DEPENDS ${MULTIKEY_RUST_SOURCES}
    COMMENT "Building multikey_ffi Rust static library (offline)"
    VERBATIM
)

add_custom_target(multikey_ffi_build DEPENDS "${MULTIKEY_FFI_LIB}")

add_library(multikey_ffi STATIC IMPORTED GLOBAL)
set_target_properties(multikey_ffi PROPERTIES
    IMPORTED_LOCATION "${MULTIKEY_FFI_LIB}"
)
add_dependencies(multikey_ffi multikey_ffi_build)

# Isolated target for standalone MinaCalc snapshots + musl math so flags never leak onto Etterna.
add_library(multikey_ett_native STATIC
    "${MULTIKEY_ETT_NATIVE_DIR}/minacalc_0723.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/minacalc_0740.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/minacalc_0750.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_common.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_erf.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_erff.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_exp.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_exp2.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_expf.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_log.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_log2.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_logf.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_pow.cpp"
    "${MULTIKEY_ETT_NATIVE_DIR}/musl_powf.cpp"
)
target_include_directories(multikey_ett_native PRIVATE "${MULTIKEY_ETT_NATIVE_DIR}")
target_compile_features(multikey_ett_native PRIVATE cxx_std_20)
target_compile_definitions(multikey_ett_native PRIVATE STANDALONE_CALC NDEBUG)
if(MSVC)
    target_compile_options(multikey_ett_native PRIVATE /U_DEBUG /fp:precise)
else()
    target_compile_options(multikey_ett_native PRIVATE -U_DEBUG -ffp-contract=off)
endif()

add_library(multikey_calc STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/MultiKeyCalc.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/MultiKeyCalc.cpp"
)
target_include_directories(multikey_calc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(multikey_calc PUBLIC cxx_std_20)
target_link_libraries(multikey_calc PUBLIC multikey_ffi multikey_ett_native)
if(WIN32)
    target_link_libraries(multikey_calc PUBLIC ws2_32 userenv bcrypt ntdll)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(multikey_calc PUBLIC dl m)
endif()
