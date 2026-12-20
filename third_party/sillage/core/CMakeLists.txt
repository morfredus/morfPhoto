# The engine core: standard C++17, no dependency (never a Qt include).
add_library(sillage_core STATIC
    src/analysis.cpp
    src/context_rules.cpp
    src/dataset.cpp
    src/datetime.cpp
    src/text.cpp
    src/version.cpp
)
add_library(sillage::core ALIAS sillage_core)

target_include_directories(sillage_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_definitions(sillage_core PRIVATE SILLAGE_VERSION_STRING="${SILLAGE_VERSION_LINE}" SILLAGE_BUILD_STRING="${SILLAGE_BUILD}")
