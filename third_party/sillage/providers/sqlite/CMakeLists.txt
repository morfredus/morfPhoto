# Provider: the catalog database, in the same SQLite schema as morfPhoto (version 8), so a base made by
# morfPhoto can be read as it is and a base made here can be read by morfPhoto. Uses the SQLite compiled with the
# project (third_party/sqlite), never Qt.
add_library(sillage_sqlite STATIC src/database.cpp src/schema.cpp src/load_dataset.cpp src/catalog.cpp
    src/basecommon.cpp src/digikam.cpp src/darktablelib.cpp src/lightroom.cpp)
add_library(sillage::sqlite ALIAS sillage_sqlite)
target_include_directories(sillage_sqlite PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sillage_sqlite PUBLIC sillage::core sillage::sidecars sillage::exiftool sillage::fs sillage::context
    PRIVATE sillage_sqlite3 nlohmann_json_vendored)
