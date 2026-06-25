cmake_minimum_required(VERSION 3.10)
project(nsf_parser VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files
set(SOURCES
    main.cpp
    nsf.cpp
    nsf.h
)

# Create executable
add_executable(nsf_parser ${SOURCES})

# Compiler options
if(MSVC)
    target_compile_options(nsf_parser PRIVATE /W4)
else()
    target_compile_options(nsf_parser PRIVATE -Wall -Wextra -pedantic)
endif()
