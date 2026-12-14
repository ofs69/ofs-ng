# Runs ofs_download_checked once, in its own process, so test_download_checked.cmake can observe a
# FATAL_ERROR as a non-zero exit. Inputs: URL, DESTINATION, MAGIC, ATTEMPTS.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DownloadChecked.cmake")
ofs_download_checked(URL "${URL}" DESTINATION "${DESTINATION}" MAGIC "${MAGIC}" ATTEMPTS "${ATTEMPTS}")
