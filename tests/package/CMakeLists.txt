# Builds against an installed Orpheus, the way a user's project would:
#   cmake --install build --prefix <dir>
#   cmake -S tests/package -B build-package -DCMAKE_PREFIX_PATH=<dir>
cmake_minimum_required(VERSION 3.16)
project(OrpheusPackageTest LANGUAGES C CXX)

find_package(Orpheus REQUIRED)

add_executable(package_test main.cpp)
target_link_libraries(package_test PRIVATE Orpheus::orpheus)

enable_testing()
add_test(NAME package_test COMMAND package_test)
