
include(${CMAKE_CURRENT_LIST_DIR}/script_support.cmake)

if(MSVC)
  set(PCRE2_ROOT "${CMAKE_CURRENT_LIST_DIR}/pcre2_vs_${CMAKE_VS_PLATFORM_TOOLSET}_${CMAKE_GENERATOR_PLATFORM}")
else()
  set(PCRE2_ROOT ${CMAKE_CURRENT_LIST_DIR}/pcre2_${TOOLSET})
endif()

# pcre2.h を include する前に次のマクロを定義すること
#   PCRE2_STATIC                スタティックライブラリを使う
#   PCRE2_CODE_UNIT_WIDTH 8     8bit版を使う
set(PCRE2_INCLUDE_DIRS ${PCRE2_ROOT}/include)
set(PCRE2_LIBRARY_DIRS ${PCRE2_ROOT}/lib)

if(MINGW)
  set(PCRE2_LIB ${PCRE2_LIBRARY_DIRS}/libpcre2-8.a)
else()
  if(IS_MULTI_CONFIG)
    set(PCRE2_LIB
      debug ${PCRE2_LIBRARY_DIRS}/pcre2-8-staticd.lib
      optimized ${PCRE2_LIBRARY_DIRS}/pcre2-8-static.lib
    )
  else()
    set(PCRE2_LIB
      ${PCRE2_LIBRARY_DIRS}/pcre2-8-static.lib
    )
  endif()
endif()
