set(VERSION "${RELEASE_VERSION}")
if(EXISTS "${SOURCE_DIR}/.git")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" describe --tags --dirty --always
      WORKING_DIRECTORY "${SOURCE_DIR}"
      RESULT_VARIABLE GIT_RESULT
      OUTPUT_VARIABLE GIT_VERSION
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
    if(GIT_RESULT EQUAL 0)
      if(GIT_VERSION MATCHES "^v[0-9]")
        string(REGEX REPLACE "^v" "" VERSION "${GIT_VERSION}")
      else()
        set(VERSION "${RELEASE_VERSION}-dev+${GIT_VERSION}")
      endif()
    endif()
  endif()
endif()
set(HEADER "#define MINOTAUR_VERSION \"${VERSION}\"\n")
if(EXISTS "${OUTPUT_FILE}")
  file(READ "${OUTPUT_FILE}" OLD_HEADER)
endif()
if(NOT HEADER STREQUAL OLD_HEADER)
  file(WRITE "${OUTPUT_FILE}" "${HEADER}")
endif()
