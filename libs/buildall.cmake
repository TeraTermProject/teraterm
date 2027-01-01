# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=Win32 -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=x64   -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 17 2022" -DTARGET_PLATFORM=ARM64 -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 16 2019" -DTARGET_PLATFORM=Win32 -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Visual Studio 16 2019" -DTARGET_PLATFORM=x64   -P buildall.cmake
# .\cmake-3.11.4-win32-x86\bin\cmake.exe -DCMAKE_GENERATOR="Visual Studio 8 2005" -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Unix Makefiles" -Darch=i686 -P buildall.cmake
# cmake -DCMAKE_GENERATOR="Unix Makefiles" -Darch=x86_64 -P buildall.cmake
# cmake -DCMAKE_GENERATOR="NMake Makefiles" -DBUILD_SSL_LIBRARY=OFF -P buildall.cmake

set(BUILD_OPENSSL1 OFF)
set(BUILD_OPENSSL3 OFF)

if("${CMAKE_GENERATOR}" STREQUAL "")
  message(FATAL_ERROR "set CMAKE_GENERATOR!")
endif()

if(${CMAKE_GENERATOR} MATCHES "Visual Studio")
  if("${CMAKE_HOST_SYSTEM_NAME}" STREQUAL "CYGWIN")
    message(FATAL_ERROR "cmake command is from cygwin")
  endif()
endif()

if((${CMAKE_GENERATOR} MATCHES "Visual Studio 8 2005") OR
    (${CMAKE_GENERATOR} MATCHES "Visual Studio 9 2008"))
  set(BUILD_SSL_LIBRARY OFF)
  # PCRE2 は cmake 3.15 以上が必要
  set(BUILD_PCRE2 OFF)
  set(TARGET_PLATFORM Win32)
endif()

if(${CMAKE_GENERATOR} MATCHES "Visual Studio")
  if(NOT DEFINED TARGET_PLATFORM)
    set(TARGET_PLATFORM Win32)
    #message(FATAL_ERROR "check TARGET_PLATFORM")
  endif()
  set(PLATFORM_OPTION -DTARGET_PLATFORM=${TARGET_PLATFORM})
elseif(${CMAKE_GENERATOR} MATCHES "NMake Makefiles")
  unset(PLATFORM_OPTION)
else()
  if(NOT DEFINED arch)
    set(arch i686)
  endif()
  set(PLATFORM_OPTION -Darch=${arch})
endif()

if(NOT DEFINED BUILD_SSL_LIBRARY)
  set(BUILD_SSL_LIBRARY ON)
endif()

if(NOT DEFINED BUILD_PCRE2)
  set(BUILD_PCRE2 ON)
endif()

# install tools
include(${CMAKE_CURRENT_LIST_DIR}/../buildtools/checkperl.cmake)
message("perl=${PERL}")

# ライブラリを1つビルドする, 失敗したら停止する
#   NAME    表示用のライブラリ名
#   ARGN    cmake に渡す引数
function(build_library NAME)
  message("${NAME}")
  execute_process(
    COMMAND ${CMAKE_COMMAND} ${ARGN}
    RESULT_VARIABLE rv
    )
  if(NOT rv STREQUAL "0")
    message(FATAL_ERROR "${NAME} build fail ${rv}")
  endif()
endfunction()

set(GENERATOR_OPTION
  -DCMAKE_GENERATOR=${CMAKE_GENERATOR} ${PLATFORM_OPTION})

# build
build_library("oniguruma" ${GENERATOR_OPTION} -P buildoniguruma.cmake)
if(BUILD_PCRE2)
  build_library("PCRE2" ${GENERATOR_OPTION} -P buildpcre2.cmake)
endif(BUILD_PCRE2)
build_library("zlib" ${GENERATOR_OPTION} -P buildzlib.cmake)
build_library("SFMT" ${GENERATOR_OPTION} -P buildsfmt.cmake)
if(BUILD_SSL_LIBRARY)
  if(BUILD_OPENSSL1)
    build_library("openssl 1.1" ${GENERATOR_OPTION} -P openssl11.cmake)
  endif(BUILD_OPENSSL1)
  if(BUILD_OPENSSL3)
    build_library("openssl 3" ${GENERATOR_OPTION} -P openssl3.cmake)
  endif(BUILD_OPENSSL3)
endif(BUILD_SSL_LIBRARY)
build_library("cJSON" -P buildcjson.cmake)
build_library("argon2" -P buildargon2.cmake)
if(BUILD_SSL_LIBRARY)
  build_library("libressl" ${GENERATOR_OPTION} -P buildlibressl.cmake)
endif(BUILD_SSL_LIBRARY)

message("done buildall.cmake")
