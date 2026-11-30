# bigtop-analyze: the beat detection helper. The app starts it as a child process with a file of
# samples and reads beats as JSON from its stdout, so ONNX Runtime never runs in the show process.
# Links bigtop_core (chunking, peak picking) and ONNX Runtime, nothing else (no JUCE).
add_executable(bigtop_analyze main.cpp Model.cpp)
set_target_properties(bigtop_analyze PROPERTIES OUTPUT_NAME bigtop-analyze
                                                # Linux and macOS: find the runtime library next to the exe.
                                                BUILD_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>")
target_link_libraries(bigtop_analyze PRIVATE bigtop_core onnxruntime::onnxruntime)
bigtop_warnings(bigtop_analyze)

# What has to sit next to bigtop-analyze for it to run: the ONNX Runtime library and, on Windows,
# the VC runtime DLLs it needs (our own exes link the runtime statically; Microsoft's DLL does not).
set(BIGTOP_ANALYZE_RUNTIME "${BIGTOP_ORT_RUNTIME}")
if(MSVC)
    # The app-local runtime from the newest redist of any installed Visual Studio (a newer
    # runtime serves code built with an older compiler, so an old toolset can still ship a new
    # enough one). Candidates: the compiler in use (cl.exe sits in VC/Tools/MSVC/<version>/bin/
    # Host<arch>/<arch>, the DLLs in VC/Redist/MSVC/<version>/x64) and every install vswhere knows.
    cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH bigtop_vc)
    foreach(_ RANGE 1 6)
        cmake_path(GET bigtop_vc PARENT_PATH bigtop_vc)
    endforeach()
    set(bigtop_vc_roots "${bigtop_vc}")
    set(bigtop_vswhere "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer/vswhere.exe")
    if(EXISTS "${bigtop_vswhere}")
        execute_process(COMMAND "${bigtop_vswhere}" -all -products * -property installationPath
                        OUTPUT_VARIABLE bigtop_installs OUTPUT_STRIP_TRAILING_WHITESPACE)
        string(REGEX REPLACE "[\r\n]+" ";" bigtop_installs "${bigtop_installs}")
        foreach(install IN LISTS bigtop_installs)
            file(TO_CMAKE_PATH "${install}/VC" install)
            list(APPEND bigtop_vc_roots "${install}")
        endforeach()
    endif()
    # Each redist version folder (names such as 14.44.35112; skip the others) as "<version>|<root>".
    set(bigtop_redists "")
    foreach(root IN LISTS bigtop_vc_roots)
        file(GLOB versions LIST_DIRECTORIES true RELATIVE "${root}/Redist/MSVC" "${root}/Redist/MSVC/*")
        list(FILTER versions INCLUDE REGEX "^[0-9]+\\.[0-9.]+$")
        foreach(version IN LISTS versions)
            list(APPEND bigtop_redists "${version}|${root}")
        endforeach()
    endforeach()
    list(SORT bigtop_redists COMPARE NATURAL)
    list(POP_BACK bigtop_redists bigtop_newest)
    string(REPLACE "|" ";" bigtop_newest "${bigtop_newest}")
    list(GET bigtop_newest 0 bigtop_redist)
    list(GET bigtop_newest -1 bigtop_vc)
    file(GLOB bigtop_crt LIST_DIRECTORIES true "${bigtop_vc}/Redist/MSVC/${bigtop_redist}/x64/Microsoft.VC*.CRT")
    set(bigtop_crt_dlls msvcp140.dll msvcp140_1.dll vcruntime140.dll vcruntime140_1.dll)
    if(NOT bigtop_redist OR bigtop_redist VERSION_LESS BIGTOP_ORT_MIN_VC_RUNTIME)
        # An app-local runtime older than the one ONNX Runtime was built with crashes it (seen
        # with 14.29), so none is better: then the helper uses the runtime installed in Windows.
        message(WARNING "No Visual C++ redist ${BIGTOP_ORT_MIN_VC_RUNTIME} or newer in any installed Visual Studio (newest: '${bigtop_redist}'): "
                        "bigtop-analyze gets no VC runtime next to it and runs only where Windows has a new enough one installed.")
    else()
        foreach(dll IN LISTS bigtop_crt_dlls)
            if(NOT EXISTS "${bigtop_crt}/${dll}")
                message(FATAL_ERROR "${dll} is missing from ${bigtop_crt}.")
            endif()
            list(APPEND BIGTOP_ANALYZE_RUNTIME "${bigtop_crt}/${dll}")
        endforeach()
    endif()
endif()
set(BIGTOP_ANALYZE_RUNTIME "${BIGTOP_ANALYZE_RUNTIME}" PARENT_SCOPE)
add_custom_command(TARGET bigtop_analyze POST_BUILD
                   COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BIGTOP_ANALYZE_RUNTIME} "$<TARGET_FILE_DIR:bigtop_analyze>"
                   VERBATIM)

# The beat model, built by tools/build-beat-model.py (Python 3.12 or 3.13 with PyTorch) into this
# build folder: a venv here gets the hash-pinned packages once, and the model is rebuilt only when
# the script or its pins change. The script checks the model's accuracy and fails the build if it
# misses. BIGTOP_BEAT_CHECKPOINT (a local checkpoint file) avoids the download.
option(BIGTOP_BUILD_BEAT_MODEL "Build the beat model with Python as part of the build" ON)
set(BIGTOP_BEAT_MODEL_FILE "${CMAKE_BINARY_DIR}/beat-model/beat-this.onnx")
set(BIGTOP_BEAT_MODEL_FILE "${BIGTOP_BEAT_MODEL_FILE}" PARENT_SCOPE)
set(bigtop_model_script "${PROJECT_SOURCE_DIR}/tools/build-beat-model.py")
set(bigtop_model_pins "${PROJECT_SOURCE_DIR}/tools/beat-model-requirements.txt")
if(BIGTOP_BUILD_BEAT_MODEL)
    find_package(Python3 3.12...<3.14 COMPONENTS Interpreter)
    # Some Linux Pythons come without venv or pip (separate packages): then skip, not fail the build.
    if(Python3_Interpreter_FOUND)
        execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import venv, ensurepip"
                        RESULT_VARIABLE bigtop_no_venv OUTPUT_QUIET ERROR_QUIET)
    endif()
endif()
if(BIGTOP_BUILD_BEAT_MODEL AND Python3_Interpreter_FOUND AND bigtop_no_venv EQUAL 0)
    set(venv "${CMAKE_BINARY_DIR}/beat-model/venv")
    set(venv_python "${venv}/$<IF:$<PLATFORM_ID:Windows>,Scripts/python.exe,bin/python>")
    add_custom_command(OUTPUT "${venv}/installed.stamp"
                       COMMAND "${Python3_EXECUTABLE}" -m venv "${venv}"
                       COMMAND "${venv_python}" -m pip install --quiet --disable-pip-version-check --require-hashes -r "${bigtop_model_pins}"
                       COMMAND ${CMAKE_COMMAND} -E touch "${venv}/installed.stamp"
                       DEPENDS "${bigtop_model_pins}"
                       COMMENT "Installing the beat model's Python packages (once)" VERBATIM)
    add_custom_command(OUTPUT "${BIGTOP_BEAT_MODEL_FILE}"
                       COMMAND "${venv_python}" "${bigtop_model_script}" --out "${CMAKE_BINARY_DIR}/beat-model"
                       DEPENDS "${venv}/installed.stamp" "${bigtop_model_script}"
                       COMMENT "Building and checking the beat model" VERBATIM)
    add_custom_target(bigtop_beat_model ALL DEPENDS "${BIGTOP_BEAT_MODEL_FILE}")
else()
    if(NOT BIGTOP_BUILD_BEAT_MODEL)
        set(bigtop_why "BIGTOP_BUILD_BEAT_MODEL is OFF")
    elseif(NOT Python3_Interpreter_FOUND)
        set(bigtop_why "no Python 3.12 or 3.13 found")
    else()
        set(bigtop_why "${Python3_EXECUTABLE} has no venv or pip")
    endif()
    if(NOT EXISTS "${BIGTOP_BEAT_MODEL_FILE}")
        message(STATUS "No beat model (${bigtop_why}): run python tools/build-beat-model.py, then configure again. "
                       "Until then the model tests are skipped and the app has no beat detection.")
    endif()
endif()

# Catch2 tests that start the built helper. The model tests read the model from BIGTOP_BEAT_MODEL
# at run time (default: the build's own model) and are skipped when it is missing.
add_executable(bigtop_analyze_tests tests/AnalyzeTests.cpp)
target_link_libraries(bigtop_analyze_tests PRIVATE Catch2::Catch2WithMain nlohmann_json::nlohmann_json)
target_compile_definitions(bigtop_analyze_tests PRIVATE BIGTOP_ANALYZE="$<TARGET_FILE:bigtop_analyze>"
                                                        BIGTOP_DEFAULT_BEAT_MODEL="${BIGTOP_BEAT_MODEL_FILE}")
add_dependencies(bigtop_analyze_tests bigtop_analyze)
if(TARGET bigtop_beat_model)
    add_dependencies(bigtop_analyze_tests bigtop_beat_model)
endif()
bigtop_warnings(bigtop_analyze_tests)
# The "analyze:" prefix lets `ctest -R "^analyze:"` pick exactly these.
catch_discover_tests(bigtop_analyze_tests TEST_PREFIX "analyze:")
