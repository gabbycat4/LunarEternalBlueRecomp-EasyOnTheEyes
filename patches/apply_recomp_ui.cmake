# Applies patches/recomp-ui-value-look.patch to the fetched menu library (recomp-ui), run by
# CMakeLists.txt in the library's folder. Safe to run again: an applied patch is skipped.
find_program(GIT_EXE git REQUIRED)
execute_process(COMMAND "${GIT_EXE}" apply --reverse --check "${PATCH_FILE}" RESULT_VARIABLE missing OUTPUT_QUIET ERROR_QUIET)
if(missing)
    execute_process(COMMAND "${GIT_EXE}" apply "${PATCH_FILE}" RESULT_VARIABLE failed)
    if(failed)
        message(FATAL_ERROR "recomp-ui: ${PATCH_FILE} does not apply (was the pinned version changed?)")
    endif()
    message(STATUS "recomp-ui: value colours patch applied")
endif()
