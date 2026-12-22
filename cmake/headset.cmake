# Adds the headset (OpenXR) to ps2run. Included by the recompiler's CMakeLists.txt
# (patches/3-headset.patch).
get_filename_component(GGB_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Khronos' loader, linked in: it finds the headset's runtime when the game starts.
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_SYSTEM_JSONCPP OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
add_subdirectory("${GGB_ROOT}/third_party/openxr-sdk" "${CMAKE_BINARY_DIR}/openxr" EXCLUDE_FROM_ALL)

target_sources(ps2run PRIVATE "${GGB_ROOT}/src/xr.cpp" "${GGB_ROOT}/src/xr_input.cpp")
set_source_files_properties("${GGB_ROOT}/src/xr.cpp" "${GGB_ROOT}/src/xr_input.cpp" PROPERTIES INCLUDE_DIRECTORIES
    "${CMAKE_SOURCE_DIR}/host;${CMAKE_SOURCE_DIR}/pcsx2-gs/pcsx2;${CMAKE_SOURCE_DIR}/pcsx2-gs/3rdparty/vulkan/include;${GGB_ROOT}/third_party/openxr-sdk/include")
target_link_libraries(ps2run PRIVATE openxr_loader)

# Texture packs are PNG files. The static library where there is one, so that the
# headset needs none.
find_library(GGB_PNG NAMES libpng16.a libpng.a png16 png REQUIRED)
find_library(GGB_Z NAMES libz.a z REQUIRED)
target_link_libraries(ps2run PRIVATE "${GGB_PNG}" "${GGB_Z}" m)
