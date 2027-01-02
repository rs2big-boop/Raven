# Translate FindOpenSSL's ordered link interface to quoted C++ argument
# literals for the native compiler's direct host-process invocation.
function(raven_native_crypto_dependencies output)
    set(args "")
    foreach(dep IN LISTS OPENSSL_CRYPTO_LIBRARIES)
        if(dep STREQUAL OPENSSL_CRYPTO_LIBRARY OR dep STREQUAL "OpenSSL::Crypto" OR dep IN_LIST CMAKE_DL_LIBS)
            continue()
        endif()
        if(IS_ABSOLUTE "${dep}" OR dep MATCHES "^-")
            set(arg "${dep}")
        # pkg-config's -l:filename is reported by FindOpenSSL as :filename,
        # e.g. a versioned libjitterentropy shared library without -dev symlink.
        elseif(dep MATCHES "^:?[A-Za-z0-9_.+-]+$")
            set(arg "-l${dep}")
        else()
            continue()
        endif()
        string(REPLACE "\\" "\\\\" arg "${arg}")
        string(REPLACE "\"" "\\\"" arg "${arg}")
        string(APPEND args "    \"${arg}\",\n")
    endforeach()
    set(${output} "${args}" PARENT_SCOPE)
endfunction()
