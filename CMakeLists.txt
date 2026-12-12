cmake_minimum_required(VERSION 3.22)
project(SampliteExplorer VERSION 1.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# Classic Look (MIT): the themes, as a JUCE module. It needs JUCE to be available first.
FetchContent_Declare(classiclook
    GIT_REPOSITORY https://github.com/asanielofficial/Classic-Look.git
    GIT_TAG a7ae73c629e53104485853938a55d09202820efc
    SOURCE_SUBDIR juce)
FetchContent_MakeAvailable(classiclook)

set(COMMON_DEFS JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=1)

juce_add_gui_app(SampliteExplorer
    PRODUCT_NAME "Samplite Explorer"
    COMPANY_NAME "Samplite"
    BUNDLE_ID com.samplite.explorer)
target_sources(SampliteExplorer PRIVATE Source/Main.cpp Source/FileActions.cpp)
target_compile_definitions(SampliteExplorer PRIVATE ${COMMON_DEFS} APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(SampliteExplorer
    PRIVATE classic::classic_look juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

juce_add_console_app(ExplorerTests)
target_sources(ExplorerTests PRIVATE Tests/Tests.cpp Source/FileActions.cpp)
target_compile_definitions(ExplorerTests PRIVATE ${COMMON_DEFS})
target_link_libraries(ExplorerTests
    PRIVATE juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags)

enable_testing()
add_test(NAME ExplorerTests COMMAND ExplorerTests)

# Files the installer scripts pick up.
file(WRITE ${CMAKE_BINARY_DIR}/version.txt "${PROJECT_VERSION}")
configure_file(THIRD-PARTY.md ${CMAKE_BINARY_DIR}/licenses/THIRD-PARTY.md COPYONLY)
configure_file(${classiclook_SOURCE_DIR}/LICENSE ${CMAKE_BINARY_DIR}/licenses/ClassicLook.txt COPYONLY)
configure_file(${juce_SOURCE_DIR}/LICENSE.md ${CMAKE_BINARY_DIR}/licenses/JUCE.md COPYONLY)
