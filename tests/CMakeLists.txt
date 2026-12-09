# Host unit tests. Each variant builds osal.c and the tests with one
# configuration; ctest runs them all.

function(swi_osal_add_test name)
    set(target swi_osal_test_${name})
    add_executable(${target}
        ${PROJECT_SOURCE_DIR}/osal.c
        harness.c test_core.c test_timer.c)
    target_include_directories(${target} PRIVATE
        ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/port)
    target_compile_definitions(${target} PRIVATE ${ARGN})
    swi_osal_strict(${target})
    add_test(NAME ${name} COMMAND ${target})
endfunction()

swi_osal_add_test(default)
swi_osal_add_test(no_assert   OSAL_ASSERT_ENABLE=0)
swi_osal_add_test(statistics  OSAL_STATISTIC_ENABLE=1)
swi_osal_add_test(minimal     OSAL_SUBSCRIBE_ENABLE=0 OSAL_TIMER_ENABLE=0)
swi_osal_add_test(small       MAX_OSAL_SUB_TASK=2 MAX_SWI_TCB=1)

# The example ring buffer examples/common/cbuf_cm.h needs C11 atomics; it
# is tested on its own, without osal.c.
add_executable(swi_osal_test_cbuf test_cbuf.c)
target_include_directories(swi_osal_test_cbuf PRIVATE
    ${PROJECT_SOURCE_DIR}/examples/common)
swi_osal_strict(swi_osal_test_cbuf)
set_target_properties(swi_osal_test_cbuf PROPERTIES C_STANDARD 11)
add_test(NAME cbuf COMMAND swi_osal_test_cbuf)
