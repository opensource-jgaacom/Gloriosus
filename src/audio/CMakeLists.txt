function(add_whisper_dependencies)
    foreach(dep IN ITEMS ggml whisper.cpp)
        if(NOT EXISTS "${PROJECT_SOURCE_DIR}/externals/${dep}/CMakeLists.txt")
            message(FATAL_ERROR "Initialize the submodule with: git submodule update --init externals/${dep}")
        endif()
    endforeach()
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_STATIC_LIBS ON)
    set(GGML_NATIVE OFF)
    set(GGML_BUILD_EXAMPLES OFF)
    set(GGML_BUILD_TESTS OFF)
    set(GGML_METAL OFF)
    set(WHISPER_BUILD_IS_DEV OFF)
    set(WHISPER_BUILD_TESTS OFF)
    set(WHISPER_BUILD_EXAMPLES OFF)
    set(WHISPER_BUILD_SERVER OFF)
    add_subdirectory("${PROJECT_SOURCE_DIR}/externals/ggml" ggml EXCLUDE_FROM_ALL)
    add_subdirectory("${PROJECT_SOURCE_DIR}/externals/whisper.cpp" whisper EXCLUDE_FROM_ALL)
endfunction()

add_whisper_dependencies()

add_library(gloriosus-audio STATIC
    local_transcriber.cpp
    microphone_recorder.cpp
    model_download.cpp
)
target_include_directories(gloriosus-audio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gloriosus-audio
    PUBLIC gloriosus-api Qt6::Multimedia
    PRIVATE Qt6::Concurrent Qt6::Network QCoro6::Core QCoro6::Network whisper logfault::logfault
)
