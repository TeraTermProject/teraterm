if(CMAKE_HOST_WIN32)
  find_program(
    HHC hhc.exe
    HINTS "C:/Program Files \(x86\)/HTML Help Workshop"
    HINTS "C:/Program Files/HTML Help Workshop"
    HINTS "$ENV{ProgramFiles}/HTML Help Workshop"
    HINTS "$ENV{ProgramFiles\(x86\)}/HTML Help Workshop"
  )
  find_program(
    CHMCMD chmcmd.exe
    HINTS ${CMAKE_CURRENT_LIST_DIR}/../buildtools/chmcmd
  )
else(CMAKE_HOST_WIN32)
  set(HHC "HHC-NOTFOUND")
  find_program(
    CHMCMD chmcmd
  )
endif(CMAKE_HOST_WIN32)

if(HHC)
  set(USE_CHMCMD_DEFAULT OFF)
else()
  set(USE_CHMCMD_DEFAULT ON)
endif()
option(USE_CHMCMD "Use chmcmd instead of HTML Help Workshop to build CHM files" ${USE_CHMCMD_DEFAULT})

if(USE_CHMCMD AND CHMCMD)
  set(CHM_COMPILER_COMMAND ${CHMCMD} teraterm.hhp)
  message(STATUS "Using chmcmd to build CHM files")
elseif(NOT USE_CHMCMD AND HHC)
  set(CHM_COMPILER_COMMAND cmd /c "\"\"${HHC}\" teraterm.hhp & exit /b 0\"")
  message(STATUS "Using HTML Help Workshop to build CHM files")
elseif(CHMCMD)
  set(CHM_COMPILER_COMMAND ${CHMCMD} teraterm.hhp)
  message(STATUS "HTML Help Workshop is unavailable; using chmcmd")
elseif(HHC)
  set(CHM_COMPILER_COMMAND cmd /c "\"\"${HHC}\" teraterm.hhp & exit /b 0\"")
  message(STATUS "chmcmd is unavailable; using HTML Help Workshop")
else()
  message(STATUS "Neither HTML Help Workshop nor chmcmd was found; CHM targets are disabled")
  return()
endif()

if ("${PERL}" STREQUAL "PERL-NOTFOUND")
  return()
endif()

add_subdirectory(en)
set_target_properties(chm_en PROPERTIES FOLDER doc)
add_subdirectory(ja)
set_target_properties(chm_ja PROPERTIES FOLDER doc)
