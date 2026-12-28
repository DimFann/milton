# A host can add this directory after providing SDL3::SDL3.
add_library(mlt_canvas INTERFACE)
add_library(mlt::canvas ALIAS mlt_canvas)
target_compile_features(mlt_canvas INTERFACE cxx_std_17)
target_include_directories(mlt_canvas INTERFACE "${CMAKE_CURRENT_LIST_DIR}/..")
add_library(mlt_sdl3 INTERFACE)
add_library(mlt::sdl3 ALIAS mlt_sdl3)
target_link_libraries(mlt_sdl3 INTERFACE mlt::canvas SDL3::SDL3)
