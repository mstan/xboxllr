cmake_minimum_required(VERSION 3.20)
project(pilot_mod_packages_contract LANGUAGES C CXX)
enable_testing()
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ModPackages.cmake")
add_executable(pilot_mod_packages_test ../test_native_mod_packages.cpp)
target_link_libraries(pilot_mod_packages_test PRIVATE pilot_mod_packages)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME native_package_transactions COMMAND Python3::Interpreter
  "${CMAKE_CURRENT_LIST_DIR}/../native_mod_packages_suite.py" "$<TARGET_FILE:pilot_mod_packages_test>" "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
add_executable(pilot_mod_file_packages_test ../test_native_mod_file_packages.cpp)
find_package(Threads REQUIRED)
target_link_libraries(pilot_mod_file_packages_test PRIVATE pilot_mod_packages Threads::Threads)
add_test(NAME native_package_file_reads COMMAND Python3::Interpreter
  "${CMAKE_CURRENT_LIST_DIR}/../native_mod_file_packages_suite.py" "$<TARGET_FILE:pilot_mod_file_packages_test>" "${CMAKE_CURRENT_BINARY_DIR}/file-fixtures")
