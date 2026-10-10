if (NOT DEFINED NGL_ANDROID_ENV)
    message(FATAL_ERROR "NGL_ANDROID_ENV must be set")
endif()

set(NGL_ANDROID_ENV ${NGL_ANDROID_ENV}/${ANDROID_ABI})
set(NGL_LIB_PATH ${NGL_ANDROID_ENV}/lib)
set(NGL_HEADER_PATH ${NGL_ANDROID_ENV}/include)

cmake_minimum_required(VERSION 3.22.1)

project("nope_jni")

add_library(${CMAKE_PROJECT_NAME} SHARED
        nope_jni.c
        canvas.c
        nopegl.c
        nopemedia.c
        nopeaudio.c
)

include_directories(${NGL_HEADER_PATH})

set(NGL_LIBS
        nopegl
        nopegpu
        nopemedia
        nopeaudio
        avfilter
        swresample
        swscale
        avformat
        avcodec
        avutil
        avdevice
        fribidi
        harfbuzz
        harfbuzz-raster
        lcms2
        )

foreach(LIB ${NGL_LIBS})
    add_library(${LIB} SHARED IMPORTED)
    set_target_properties(${LIB} PROPERTIES IMPORTED_LOCATION ${NGL_LIB_PATH}/lib${LIB}.so)
endforeach()

target_link_libraries(${CMAKE_PROJECT_NAME}
        log
        android
        jnigraphics
        nativewindow
        mediandk
        EGL
        GLESv2
        vulkan
        m
        c++_shared
        ${NGL_LIBS}
        )
