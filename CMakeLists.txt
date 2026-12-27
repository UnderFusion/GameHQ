cmake_minimum_required(VERSION 3.24)

# Version comes from the VERSION file (single source of truth, see docs/versioning.md)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" GAMEHQ_VERSION_FULL)
string(STRIP "${GAMEHQ_VERSION_FULL}" GAMEHQ_VERSION_FULL)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" GAMEHQ_VERSION_BASE "${GAMEHQ_VERSION_FULL}")

# The compact About / What's New modal must remain useful offline. The
# versioned release-note source and its generated bundles are the only source
# of that text, so keep the generated index tied to VERSION at configure time
# and a release cannot quietly ship the previous build's notes.
set(GAMEHQ_RELEASE_NOTES_INDEX
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/release-notes/generated/release-notes.index.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${GAMEHQ_RELEASE_NOTES_INDEX}")
file(READ "${GAMEHQ_RELEASE_NOTES_INDEX}" GAMEHQ_RELEASE_NOTES_INDEX_JSON)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_VERSION ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_INDEX_ERROR
    GET "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" current_version)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_SCHEMA ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_SCHEMA_ERROR
    GET "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" schema_version)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_SOURCE ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_SOURCE_ERROR
    GET "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" source_locale)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_HISTORY_LIMIT ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_HISTORY_ERROR
    GET "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" history_limit)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_DOCUMENTS ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_DOCUMENTS_ERROR
    LENGTH "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" documents)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_BUNDLES ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_BUNDLES_ERROR
    LENGTH "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" bundles)
string(JSON GAMEHQ_RELEASE_NOTES_INDEX_FIRST_VERSION ERROR_VARIABLE GAMEHQ_RELEASE_NOTES_FIRST_ERROR
    GET "${GAMEHQ_RELEASE_NOTES_INDEX_JSON}" documents 0 version)
if(GAMEHQ_RELEASE_NOTES_INDEX_ERROR OR GAMEHQ_RELEASE_NOTES_SCHEMA_ERROR
   OR GAMEHQ_RELEASE_NOTES_SOURCE_ERROR OR GAMEHQ_RELEASE_NOTES_HISTORY_ERROR
   OR GAMEHQ_RELEASE_NOTES_DOCUMENTS_ERROR OR GAMEHQ_RELEASE_NOTES_BUNDLES_ERROR
   OR GAMEHQ_RELEASE_NOTES_FIRST_ERROR
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_SCHEMA EQUAL 2
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_SOURCE STREQUAL "en-US"
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_HISTORY_LIMIT EQUAL 12
   OR GAMEHQ_RELEASE_NOTES_INDEX_DOCUMENTS LESS 1
   OR GAMEHQ_RELEASE_NOTES_INDEX_DOCUMENTS GREATER 13
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_BUNDLES EQUAL 16
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_FIRST_VERSION STREQUAL GAMEHQ_RELEASE_NOTES_INDEX_VERSION
   OR NOT GAMEHQ_RELEASE_NOTES_INDEX_VERSION STREQUAL GAMEHQ_VERSION_FULL)
    message(FATAL_ERROR
        "generated release-note index must be schema 2, en-US, history limit 12, "
        "cover sixteen bundles, and match VERSION '${GAMEHQ_VERSION_FULL}' "
        "(index version: '${GAMEHQ_RELEASE_NOTES_INDEX_VERSION}')")
endif()

project(GameHQ VERSION ${GAMEHQ_VERSION_BASE} LANGUAGES C CXX)

include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "Disable miniz examples" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "Disable miniz fuzzers" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "Disable miniz tests" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "Disable miniz install rules" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static dependencies" FORCE)
FetchContent_Declare(miniz
    URL https://github.com/richgel999/miniz/archive/refs/tags/3.1.2.tar.gz
    URL_HASH SHA256=98468f8924934b723276680f85238b6c78bf1f8b49b4459cc9b7214a20e2e9fb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(miniz)

# Release-manifest verification uses the reviewed upstream Ed25519
# implementation. Keep this an exact immutable archive pin; 4.0.3 contains
# the June 2026 EdDSA timing-leak fix (docs/release-manifest-security-review.md).
FetchContent_Declare(monocypher
    URL https://monocypher.org/download/monocypher-4.0.3.tar.gz
    URL_HASH SHA512=40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(monocypher)

# Tests are opt-in so a normal build/run stays as fast as it was; start.bat does
# not enable them. Enabling them no longer changes what the shipped binaries
# trust: the TEST-ONLY signing key lives in a separate trust library that only
# test targets link, so one build tree is both shippable and testable.
option(GAMEHQ_BUILD_TESTS "Build the automated test target" OFF)
option(GAMEHQ_INTERNAL_OVERLAY_PANELS "Enable the development overlay panel prototype" OFF)
# Explicitly enabled only by the Beta 4 packaging build; normal builds stay OFF.
option(GAMEHQ_SONY_HID_READER_DEFAULT "Enable the bounded Sony HID reader by build default" OFF)
# Beta number of a GitHub pre-release build ("beta3" for tag v<VERSION>-beta3),
# empty for stable and development builds. VERSION never carries it; the
# updater needs it to tell betas of one version apart. validate-release.ps1
# requires it to match the tag being packaged.
set(GAMEHQ_PRERELEASE "" CACHE STRING "Pre-release suffix of this build, e.g. beta3; empty for stable")
if(NOT GAMEHQ_PRERELEASE STREQUAL "" AND NOT GAMEHQ_PRERELEASE MATCHES "^beta[1-9][0-9]*$")
    message(FATAL_ERROR "GAMEHQ_PRERELEASE must be empty or betaN, got '${GAMEHQ_PRERELEASE}'")
endif()
# Telegram Integrated (TDLib account sharing) is owner-deferred (plan t13/t25).
# Developer-only: a standard build never registers it, whatever config.json says.
option(GAMEHQ_TELEGRAM_INTEGRATED
    "Build Telegram Integrated into the Share providers (developer only, default OFF)" OFF)
option(GAMEHQ_ENABLE_PSEUDO_LOCALES
    "Expose development-only en-XA and ar-XB pseudo-locales"
    OFF)

# Pseudo catalogs and their internal registry exist only in the build tree.
# Production targets never embed or package them unless explicitly opted in.
if(GAMEHQ_BUILD_TESTS OR GAMEHQ_ENABLE_PSEUDO_LOCALES)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
    set(GAMEHQ_PSEUDO_I18N_DIR "${CMAKE_BINARY_DIR}/pseudo-i18n")
    set(GAMEHQ_PSEUDO_MANIFEST "${GAMEHQ_PSEUDO_I18N_DIR}/locales.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/i18n/generate_pseudo.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/locales.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/extracted/messages.json")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/i18n/generate_pseudo.py"
            --root "${CMAKE_CURRENT_SOURCE_DIR}"
            --output-dir "${GAMEHQ_PSEUDO_I18N_DIR}"
            --manifest-output "${GAMEHQ_PSEUDO_MANIFEST}"
        RESULT_VARIABLE GAMEHQ_PSEUDO_GENERATION_RESULT
        ERROR_VARIABLE GAMEHQ_PSEUDO_GENERATION_ERROR)
    if(NOT GAMEHQ_PSEUDO_GENERATION_RESULT EQUAL 0)
        message(FATAL_ERROR "Pseudo-locale generation failed: ${GAMEHQ_PSEUDO_GENERATION_ERROR}")
    endif()
endif()
# Escape hatch only. It stays OFF for every configuration this project builds,
# including test builds; tests get the RFC vector key from
# gamehq_release_trust_testkeys instead. packaging/validate-release.ps1 refuses
# to publish a production package whose updater reports a gamehq-test key.
option(GAMEHQ_RELEASE_TRUST_TEST_KEYS
    "Compile the TEST-ONLY release signing key into the SHIPPED trust table"
    OFF)

# The production trust input contains public material only. CMake generates one
# header shared by the app and static updater; private signing material never
# enters the source tree or compiler command line.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/packaging/release-trust.json"
    GAMEHQ_RELEASE_TRUST_JSON)
string(JSON GAMEHQ_RELEASE_TRUST_SCHEMA GET "${GAMEHQ_RELEASE_TRUST_JSON}" schemaVersion)
string(JSON GAMEHQ_PRODUCTION_KEY_ID GET "${GAMEHQ_RELEASE_TRUST_JSON}" currentKey keyId)
string(JSON GAMEHQ_PRODUCTION_PUBLIC_KEY_BASE64 GET
    "${GAMEHQ_RELEASE_TRUST_JSON}" currentKey publicKeyBase64)
string(JSON GAMEHQ_PRODUCTION_KEY_STATE GET
    "${GAMEHQ_RELEASE_TRUST_JSON}" currentKey state)
string(JSON GAMEHQ_PRODUCTION_MINIMUM_RELEASE_SEQUENCE GET
    "${GAMEHQ_RELEASE_TRUST_JSON}" currentKey minimumReleaseSequence)
string(LENGTH "${GAMEHQ_PRODUCTION_KEY_ID}" GAMEHQ_PRODUCTION_KEY_ID_LENGTH)
string(LENGTH "${GAMEHQ_PRODUCTION_PUBLIC_KEY_BASE64}"
    GAMEHQ_PRODUCTION_PUBLIC_KEY_BASE64_LENGTH)
if(NOT GAMEHQ_RELEASE_TRUST_SCHEMA EQUAL 1
   OR NOT GAMEHQ_PRODUCTION_KEY_STATE STREQUAL "current"
   OR GAMEHQ_PRODUCTION_KEY_ID_LENGTH GREATER 64
   OR NOT GAMEHQ_PRODUCTION_KEY_ID MATCHES "^[a-z0-9][a-z0-9._-]*$"
   OR NOT GAMEHQ_PRODUCTION_PUBLIC_KEY_BASE64_LENGTH EQUAL 44
   OR NOT GAMEHQ_PRODUCTION_PUBLIC_KEY_BASE64 MATCHES "^[A-Za-z0-9+/]*=$"
   OR GAMEHQ_PRODUCTION_MINIMUM_RELEASE_SEQUENCE LESS 1)
    message(FATAL_ERROR "packaging/release-trust.json is invalid")
endif()
configure_file(src/security/ReleaseTrustConfig.h.in
    generated/ReleaseTrustConfig.h @ONLY)

# Compiler warnings for GameHQ's own targets (never -Werror). Applied per
# target and to C++ only, so the FetchContent dependencies (miniz, the
# monocypher C sources compiled into the trust library) and third_party code
# keep their upstream flags. Two cosmetic categories stay off:
#  - missing-field-initializers: aggregate initializers deliberately leave the
#    trailing QString members of structs like ControlId::DeviceProfile empty;
#  - cast-function-type: the FARPROC casts of the GetProcAddress idiom.
function(gamehq_enable_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wall -Wextra
            -Wno-missing-field-initializers -Wno-cast-function-type>)
endfunction()

# One definition of the trust library, instantiated at most twice from the same
# sources: the shipped gamehq_release_trust, and - only in a test build - the
# TEST-ONLY gamehq_release_trust_testkeys (src/CMakeLists.txt). Keeping both on
# one recipe means the variant a test verifies can never drift from the variant
# the release ships; the trust table is the single difference between them.
function(gamehq_add_release_trust_library target trust_test_keys)
    add_library(${target} STATIC
        "${CMAKE_SOURCE_DIR}/src/security/ReleaseTrust.cpp"
        "${CMAKE_SOURCE_DIR}/src/security/ReleaseTrust.h"
        "${CMAKE_SOURCE_DIR}/src/security/ReleaseManifest.cpp"
        "${CMAKE_SOURCE_DIR}/src/security/ReleaseManifest.h"
        "${CMAKE_SOURCE_DIR}/src/core/Sha256.cpp"
        "${CMAKE_SOURCE_DIR}/src/core/Sha256.h"
        "${GAMEHQ_MONOCYPHER_SOURCE_DIR}/src/monocypher.c"
        "${GAMEHQ_MONOCYPHER_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
    target_include_directories(${target} PUBLIC
        "${CMAKE_SOURCE_DIR}/src"
        PRIVATE "${CMAKE_BINARY_DIR}/generated"
                "${GAMEHQ_MONOCYPHER_SOURCE_DIR}/src"
                "${GAMEHQ_MONOCYPHER_SOURCE_DIR}/src/optional")
    target_link_libraries(${target} PUBLIC bcrypt)
    gamehq_enable_warnings(${target})
    if(trust_test_keys)
        target_compile_definitions(${target} PUBLIC GAMEHQ_RELEASE_TRUST_TEST_KEYS)
    endif()
endfunction()

set(GAMEHQ_MONOCYPHER_SOURCE_DIR "${monocypher_SOURCE_DIR}"
    CACHE INTERNAL "Vendored monocypher checkout shared by both trust libraries")
gamehq_add_release_trust_library(gamehq_release_trust ${GAMEHQ_RELEASE_TRUST_TEST_KEYS})

# Brand.qml is the single source of truth for the visible product name. It is
# read at configure time so C++ and QML always expose the same branding.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/qml/Brand.qml" GAMEHQ_BRAND_QML)
string(REGEX MATCH "property string name: \"([^\"]+)\"" _brand_name_match "${GAMEHQ_BRAND_QML}")
set(GAMEHQ_BRAND_NAME "${CMAKE_MATCH_1}")
string(REGEX MATCH "property string slug: \"([^\"]+)\"" _brand_slug_match "${GAMEHQ_BRAND_QML}")
set(GAMEHQ_BRAND_SLUG "${CMAKE_MATCH_1}")
configure_file(src/config/Brand.h.in generated/Brand.h @ONLY)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOMOC_COMPILER_PREDEFINES OFF)

if(WIN32)
    # MinGW's windres is not on PATH (project-local toolchain) — point CMake at
    # the one next to the C++ compiler before enabling the RC language.
    if(NOT CMAKE_RC_COMPILER)
        get_filename_component(_toolchain_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        if(EXISTS "${_toolchain_bin}/windres.exe")
            # CACHE so the language-determination step (fresh configure) sees it.
            set(CMAKE_RC_COMPILER "${_toolchain_bin}/windres.exe"
                CACHE FILEPATH "windres from the project-local MinGW toolchain")
        endif()
    endif()
    enable_language(RC)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS
    Core Gui Quick Sql Widgets Svg Multimedia Network LinguistTools)

qt_standard_project_setup(REQUIRES 6.5)
qt_policy(SET QTP0004 NEW)

include(cmake/GameHQTranslations.cmake)
add_subdirectory(src)

if(GAMEHQ_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
