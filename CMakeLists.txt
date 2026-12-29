cmake_minimum_required(VERSION 3.16)
project(rpp-release-tool VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

# Runtime PO catalogs: the build tree points at the checked-out po/ directory,
# installed binaries fall back to the shared data directories below.
set(RPP_SOURCE_PO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/po")
set(RPP_SERVER_PO_DIR "${CMAKE_INSTALL_FULL_DATADIR}/rpp-release-tool/po")
set(RPP_CLIENT_PO_DIR "${CMAKE_INSTALL_FULL_DATADIR}/rpp-client/po")

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

include(FetchContent)

# --- FTXUI: prefer the system package (Debian trixie ships libftxui-dev) ----
find_package(ftxui CONFIG QUIET)
if(NOT ftxui_FOUND)
  message(STATUS "ftxui not found locally, fetching v6.1.9")
  FetchContent_Declare(ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI
    GIT_TAG v6.1.9
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(ftxui)
endif()

# --- toml++ -----------------------------------------------------------------
find_package(tomlplusplus CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
  message(STATUS "tomlplusplus not found locally, fetching v3.4.0")
  FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus
    GIT_TAG v3.4.0
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(tomlplusplus)
endif()

# Self-contained JSON parser/serializer shared by the API server and client.
add_library(rpp_json STATIC src/web/json.cpp)
target_include_directories(rpp_json PUBLIC src)

add_library(rpp_core STATIC
  src/i18n.cpp
  src/config.cpp
  src/reprepro_conf.cpp
  src/overrides.cpp
  src/scan.cpp
  src/stage.cpp
  src/version.cpp
  src/checks.cpp
  src/repo_state.cpp
  src/diff.cpp
  src/exec.cpp
  src/publish.cpp
  src/smart.cpp
  src/sync.cpp
)
target_include_directories(rpp_core PUBLIC src)
target_link_libraries(rpp_core PUBLIC tomlplusplus::tomlplusplus)
target_compile_definitions(rpp_core PRIVATE
  RPP_PO_DIR="${RPP_SOURCE_PO_DIR}"
  RPP_INSTALL_PO_DIR="${RPP_SERVER_PO_DIR}")

# --- optional browser UI ----------------------------------------------------
# libmicrohttpd provides the HTTP server, libarchive does safe tar/zip
# extraction.  Both are optional: without them the TUI and the batch mode still
# build and run.
option(RPP_WEB "Build the optional browser UI (needs libmicrohttpd and libarchive)" ON)

set(RPP_HAVE_WEB FALSE)
if(RPP_WEB)
  find_path(MICROHTTPD_INCLUDE_DIR microhttpd.h)
  find_library(MICROHTTPD_LIBRARY NAMES microhttpd)
  find_path(LIBARCHIVE_INCLUDE_DIR archive.h)
  find_library(LIBARCHIVE_LIBRARY NAMES archive)
  find_package(Threads QUIET)
  if(MICROHTTPD_INCLUDE_DIR AND MICROHTTPD_LIBRARY AND
     LIBARCHIVE_INCLUDE_DIR AND LIBARCHIVE_LIBRARY AND Threads_FOUND)
    set(RPP_HAVE_WEB TRUE)
  else()
    message(STATUS "libmicrohttpd and/or libarchive not found: building without the browser UI")
  endif()
endif()

if(RPP_HAVE_WEB)
  add_library(rpp_web STATIC
    src/archive_util.cpp
    src/web/util.cpp
    src/web/uploads.cpp
    src/web/assets.cpp
    src/web/pages.cpp
    src/web/api.cpp
    src/web/server.cpp
  )
  target_include_directories(rpp_web PUBLIC
    src
    ${MICROHTTPD_INCLUDE_DIR}
    ${LIBARCHIVE_INCLUDE_DIR})
  target_link_libraries(rpp_web PUBLIC
    rpp_core
    rpp_json
    ${MICROHTTPD_LIBRARY}
    ${LIBARCHIVE_LIBRARY}
    Threads::Threads)
  target_compile_definitions(rpp_web PUBLIC RPP_HAS_WEB=1)
  target_compile_definitions(rpp_web PRIVATE RPP_VERSION="${PROJECT_VERSION}")
endif()

add_executable(rpp-release-tool
  src/main.cpp
  src/ui/app.cpp
)
target_link_libraries(rpp-release-tool PRIVATE
  rpp_core
  ftxui::component
  ftxui::dom
  ftxui::screen
)
if(RPP_HAVE_WEB)
  target_link_libraries(rpp-release-tool PRIVATE rpp_web)
endif()
target_compile_definitions(rpp-release-tool PRIVATE RPP_VERSION="${PROJECT_VERSION}")

# --- Linux CLI client --------------------------------------------------------
# Standalone command-line client for /api/v1.  It has no FTXUI or browser-UI
# dependency and talks to the existing --web process over TCP or a Unix socket.
add_library(rpp_client_core STATIC
  src/i18n.cpp
  src/client/messages.cpp
  src/client/http.cpp
  src/client/notify.cpp
  src/client/api.cpp
  src/client/config.cpp
  src/client/render.cpp
)
target_include_directories(rpp_client_core PUBLIC src)
target_link_libraries(rpp_client_core PUBLIC rpp_json tomlplusplus::tomlplusplus)
target_compile_definitions(rpp_client_core PRIVATE
  RPP_PO_DIR="${RPP_SOURCE_PO_DIR}"
  RPP_INSTALL_PO_DIR="${RPP_CLIENT_PO_DIR}")

add_executable(rpp-client
  src/client/main.cpp
)
target_link_libraries(rpp-client PRIVATE rpp_client_core)
target_compile_definitions(rpp-client PRIVATE RPP_VERSION="${PROJECT_VERSION}")

enable_testing()
add_executable(rpp_tests tests/unit_tests.cpp)
target_link_libraries(rpp_tests PRIVATE rpp_core)
if(RPP_HAVE_WEB)
  target_link_libraries(rpp_tests PRIVATE rpp_web)
endif()
add_test(NAME unit COMMAND rpp_tests)
add_test(NAME integration COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration.sh $<TARGET_FILE:rpp-release-tool>)
add_test(NAME completion_smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/completion_smoke.sh)
add_test(NAME deb_postinst_smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/deb_postinst_smoke.sh ${CMAKE_CURRENT_SOURCE_DIR}/debian/rpp-release-tool.postinst)
set_tests_properties(deb_postinst_smoke PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
if(RPP_HAVE_WEB)
  add_test(NAME web_smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_smoke.sh $<TARGET_FILE:rpp-release-tool>)
  set_tests_properties(web_smoke PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
  add_test(NAME api_smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/api_smoke.sh $<TARGET_FILE:rpp-release-tool>)
  set_tests_properties(api_smoke PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
  add_test(NAME client_smoke COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/client_smoke.sh $<TARGET_FILE:rpp-client> $<TARGET_FILE:rpp-release-tool>)
  set_tests_properties(client_smoke PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# --- install / packaging ----------------------------------------------------
install(TARGETS rpp-release-tool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS rpp-client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES README.md LICENSE docs/api-v1.md docs/translating.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES docs/client.md
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/rpp-client)
install(DIRECTORY po/ DESTINATION ${CMAKE_INSTALL_DATADIR}/rpp-release-tool/po
        FILES_MATCHING PATTERN "*.po")
install(FILES docs/translating.md
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/rpp-client)
install(DIRECTORY po/ DESTINATION ${CMAKE_INSTALL_DATADIR}/rpp-client/po
        FILES_MATCHING PATTERN "*.po")
install(FILES examples/client.toml
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/rpp-client/examples)
install(FILES examples/config.toml
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/examples)
install(FILES examples/nginx.conf
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/examples)
install(FILES
        examples/systemd/rpp-release-tool-web.service
        examples/systemd/rpp-release-tool-web.socket
        examples/systemd/rpp-release-tool-web-unix.socket
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/examples/systemd)

# --- shell completions ------------------------------------------------------
install(FILES completions/bash/rpp-client completions/bash/rpp-release-tool
        DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions)
install(FILES completions/zsh/_rpp-client completions/zsh/_rpp-release-tool
        DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/vendor-completions)
install(FILES completions/fish/rpp-client.fish completions/fish/rpp-release-tool.fish
        DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d)

set(CPACK_PACKAGE_NAME "rpp-release-tool")
set(CPACK_PACKAGE_VENDOR "Coecho Li")
set(CPACK_PACKAGE_CONTACT "Coecho Li <jianyin@sparkorg.dpdns.org>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "reprepro release gate TUI")
set(CPACK_PACKAGE_DESCRIPTION "Scan and validate .deb/.dsc artifacts, preview the reprepro diff, publish through reprepro, verify the result, and maintain published packages.")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION "${CPACK_PACKAGE_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Coecho-Li/rpp-release-tool")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "rpp-release-tool")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
set(CPACK_STRIP_FILES ON)

set(CPACK_GENERATOR "DEB")
set(CPACK_DEBIAN_PACKAGE_NAME "rpp-release-tool")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Coecho Li <jianyin@sparkorg.dpdns.org>")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "${CPACK_PACKAGE_HOMEPAGE_URL}")
if(RPP_HAVE_WEB)
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "reprepro, dpkg, gnupg, libmicrohttpd12 | libmicrohttpd12t64, libarchive13 | libarchive13t64")
  # When libmicrohttpd/libarchive live outside the standard loader path (for
  # example a local dependency prefix), dpkg-shlibdeps needs to be told where
  # they are.  On a normal system build these are /usr/lib/... and harmless.
  get_filename_component(_mhd_lib_dir "${MICROHTTPD_LIBRARY}" DIRECTORY)
  get_filename_component(_archive_lib_dir "${LIBARCHIVE_LIBRARY}" DIRECTORY)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS
      "${_mhd_lib_dir};${_archive_lib_dir}")
else()
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "reprepro, dpkg, gnupg")
endif()
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
find_program(DPKG_SHLIBDEPS_EXECUTABLE dpkg-shlibdeps)
find_program(FILE_EXECUTABLE file)
if(DPKG_SHLIBDEPS_EXECUTABLE AND FILE_EXECUTABLE)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
endif()

include(CPack)
