cmake_minimum_required(VERSION 3.22)

# libQTExt 的 GTest。libQTExt 本身由 libQTExt.vcxproj（MSBuild）构建，这里单独起一个
# CMake 工程，把被测的 libQTExt 源码直接编进测试程序，头文件交给 AUTOMOC。
#
# Windows（x64 开发者命令行，单配置生成器；Debug 以外的配置都链 Release 版 libzce）：
#   cmake -S tests -B tests/build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#         -DCMAKE_PREFIX_PATH="C:/Qt/6.10.3/msvc2022_64;D:/Github/vcpkg/installed/x64-windows-static-md"
#   cmake --build tests/build
#   ctest --test-dir tests/build --output-on-failure
# 运行时 PATH 需带 Qt 的 bin。未设置 QT_QPA_PLATFORM 时测试自己切到 offscreen。
project(libqtext_tests LANGUAGES CXX)

include(CTest)
if(NOT BUILD_TESTING)
    return()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test)

find_package(GTest CONFIG QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG f8d7d77c06936315286eb55f8de22cd23c188571  # v1.14.0
    )
    FetchContent_MakeAvailable(googletest)
endif()

get_filename_component(LIBQTEXT_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
# 默认按 cxxproj/libsrc/libQTExt 的位置推算；在 git worktree 等别处检出时手动指定。
get_filename_component(_default_cxxproj_root "${LIBQTEXT_DIR}/../.." ABSOLUTE)
set(CXXPROJ_ROOT "${_default_cxxproj_root}" CACHE PATH
    "cxxproj workspace root (provides include/zce and the libzce build)")

# xTableView.cpp / xItemDelegate.cpp 用到 zce::Any，它的 JSON 转换实现在 libzce 里。
if(WIN32)
    # libzce.lib 是 MSBuild 的产物：Debug 是 /MDd，Release 是 /MD。它用到的 libuv / bz2 /
    # libcrypto 取自 CMAKE_PREFIX_PATH 里的 vcpkg 安装树，Debug 配置取其中 debug/lib 下的版本，
    # 免得一个进程里混两种 CRT。
    set(_zce_config Release)
    set(_zce_dep_hints "")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_zce_config Debug)
        foreach(_prefix IN LISTS CMAKE_PREFIX_PATH)
            list(APPEND _zce_dep_hints "${_prefix}/debug/lib")
        endforeach()
    endif()
    find_library(LIBQTEXT_ZCE_LIBRARY NAMES libzce
                 PATHS "${CXXPROJ_ROOT}/libsrc/libzce/bin/x64/${_zce_config}" NO_DEFAULT_PATH)
    find_library(LIBQTEXT_UV_LIBRARY NAMES libuv uv HINTS ${_zce_dep_hints})
    find_library(LIBQTEXT_BZ2_LIBRARY NAMES bz2d bz2 HINTS ${_zce_dep_hints})
    find_library(LIBQTEXT_CRYPTO_LIBRARY NAMES libcrypto HINTS ${_zce_dep_hints})
    foreach(_dep LIBQTEXT_UV_LIBRARY LIBQTEXT_BZ2_LIBRARY LIBQTEXT_CRYPTO_LIBRARY)
        if(NOT ${_dep})
            message(FATAL_ERROR "${_dep} not found; add the vcpkg install tree "
                                "(e.g. vcpkg/installed/x64-windows-static-md) to CMAKE_PREFIX_PATH")
        endif()
    endforeach()
    set(LIBQTEXT_ZCE_DEPS
        "${LIBQTEXT_UV_LIBRARY}" "${LIBQTEXT_BZ2_LIBRARY}" "${LIBQTEXT_CRYPTO_LIBRARY}"
        ws2_32 iphlpapi shlwapi psapi crypt32 userenv dbghelp ole32 advapi32 user32 shell32)
else()
    # 与 xRto 的 Linux 构建同一套依赖。
    find_library(LIBQTEXT_ZCE_LIBRARY NAMES zce libzce.a
                 PATHS "${CXXPROJ_ROOT}/lib/linux_x86_64" "${CXXPROJ_ROOT}/libsrc/libzce/build"
                 NO_DEFAULT_PATH)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBUV REQUIRED IMPORTED_TARGET libuv)
    find_package(OpenSSL REQUIRED)
    find_package(BZip2 REQUIRED)
    set(LIBQTEXT_ZCE_DEPS
        PkgConfig::LIBUV BZip2::BZip2 OpenSSL::SSL OpenSSL::Crypto uuid dl pthread)
endif()
if(NOT LIBQTEXT_ZCE_LIBRARY)
    message(FATAL_ERROR "libzce not found; build libsrc/libzce first "
                        "(or pass -DLIBQTEXT_ZCE_LIBRARY=<path to libzce>)")
endif()

set(LIBQTEXT_TABLE_SOURCES
    "${LIBQTEXT_DIR}/xItemDelegate.cpp"
    "${LIBQTEXT_DIR}/xItemDelegate.h"
    "${LIBQTEXT_DIR}/xTableEditor.cpp"
    "${LIBQTEXT_DIR}/xTableEditor.h"
    "${LIBQTEXT_DIR}/xTableHeader.cpp"
    "${LIBQTEXT_DIR}/xTableHeader.h"
    "${LIBQTEXT_DIR}/xTableView.cpp"
    "${LIBQTEXT_DIR}/xTableView.h"
)

# 追加模式：往占位行提交空值不新增行（xAbstractTableModel::setData / xTableView::paste）。
add_executable(test_append_mode_placeholder
    test_append_mode_placeholder.cpp
    ${LIBQTEXT_TABLE_SOURCES}
)
target_compile_definitions(test_append_mode_placeholder PRIVATE USE_GTEST_MAIN)
target_include_directories(test_append_mode_placeholder
    PRIVATE
        "${LIBQTEXT_DIR}"
        "${CXXPROJ_ROOT}/include"
)
target_link_libraries(test_append_mode_placeholder
    PRIVATE
        GTest::gtest
        GTest::gtest_main
        Qt6::Widgets
        Qt6::Test
        "${LIBQTEXT_ZCE_LIBRARY}"
        ${LIBQTEXT_ZCE_DEPS}
)
if(MSVC)
    target_compile_options(test_append_mode_placeholder PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME append_mode_placeholder COMMAND test_append_mode_placeholder)

# 列宽：比例模式与 stretchLastSection 的互斥、resizeEvent 调基类、UI 状态 v2、autoFitColumns。
add_executable(test_column_width
    test_column_width.cpp
    ${LIBQTEXT_TABLE_SOURCES}
)
target_compile_definitions(test_column_width PRIVATE USE_GTEST_MAIN)
target_include_directories(test_column_width
    PRIVATE
        "${LIBQTEXT_DIR}"
        "${CXXPROJ_ROOT}/include"
)
target_link_libraries(test_column_width
    PRIVATE
        GTest::gtest
        GTest::gtest_main
        Qt6::Widgets
        Qt6::Test
        "${LIBQTEXT_ZCE_LIBRARY}"
        ${LIBQTEXT_ZCE_DEPS}
)
if(MSVC)
    target_compile_options(test_column_width PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME column_width COMMAND test_column_width)

# 表头绘制：窄列保留左侧前缀并右侧省略、布尔列复选框避让、垂直表头复选框与图标宽度扣减。
add_executable(test_table_header
    test_table_header.cpp
    ${LIBQTEXT_TABLE_SOURCES}
)
target_compile_definitions(test_table_header PRIVATE USE_GTEST_MAIN)
target_include_directories(test_table_header
    PRIVATE
        "${LIBQTEXT_DIR}"
        "${CXXPROJ_ROOT}/include"
)
target_link_libraries(test_table_header
    PRIVATE
        GTest::gtest
        GTest::gtest_main
        Qt6::Widgets
        Qt6::Test
        "${LIBQTEXT_ZCE_LIBRARY}"
        ${LIBQTEXT_ZCE_DEPS}
)
if(MSVC)
    target_compile_options(test_table_header PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME table_header COMMAND test_table_header)

# 浮点显示：三档模式的精度口径、科学计数法格式串、UI 状态往返。
add_executable(test_number_display
    test_number_display.cpp
    ${LIBQTEXT_TABLE_SOURCES}
)
target_compile_definitions(test_number_display PRIVATE USE_GTEST_MAIN)
target_include_directories(test_number_display
    PRIVATE
        "${LIBQTEXT_DIR}"
        "${CXXPROJ_ROOT}/include"
)
target_link_libraries(test_number_display
    PRIVATE
        GTest::gtest
        GTest::gtest_main
        Qt6::Widgets
        Qt6::Test
        "${LIBQTEXT_ZCE_LIBRARY}"
        ${LIBQTEXT_ZCE_DEPS}
)
if(MSVC)
    target_compile_options(test_number_display PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME number_display COMMAND test_number_display)

# User selections commit without requiring focus loss.
add_executable(test_combo_commit test_combo_commit.cpp ${LIBQTEXT_TABLE_SOURCES})
target_compile_definitions(test_combo_commit PRIVATE USE_GTEST_MAIN)
target_include_directories(test_combo_commit PRIVATE "${LIBQTEXT_DIR}" "${CXXPROJ_ROOT}/include")
target_link_libraries(test_combo_commit PRIVATE
    GTest::gtest GTest::gtest_main Qt6::Widgets Qt6::Test
    "${LIBQTEXT_ZCE_LIBRARY}" ${LIBQTEXT_ZCE_DEPS})
if(MSVC)
    target_compile_options(test_combo_commit PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME combo_commit COMMAND test_combo_commit)

# 时间轴刻度文字：精简格式的进位规则与前一刻度查找。xTimeAxisFormat.h 只有头文件、只依赖 QtCore。
add_executable(test_time_axis_format test_time_axis_format.cpp)
target_include_directories(test_time_axis_format PRIVATE "${LIBQTEXT_DIR}")
target_link_libraries(test_time_axis_format PRIVATE GTest::gtest GTest::gtest_main Qt6::Core)
if(MSVC)
    target_compile_options(test_time_axis_format PRIVATE /utf-8)
endif()
add_test(NAME time_axis_format COMMAND test_time_axis_format)

# 量程与百分比互换：xQwtCurveScaling 按量程画曲线的换算。xValueRange.h 只有头文件、不依赖 Qt。
add_executable(test_value_range test_value_range.cpp)
target_include_directories(test_value_range PRIVATE "${LIBQTEXT_DIR}")
target_link_libraries(test_value_range PRIVATE GTest::gtest GTest::gtest_main)
if(MSVC)
    target_compile_options(test_value_range PRIVATE /utf-8)
endif()
add_test(NAME value_range COMMAND test_value_range)

# xQwtChartWidget（趋势图部件）：轴线、标题重入保护、setCurveData 的 NaN 策略、setAxisScale
# 的量程兜底。用例要真的画 QWT，而 libQTExt 自己不带 QWT 的预编译产物，所以把
# libsrc/libQWT 的源码编成一个只给测试用的静态库（不含 OpenGL 画布那两个文件，与 KeelDeck
# 的 CMake 同一口径；不定义 QWT_DLL，静态链接）。
find_package(Qt6 REQUIRED COMPONENTS PrintSupport Svg Concurrent)
file(GLOB LIBQTEXT_TEST_QWT_SOURCES "${CXXPROJ_ROOT}/libsrc/libQWT/*.cpp")
file(GLOB LIBQTEXT_TEST_QWT_HEADERS "${CXXPROJ_ROOT}/libsrc/libQWT/*.h")
list(FILTER LIBQTEXT_TEST_QWT_SOURCES EXCLUDE REGEX "qwt_plot_(glcanvas|opengl_canvas)\\.cpp$")
list(FILTER LIBQTEXT_TEST_QWT_HEADERS EXCLUDE REGEX "qwt_plot_(glcanvas|opengl_canvas)\\.h$")
add_library(libqtext_test_qwt STATIC EXCLUDE_FROM_ALL
    ${LIBQTEXT_TEST_QWT_SOURCES} ${LIBQTEXT_TEST_QWT_HEADERS})
target_include_directories(libqtext_test_qwt PUBLIC "${CXXPROJ_ROOT}/libsrc/libQWT")
target_link_libraries(libqtext_test_qwt PUBLIC
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::PrintSupport Qt6::Svg Qt6::Concurrent)
if(MSVC)
    target_compile_options(libqtext_test_qwt PRIVATE /utf-8 /wd4996)
endif()

add_executable(test_qwt_chart_widget
    test_qwt_chart_widget.cpp
    "${LIBQTEXT_DIR}/xQwtChartWidget.cpp"
    "${LIBQTEXT_DIR}/xQwtChartWidget.h"
    "${LIBQTEXT_DIR}/xQwtChart.cpp"
    "${LIBQTEXT_DIR}/xQwtChart.h"
)
target_compile_definitions(test_qwt_chart_widget PRIVATE USE_GTEST_MAIN)
target_include_directories(test_qwt_chart_widget PRIVATE "${LIBQTEXT_DIR}")
target_link_libraries(test_qwt_chart_widget PRIVATE
    GTest::gtest
    GTest::gtest_main
    Qt6::Widgets
    Qt6::Test
    libqtext_test_qwt
)
if(MSVC)
    target_compile_options(test_qwt_chart_widget PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME qwt_chart_widget COMMAND test_qwt_chart_widget)

add_executable(test_qwt_curve_scaling
    test_qwt_curve_scaling.cpp
    "${LIBQTEXT_DIR}/xQwtChart.cpp"
    "${LIBQTEXT_DIR}/xQwtChart.h"
)
target_compile_definitions(test_qwt_curve_scaling PRIVATE USE_GTEST_MAIN)
target_include_directories(test_qwt_curve_scaling PRIVATE "${LIBQTEXT_DIR}")
target_link_libraries(test_qwt_curve_scaling PRIVATE
    GTest::gtest
    GTest::gtest_main
    Qt6::Widgets
    Qt6::Test
    libqtext_test_qwt
)
if(MSVC)
    target_compile_options(test_qwt_curve_scaling PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME qwt_curve_scaling COMMAND test_qwt_curve_scaling)

add_executable(test_log_view
    test_log_view.cpp
    "${LIBQTEXT_DIR}/xLogView.cpp"
    "${LIBQTEXT_DIR}/xLogView.h"
    "${LIBQTEXT_DIR}/xTheme.cpp"
    "${LIBQTEXT_DIR}/xTheme.h"
    "${LIBQTEXT_DIR}/qtext.qrc"
)
set_target_properties(test_log_view PROPERTIES AUTORCC ON)
target_compile_definitions(test_log_view PRIVATE USE_GTEST_MAIN)
target_include_directories(test_log_view PRIVATE "${LIBQTEXT_DIR}" "${CXXPROJ_ROOT}/include")
target_link_libraries(test_log_view PRIVATE
    GTest::gtest
    GTest::gtest_main
    Qt6::Widgets
    Qt6::Svg
    Qt6::Test
)
if(MSVC)
    target_compile_options(test_log_view PRIVATE /utf-8 /wd4996)
endif()
add_test(NAME log_view COMMAND test_log_view)

# Tree Grid：[+]/[-] 展开框、点状连接线、选中行线色、QTreeWidget 版共用绘制、展开框点击。
add_executable(test_tree_grid
    test_tree_grid.cpp
    "${LIBQTEXT_DIR}/xTreeGridView.cpp"
    "${LIBQTEXT_DIR}/xTreeGridView.h"
    "${LIBQTEXT_DIR}/xTreeView.cpp"
    "${LIBQTEXT_DIR}/xTreeView.h"
)
target_include_directories(test_tree_grid PRIVATE "${LIBQTEXT_DIR}")
target_link_libraries(test_tree_grid PRIVATE GTest::gtest GTest::gtest_main Qt6::Widgets Qt6::Test)
if(MSVC)
    target_compile_options(test_tree_grid PRIVATE /utf-8)
endif()
add_test(NAME tree_grid COMMAND test_tree_grid)
# 高 DPI：分支区按逻辑像素画，150% / 200% 下同一组像素检查也要通过（用例按 devicePixelRatio 取样）。
add_test(NAME tree_grid_dpi150 COMMAND test_tree_grid)
set_tests_properties(tree_grid_dpi150 PROPERTIES ENVIRONMENT "QT_SCALE_FACTOR=1.5")
add_test(NAME tree_grid_dpi200 COMMAND test_tree_grid)
set_tests_properties(tree_grid_dpi200 PROPERTIES ENVIRONMENT "QT_SCALE_FACTOR=2")
