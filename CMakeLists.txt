cmake_minimum_required(VERSION 3.20)
project(simplat_ascii VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SFML 3 REQUIRED COMPONENTS Graphics Window System)

# F3: the monospace font used by the SFML glyph atlas is shipped in the repo and
# embedded into the binary at build time, so the viewer needs no system font and
# no runtime asset path. Generation is pure CMake (cmake/embed_font.cmake):
# no xxd/python/objcopy, i.e. no new dependency.
set(SIMPLAT_FONT_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/DejaVuSansMono.ttf")
set(SIMPLAT_FONT_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_font.cpp")
add_custom_command(
  OUTPUT "${SIMPLAT_FONT_GENERATED}"
  COMMAND ${CMAKE_COMMAND}
          -DASSET_FILE=${SIMPLAT_FONT_SOURCE}
          -DOUTPUT_FILE=${SIMPLAT_FONT_GENERATED}
          -DSOURCE_LABEL=assets/fonts/DejaVuSansMono.ttf
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_font.cmake"
  DEPENDS "${SIMPLAT_FONT_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_font.cmake"
  COMMENT "Embedding assets/fonts/DejaVuSansMono.ttf into simcore"
  VERBATIM)

add_library(simcore STATIC
  src/engine.cpp src/render.cpp src/settlement.cpp src/view.cpp src/mod_loader.cpp
  "${SIMPLAT_FONT_GENERATED}")
target_include_directories(simcore PUBLIC include)
target_link_libraries(simcore PUBLIC SFML::Graphics SFML::Window SFML::System)
target_compile_options(simcore PRIVATE -Wall -Wextra -Wpedantic)

# Discover native mods from mods/*/mod.toml. Each module is built as a shared
# plugin exporting sim_create_mod_v1/sim_destroy_mod_v1; the manifest's
# `library` key names the output (falling back to the directory name).
set(SIMPLAT_MOD_TARGETS)
file(GLOB SIMPLAT_MOD_MANIFESTS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/mods/*/mod.toml")
foreach(manifest_rel ${SIMPLAT_MOD_MANIFESTS})
  get_filename_component(mod_dir_rel "${manifest_rel}" DIRECTORY)
  get_filename_component(mod_name "${mod_dir_rel}" NAME)
  file(GLOB mod_sources "${CMAKE_CURRENT_SOURCE_DIR}/${mod_dir_rel}/*.cpp")
  if(NOT mod_sources)
    continue()
  endif()

  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/${manifest_rel}" library_line REGEX "^[ \t]*library[ \t]*=")
  set(library_name "${mod_name}")
  if(library_line)
    list(GET library_line 0 library_line)
    string(REGEX REPLACE "^[ \t]*library[ \t]*=[ \t]*\"?([^\"]*)\"?.*$" "\\1" library_name "${library_line}")
    string(STRIP "${library_name}" library_name)
  endif()

  set(mod_target "mod_${mod_name}")
  add_library(${mod_target} MODULE ${mod_sources})
  target_include_directories(${mod_target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_compile_options(${mod_target} PRIVATE -Wall -Wextra -Wpedantic)
  set_target_properties(${mod_target} PROPERTIES OUTPUT_NAME "${library_name}")
  if(APPLE)
    # Plugins resolve engine symbols from the exporting host executable.
    target_link_options(${mod_target} PRIVATE "-undefined" "dynamic_lookup")
  endif()
  list(APPEND SIMPLAT_MOD_TARGETS ${mod_target})
endforeach()

add_executable(simplat src/main.cpp)
target_link_libraries(simplat PRIVATE simcore)
target_compile_definitions(simplat PRIVATE
  SIMPLAT_MOD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/mods"
  SIMPLAT_MOD_LIB_DIR="${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(simplat PROPERTIES ENABLE_EXPORTS ON)
if(SIMPLAT_MOD_TARGETS)
  add_dependencies(simplat ${SIMPLAT_MOD_TARGETS})
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(simplat_smoke tests/smoke.cpp)
  target_link_libraries(simplat_smoke PRIVATE simcore)
  target_compile_definitions(simplat_smoke PRIVATE
    SIMPLAT_MOD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/mods"
    SIMPLAT_MOD_LIB_DIR="${CMAKE_CURRENT_BINARY_DIR}")
  set_target_properties(simplat_smoke PROPERTIES ENABLE_EXPORTS ON)
  if(SIMPLAT_MOD_TARGETS)
    add_dependencies(simplat_smoke ${SIMPLAT_MOD_TARGETS})
  endif()
  add_test(NAME simplat_smoke COMMAND simplat_smoke)

  # Multi-scale world grid regression: micro determinism, index helpers, macro
  # ASCII byte-identity golden, and v1 -> v2 snapshot migration.
  add_executable(simplat_grid_test tests/grid_test.cpp)
  target_link_libraries(simplat_grid_test PRIVATE simcore)
  target_compile_definitions(simplat_grid_test PRIVATE SIMPLAT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME simplat_grid_test COMMAND simplat_grid_test)

  # F2: block/climb/tool-tier logic, determinism, snapshot round-trip.
  add_executable(simplat_blocks_test tests/blocks_test.cpp)
  target_link_libraries(simplat_blocks_test PRIVATE simcore)
  add_test(NAME simplat_blocks_test COMMAND simplat_blocks_test)

  # F8: NEAT genome/speciation primitives, engine intent gates and mod snapshot.
  # The mod source is compiled into the test so its internals are reachable.
  add_executable(simplat_neat_test tests/neat_test.cpp mods/neat_brain/neat_brain.cpp)
  target_link_libraries(simplat_neat_test PRIVATE simcore)
  target_include_directories(simplat_neat_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/mods/neat_brain")
  target_compile_definitions(simplat_neat_test PRIVATE SIMPLAT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME simplat_neat_test COMMAND simplat_neat_test)

  # F2: SFML-free zoom state machine + offscreen micro-frame raster test.
  # Returns 77 (skipped) when no offscreen GL context is available.
  add_executable(simplat_view_test tests/view_test.cpp)
  target_link_libraries(simplat_view_test PRIVATE simcore)
  add_test(NAME simplat_view_test COMMAND simplat_view_test)
  set_tests_properties(simplat_view_test PROPERTIES SKIP_RETURN_CODE 77)

  # Reproducible perf harness for the perf report; not a timed ctest.
  add_executable(simplat_bench tests/bench.cpp)
  target_link_libraries(simplat_bench PRIVATE simcore)
endif()

install(TARGETS simplat simcore RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
