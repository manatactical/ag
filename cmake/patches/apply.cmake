# Applies the AudioGridder JUCE patch, skipping it when it is already applied.
# Usage: cmake -DGIT_EXECUTABLE=<git> -DPATCH_FILE=<patch> -P apply.cmake (run in the JUCE source dir)
execute_process(COMMAND ${GIT_EXECUTABLE} apply --check --reverse ${PATCH_FILE} RESULT_VARIABLE already_applied
                OUTPUT_QUIET ERROR_QUIET)
if(already_applied EQUAL 0)
  return()
endif()
execute_process(COMMAND ${GIT_EXECUTABLE} apply ${PATCH_FILE} RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "Failed to apply ${PATCH_FILE}")
endif()
