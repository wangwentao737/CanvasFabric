cmake_minimum_required(VERSION 3.24)
project(CanvasFabric VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_INSTALL_BINDIR "." CACHE PATH "Portable application directory")
include(GNUInstallDirs)
include(CTest)

if(NOT WIN32)
    message(FATAL_ERROR "CanvasFabric currently targets Windows.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent)

add_library(canvasfabric_pen STATIC
    src/ui_language.cpp
    src/ui_language.h
    src/pen_input.cpp
    src/pen_input.h
    src/ink_geometry.cpp
    src/ink_geometry.h
)
target_link_libraries(canvasfabric_pen PUBLIC Qt6::Widgets PRIVATE user32)
target_compile_definitions(canvasfabric_pen PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)

add_library(canvasfabric_board STATIC
    src/board_canvas.cpp
    src/board_canvas.h
    src/board_document.cpp
    src/board_document.h
    src/board_export.cpp
    src/board_export.h
    src/pdf_import.cpp
    src/pdf_import.h
    src/pdf_import_dialog.cpp
    src/pdf_import_dialog.h
    src/page_panel.cpp
    src/page_panel.h
    src/project_recovery.cpp
    src/project_recovery.h
    src/dialog_style.h
    src/ui_theme.h
    src/pen_settings.cpp
    src/pen_settings.h
)
target_link_libraries(canvasfabric_board PUBLIC canvasfabric_pen PRIVATE Qt6::Concurrent bcrypt cabinet windowsapp)
target_compile_definitions(canvasfabric_board PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

qt_add_executable(CanvasFabric WIN32
    src/main.cpp src/desktop_pen_switch.cpp src/desktop_pen_switch.h
    assets/canvasfabric.rc
)
qt_add_resources(CanvasFabric "application_icon" PREFIX "/" FILES assets/canvasfabric.ico)
target_link_libraries(CanvasFabric PRIVATE canvasfabric_board Qt6::Concurrent user32 dwmapi hid)
target_compile_definitions(CanvasFabric PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    target_compile_options(canvasfabric_pen PRIVATE /utf-8 /W4)
    target_compile_options(canvasfabric_board PRIVATE /utf-8 /W4)
    target_compile_options(CanvasFabric PRIVATE /utf-8 /W4)
endif()

install(TARGETS CanvasFabric RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
include(InstallRequiredSystemLibraries)

qt_generate_deploy_app_script(
    TARGET CanvasFabric
    OUTPUT_SCRIPT deploy_canvasfabric
    NO_TRANSLATIONS
)
install(SCRIPT "${deploy_canvasfabric}")
install(FILES THIRD-PARTY.md DESTINATION .)
install(DIRECTORY licenses/ DESTINATION licenses)

if(BUILD_TESTING)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)

    add_executable(CanvasFabricPenFilterTest tests/pen_filter_test.cpp)
    target_link_libraries(CanvasFabricPenFilterTest PRIVATE canvasfabric_pen user32)
    target_compile_definitions(CanvasFabricPenFilterTest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    add_test(NAME queued_pen_mouse_filter COMMAND CanvasFabricPenFilterTest)

    add_executable(CanvasFabricBoardEditingTest tests/board_editing_test.cpp)
    target_link_libraries(CanvasFabricBoardEditingTest PRIVATE canvasfabric_board Qt6::Test)
    add_test(NAME board_lasso_and_local_eraser COMMAND CanvasFabricBoardEditingTest)

    add_executable(CanvasFabricStorageTest tests/storage_test.cpp)
    target_link_libraries(CanvasFabricStorageTest PRIVATE canvasfabric_board Qt6::Test Qt6::Concurrent)
    if(MSVC)
        target_compile_options(CanvasFabricStorageTest PRIVATE /utf-8 /W4)
    endif()
    add_test(NAME storage_roundtrip COMMAND CanvasFabricStorageTest)

    set_tests_properties(queued_pen_mouse_filter board_lasso_and_local_eraser storage_roundtrip PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
    )
endif()

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_VENDOR CanvasFabric)
set(CPACK_PACKAGE_NAME CanvasFabric)
set(CPACK_PACKAGE_FILE_NAME "CanvasFabric-${PROJECT_VERSION}-win-x64")
include(CPack)
