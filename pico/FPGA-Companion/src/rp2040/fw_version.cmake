# Writes OUT (fw_version.h) with the git revision and build time, for the
# telnet 'version' command. Run on every build; only rewrites the header when
# its contents change.
set(V "unknown")
if(GIT)
  execute_process(COMMAND "${GIT}" describe --always --dirty --tags --exclude "pre-*"
                  OUTPUT_VARIABLE V OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(NOT V)
    set(V "unknown")
  endif()
endif()
string(TIMESTAMP T "%Y-%m-%d %H:%M:%S")

set(CONTENT "#define FW_GIT_VERSION \"${V}\"\n#define FW_BUILD_TIME \"${T}\"\n")
if(EXISTS "${OUT}")
  file(READ "${OUT}" OLD)
endif()
if(NOT "${OLD}" STREQUAL "${CONTENT}")
  file(WRITE "${OUT}" "${CONTENT}")
endif()
