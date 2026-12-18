cmake_minimum_required(VERSION 3.20)
project(svm LANGUAGES CXX)

add_library(svm_bytecode STATIC
    src/bytecode/loader.cpp
    src/bytecode/validation.cpp
    src/bytecode/linker.cpp
    src/bytecode/class_linker.cpp
    src/bytecode/liveness.cpp
)
target_include_directories(svm_bytecode PUBLIC src/bytecode)
target_compile_features(svm_bytecode PUBLIC cxx_std_20)

add_library(svm_runtime STATIC src/runtime/heap.cpp src/runtime/exceptions.cpp src/runtime/vm.cpp)
target_include_directories(svm_runtime PUBLIC src/runtime)
target_link_libraries(svm_runtime PUBLIC svm_bytecode)

add_library(svm_cli STATIC src/cli/cli.cpp)
target_include_directories(svm_cli PUBLIC src/cli)
target_link_libraries(svm_cli PUBLIC svm_runtime)

add_executable(svm src/cli/main.cpp)
target_link_libraries(svm PRIVATE svm_cli)

add_library(svm_language STATIC
    src/language/lexer.cpp
    src/language/language.cpp
    src/language/expression.cpp
    src/language/statement.cpp
    src/language/scope.cpp
    src/language/types.cpp
    src/language/semantic.cpp
    src/language/resolution.cpp
    src/language/emitter.cpp
    src/language/lowered.cpp
    src/language/lower_module.cpp
    src/language/external_api.cpp
    src/language/generator_expression.cpp
    src/language/generator_statement.cpp
    src/language/compiler.cpp
)
target_include_directories(svm_language PUBLIC src/language)
target_link_libraries(svm_language PUBLIC svm_runtime)
add_executable(svmc src/cli/compiler_main.cpp)
target_link_libraries(svmc PRIVATE svm_language)
set_target_properties(svm_bytecode svm_runtime svm_cli svm svm_language svmc PROPERTIES CXX_EXTENSIONS OFF)

include(CTest)
if(BUILD_TESTING)
    find_package(Catch2 3 REQUIRED)
    add_executable(svm_tests
        tests/core.cpp
        tests/runtime.cpp
        tests/liveness.cpp
        tests/runtime_objects.cpp
        tests/compiler.cpp
        tests/compiler_oop.cpp
        tests/compiler_memory.cpp
        tests/review_regressions.cpp
    )
    target_link_libraries(svm_tests PRIVATE svm_language svm_cli Catch2::Catch2WithMain)
    set_target_properties(svm_tests PROPERTIES CXX_EXTENSIONS OFF)

    add_executable(svm_allocation_tests tests/allocation_failure.cpp)
    target_link_libraries(svm_allocation_tests PRIVATE svm_language Catch2::Catch2WithMain)
    set_target_properties(svm_allocation_tests PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME svm_allocation COMMAND svm_allocation_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(svm_allocation PROPERTIES TIMEOUT 15)
    add_test(NAME svm_core COMMAND svm_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(svm_core PROPERTIES TIMEOUT 15)
endif()
