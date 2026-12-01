cmake_minimum_required(VERSION 3.24)
project(CanvasFabric VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

if(NOT WIN32)
    message(FATAL_ERROR "CanvasFabric currently targets Windows.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)

add_library(canvasfabric_pen STATIC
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
    src/pen_settings.cpp
    src/pen_settings.h
)
target_link_libraries(canvasfabric_board PUBLIC canvasfabric_pen)

qt_add_executable(CanvasFabric WIN32 src/main.cpp src/desktop_pen_switch.cpp src/desktop_pen_switch.h src/pen_range_mapping.h)
target_link_libraries(CanvasFabric PRIVATE canvasfabric_board user32 dwmapi hid)
target_compile_definitions(CanvasFabric PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

qt_add_executable(CanvasFabricInputProbe WIN32 src/input_probe.cpp src/desktop_pointer_probe.cpp src/desktop_pointer_probe.h)
target_link_libraries(CanvasFabricInputProbe PRIVATE canvasfabric_pen user32)
target_compile_definitions(CanvasFabricInputProbe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    target_compile_options(canvasfabric_pen PRIVATE /utf-8 /W4)
    target_compile_options(canvasfabric_board PRIVATE /utf-8 /W4)
    target_compile_options(CanvasFabric PRIVATE /utf-8 /W4)
    target_compile_options(CanvasFabricInputProbe PRIVATE /utf-8 /W4)
endif()

install(TARGETS CanvasFabric CanvasFabricInputProbe RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
include(InstallRequiredSystemLibraries)

qt_generate_deploy_app_script(
    TARGET CanvasFabric
    OUTPUT_SCRIPT deploy_canvasfabric
    NO_TRANSLATIONS
)
install(SCRIPT "${deploy_canvasfabric}")

qt_generate_deploy_app_script(
    TARGET CanvasFabricInputProbe
    OUTPUT_SCRIPT deploy_input_probe
    NO_TRANSLATIONS
)
install(SCRIPT "${deploy_input_probe}")

if(BUILD_TESTING)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)

    add_executable(CanvasFabricPenFilterTest tests/pen_filter_test.cpp)
    target_link_libraries(CanvasFabricPenFilterTest PRIVATE canvasfabric_pen user32)
    target_compile_definitions(CanvasFabricPenFilterTest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    add_test(NAME queued_pen_mouse_filter COMMAND CanvasFabricPenFilterTest)

    add_executable(CanvasFabricBoardEditingTest tests/board_editing_test.cpp)
    target_link_libraries(CanvasFabricBoardEditingTest PRIVATE canvasfabric_board Qt6::Test)
    add_test(NAME board_lasso_and_local_eraser COMMAND CanvasFabricBoardEditingTest)

    add_executable(CanvasFabricPenRangeTest tests/pen_range_mapping_test.cpp)
    target_link_libraries(CanvasFabricPenRangeTest PRIVATE Qt6::Core)
    add_test(NAME pen_handoff_reaches_canvas_edges COMMAND CanvasFabricPenRangeTest)

    set_tests_properties(queued_pen_mouse_filter board_lasso_and_local_eraser pen_handoff_reaches_canvas_edges PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
    )
endif()

set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_VENDOR CanvasFabric)
set(CPACK_PACKAGE_NAME CanvasFabric)
set(CPACK_PACKAGE_FILE_NAME "CanvasFabric-${PROJECT_VERSION}-win-x64")
include(CPack)
