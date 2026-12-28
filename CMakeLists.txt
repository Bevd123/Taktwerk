cmake_minimum_required(VERSION 3.22)
project(TaktwerkNative VERSION 0.1.0 LANGUAGES C CXX)
option(TK_APP "Build the JUCE application" OFF)
option(TK_AVX2 "Target x86-64-v3 (CPUs from about 2013 on)" ON)
option(TK_SANITIZE "Address and UB sanitizer" OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static: the app needs no Visual C++ runtime installed
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_program(CCACHE ccache)
if(CCACHE)
  set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE})
endif()
# modules register by file name: engine/src/instruments/<id>.cpp defines make_<id>()
file(GLOB INST CONFIGURE_DEPENDS engine/src/instruments/*.cpp)
file(GLOB FX CONFIGURE_DEPENDS engine/src/effects/*.cpp)
file(GLOB CORE CONFIGURE_DEPENDS engine/src/*.cpp)
set(DECL "")
set(LI "")
set(LF "")
foreach(f ${INST})
  get_filename_component(n ${f} NAME_WE)
  string(APPEND DECL "std::unique_ptr<Instrument> make_${n}(const ModuleDef&);\n")
  string(APPEND LI "    if (id == \"${n}\") return make_${n}(*d);\n")
endforeach()
foreach(f ${FX})
  get_filename_component(n ${f} NAME_WE)
  string(APPEND DECL "std::unique_ptr<Effect> make_fx_${n}(const ModuleDef&);\n")
  string(APPEND LF "    if (id == \"${n}\") return make_fx_${n}(*d);\n")
endforeach()
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/registry.cpp @ONLY CONTENT [[
#include "tk/api.h"
namespace tk {
@DECL@
static const ModuleDef* find(const std::unordered_map<std::string, ModuleDef>& m, std::string_view id) { auto i = m.find(std::string(id)); return i == m.end() ? nullptr : &i->second; }
std::unique_ptr<Instrument> makeInstrument(std::string_view id) {
    const auto* d = find(Defs::get().instruments, id); if (!d) return nullptr;
@LI@    return nullptr;
}
std::unique_ptr<Effect> makeEffect(std::string_view id) {
    const auto* d = find(Defs::get().effects, id); if (!d) return nullptr;
@LF@    return nullptr;
}
}
]])
add_library(tkengine STATIC ${CORE} ${INST} ${FX} ${CMAKE_BINARY_DIR}/registry.cpp)
target_include_directories(tkengine PUBLIC engine/include libs)
target_compile_definitions(tkengine PRIVATE TK_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
if(MSVC)
  target_compile_options(tkengine PUBLIC /utf-8 /bigobj $<$<BOOL:${TK_AVX2}>:/arch:AVX2>)
  target_compile_options(tkengine PRIVATE /fp:precise)   # not /fp:contract: it broke the equal power fades and block split invariance
  target_compile_definitions(tkengine PUBLIC NOMINMAX _USE_MATH_DEFINES)
else()
  target_compile_options(tkengine PUBLIC $<$<BOOL:${TK_AVX2}>:-march=x86-64-v3>)
  target_compile_options(tkengine PRIVATE -O3 -fno-math-errno -fno-trapping-math -Wall -Wno-misleading-indentation)
endif()
if(TK_SANITIZE)
  target_compile_options(tkengine PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(tkengine PUBLIC -fsanitize=address,undefined)
endif()
find_package(Threads REQUIRED)
target_link_libraries(tkengine PUBLIC Threads::Threads)
add_executable(tk-check tools/check.cpp)
target_link_libraries(tk-check PRIVATE tkengine)
target_compile_definitions(tk-check PRIVATE TK_REF="${CMAKE_SOURCE_DIR}/reference" TK_KNOWN="${CMAKE_SOURCE_DIR}/tests/known-differences.txt")
if(EXISTS ${CMAKE_SOURCE_DIR}/cli/main.cpp)
  add_executable(tk cli/main.cpp)
  target_link_libraries(tk PRIVATE tkengine)
endif()
file(GLOB TESTS CONFIGURE_DEPENDS tests/*.cpp)
if(WIN32)   # kills processes and fills disks, POSIX only
  list(FILTER TESTS EXCLUDE REGEX "test_ctrl_f")
endif()
if(TESTS)
  add_executable(tk-tests ${TESTS})
  target_link_libraries(tk-tests PRIVATE tkengine)
endif()
if(TK_APP)
  add_subdirectory(app)
endif()
