# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(bcm5720.device LANGUAGES C VERSION 1.0)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(CPM-init)
get_verstring(VERSTRING)

if(NOT TARGET pcie)
    CPMGetPackage(pcie.library)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

add_library(bcm5720_transport OBJECT
    src/bcm5720.c
    src/firmware.c
    src/hardware.c
)

target_include_directories(bcm5720_transport PRIVATE include/private)
target_link_libraries(bcm5720_transport PRIVATE pcie)
target_compile_options(bcm5720_transport PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)

add_executable(bcm5720.device
    src/main.c
    src/beginio.c
    src/unit.c
    src/sana.c
)

set_source_files_properties(src/beginio.c PROPERTIES
    COMPILE_OPTIONS "-fcall-saved-d1;-fcall-saved-a0;-fcall-saved-a1")

target_include_directories(bcm5720.device PRIVATE include/private)
target_compile_definitions(bcm5720.device PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR}
    LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}"
)
target_compile_options(bcm5720.device PRIVATE -Os -m68040 -fomit-frame-pointer
    -ffreestanding -fno-builtin -fno-common -Wall -Wextra -Werror)
set_property(TARGET bcm5720.device APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds")
target_link_options(bcm5720.device PRIVATE -m68020 -nostdlib -nostartfiles -s
    "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds"
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/bcm5720.device.map")
target_link_libraries(bcm5720.device PRIVATE bcm5720_transport pcie gcc)

check_rom(bcm5720.device bcm5720.device)
bin_to_header(bcm5720.device)

add_project_info(
    "bcm5720.device for AmigaOS 3.x"
    "marlon@amigadev.com (Marlon Beijer)"
    "driver/net"
    "m68k-amigaos"
)
add_aminet_readme_generator(bcm5720.device "bcm5720.device.readme")

install(PROGRAMS ${CMAKE_CURRENT_BINARY_DIR}/bcm5720.device DESTINATION Devs/Networks)
install(FILES NetInterfaces/BCM5720 DESTINATION Storage/NetInterfaces)
install(FILES README.md SOURCES.md LICENSE COPYING.BSD DESTINATION BCM5720)
