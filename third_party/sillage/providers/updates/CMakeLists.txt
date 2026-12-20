# Provider: what a new-version check needs apart from the network: comparing versions and reading the list of
# releases GitHub answers. Standard C++ (the request itself belongs to the application), tested without any network.
add_library(sillage_updates STATIC src/updates.cpp)
add_library(sillage::updates ALIAS sillage_updates)
target_include_directories(sillage_updates PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_updates PUBLIC sillage::core PRIVATE nlohmann_json_vendored)
