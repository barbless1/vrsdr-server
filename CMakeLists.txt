cmake_minimum_required(VERSION 3.20)
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW) # paths of DLLs with forward slashes
endif()
project(vrsdr-server VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# SDR++ provides the DSP headers only. Its own build system is never run from here.
set(SDRPP_COMMIT cd06c7d19214b6c5250d9d46c21d5294f8d89fa0)
set(SDRPP_DIR "" CACHE PATH "Existing SDR++ source tree (downloaded when empty)")
if(SDRPP_DIR)
    set(SDRPP_SOURCE "${SDRPP_DIR}")
else()
    include(FetchContent)
    FetchContent_Declare(sdrpp
        GIT_REPOSITORY https://github.com/AlexandreRouma/SDRPlusPlus.git
        GIT_TAG ${SDRPP_COMMIT}
        SOURCE_SUBDIR do-not-build)
    FetchContent_MakeAvailable(sdrpp)
    set(SDRPP_SOURCE "${sdrpp_SOURCE_DIR}")
endif()
if(NOT EXISTS "${SDRPP_SOURCE}/core/src/dsp/channel/rx_vfo.h")
    message(FATAL_ERROR "No SDR++ sources in '${SDRPP_SOURCE}'")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(VOLK REQUIRED IMPORTED_TARGET volk)
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
find_package(Threads REQUIRED)

add_library(vrsdr_core STATIC
    src/radio.cpp
    src/audio_spectrum.cpp
    src/net.cpp
    src/rds.cpp
    src/receiver.cpp
    src/sdrpp_client.cpp
    src/seeker.cpp
    src/signal_finder.cpp
    src/source_controls.cpp
    src/spectrum.cpp
    src/spectrum_view.cpp
    src/stream_server.cpp
    src/wav_writer.cpp)
target_include_directories(vrsdr_core PUBLIC src)
target_include_directories(vrsdr_core SYSTEM PUBLIC "${SDRPP_SOURCE}/core/src")
target_link_libraries(vrsdr_core PUBLIC PkgConfig::VOLK PkgConfig::FFTW3F Threads::Threads)
target_compile_options(vrsdr_core PRIVATE -Wall -Wextra)
if(WIN32)
    target_link_libraries(vrsdr_core PUBLIC ws2_32)
endif()

add_executable(vrsdr-server src/main.cpp)
target_link_libraries(vrsdr-server PRIVATE vrsdr_core)
target_compile_options(vrsdr-server PRIVATE -Wall -Wextra)

# cmake --install build --prefix FOLDER
if(WIN32)
    # With the DLLs beside it, the program runs outside MSYS2 and on other computers.
    get_filename_component(TOOLCHAIN_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    install(TARGETS vrsdr-server
        RUNTIME_DEPENDENCIES
            DIRECTORIES "${TOOLCHAIN_BIN}"
            PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
            POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]"
        RUNTIME DESTINATION .)
else()
    install(TARGETS vrsdr-server RUNTIME DESTINATION bin)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(test_receiver tests/test_receiver.cpp)
    target_link_libraries(test_receiver PRIVATE vrsdr_core)
    target_compile_options(test_receiver PRIVATE -Wall -Wextra)
    add_test(NAME receiver COMMAND test_receiver)
    set_tests_properties(receiver PROPERTIES TIMEOUT 120)

    add_executable(test_rds tests/test_rds.cpp)
    target_link_libraries(test_rds PRIVATE vrsdr_core)
    target_compile_options(test_rds PRIVATE -Wall -Wextra)
    add_test(NAME rds COMMAND test_rds)
    set_tests_properties(rds PROPERTIES TIMEOUT 120)

    add_executable(test_seeker tests/test_seeker.cpp)
    target_link_libraries(test_seeker PRIVATE vrsdr_core)
    target_compile_options(test_seeker PRIVATE -Wall -Wextra)
    add_test(NAME seeker COMMAND test_seeker)
    set_tests_properties(seeker PROPERTIES TIMEOUT 120)

    add_executable(test_signals tests/test_signals.cpp)
    target_link_libraries(test_signals PRIVATE vrsdr_core)
    target_compile_options(test_signals PRIVATE -Wall -Wextra)
    add_test(NAME signals COMMAND test_signals)
    set_tests_properties(signals PROPERTIES TIMEOUT 120)

    add_executable(test_stream tests/test_stream.cpp)
    target_link_libraries(test_stream PRIVATE vrsdr_core)
    target_compile_options(test_stream PRIVATE -Wall -Wextra)
    add_test(NAME stream COMMAND test_stream)
    set_tests_properties(stream PROPERTIES TIMEOUT 120)

    add_executable(test_controls tests/test_controls.cpp)
    target_link_libraries(test_controls PRIVATE vrsdr_core)
    target_compile_options(test_controls PRIVATE -Wall -Wextra)
    add_test(NAME controls COMMAND test_controls)

    # The end-to-end test needs an installed SDR++ (for its server mode) and Python 3.
    # It relies on Linux for its signals and its look at the open ports.
    find_program(SDRPP_EXECUTABLE sdrpp)
    find_package(Python3 COMPONENTS Interpreter)
    if(WIN32)
        message(STATUS "end_to_end test: Linux only")
    elseif(SDRPP_EXECUTABLE AND Python3_Interpreter_FOUND)
        add_test(NAME end_to_end
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tests/e2e_test.py"
                    $<TARGET_FILE:vrsdr-server> --sdrpp "${SDRPP_EXECUTABLE}")
        set_tests_properties(end_to_end PROPERTIES TIMEOUT 240)
    else()
        message(STATUS "sdrpp or python3 not found: end_to_end test disabled")
    endif()
endif()
