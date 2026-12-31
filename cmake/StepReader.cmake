# Only the desktop STEP viewer needs these files. Do not run npm or package scripts.
set(WAVETRACE_OCCT_ARCHIVE "" CACHE FILEPATH "Local occt-import-js-0.0.23.tgz for offline builds")
set(step_package "occt-import-js-0.0.23.tgz")
set(step_sha256 "eaab9ca7bf02799360d8fc70468dc8bf78eb2073c3fafb1ff982006e558fc1f3")
set(step_root "${CMAKE_BINARY_DIR}/_deps/step")
file(MAKE_DIRECTORY "${step_root}")
if(WAVETRACE_OCCT_ARCHIVE)
    set(step_archive "${WAVETRACE_OCCT_ARCHIVE}")
    file(SHA256 "${step_archive}" actual_sha256)
    if(NOT actual_sha256 STREQUAL step_sha256)
        message(FATAL_ERROR "WAVETRACE_OCCT_ARCHIVE must be the original ${step_package} (SHA256 ${step_sha256}).")
    endif()
else()
    # EXPECTED_HASH also skips the network when the cached archive matches.
    set(step_archive "${step_root}/${step_package}")
    file(DOWNLOAD "https://registry.npmjs.org/occt-import-js/-/${step_package}" "${step_archive}"
         EXPECTED_HASH "SHA256=${step_sha256}" TLS_VERIFY ON TIMEOUT 120 INACTIVITY_TIMEOUT 30)
endif()
set(step_dist "${step_root}/package/dist")
file(ARCHIVE_EXTRACT INPUT "${step_archive}" DESTINATION "${step_root}" PATTERNS
     package/dist/occt-import-js.js package/dist/occt-import-js.wasm
     package/dist/license.occt-import-js.txt package/dist/license.occt.txt)
