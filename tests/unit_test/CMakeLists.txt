cmake_minimum_required(VERSION 3.16)

project("unit_test")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  # ソースは UTF-8
  add_compile_options(/utf-8)
endif()

# URL から取得したファイルの日時を、展開した時刻にする
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

# googletest
#   configure 時にダウンロードして、このプロジェクトと一緒にビルドする
include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.zip
  URL_HASH SHA256=63b9c77751a5b8f492486005f67533fdc58682b67476fcb91650be5958d5195a
)
# MSVC のランタイムをこのプロジェクト(/MD)に合わせる
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# テスト対象は本体の common_static (teraterm/common)
set(COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}/../../teraterm/common")
set(COMMON_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/common_static")
if(NOT EXISTS "${COMMON_BINARY_DIR}/svnversion.h")
  # common_static のビルドに必要、テストでは中身を使わない
  file(WRITE "${COMMON_BINARY_DIR}/svnversion.h" "/* for test */\n")
endif()
add_subdirectory(${COMMON_DIR} ${COMMON_BINARY_DIR} EXCLUDE_FROM_ALL)

add_executable(
  ${PROJECT_NAME}
  inifile_com_test.cpp
)

target_link_libraries(
  ${PROJECT_NAME}
  PRIVATE
  common_static
  GTest::gtest_main
)

# ctest から実行できるようにする
#   テスト1つが1プロセスになるので "ctest -j" で並列実行できる
enable_testing()
include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME})
