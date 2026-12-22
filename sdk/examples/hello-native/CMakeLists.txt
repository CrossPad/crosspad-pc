cmake_minimum_required(VERSION 3.16)
project(hello-native CXX)
find_package(CrossPadPlugin REQUIRED)
crosspad_add_app(hello-native hello.cpp)
