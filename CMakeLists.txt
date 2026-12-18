cmake_minimum_required(VERSION 3.20)
project(svm LANGUAGES CXX)

add_library(svm_core STATIC
    src/cli/cli.cpp
    src/bytecode/loader.cpp
    src/bytecode/linker.cpp
    src/bytecode/liveness.cpp
    src/runtime/heap.cpp
    src/runtime/vm.cpp
)
target_include_directories(svm_core PUBLIC src/bytecode src/runtime src/cli)
target_compile_features(svm_core PUBLIC cxx_std_20)

add_executable(svm src/cli/main.cpp)
target_link_libraries(svm PRIVATE svm_core)

add_library(svm_language STATIC
    src/language/lexer.cpp
    src/language/language.cpp
    src/language/expression.cpp
    src/language/statement.cpp
    src/language/scope.cpp
    src/language/types.cpp
    src/language/semantic.cpp
    src/language/emitter.cpp
    src/language/generator_expression.cpp
    src/language/generator_statement.cpp
    src/language/compiler.cpp
)
target_include_directories(svm_language PUBLIC src/language)
target_link_libraries(svm_language PUBLIC svm_core)
add_executable(svmc src/cli/compiler_main.cpp)
target_link_libraries(svmc PRIVATE svm_language)
set_target_properties(svm_core svm svm_language svmc PROPERTIES CXX_EXTENSIONS OFF)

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
    )
    target_link_libraries(svm_tests PRIVATE svm_language Catch2::Catch2WithMain)
    set_target_properties(svm_tests PROPERTIES CXX_EXTENSIONS OFF)

    add_test(NAME svm_core COMMAND svm_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(svm_core PROPERTIES TIMEOUT 15)
endif()
