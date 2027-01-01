# cmake -P install_chmcmd.cmake
if(DEFINED ENV{REMOVE_TMP})
  set(REMOVE_TMP ON)
else()
  option(REMOVE_TMP "" OFF)
endif()

# FPC 3.2.4
set(FPC_EXE "fpc-3.2.4.i386-win32.exe")
set(FPC_URL "https://downloads.freepascal.org/fpc/dist/3.2.4/i386-win32/${FPC_EXE}")
set(FPC_HASH "476d558f271bf13525b8f4e7394ff07c350afcd1cc6c05d2e616e0c7b4175586")
set(CHMCMD_CHECK_FILE chmcmd/chmcmd.exe)
set(CHMCMD_CHECK_HASH "52980aba1b92f4890489f8ee1a46ee1961b535425e41751c269f80fcc557997d")

# check chmcmd
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/${CHMCMD_CHECK_FILE})
  file(SHA256 ${CMAKE_CURRENT_LIST_DIR}/${CHMCMD_CHECK_FILE} HASH)
  if(${HASH} STREQUAL ${CHMCMD_CHECK_HASH})
    return()
  endif()
  message("file ${CMAKE_CURRENT_LIST_DIR}/${CHMCMD_CHECK_FILE}")
  message("actual HASH=${HASH}")
  message("expect HASH=${CHMCMD_CHECK_HASH}")
endif()

# download
message("download ${FPC_EXE} from ${FPC_URL}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/download/fpc")
file(DOWNLOAD
  ${FPC_URL}
  ${CMAKE_CURRENT_LIST_DIR}/download/fpc/${FPC_EXE}
  EXPECTED_HASH SHA256=${FPC_HASH}
  SHOW_PROGRESS
  )

# setup
#   インストーラー(Inno Setup)で chmcmd/tmp に展開する
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/chmcmd")
  file(REMOVE_RECURSE "${CMAKE_CURRENT_LIST_DIR}/chmcmd")
endif()
file(MAKE_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/chmcmd/tmp")
execute_process(
  COMMAND ${CMAKE_CURRENT_LIST_DIR}/download/fpc/${FPC_EXE} /dir=. /CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOICONS /TASKS=
  WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/chmcmd/tmp"
  )

# chmcmd をコピー
file(COPY ${CMAKE_CURRENT_LIST_DIR}/chmcmd/tmp/bin/i386-win32/chmcmd.exe
  DESTINATION ${CMAKE_CURRENT_LIST_DIR}/chmcmd)

# アンインストールする
#   インストーラーが追加した PATH, アンインストール情報を削除する
execute_process(
  COMMAND ${CMAKE_CURRENT_LIST_DIR}/chmcmd/tmp/unins000.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
  WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/chmcmd"
  )

# そのほかを削除
file(REMOVE_RECURSE "${CMAKE_CURRENT_LIST_DIR}/chmcmd/tmp")
if(REMOVE_TMP)
  file(REMOVE_RECURSE "${CMAKE_CURRENT_LIST_DIR}/download/fpc")
endif()
