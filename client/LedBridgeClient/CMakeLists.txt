set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(FAMILIES "${CMAKE_CURRENT_SOURCE_DIR}/../../protocol/data/families.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FAMILIES}")
file(READ "${FAMILIES}" FAMILIES_JSON)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/families_json.h" @ONLY
     CONTENT "inline constexpr const char *FAMILIES_JSON = R\"json(@FAMILIES_JSON@)json\";\n")

file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h" @ONLY CONTENT
"#define LEDBRIDGE_VERSION \"@PROJECT_VERSION@\"
#define LEDBRIDGE_VERSION_NUMBERS @PROJECT_VERSION_MAJOR@,@PROJECT_VERSION_MINOR@,@PROJECT_VERSION_PATCH@,0
")

add_library(LedBridgeCommon INTERFACE)
target_include_directories(LedBridgeCommon INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(WIN32)
    target_compile_definitions(LedBridgeCommon INTERFACE
        WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 _USE_MATH_DEFINES)
    target_link_libraries(LedBridgeCommon INTERFACE
        winhttp bcrypt ncrypt secur32 crypt32 iphlpapi ws2_32 runtimeobject ole32)
else()
    find_package(PkgConfig REQUIRED)
    find_package(Threads REQUIRED)
    pkg_check_modules(SYSTEM REQUIRED IMPORTED_TARGET gnutls>=3.6.5 gio-unix-2.0>=2.56)
    target_link_libraries(LedBridgeCommon INTERFACE PkgConfig::SYSTEM Threads::Threads)
endif()
target_compile_options(LedBridgeCommon INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
if(WIN32)
    # Keep third-party and MinGW runtimes static; Windows system DLLs remain OS-provided.
    target_link_options(LedBridgeCommon INTERFACE -static $<$<CONFIG:Release>:-s>)
endif()

add_executable(LedBridgeClient WIN32 LedBridgeClient.cpp third_party/qrcodegen.cpp)
target_link_libraries(LedBridgeClient PRIVATE LedBridgeCommon)
if(WIN32)
    target_sources(LedBridgeClient PRIVATE resource.rc)
else()
    include(GNUInstallDirs)
    pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0)
    target_link_libraries(LedBridgeClient PRIVATE PkgConfig::GTK)
    set_target_properties(LedBridgeClient PROPERTIES OUTPUT_NAME ledbridge-client)
    install(TARGETS LedBridgeClient COMPONENT client)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../linux/share/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}" COMPONENT client)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../../licenses/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/ledbridge-client" COMPONENT client)
endif()
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # wxWidgets 3.2.12 built with makefile.gcc (SHARED=0 UNICODE=1 MONOLITHIC=0), as SchoolPortal
    # uses it. Without it, wxWidgets is built from source.
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(WX_ROOT "C:/wx-3.2.12-ucrt64/wxWidgets-3.2.12" CACHE PATH "Static wxWidgets tree")
    else()
        set(WX_ROOT "C:/wx-3.2.12-mingw32/wxWidgets-3.2.12" CACHE PATH "Static wxWidgets tree")
    endif()
    set(WXL "${WX_ROOT}/lib/gcc_lib")
endif()
if(WXL AND EXISTS "${WXL}/libwxmsw32u_core.a")
    target_include_directories(LedBridgeClient SYSTEM PRIVATE "${WXL}/mswu" "${WX_ROOT}/include")
    target_compile_definitions(LedBridgeClient PRIVATE __WXMSW__ wxUSE_GUI=1)
    target_link_libraries(LedBridgeClient PRIVATE
        -Wl,--start-group
        "${WXL}/libwxmsw32u_core.a" "${WXL}/libwxbase32u.a" "${WXL}/libwxtiff.a"
        "${WXL}/libwxjpeg.a" "${WXL}/libwxpng.a" "${WXL}/libwxregexu.a" "${WXL}/libwxexpat.a"
        "${WXL}/libwxzlib.a"
        -Wl,--end-group
        kernel32 user32 gdi32 gdiplus msimg32 comdlg32 winspool winmm shell32 shlwapi comctl32
        ole32 oleaut32 uuid rpcrt4 advapi32 version oleacc uxtheme)
else()
    # Built from source together with the client. FETCHCONTENT_SOURCE_DIR_WXWIDGETS can point to a
    # copy that is already on disk.
    include(FetchContent)
    set(wxBUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(wxBUILD_INSTALL OFF CACHE BOOL "" FORCE)
    foreach(unused STC WEBVIEW MEDIACTRL OPENGL AUI RIBBON PROPGRID RICHTEXT XRC HTML WXHTML_HELP)
        set(wxUSE_${unused} OFF CACHE BOOL "" FORCE)
    endforeach()
    foreach(unused LIBJPEG LIBTIFF)
        set(wxUSE_${unused} OFF CACHE STRING "" FORCE)
    endforeach()
    foreach(bundled LIBPNG ZLIB EXPAT REGEX NANOSVG)
        set(wxUSE_${bundled} builtin CACHE STRING "" FORCE)
    endforeach()
    set(wxBUILD_USE_STATIC_RUNTIME ${WIN32} CACHE BOOL "" FORCE)
    if(WIN32)
        # GCC's precompiled headers would take almost 1 GB.
        set(wxBUILD_PRECOMP OFF CACHE STRING "" FORCE)
    else()
        # Only what every desktop has. The rest comes with wxWidgets or is not needed.
        set(wxBUILD_TOOLKIT gtk3 CACHE STRING "" FORCE)
        foreach(unused GTKPRINT LIBGNOMEVFS LIBLZMA LIBMSPACK LIBNOTIFY LIBSDL LIBSM SECRETSTORE
                       SOUND SPELLCHECK UIACTIONSIMULATOR WEBREQUEST XTEST)
            set(wxUSE_${unused} OFF CACHE BOOL "" FORCE)
        endforeach()
    endif()
    FetchContent_Declare(wxWidgets
        URL "https://github.com/wxWidgets/wxWidgets/releases/download/v3.2.12/wxWidgets-3.2.12.tar.bz2"
        URL_HASH SHA1=8a1fc871418f1f8ec02d0a3893d51ae19dee8733
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(wxWidgets)
    target_link_libraries(LedBridgeClient PRIVATE wx::core wx::base)
endif()

if(BUILD_TESTING)
    add_executable(LedBridgeTests Tests.cpp)
    target_link_libraries(LedBridgeTests PRIVATE LedBridgeCommon)
    target_compile_definitions(LedBridgeTests PRIVATE
        SOURCE_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}"
        VECTORS_FILE="${CMAKE_CURRENT_SOURCE_DIR}/../../protocol/test/vectors.json")
    add_test(NAME LedBridgeCore COMMAND LedBridgeTests "${CMAKE_CURRENT_BINARY_DIR}/test-data")
    set_tests_properties(LedBridgeCore PROPERTIES TIMEOUT 120)
    if(UNIX)
        find_program(DBUS_DAEMON dbus-daemon)
        find_program(PYTHON3 python3)
        execute_process(COMMAND ${PYTHON3} -c "import gi" RESULT_VARIABLE NO_GI ERROR_QUIET)
        if(DBUS_DAEMON AND PYTHON3 AND NOT NO_GI)
            add_test(NAME LedBridgeBluetooth
                COMMAND "${PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/../linux/test/bluetooth.py"
                        "$<TARGET_FILE:LedBridgeTests>")
            set_tests_properties(LedBridgeBluetooth PROPERTIES TIMEOUT 120)
        else()
            message(STATUS "Bluetooth is not tested: needs dbus-daemon and python3-gobject")
        endif()
    endif()
endif()
