# ONNX Runtime for the beat detection helper (analyze/), never for the app itself.
#
# One pinned release, from Microsoft's NuGet package: that single file holds the headers and the
# prebuilt library for Windows x64, Linux x64 and macOS arm64. Downloaded once into
# build/_deps/onnxruntime and checked against its SHA-256; a new version is a change of its own.
# On success it defines the imported target onnxruntime::onnxruntime (its includes are SYSTEM, so
# our warning flags do not reach the ONNX Runtime headers) and sets BIGTOP_ORT_RUNTIME, the shared
# library that has to sit next to the helper. Otherwise it warns once and defines nothing.

set(BIGTOP_ORT_VERSION 1.32.0)
# A cache variable so a mirror (or, in a check, an unreachable host) can stand in; the hash stays pinned.
set(BIGTOP_ORT_URL "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${BIGTOP_ORT_VERSION}/microsoft.ml.onnxruntime.${BIGTOP_ORT_VERSION}.nupkg"
    CACHE STRING "Where the pinned ONNX Runtime package is downloaded from")
set(BIGTOP_ORT_SHA256 a9150bc2992cbbb6722070da9910e1ffa989a8bfc67bdd5bb8e745ca755641db)
# The Visual C++ version this onnxruntime.dll was linked with (dumpbin /headers: "linker version");
# the app-local VC runtime next to the helper must be at least this new.
set(BIGTOP_ORT_MIN_VC_RUNTIME 14.44)

# The package's runtime folder for this platform, the library's file name in it, and the name the
# loader looks for (the library's SONAME or install name), which is what sits next to the helper.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" bigtop_ort_cpu)
set(bigtop_ort_rid "")
if(WIN32 AND bigtop_ort_cpu MATCHES "^(amd64|x86_64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(bigtop_ort_rid win-x64)
    set(bigtop_ort_lib onnxruntime.dll)
    set(bigtop_ort_load onnxruntime.dll)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND bigtop_ort_cpu MATCHES "^(amd64|x86_64)$")
    set(bigtop_ort_rid linux-x64)
    set(bigtop_ort_lib libonnxruntime.so)
    set(bigtop_ort_load libonnxruntime.so.1)
elseif(APPLE AND bigtop_ort_cpu MATCHES "^(arm64|aarch64)$")
    # The package has no x86_64 or universal macOS library, so Intel Macs build without the helper.
    set(bigtop_ort_rid osx-arm64)
    set(bigtop_ort_lib libonnxruntime.dylib)
    set(bigtop_ort_load libonnxruntime.1.dylib)
endif()
if(NOT bigtop_ort_rid)
    message(WARNING "No pinned ONNX Runtime for ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}: building without beat detection (bigtop-analyze).")
    return()
endif()

set(bigtop_ort_dir "${CMAKE_BINARY_DIR}/_deps/onnxruntime")
set(bigtop_ort_pkg "${bigtop_ort_dir}/onnxruntime-${BIGTOP_ORT_VERSION}.nupkg")
set(bigtop_ort_root "${bigtop_ort_dir}/${BIGTOP_ORT_VERSION}")
set(bigtop_ort_native "${bigtop_ort_root}/runtimes/${bigtop_ort_rid}/native")
if(NOT EXISTS "${bigtop_ort_native}/${bigtop_ort_load}")
    # A package already there with the right hash is used as it is (a cache or an offline copy).
    set(bigtop_ort_hash "")
    if(EXISTS "${bigtop_ort_pkg}")
        file(SHA256 "${bigtop_ort_pkg}" bigtop_ort_hash)
    endif()
    if(NOT bigtop_ort_hash STREQUAL BIGTOP_ORT_SHA256)
        # No EXPECTED_HASH here: with it a failed download is a fatal error, and an offline machine
        # could not configure even core. The hash is checked right after instead.
        file(DOWNLOAD "${BIGTOP_ORT_URL}" "${bigtop_ort_pkg}" STATUS bigtop_ort_status)
        list(GET bigtop_ort_status 0 bigtop_ort_code)
        if(NOT bigtop_ort_code EQUAL 0)
            list(GET bigtop_ort_status 1 bigtop_ort_error)
            file(REMOVE "${bigtop_ort_pkg}")
            message(WARNING "ONNX Runtime ${BIGTOP_ORT_VERSION} could not be downloaded (${bigtop_ort_error}): building without beat detection (bigtop-analyze).")
            return()
        endif()
        file(SHA256 "${bigtop_ort_pkg}" bigtop_ort_hash)
        if(NOT bigtop_ort_hash STREQUAL BIGTOP_ORT_SHA256)
            # A different file under the pinned name is never used: it may have been tampered with.
            file(REMOVE "${bigtop_ort_pkg}")
            message(FATAL_ERROR "The ONNX Runtime package from ${BIGTOP_ORT_URL} has SHA-256 ${bigtop_ort_hash}, not the pinned ${BIGTOP_ORT_SHA256}.")
        endif()
    endif()
    # Only the headers and this platform's library; the package also holds other platforms.
    file(ARCHIVE_EXTRACT INPUT "${bigtop_ort_pkg}" DESTINATION "${bigtop_ort_root}"
         PATTERNS "build/native/include/*" "runtimes/${bigtop_ort_rid}/native/*")
    if(NOT bigtop_ort_load STREQUAL bigtop_ort_lib)
        file(COPY_FILE "${bigtop_ort_native}/${bigtop_ort_lib}" "${bigtop_ort_native}/${bigtop_ort_load}")
    endif()
    # The checked package is not needed any more (180 MB); the extracted files are what CI caches.
    file(REMOVE "${bigtop_ort_pkg}")
endif()

add_library(onnxruntime::onnxruntime SHARED IMPORTED GLOBAL)
set_target_properties(onnxruntime::onnxruntime PROPERTIES
    IMPORTED_LOCATION "${bigtop_ort_native}/${bigtop_ort_load}"
    INTERFACE_INCLUDE_DIRECTORIES "${bigtop_ort_root}/build/native/include")
if(WIN32)
    set_target_properties(onnxruntime::onnxruntime PROPERTIES IMPORTED_IMPLIB "${bigtop_ort_native}/onnxruntime.lib")
endif()
set(BIGTOP_ORT_RUNTIME "${bigtop_ort_native}/${bigtop_ort_load}")
