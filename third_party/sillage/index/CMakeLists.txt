# The indexing pass: walks the watched folders, reads what changed (ExifTool, sidecars) and writes the catalog.
# It only orchestrates the providers; each rule it applies is theirs. No Qt.
add_library(sillage_index STATIC src/indexer.cpp src/sha1.cpp)
add_library(sillage::index ALIAS sillage_index)
target_include_directories(sillage_index PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_index PUBLIC sillage::sqlite sillage::fs sillage::exiftool sillage::sidecars)
