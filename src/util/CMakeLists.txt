cmake_minimum_required(VERSION 3.12)
cmake_policy(VERSION 3.12)

set(util_CORE_SOURCES
    Assert.cpp
    GzUtil.cpp
    OutputStream.cpp
    PathUtil.cpp
    PlaceholderString.cpp
    StringUtils.cpp
    Util.cpp
    XojPreviewExtractor.cpp
    raii/CStringWrapper.cpp
)

add_library(util_core STATIC ${util_CORE_SOURCES})
target_link_libraries(util_core PUBLIC xoj::defaults PkgConfig::ThumbnailerModules ZLIB::ZLIB)
target_compile_features(util_core PUBLIC ${PROJECT_CXX_FEATURES} cxx_std_20)
target_include_directories(util_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
add_library(xoj::util_core ALIAS util_core)

# Util is pretty small so GLOB_RECURSE is sufficient
unset(util_SOURCES)
file(GLOB_RECURSE util_SOURCES CONFIGURE_DEPENDS *.cpp *.h)
foreach(_core_src IN LISTS util_CORE_SOURCES)
    list(REMOVE_ITEM util_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_core_src}")
endforeach()

add_library(util STATIC ${util_SOURCES})
target_link_libraries(util PUBLIC xoj::util_core xoj::defaults xoj::external_modules)
target_compile_features(util PUBLIC ${PROJECT_CXX_FEATURES} cxx_std_20)
target_include_directories(util PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
add_library(xoj::util ALIAS util)
