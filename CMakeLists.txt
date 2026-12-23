cmake_minimum_required(VERSION 3.16)

# Mount profile — mandatory build selection.  Pass it as a CMake cache entry
# (idf.py -D MOUNT_PROFILE=H300) or as an environment variable
# (MOUNT_PROFILE=H300 idf.py build).  A missing or unknown profile is a
# configuration error; the selected profile is normalized into a cache variable
# so the main component can consume it.
if(NOT DEFINED MOUNT_PROFILE OR MOUNT_PROFILE STREQUAL "")
    set(MOUNT_PROFILE "$ENV{MOUNT_PROFILE}")
endif()
if(NOT MOUNT_PROFILE MATCHES "^(H300|bft|monturita|test)$")
    message(FATAL_ERROR "MOUNT_PROFILE must be 'H300', 'bft', 'monturita' or 'test' (got '${MOUNT_PROFILE}') — pass -D MOUNT_PROFILE=H300 to idf.py")
endif()
set(MOUNT_PROFILE "${MOUNT_PROFILE}" CACHE STRING "Mount profile (H300|bft|monturita|test)" FORCE)
set(MOUNT_PROFILE_SRC "profiles/profile_${MOUNT_PROFILE}.c" CACHE STRING "" FORCE)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(mount_firmware)
