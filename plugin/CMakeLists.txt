cmake_minimum_required(VERSION 3.15)
project(JclRexxIspf CXX)

add_library(JclRexxIspf SHARED
  src/JclRexxPlugin.cpp
  src/JclRexxLexer.cpp)

target_compile_features(JclRexxIspf PRIVATE cxx_std_17)

if(MSVC)
  target_compile_options(JclRexxIspf PRIVATE /utf-8 /W4 /EHsc)
  target_compile_definitions(JclRexxIspf PRIVATE UNICODE _UNICODE)
  target_link_options(JclRexxIspf PRIVATE /MT)
else()
  target_compile_options(JclRexxIspf PRIVATE -Wall -Wextra)
  target_link_options(JclRexxIspf PRIVATE -static -static-libgcc -static-libstdc++)
endif()
