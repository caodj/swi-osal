# Host demo: consumes swi_osal like an application would.
add_executable(swi_osal_host_demo main.c)
target_link_libraries(swi_osal_host_demo PRIVATE swi_osal)
target_include_directories(swi_osal_host_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
swi_osal_strict(swi_osal_host_demo)
add_test(NAME host_demo COMMAND swi_osal_host_demo)
