# Host demo: consumes swi_osal like an application would. C11 for the
# example ring buffer (examples/common/cbuf_cm.h); osal.c itself is C99.
add_executable(swi_osal_host_demo main.c)
target_link_libraries(swi_osal_host_demo PRIVATE swi_osal)
target_include_directories(swi_osal_host_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../common)
swi_osal_strict(swi_osal_host_demo)
set_target_properties(swi_osal_host_demo PROPERTIES C_STANDARD 11)
add_test(NAME host_demo COMMAND swi_osal_host_demo)
