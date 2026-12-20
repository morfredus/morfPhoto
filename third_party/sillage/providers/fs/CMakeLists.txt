# Provider: walking the watched folders (standard C++17, no Qt). Finds the images and the sidecar files, and
# answers "is this path under an allowed root" and "is this folder reachable". It reads no content.
find_package(Threads REQUIRED)
add_library(sillage_fs STATIC src/scanner.cpp)
add_library(sillage::fs ALIAS sillage_fs)
target_include_directories(sillage_fs PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_fs PUBLIC sillage::sidecars Threads::Threads)
