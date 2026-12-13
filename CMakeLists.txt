cmake_minimum_required(VERSION 3.20)
project(simplat VERSION 1.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Build the React/Vite client together with the native executable when Node is available.
find_program(NPM_EXECUTABLE npm)
if(NPM_EXECUTABLE)
  set(SIMPLAT_WEB_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/web-dist")
  add_custom_command(
    OUTPUT "${SIMPLAT_WEB_BUILD_DIR}/index.html"
    COMMAND ${CMAKE_COMMAND} -E env "SIMPLAT_WEB_OUT_DIR=${SIMPLAT_WEB_BUILD_DIR}" ${NPM_EXECUTABLE} ci --no-audit --no-fund
    COMMAND ${CMAKE_COMMAND} -E env "SIMPLAT_WEB_OUT_DIR=${SIMPLAT_WEB_BUILD_DIR}" ${NPM_EXECUTABLE} run build
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/web"
    DEPENDS web/package.json web/package-lock.json web/vite.config.js web/index.html
            web/src/main.jsx web/src/style.css
    COMMENT "Building React Web Observatory (Vite)"
    VERBATIM)
  add_custom_target(simplat_web_assets DEPENDS "${SIMPLAT_WEB_BUILD_DIR}/index.html")
else()
  set(SIMPLAT_WEB_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/web/dist")
  message(WARNING "npm not found: run 'cd web && npm ci && npm run build' before using --web")
endif()

add_library(simcore STATIC src/engine.cpp src/render.cpp src/mod_loader.cpp src/view.cpp src/web.cpp src/web_security.cpp)
target_include_directories(simcore PUBLIC include)
target_compile_definitions(simcore PRIVATE SIMPLAT_WEB_DIR="${SIMPLAT_WEB_BUILD_DIR}")
target_compile_options(simcore PRIVATE -Wall -Wextra -Wpedantic)
add_library(mod_recurrent_brain MODULE mods/recurrent_brain/recurrent_brain.cpp)
target_include_directories(mod_recurrent_brain PRIVATE include mods/recurrent_brain)
target_compile_options(mod_recurrent_brain PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(mod_recurrent_brain PROPERTIES OUTPUT_NAME recurrent_brain)
if(APPLE)
  target_link_options(mod_recurrent_brain PRIVATE "-undefined" "dynamic_lookup")
endif()
add_executable(simplat src/main.cpp)
target_link_libraries(simplat PRIVATE simcore)
target_compile_definitions(simplat PRIVATE
  SIMPLAT_MOD_DIR="${CMAKE_CURRENT_SOURCE_DIR}/mods"
  SIMPLAT_MOD_LIB_DIR="${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(simplat PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(simplat mod_recurrent_brain)
if(TARGET simplat_web_assets)
  add_dependencies(simplat simplat_web_assets)
endif()
include(CTest)
if(BUILD_TESTING)
  add_executable(simplat_smoke tests/smoke.cpp)
  target_link_libraries(simplat_smoke PRIVATE simcore)
  add_test(NAME simplat_smoke COMMAND simplat_smoke)
  add_executable(simplat_recurrent_test tests/recurrent_test.cpp mods/recurrent_brain/recurrent_brain.cpp)
  target_include_directories(simplat_recurrent_test PRIVATE mods/recurrent_brain)
  target_link_libraries(simplat_recurrent_test PRIVATE simcore)
  add_test(NAME simplat_recurrent_test COMMAND simplat_recurrent_test)
  add_executable(simplat_web_security_test tests/web_security_test.cpp)
  target_link_libraries(simplat_web_security_test PRIVATE simcore)
  add_test(NAME simplat_web_security_test COMMAND simplat_web_security_test)
  add_executable(simplat_bench tests/bench.cpp)
  target_link_libraries(simplat_bench PRIVATE simcore)
endif()
install(TARGETS simplat simcore RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
