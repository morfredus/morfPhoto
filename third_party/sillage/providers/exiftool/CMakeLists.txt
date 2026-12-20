# Provider: ExifTool. The pure part (arguments, guards, reading and mapping of the answer) is testable
# anywhere; the session runs the process (-stay_open). Standard C++ plus the vendored JSON parser and the
# operating system's process API, never Qt.
add_library(sillage_exiftool STATIC src/exiftool.cpp src/session.cpp)
# The process is the one platform-specific piece: two small files, the same interface.
if(WIN32)
    target_sources(sillage_exiftool PRIVATE src/process_win.cpp)
else()
    target_sources(sillage_exiftool PRIVATE src/process_posix.cpp)
endif()
add_library(sillage::exiftool ALIAS sillage_exiftool)
target_include_directories(sillage_exiftool PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
# text.h (trim, number parsing) is shared with the sidecar provider: same rules, one implementation.
target_link_libraries(sillage_exiftool PUBLIC sillage::core sillage::sidecars PRIVATE nlohmann_json_vendored)
