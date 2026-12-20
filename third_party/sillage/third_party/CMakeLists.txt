# Vendored dependencies (see THIRD_PARTY_NOTICES.md).
# SYSTEM: warnings coming from these headers are not ours to fix.
add_library(nlohmann_json_vendored INTERFACE)
target_include_directories(nlohmann_json_vendored SYSTEM INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/nlohmann-json/include
)

# SQLite, compiled with the project: a package then needs no SQLite installed, and every platform runs the same
# version. No dynamic extension loading (nothing here needs it, and it drops the dependency on libdl). Its own
# warnings are silenced (-w): the file is not ours.
find_package(Threads REQUIRED)
# A host that already links SQLite in the same process (morfPhoto, through Qt) asks for the system copy: two copies of SQLite
# in one process each drop the other's POSIX file locks when a connection closes, which corrupts the locking of a shared base.
option(SILLAGE_SYSTEM_SQLITE "Use the SQLite of the system instead of the one compiled with the project" OFF)
if(SILLAGE_SYSTEM_SQLITE)
    find_package(SQLite3 REQUIRED)
    add_library(sillage_sqlite3 INTERFACE)
    # CMake 4 renamed the imported target; the old name still exists on older CMake.
    if(TARGET SQLite3::SQLite3)
        target_link_libraries(sillage_sqlite3 INTERFACE SQLite3::SQLite3 Threads::Threads)
    else()
        target_link_libraries(sillage_sqlite3 INTERFACE SQLite::SQLite3 Threads::Threads)
    endif()
else()
    add_library(sillage_sqlite3 STATIC sqlite/sqlite3.c)
    target_include_directories(sillage_sqlite3 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/sqlite)
    target_compile_definitions(sillage_sqlite3 PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_THREADSAFE=1)
    target_compile_options(sillage_sqlite3 PRIVATE $<$<C_COMPILER_ID:GNU,Clang>:-w>)
    target_link_libraries(sillage_sqlite3 PUBLIC Threads::Threads $<$<NOT:$<PLATFORM_ID:Windows>>:m>)
endif()
