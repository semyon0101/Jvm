cmake_minimum_required(VERSION 3.20)
project(svm LANGUAGES CXX)

add_library(svm_core STATIC src/cli.cpp src/loader.cpp src/vm.cpp)
target_include_directories(svm_core PUBLIC src)
target_compile_features(svm_core PUBLIC cxx_std_20)

add_executable(svm src/main.cpp)
target_link_libraries(svm PRIVATE svm_core)

add_library(svm_language STATIC src/language.cpp src/expression.cpp src/compiler.cpp)
target_link_libraries(svm_language PUBLIC svm_core)
add_executable(svmc src/compiler_main.cpp)
target_link_libraries(svmc PRIVATE svm_language)
set_target_properties(svm_core svm svm_language svmc PROPERTIES CXX_EXTENSIONS OFF)

include(CTest)
if(BUILD_TESTING)
    find_package(Catch2 3 REQUIRED)
    add_executable(svm_tests tests/core.cpp tests/runtime.cpp tests/compiler.cpp)
    target_link_libraries(svm_tests PRIVATE svm_language Catch2::Catch2WithMain)
    set_target_properties(svm_tests PROPERTIES CXX_EXTENSIONS OFF)

    add_test(NAME svm_core COMMAND svm_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(svm_core PROPERTIES TIMEOUT 15)
endif()
