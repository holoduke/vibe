# One shader, through the shader cache (CMakeLists.txt "THE SHADER CACHE", docs/ARCHITECTURE.md "Build speed").
#   cmake -DGLSLC=<glslc> -DARGS="<switches>" -DSRC=<source> -DOUT=<out.spv> -DCACHE=<folder> -DGLSLC_ID=<id> -P shader_cache.cmake
# 1. glslc -E: the source with its includes and switches applied (a second at most), and the dependency
#    file for Ninja (<out>.d, naming <out>).
# 2. The key: that text + the switches + the compiler's version. In the cache: a copy. Not in it: the real
#    compile (from the source itself, so the bytes are what a plain build gives), then into the cache.
# A cache that cannot be written (no folder, a full disk) never fails the build: the shader is compiled.
string(REPLACE " " ";" _args "${ARGS}")
execute_process(
    COMMAND "${GLSLC}" ${_args} -E -MD -MF "${OUT}.d" -MT "${OUT}" "${SRC}" -o "${OUT}.pp"
    RESULT_VARIABLE _rc ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
    file(REMOVE "${OUT}.pp")
    message(FATAL_ERROR "${_err}")
endif()
file(SHA256 "${OUT}.pp" _text_hash)
file(REMOVE "${OUT}.pp")
string(SHA256 _key "${_text_hash}|${ARGS}|${GLSLC_ID}")
string(SUBSTRING "${_key}" 0 2 _sub)
set(_hit "${CACHE}/${_sub}/${_key}.spv")
if(EXISTS "${_hit}")
    file(COPY_FILE "${_hit}" "${OUT}" RESULT _copy_rc)
    if(_copy_rc EQUAL 0)
        file(TOUCH "${OUT}")              # (Ninja: made now)
        file(TOUCH_NOCREATE "${_hit}")    # (the cache's clean-up keeps what was used lately)
        return()
    endif()
endif()
execute_process(
    COMMAND "${GLSLC}" ${_args} "${SRC}" -o "${OUT}"
    RESULT_VARIABLE _rc ERROR_VARIABLE _err)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "${_err}")
endif()
if(_err)
    message(STATUS "${_err}")
endif()
# Into the cache under a temporary name first: two build folders may compile the same shader at once.
string(RANDOM LENGTH 8 _rnd)
file(MAKE_DIRECTORY "${CACHE}/${_sub}")
file(COPY_FILE "${OUT}" "${_hit}.${_rnd}.tmp" RESULT _copy_rc)
if(_copy_rc EQUAL 0)
    file(RENAME "${_hit}.${_rnd}.tmp" "${_hit}" RESULT _mv_rc)
    if(NOT _mv_rc EQUAL 0)
        file(REMOVE "${_hit}.${_rnd}.tmp")
    endif()
endif()
