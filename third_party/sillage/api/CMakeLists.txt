# The public interface: the typed Engine, its JSON dispatcher, and the C interface.
# Depends on the core and on the JSON dataset provider; the JSON parser stays out of the public headers.
add_library(sillage_api STATIC src/engine.cpp src/dispatch.cpp)
add_library(sillage::api ALIAS sillage_api)
target_include_directories(sillage_api PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(sillage_api PUBLIC sillage::core PRIVATE sillage::json_dataset nlohmann_json_vendored)

# The C interface as a shared library, for hosts written in other languages.
add_library(sillage_c SHARED src/c_api.cpp)
target_include_directories(sillage_c PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/c>)
target_link_libraries(sillage_c PRIVATE sillage::api)
set_target_properties(sillage_c PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
# No C++ runtime to ship next to it on Windows.
if(MINGW)
    # -static, not only libgcc and libstdc++: libwinpthread would remain, and a Python or C# host cannot find it.
    target_link_options(sillage_c PRIVATE -static)
endif()
