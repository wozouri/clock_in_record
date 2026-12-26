cmake_minimum_required(VERSION 3.16)
if(CMAKE_HOST_APPLE)
    set(ATTENDANCE_VERSION 2026.12.26)
else()
    set(ATTENDANCE_VERSION 2026.12.22)
endif()
project(AttendanceApp VERSION ${ATTENDANCE_VERSION} LANGUAGES CXX)

# 设置C++标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 查找Qt库
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Widgets Sql Network WebSockets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Widgets Sql Network WebSockets)

# Qt MOC设置
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# 编译器特定设置
if(MSVC)
    add_compile_options(/utf-8)
endif()

# 添加src子目录
if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(ELA_SOURCE_DIR "" CACHE PATH "Shared ElaWidgetTools directory containing ElaWindow.cpp")
    if(NOT EXISTS "${ELA_SOURCE_DIR}/ElaWindow.cpp")
        message(FATAL_ERROR "Set ELA_SOURCE_DIR to AppFusion/third_party/ElaWidgetTools/ElaWidgetTools")
    endif()
    set(ELAWIDGETTOOLS_BUILD_STATIC_LIB ON CACHE BOOL "Link Ela statically on macOS" FORCE)
    add_subdirectory("${ELA_SOURCE_DIR}" _deps/ElaWidgetTools)
    set(SERVICE_DEFAULT OFF)
else()
    add_subdirectory(third_party/ElaWidgetTools)
    set(SERVICE_DEFAULT ON)
endif()
option(BUILD_UPDATE_SERVICE "Build update and backup server" ${SERVICE_DEFAULT})
if(BUILD_UPDATE_SERVICE)
    add_subdirectory(service)
endif()
add_subdirectory(src)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests/storage_compatibility)
    add_subdirectory(tests/stats)
    add_subdirectory(tests/sync)
    add_subdirectory(tests/legacy_ui)
    if(BUILD_UPDATE_SERVICE)
        add_subdirectory(tests/backup)
    endif()
endif()
