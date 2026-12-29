cmake_minimum_required(VERSION 3.22)
set(IDF_TARGET esp32c3 CACHE STRING "Target")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
if(FASTOTA_BUILD_FBL)
    project(fastota_fbl)
elseif(FASTOTA_BUILD_RV_BULK)
    project(fastota_xmcd)
else()
    project(fastota_demo)
endif()

# The stock targets always compile the original SDK. This opt-in comparison
# builds a separate application object without changing the SDK installation.
if(FASTOTA_BENCH_GROUP_CHECKSUM)
    include(experiments/grouped-checksum/verify-xor.cmake)
endif()
