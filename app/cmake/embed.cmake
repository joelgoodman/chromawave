# Turns app/ui/index.html into a C++ header, so the UI ships inside the binary and is
# served from memory (ADR 004 decision 4). Usage: cmake -DIN=... -DOUT=... -P embed.cmake
file(READ "${IN}" content)
string(FIND "${content}" ")cwui\"" clash)
if (NOT clash EQUAL -1)
    message(FATAL_ERROR "${IN} contains the raw-string delimiter )cwui\"")
endif()
file(WRITE "${OUT}" "// Generated from app/ui/index.html by app/cmake/embed.cmake. Do not edit.\n#pragma once\nnamespace chromawave::app::ui_assets {\ninline constexpr const char* kIndexHtml = R\"cwui(${content})cwui\";\n}\n")
