# Installed source SDK. Downstream projects may reuse existing dependency targets.
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/history.cpp" EXCLUDE_FROM_ALL)
