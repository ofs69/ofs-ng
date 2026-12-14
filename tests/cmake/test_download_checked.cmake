# ctest `cmake-download`: ofs_download_checked (cmake/DownloadChecked.cmake) never leaves a bad file where
# the build expects a bundled download, and repairs one a failed transfer left behind earlier.
#
#   cmake -DWORK_DIR=<scratch dir> -P test_download_checked.cmake
#
# Every case downloads from a local file:// URL, so the test needs no network. The magic used is "MZ"
# (4d5a), the leading bytes of a Windows executable.
if (NOT WORK_DIR)
    message(FATAL_ERROR "pass -DWORK_DIR=<scratch dir>")
endif ()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

function(file_url path out)
    if (path MATCHES "^/")
        set(${out} "file://${path}" PARENT_SCOPE)
    else ()
        set(${out} "file:///${path}" PARENT_SCOPE)
    endif ()
endfunction()

file(WRITE "${WORK_DIR}/good.exe" "MZ fake executable")
file(WRITE "${WORK_DIR}/empty.exe" "")
file(WRITE "${WORK_DIR}/error-page.exe" "<html>503 Service Unavailable</html>")
file_url("${WORK_DIR}/good.exe" good_url)
file_url("${WORK_DIR}/empty.exe" empty_url)
file_url("${WORK_DIR}/error-page.exe" error_url)
file_url("${WORK_DIR}/does-not-exist.exe" missing_url)

set(failures 0)
macro(fail description)
    message(SEND_ERROR "FAILED: ${description}")
    math(EXPR failures "${failures} + 1")
endmacro()

# Runs the helper in a child process; sets `exit_code`, and `content` to the destination's text ("<absent>"
# when there is no file).
function(download url dest)
    execute_process(
            COMMAND "${CMAKE_COMMAND}" "-DURL=${url}" "-DDESTINATION=${dest}" "-DMAGIC=4d5a" "-DATTEMPTS=2"
            -P "${CMAKE_CURRENT_LIST_DIR}/download_checked_driver.cmake"
            RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    set(exit_code ${rc} PARENT_SCOPE)
    if (EXISTS "${dest}")
        file(READ "${dest}" text)
        set(content "${text}" PARENT_SCOPE)
    else ()
        set(content "<absent>" PARENT_SCOPE)
    endif ()
    if (EXISTS "${dest}.part")
        message(SEND_ERROR "FAILED: ${dest}.part was left behind")
    endif ()
endfunction()

download("${good_url}" "${WORK_DIR}/out/a.exe")
if (NOT exit_code EQUAL 0)
    fail("a good download succeeds")
endif ()
if (NOT content STREQUAL "MZ fake executable")
    fail("a good download lands at the destination")
endif ()

download("${empty_url}" "${WORK_DIR}/out/b.exe")
if (exit_code EQUAL 0)
    fail("an empty download fails the configure")
endif ()
if (NOT content STREQUAL "<absent>")
    fail("an empty download leaves no file behind")
endif ()

download("${error_url}" "${WORK_DIR}/out/c.exe")
if (exit_code EQUAL 0)
    fail("a download of the wrong kind of file fails the configure")
endif ()
if (NOT content STREQUAL "<absent>")
    fail("a download of the wrong kind of file leaves no file behind")
endif ()

download("${missing_url}" "${WORK_DIR}/out/d.exe")
if (exit_code EQUAL 0)
    fail("a failed transfer fails the configure")
endif ()
if (NOT content STREQUAL "<absent>")
    fail("a failed transfer leaves no file behind")
endif ()

file(WRITE "${WORK_DIR}/out/e.exe" "")
download("${good_url}" "${WORK_DIR}/out/e.exe")
if (NOT exit_code EQUAL 0)
    fail("an empty file left by an earlier failure is downloaded again")
endif ()
if (NOT content STREQUAL "MZ fake executable")
    fail("the empty file is replaced by the good download")
endif ()

file(WRITE "${WORK_DIR}/out/f.exe" "MZ already here")
download("${missing_url}" "${WORK_DIR}/out/f.exe")
if (NOT exit_code EQUAL 0)
    fail("a valid file already in place is kept without downloading")
endif ()
if (NOT content STREQUAL "MZ already here")
    fail("the valid file in place is left untouched")
endif ()

if (failures GREATER 0)
    message(FATAL_ERROR "${failures} download check(s) failed")
endif ()
message(STATUS "All download checks passed")
