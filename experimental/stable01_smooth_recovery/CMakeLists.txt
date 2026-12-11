cmake_minimum_required(VERSION 3.20)
project(stable01_smooth_recovery LANGUAGES CXX)
enable_testing()
add_executable(test_d13_smooth_recovery historical/test_d13_smooth_recovery.cc)
target_compile_features(test_d13_smooth_recovery PRIVATE cxx_std_17)
add_executable(smooth_plan smooth_plan.cc)
target_compile_features(smooth_plan PRIVATE cxx_std_17)
add_test(NAME historical_pass_policy COMMAND test_d13_smooth_recovery)
add_test(NAME classic_dense COMMAND smooth_plan classic 100 500001)
set_tests_properties(classic_dense PROPERTIES PASS_REGULAR_EXPRESSION "^0 24 24")
add_test(NAME original_dense COMMAND smooth_plan original 100 500001)
set_tests_properties(original_dense PROPERTIES PASS_REGULAR_EXPRESSION "^4 12 12")
add_test(NAME invalid_policy COMMAND smooth_plan multiscale 100 500001)
set_tests_properties(invalid_policy PROPERTIES WILL_FAIL TRUE)

option(STABLE01_SMOOTH_NATIVE_BRIDGE "Compile the real C++ Warp bridge for a Windows smoke" OFF)
set(SCULPT_WARP_ROOT "" CACHE PATH "Pinned Warp 1.19.0 SDK")
set(SCULPT_WARP_SMOOTH_PTX "" CACHE FILEPATH "Validated A3 PTX module")
if(STABLE01_SMOOTH_NATIVE_BRIDGE)
  if(NOT WIN32 OR NOT EXISTS "${SCULPT_WARP_ROOT}/warp/native/warp.h" OR
      NOT EXISTS "${SCULPT_WARP_ROOT}/warp/bin/warp.lib" OR
      NOT EXISTS "${SCULPT_WARP_ROOT}/warp/bin/warp.dll" OR
      NOT EXISTS "${SCULPT_WARP_SMOOTH_PTX}")
    message(FATAL_ERROR "Native bridge smoke needs Windows Warp SDK and validated A3 PTX")
  endif()
  add_executable(test_smooth_cuda test_smooth_cuda.cc smooth_cuda.cc)
  target_compile_features(test_smooth_cuda PRIVATE cxx_std_17)
  target_include_directories(test_smooth_cuda PRIVATE "${SCULPT_WARP_ROOT}/warp/native")
  target_link_libraries(test_smooth_cuda PRIVATE "${SCULPT_WARP_ROOT}/warp/bin/warp.lib")
  add_custom_command(TARGET test_smooth_cuda POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${SCULPT_WARP_ROOT}/warp/bin/warp.dll" "$<TARGET_FILE_DIR:test_smooth_cuda>")
  foreach(policy IN ITEMS classic original)
    add_test(NAME "native_bridge_${policy}" COMMAND test_smooth_cuda "${policy}")
    set_tests_properties("native_bridge_${policy}" PROPERTIES
      ENVIRONMENT "BLENDER_SCULPT_WARP_SMOOTH_PTX=${SCULPT_WARP_SMOOTH_PTX};BLENDER_SCULPT_SMOOTH_DIAG=1"
      TIMEOUT 120)
  endforeach()
endif()
