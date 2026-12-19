cmake_minimum_required(VERSION 3.13)
project(xbe-inspect VERSION 1.0 LANGUAGES CXX)

include(CTest)
find_package(Threads REQUIRED)

# Share the i386 ABI and the actual device implementations with the tests.
# A guest caller only guarantees four-byte stack alignment.
add_library(xxcl_core STATIC
    src/xbe.cpp
    src/loader.cpp
    src/omega_live.cpp
    src/kernel.cpp
    src/kernel/apu.cpp
    src/kernel/apu_dsp.cpp
    src/kernel/apu_dsp_dma.cpp
    src/kernel/critical_section.cpp
    src/kernel/device_io.cpp
    src/kernel/dispatcher.cpp
    src/kernel/ex.cpp
    src/kernel/exports.cpp
    src/kernel/guest_dma_memory.cpp
    src/kernel/hal.cpp
    src/kernel/handles.cpp
    src/kernel/io.cpp
    src/kernel/ke.cpp
    src/kernel/kpcr.cpp
    src/kernel/mm.cpp
    src/kernel/mmio.cpp
    src/kernel/nt_time.cpp
    src/kernel/nv2a.cpp
    src/kernel/nv2a_blit.cpp
    src/kernel/nv2a_graphics.cpp
    src/kernel/nv2a_raster.cpp
    src/kernel/nv2a_texture.cpp
    src/kernel/physical_memory.cpp
    src/kernel/ps.cpp
    src/kernel/rtl.cpp
    src/kernel/unwind.cpp
    src/kernel/vfs.cpp
    src/kernel/virtual_memory.cpp
    src/kernel/xodk.cpp
    src/kernel/xodk_system.cpp
    src/kernel/xe.cpp
)
target_compile_features(xxcl_core PUBLIC cxx_std_20)
target_compile_options(xxcl_core PUBLIC -m32 -mstackrealign -fno-omit-frame-pointer -Wall -Wextra)
target_compile_definitions(xxcl_core PUBLIC _FILE_OFFSET_BITS=64)
target_link_options(xxcl_core PUBLIC -m32)
target_link_libraries(xxcl_core PUBLIC Threads::Threads crypto)

add_executable(xbe-inspect src/main.cpp src/video/window.cpp)
target_link_libraries(xbe-inspect PRIVATE xxcl_core SDL2)

if(BUILD_TESTING)
    foreach(test IN ITEMS
        apu_contract_tests
        apu_dsp_contract_tests
        apu_dsp_dma_contract_tests
        io_contract_tests
        xodk_tests
        kernel_runtime_tests
        memory_contract_tests
        mmio_contract_tests
        nv2a_contract_tests
        nv2a_graphics_tests
        physical_memory_contract_tests
        vfs_contract_tests
    )
        add_executable(${test} tests/${test}.cpp)
        target_link_libraries(${test} PRIVATE xxcl_core)
        add_test(NAME ${test} COMMAND ${test})
    endforeach()
    set_tests_properties(kernel_runtime_tests PROPERTIES TIMEOUT 8)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    find_program(GDB_PATH gdb)
    if(GDB_PATH)
        add_test(NAME debugger_commands COMMAND ${GDB_PATH} -nx -batch
            -x ${CMAKE_CURRENT_SOURCE_DIR}/omega.gdb
            -ex "help omega-threads" -ex "help omega-pc" $<TARGET_FILE:xbe-inspect>)
    endif()
    if(Python3_Interpreter_FOUND)
        add_test(NAME symbol_map COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/symbol_test.py)
        add_test(NAME line_map COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/lines_test.py)
        add_test(NAME live_input COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/live_test.py)
        add_test(NAME first_frame
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/first_frame.py
                    --verify $<TARGET_FILE:xbe-inspect>)
        add_test(NAME loader_contract
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/loader_contract.py
                    $<TARGET_FILE:xbe-inspect>)
        set_tests_properties(first_frame loader_contract PROPERTIES TIMEOUT 25)
    endif()
endif()
