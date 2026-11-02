cmake_minimum_required(VERSION 3.22)

# Estándar de compilación C GNU17 para el firmware embebido
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(safeaccess_iot)
