find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
add_executable(sync_tests SyncTests.cpp ../../src/Sync/SyncClient.cpp ../../src/Sync/SyncReplica.cpp
    ../../src/Data/AttendanceStorage.cpp ../../service/SyncStore.cpp)
target_include_directories(sync_tests PRIVATE ../../src ../../service)
target_link_libraries(sync_tests PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::WebSockets
    Qt${QT_VERSION_MAJOR}::Sql Qt${QT_VERSION_MAJOR}::Test)
set_target_properties(sync_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_test(NAME sync COMMAND sync_tests)
set_tests_properties(sync PROPERTIES TIMEOUT 75)
if(TARGET AttendanceUpdateService)
    add_dependencies(sync_tests AttendanceUpdateService)
    set_tests_properties(sync PROPERTIES ENVIRONMENT "ATTENDANCE_BACKUP_TEST_SERVICE=$<TARGET_FILE:AttendanceUpdateService>")
endif()
