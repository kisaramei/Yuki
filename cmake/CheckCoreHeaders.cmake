if(NOT DEFINED YUKI_CORE_INCLUDE_DIR)
  message(FATAL_ERROR "YUKI_CORE_INCLUDE_DIR must name the public core include directory")
endif()

if(NOT IS_DIRECTORY "${YUKI_CORE_INCLUDE_DIR}")
  message(FATAL_ERROR "Core include directory does not exist: ${YUKI_CORE_INCLUDE_DIR}")
endif()

file(
  GLOB_RECURSE _yuki_core_headers
  LIST_DIRECTORIES false
  "${YUKI_CORE_INCLUDE_DIR}/*.h"
  "${YUKI_CORE_INCLUDE_DIR}/*.hh"
  "${YUKI_CORE_INCLUDE_DIR}/*.hpp"
  "${YUKI_CORE_INCLUDE_DIR}/*.hxx"
)

if(NOT _yuki_core_headers)
  message(FATAL_ERROR "No public core headers found under ${YUKI_CORE_INCLUDE_DIR}")
endif()

set(
  _yuki_forbidden_platform_patterns
  "[Ww][Ii][Nn][Dd][Oo][Ww][Ss][.]h"
  "[Ww][Ii][Nn][Uu][Ss][Ee][Rr][.]h"
  "[Ww][Ii][Nn][Gg][Dd][Ii][.]h"
  "[Dd]2[Dd]1([_0-9]*)?[.]h"
  "[Dd][Ww][Rr][Ii][Tt][Ee]([_0-9]*)?[.]h"
  "[Dd][Ww][Mm][Aa][Pp][Ii][.]h"
  "[Ww][Rr][Ll]([/\\\\][A-Za-z0-9_.-]+)?[.]h"
  "[Uu][Nn][Kk][Nn][Ww][Nn][.]h"
  "[Oo][Bb][Jj][Bb][Aa][Ss][Ee][.]h"
  "[Ss][Hh][Ee][Ll][Ll][Aa][Pp][Ii][.]h"
  "[Cc][Oo][Mm][Mm][Cc][Tt][Rr][Ll][.]h"
  "(^|[^A-Za-z0-9_])(wchar_t|std::wstring|std::wistream|std::wostream|std::wfstream|std::locale|setlocale|_w[A-Za-z0-9_]*|MAX_PATH)([^A-Za-z0-9_]|$)"
  "(^|[<\"/\\])(locale|clocale|filesystem)([.>\"/\\]|$)"
  "(^|[^A-Za-z0-9_])(_WIN32|WIN32|UNICODE|_UNICODE)([^A-Za-z0-9_]|$)"
  "(^|[^A-Za-z0-9_])(HWND|HMONITOR|HDC|HINSTANCE|HMODULE|HANDLE|HRESULT|DWORD|WPARAM|LPARAM|LRESULT|GUID|IUnknown|ComPtr|BSTR|VARIANT|RECT|POINT|SIZE|COM)([^A-Za-z0-9_]|$)"
  "(^|[^A-Za-z0-9_])(ID2D[A-Za-z0-9_]*|D2D[A-Za-z0-9_]*|IDWrite[A-Za-z0-9_]*|DWRITE[A-Za-z0-9_]*|DXGI[A-Za-z0-9_]*)([^A-Za-z0-9_]|$)"
  "(^|[^A-Za-z0-9_])(AppKit|NSWindow|NSView|CoreGraphics|CGRect|CGPoint|CGFloat|Metal|MTL[A-Za-z0-9_]*)([^A-Za-z0-9_]|$)"
)

set(_yuki_header_violations)
foreach(_yuki_header IN LISTS _yuki_core_headers)
  file(READ "${_yuki_header}" _yuki_header_contents)
  foreach(_yuki_pattern IN LISTS _yuki_forbidden_platform_patterns)
    if(_yuki_header_contents MATCHES "${_yuki_pattern}")
      file(RELATIVE_PATH _yuki_relative_header "${YUKI_CORE_INCLUDE_DIR}" "${_yuki_header}")
      list(APPEND _yuki_header_violations "${_yuki_relative_header}: ${_yuki_pattern}")
    endif()
  endforeach()
endforeach()

if(_yuki_header_violations)
  list(JOIN _yuki_header_violations "\n  " _yuki_violation_report)
  message(
    FATAL_ERROR
    "Platform-specific API leakage detected in yuki_core public headers:\n  ${_yuki_violation_report}"
  )
endif()

list(LENGTH _yuki_core_headers _yuki_header_count)
message(STATUS "Checked ${_yuki_header_count} yuki_core public headers: no platform API leakage")
