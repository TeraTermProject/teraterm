# for PCRE2
# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=Win32 -P buildpcre2.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=x64   -P buildpcre2.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=ARM64 -P buildpcre2.cmake
# cmake -DCMAKE_GENERATOR="Unix Makefiles" -Darch=x86_64 -P buildpcre2.cmake
# cmake -DCMAKE_GENERATOR="Unix Makefiles" -Darch=i686 -P buildpcre2.cmake

include(script_support.cmake)

set(EXTRACT_DIR "${CMAKE_CURRENT_LIST_DIR}/build/pcre2/src")
set(SRC_DIR "${EXTRACT_DIR}/pcre2")
set(BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/build/pcre2/build_${TOOLSET}")
set(INSTALL_DIR "${CMAKE_CURRENT_LIST_DIR}/pcre2_${TOOLSET}")

########################################

# Configure + Generate
function(cmake_generate GENERATOR SRC_DIR WORKING_DIR OPTIONS)
  execute_process(
    COMMAND ${CMAKE_COMMAND} ${SRC_DIR} -G "${GENERATOR}" ${OPTIONS}
    WORKING_DIRECTORY "${BUILD_DIR}"
    ENCODING AUTO
    RESULT_VARIABLE rv
    )
  if(NOT rv STREQUAL "0")
    message(FATAL_ERROR "cmake build fail ${rv}")
  endif()
endfunction()

# build + install
function(cmake_build WORKING_DIR OPTIONS BUILD_TOOL_OPTIONS)
  execute_process(
    COMMAND ${CMAKE_COMMAND} --build . ${OPTIONS} --target install -- ${BUILD_TOOL_OPTIONS}
    WORKING_DIRECTORY "${BUILD_DIR}"
    ENCODING AUTO
    RESULT_VARIABLE rv
    )
  if(NOT rv STREQUAL "0")
    message(FATAL_ERROR "cmake build fail ${rv}")
  endif()
endfunction()

########################################

file(MAKE_DIRECTORY ${SRC_DIR})

execute_process(
  COMMAND ${CMAKE_COMMAND} -DTARGET=pcre2 -DEXT_DIR=${EXTRACT_DIR} -P download.cmake
)

if(${SRC_DIR}/LICENCE.md IS_NEWER_THAN ${CMAKE_CURRENT_LIST_DIR}/doc_help/PCRE2-LICENSE.txt)
  file(COPY
    ${SRC_DIR}/LICENCE.md
    DESTINATION ${CMAKE_CURRENT_LIST_DIR}/doc_help)
  file(RENAME
    ${CMAKE_CURRENT_LIST_DIR}/doc_help/LICENCE.md
    ${CMAKE_CURRENT_LIST_DIR}/doc_help/PCRE2-LICENSE.txt)
endif()

# 正規表現の文法の早見表
if(${SRC_DIR}/doc/html/pcre2syntax.html IS_NEWER_THAN ${CMAKE_CURRENT_LIST_DIR}/doc_help/pcre2syntax.html)
  file(COPY
    ${SRC_DIR}/doc/html/pcre2syntax.html
    DESTINATION ${CMAKE_CURRENT_LIST_DIR}/doc_help)
endif()

########################################

file(MAKE_DIRECTORY "${BUILD_DIR}")

# 8bit版のスタティックライブラリだけを作る
unset(GENERATE_OPTIONS)
list(APPEND GENERATE_OPTIONS "-DCMAKE_INSTALL_PREFIX=${INSTALL_DIR}")
list(APPEND GENERATE_OPTIONS "-DBUILD_SHARED_LIBS=OFF")
list(APPEND GENERATE_OPTIONS "-DBUILD_STATIC_LIBS=ON")
list(APPEND GENERATE_OPTIONS "-DPCRE2_BUILD_PCRE2_8=ON")
list(APPEND GENERATE_OPTIONS "-DPCRE2_BUILD_PCRE2_16=OFF")
list(APPEND GENERATE_OPTIONS "-DPCRE2_BUILD_PCRE2_32=OFF")
list(APPEND GENERATE_OPTIONS "-DPCRE2_SUPPORT_UNICODE=ON")
list(APPEND GENERATE_OPTIONS "-DPCRE2_SUPPORT_JIT=OFF")
list(APPEND GENERATE_OPTIONS "-DPCRE2_BUILD_PCRE2GREP=OFF")
list(APPEND GENERATE_OPTIONS "-DPCRE2_BUILD_TESTS=OFF")
list(APPEND GENERATE_OPTIONS "-DPCRE2_SHOW_REPORT=OFF")

if("${CMAKE_GENERATOR}" MATCHES "Visual Studio")
  # multi-configuration
  if(DEFINED TARGET_PLATFORM)
    list(APPEND GENERATE_OPTIONS "-A" ${TARGET_PLATFORM})
  endif()
  # スタティックランタイム(/MT, /MTd)を使う
  list(APPEND GENERATE_OPTIONS "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>")

  cmake_generate("${CMAKE_GENERATOR}" "${SRC_DIR}" "${BUILD_DIR}" "${GENERATE_OPTIONS}")

  unset(BUILD_OPTIONS)
  list(APPEND BUILD_OPTIONS --config Debug)
  cmake_build("${BUILD_DIR}" "${BUILD_OPTIONS}" "")

  unset(BUILD_OPTIONS)
  list(APPEND BUILD_OPTIONS --config Release)
  cmake_build("${BUILD_DIR}" "${BUILD_OPTIONS}" "")
else()
  # single-configuration
  list(APPEND GENERATE_OPTIONS "-Darch=${arch}")
  if(CMAKE_HOST_UNIX)
    list(APPEND GENERATE_OPTIONS "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_CURRENT_LIST_DIR}/../mingw.toolchain.cmake")
  endif(CMAKE_HOST_UNIX)
  if("${CMAKE_GENERATOR}" MATCHES "NMake Makefiles")
    list(APPEND GENERATE_OPTIONS "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded")
  endif()
  list(APPEND GENERATE_OPTIONS "-DCMAKE_BUILD_TYPE=Release")

  cmake_generate("${CMAKE_GENERATOR}" "${SRC_DIR}" "${BUILD_DIR}" "${GENERATE_OPTIONS}")

  if(${CMAKE_GENERATOR} MATCHES "Unix Makefiles")
    list(APPEND BUILD_TOOL_OPTIONS "-j")
  endif()

  unset(BUILD_OPTIONS)
  cmake_build("${BUILD_DIR}" "${BUILD_OPTIONS}" "${BUILD_TOOL_OPTIONS}")

endif()
