cmake_minimum_required(VERSION 3.10)
project(server_app CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(OpenCV REQUIRED)
find_package(Threads REQUIRED)

add_executable(server_app
    main.cpp
    socket_server.cpp
    web_server.cpp
)

target_include_directories(server_app PRIVATE
    ${OpenCV_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}        # pour trouver httplib.h
)

target_link_libraries(server_app PRIVATE
    ${OpenCV_LIBS}
    Threads::Threads
    stdc++fs                           # filesystem (GCC < 9)
)
