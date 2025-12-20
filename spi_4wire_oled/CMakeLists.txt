# CMakeLists.txt

cmake_minimum_required(VERSION 3.20.0)

set(BOARD nucleo_f302r8)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(my_oled_spi)

target_sources(app PRIVATE src/main.c)