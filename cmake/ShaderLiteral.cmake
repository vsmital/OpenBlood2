# MSL text as adjacent raw string literals. MSVC refuses a single literal piece
# over 16,380 bytes (C2026) and a concatenated literal over 65,535; adjacent
# pieces concatenate to exactly the original bytes, so the arrays (and sizeof)
# are unchanged on every compiler. Pieces end on a line break and stay under
# 12,000 bytes; every generated shader is far below the concatenated limit.
function(blood2_msl_literal out text)
    set(result "")
    set(rest "${text}")
    string(LENGTH "${rest}" length)
    while(length GREATER 12000)
        string(SUBSTRING "${rest}" 0 12000 head)
        string(FIND "${head}" "\n" cut REVERSE)
        if(cut LESS 1)
            set(cut 11999)
        endif()
        math(EXPR cut "${cut} + 1")
        string(SUBSTRING "${rest}" 0 ${cut} piece)
        string(SUBSTRING "${rest}" ${cut} -1 rest)
        string(APPEND result "R\"blood2msl(${piece})blood2msl\"\n    ")
        string(LENGTH "${rest}" length)
    endwhile()
    string(APPEND result "R\"blood2msl(${rest})blood2msl\"")
    set(${out} "${result}" PARENT_SCOPE)
endfunction()

# The MSL text of a generated header: every piece joined back together.
function(blood2_msl_from_header out header)
    file(READ "${header}" content)
    string(FIND "${content}" "R\"blood2msl(" begin)
    string(FIND "${content}" ")blood2msl\";" end REVERSE)
    if(begin LESS 0 OR end LESS begin)
        message(FATAL_ERROR "${header} holds no blood2msl literal")
    endif()
    math(EXPR first "${begin} + 12")
    math(EXPR count "${end} - ${first}")
    string(SUBSTRING "${content}" ${first} ${count} text)
    string(REPLACE ")blood2msl\"\n    R\"blood2msl(" "" text "${text}")
    string(SUBSTRING "${content}" 0 ${begin} prefix)
    set(${out} "${text}" PARENT_SCOPE)
    set(${out}_prefix "${prefix}" PARENT_SCOPE)
endfunction()

# Generated headers are LF on every host (file(WRITE) emits CRLF on Windows).
# file(CONFIGURE) substitutes nothing here: content holding "@" or
# "#cmakedefine" is refused, so the bytes written are exactly `content`.
function(blood2_write_lf path content)
    if(content MATCHES "@" OR content MATCHES "#cmakedefine")
        message(FATAL_ERROR "${path}: content would be altered by file(CONFIGURE)")
    endif()
    file(CONFIGURE OUTPUT "${path}" CONTENT "${content}" @ONLY NEWLINE_STYLE UNIX)
endfunction()
