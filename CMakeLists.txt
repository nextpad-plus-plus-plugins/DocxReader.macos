cmake_minimum_required(VERSION 3.20)

# Universal binary for macOS 11+, the same floor as Nextpad++ itself.
# Both must be set before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")

project(DocxReader VERSION 1.0.0 LANGUAGES C CXX OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# The DOCX engine (upstream, ported to POSIX and libxml2) and miniz, shared by
# the plugin and the tests. Same miniz configuration as upstream's build.ps1.
set(MINIZ_DEFINES MINIZ_NO_ARCHIVE_WRITING_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_STDIO MINIZ_NO_TIME)
set(LIBXML2_INCLUDE "${CMAKE_OSX_SYSROOT}/usr/include/libxml2")
function(docx_engine target)
    add_library(${target} STATIC
        third_party/miniz/miniz.c third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c
        src/engine/package.cpp src/engine/document.cpp src/engine/numbering.cpp src/engine/rich_text.cpp)
    target_compile_definitions(${target} PUBLIC ${MINIZ_DEFINES})
    target_include_directories(${target} PUBLIC src/engine third_party/miniz "${LIBXML2_INCLUDE}")
    target_link_libraries(${target} PUBLIC xml2)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra> -fvisibility=hidden)
endfunction()
docx_engine(docx-engine)

# The plugin. The host loads plugins/<Folder>/<Folder>.dylib, so the file
# must be named exactly DocxReader.dylib.
add_library(DocxReader SHARED src/Plugin.mm src/SettingsWindow.mm src/Shell.cpp)
target_include_directories(DocxReader PRIVATE vendor src)
target_compile_definitions(DocxReader PRIVATE DOCXREADER_PORT_VERSION="${PROJECT_VERSION}")
target_compile_options(DocxReader PRIVATE -Wall -Wextra -fvisibility=hidden -fobjc-arc)
target_link_libraries(DocxReader PRIVATE docx-engine "-framework Cocoa" "-framework UniformTypeIdentifiers")
set_target_properties(DocxReader PROPERTIES PREFIX "" SUFFIX ".dylib")
# Plugins Admin reads the installed version from the dylib's current_version.
target_link_options(DocxReader PRIVATE "-Wl,-current_version,${PROJECT_VERSION}")

# cmake --install build: copies the plugin and its license files into
# Nextpad++. Quit the editor first.
set(DOCX_INSTALL_DIR "$ENV{HOME}/Library/Application Support/Nextpad++/plugins/DocxReader")
install(TARGETS DocxReader DESTINATION "${DOCX_INSTALL_DIR}")
install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION "${DOCX_INSTALL_DIR}")

# Tests (no host needed): ctest --test-dir build
#  - docx-parser: upstream's parser suite on generated fixtures and the
#    regression corpus (tests/fixtures.py is a port of the PowerShell scripts);
#    a second build runs it under UndefinedBehaviorSanitizer.
#  - docx-shell: the plugin's own logic (settings file, preview store, names).
enable_testing()
docx_engine(docx-engine-ubsan)
target_compile_options(docx-engine-ubsan PRIVATE -fsanitize=undefined -fno-sanitize-recover=undefined -g)
foreach(variant IN ITEMS docx-parser docx-parser-ubsan)
    add_executable(${variant} tests/parser.cpp)
    set_target_properties(${variant} PROPERTIES OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    add_test(NAME ${variant} COMMAND sh "${CMAKE_SOURCE_DIR}/tests/run_parser.sh"
             $<TARGET_FILE:${variant}> "${CMAKE_SOURCE_DIR}/tests")
endforeach()
target_link_libraries(docx-parser PRIVATE docx-engine)
target_link_libraries(docx-parser-ubsan PRIVATE docx-engine-ubsan)
target_link_options(docx-parser-ubsan PRIVATE -fsanitize=undefined)
set_target_properties(docx-engine docx-engine-ubsan PROPERTIES OSX_ARCHITECTURES "arm64;x86_64")

add_executable(docx-port tests/test_port.cpp)
target_link_libraries(docx-port PRIVATE docx-engine)
set_target_properties(docx-port PROPERTIES OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
add_test(NAME docx-port COMMAND sh "${CMAKE_SOURCE_DIR}/tests/run_port.sh" $<TARGET_FILE:docx-port> "${CMAKE_SOURCE_DIR}/tests")

add_executable(docx-shell tests/test_shell.cpp src/Shell.cpp)
target_include_directories(docx-shell PRIVATE src)
target_link_libraries(docx-shell PRIVATE docx-engine)
set_target_properties(docx-shell PROPERTIES OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
add_test(NAME docx-shell COMMAND docx-shell)
