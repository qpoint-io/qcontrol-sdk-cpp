# Example plugins are shared libraries. A plugin author does not have to
# use this file. Each subdirectory compiles its own src/plugin.cpp.

function(qcontrol_cpp_plugin name)
    add_library(${name} SHARED src/plugin.cpp)
    target_include_directories(${name} PRIVATE "${QCONTROL_CPP_INCLUDE_DIR}")
    target_compile_features(${name} PRIVATE cxx_std_20)
    # The host loads the library by the plugin's own name, without a lib prefix.
    set_target_properties(${name} PROPERTIES PREFIX "" OUTPUT_NAME "${name}")
    # The host loads the DLL into a process that does not have the MinGW bin
    # directory on PATH. The driver flags belong on LINK_FLAGS. winpthread is
    # a library, so it has to follow the object file or the shared import
    # library is still selected.
    if(MINGW)
        set_property(TARGET ${name} APPEND_STRING PROPERTY LINK_FLAGS " -static-libgcc -static-libstdc++")
        target_link_libraries(${name} PRIVATE "-Wl,-Bstatic" "-lwinpthread" "-Wl,-Bdynamic")
    endif()
endfunction()

add_subdirectory(file-logger)
add_subdirectory(access-control)
add_subdirectory(byte-counter)
add_subdirectory(content-filter)
add_subdirectory(text-transform)
add_subdirectory(exec-logger)
add_subdirectory(net-logger)
add_subdirectory(net-transform)
add_subdirectory(http-logger)
add_subdirectory(http-rewrite)
add_subdirectory(websocket-rewrite)
add_subdirectory(sse-rewrite)
add_subdirectory(netstat-observe)
