# Provider: the photographic context of a folder (`.morfphoto.json`, contract morfphoto-context/2). Bytes in,
# structure out: no file access, no Qt.
add_library(sillage_context STATIC src/context.cpp)
add_library(sillage::context ALIAS sillage_context)
target_include_directories(sillage_context PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_context PUBLIC sillage::core PRIVATE nlohmann_json_vendored)
