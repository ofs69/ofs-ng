# file(DOWNLOAD) that never leaves a bad file where the build expects a bundled binary. A failed or cut-off
# transfer otherwise leaves an empty file (or a mirror's HTML error page) at the destination, which the
# callers' "download only if missing" guards then trust on every later configure — and CI caches the build
# directory, so the bad file outlives the run that fetched it.
#
#   ofs_download_checked(URL <url> DESTINATION <path> MAGIC <hex> [ATTEMPTS <n>])
#
# MAGIC is the file's leading bytes as lowercase hex: "377abcaf271c" for a 7z archive, "4d5a" for a
# Windows executable. A destination already holding a file with that signature is kept as is; anything else
# there is fetched again. Each attempt downloads to <path>.part and is renamed into place only once the
# transfer succeeded and the signature matches; after the last failed attempt the configure stops.

function(_ofs_has_magic path magic out)
    set(${out} FALSE PARENT_SCOPE)
    if (NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
        return()
    endif ()
    string(LENGTH "${magic}" hex_length)
    math(EXPR byte_count "${hex_length} / 2")
    file(READ "${path}" head LIMIT ${byte_count} HEX)
    if (head STREQUAL magic)
        set(${out} TRUE PARENT_SCOPE)
    endif ()
endfunction()

function(ofs_download_checked)
    cmake_parse_arguments(ARG "" "URL;DESTINATION;MAGIC;ATTEMPTS" "" ${ARGN})
    if (NOT ARG_URL OR NOT ARG_DESTINATION OR NOT ARG_MAGIC)
        message(FATAL_ERROR "ofs_download_checked needs URL, DESTINATION and MAGIC")
    endif ()
    if (NOT ARG_ATTEMPTS)
        set(ARG_ATTEMPTS 3)
    endif ()
    string(TOLOWER "${ARG_MAGIC}" magic)

    _ofs_has_magic("${ARG_DESTINATION}" "${magic}" in_place)
    if (in_place)
        return()
    endif ()

    set(part "${ARG_DESTINATION}.part")
    set(problem "")
    foreach (attempt RANGE 1 ${ARG_ATTEMPTS})
        if (attempt GREATER 1)
            execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 3)
        endif ()
        file(REMOVE "${part}")
        file(DOWNLOAD "${ARG_URL}" "${part}" STATUS status INACTIVITY_TIMEOUT 60 SHOW_PROGRESS)
        list(GET status 0 code)
        list(GET status 1 reason)
        if (NOT code EQUAL 0)
            set(problem "the transfer failed (${code}: ${reason})")
        else ()
            _ofs_has_magic("${part}" "${magic}" valid)
            if (valid)
                file(REMOVE "${ARG_DESTINATION}")
                file(RENAME "${part}" "${ARG_DESTINATION}")
                return()
            endif ()
            file(SIZE "${part}" size)
            set(problem "got ${size} bytes that are not the expected kind of file")
        endif ()
        message(WARNING "Downloading ${ARG_URL} (attempt ${attempt} of ${ARG_ATTEMPTS}): ${problem}")
    endforeach ()

    file(REMOVE "${part}")
    message(FATAL_ERROR "Could not download ${ARG_URL}: ${problem}. Re-run the configure to try again.")
endfunction()
