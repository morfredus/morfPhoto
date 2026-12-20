# Provider: reads a columnar JSON dataset (the form published by morfPhoto).
# It depends on the core and on the vendored JSON parser, never on Qt.
add_library(sillage_json_dataset STATIC src/json_dataset.cpp)
add_library(sillage::json_dataset ALIAS sillage_json_dataset)
target_include_directories(sillage_json_dataset PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_json_dataset PUBLIC sillage::core PRIVATE nlohmann_json_vendored)
