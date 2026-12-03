cmake_minimum_required(VERSION 3.20)
project(K380FnLock VERSION 1.0.1 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "K380FnLock requires Windows.")
endif()

add_executable(K380FnLock WIN32 main.cpp keyboard.cpp bluetooth.cpp app.rc)
target_compile_features(K380FnLock PRIVATE cxx_std_17)
set_target_properties(K380FnLock PROPERTIES
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(K380FnLock PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(K380FnLock PRIVATE hid cfgmgr32 user32 shell32 advapi32 bthprops)

if(MSVC)
    target_compile_options(K380FnLock PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/W4;/utf-8>
        $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:/O1>)
    target_link_options(K380FnLock PRIVATE /MANIFEST:NO $<$<CONFIG:Release>:/OPT:REF;/OPT:ICF>)
elseif(MINGW)
    target_compile_options(K380FnLock PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>
        $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:-Os;-ffunction-sections;-fdata-sections>)
    target_link_options(K380FnLock PRIVATE -municode -static
        $<$<CONFIG:Release>:-s;-Wl,--gc-sections>)
endif()
