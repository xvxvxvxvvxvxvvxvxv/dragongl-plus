# The shaders may not use pow() and normalize() directly: what GLSL leaves
# undefined is NaN on real graphics cards and shows as black squares, but
# not on the software renderers the game is tested with. safe_pow() and
# safe_dir() of shaders/common.glsl are the way.
file(GLOB sources ${SHADERS}/*.vert ${SHADERS}/*.frag)
if(NOT sources)
    message(FATAL_ERROR "no shaders in ${SHADERS}")
endif()
set(bad "")
foreach(src ${sources})
    file(STRINGS ${src} lines REGEX "(^|[^_a-zA-Z])(pow|normalize) *\\(")
    foreach(line ${lines})
        string(APPEND bad "${src}: ${line}\n")
    endforeach()
endforeach()
foreach(guard scene.frag bloom_down.frag composite.frag)
    file(READ ${SHADERS}/${guard} text)
    if(NOT text MATCHES "finite\\(")
        string(APPEND bad "${guard} does not guard its colours with finite()\n")
    endif()
endforeach()
if(bad)
    message(FATAL_ERROR "${bad}")
endif()
