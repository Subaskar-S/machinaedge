# Applies the project warning policy to a first-party target.
# Third-party targets (GoogleTest, ...) deliberately do not use this function.
function(machinaedge_configure_target target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic
            -Wshadow -Wconversion -Wsign-conversion
            -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual
            -Wnull-dereference -Wdouble-promotion -Wformat=2)
        if(MACHINAEDGE_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
