# swi-osal: cooperative SWI / main-loop scheduler for bare-metal MCUs.
#
# Usage from a parent project:
#   add_subdirectory(swi-osal)
#   target_link_libraries(app PRIVATE swi_osal)
# osal.c is compiled in the consumer's context, so it sees the consumer's
# compile definitions and include directories. The consumer must provide
# osal_port_user.h on its include path (see osal_port.h).
cmake_minimum_required(VERSION 3.15)
project(swi_osal VERSION 0.1.0 LANGUAGES C)

add_library(swi_osal INTERFACE)
target_sources(swi_osal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/osal.c)
target_include_directories(swi_osal INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_swi_osal_top_level ON)
else()
    set(_swi_osal_top_level OFF)
endif()
option(SWI_OSAL_BUILD_TESTS "Build host unit tests and the host demo"
       ${_swi_osal_top_level})
option(SWI_OSAL_SANITIZE "Build tests with AddressSanitizer and UBSan" OFF)

if(SWI_OSAL_BUILD_TESTS)
    # Strict C99 build shared by the tests and the host demo.
    function(swi_osal_strict target)
        set_target_properties(${target} PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF)
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(${target} PRIVATE
                -Wall -Wextra -Wformat=2 -Wshadow -Wconversion
                -Wno-sign-conversion -Wstrict-prototypes -Wmissing-prototypes
                -Werror)
            if(SWI_OSAL_SANITIZE)
                target_compile_options(${target} PRIVATE
                    -fsanitize=address,undefined -fno-sanitize-recover=all
                    -fno-omit-frame-pointer)
                target_link_options(${target} PRIVATE -fsanitize=address,undefined)
            endif()
        endif()
    endfunction()

    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(examples/host)
endif()
