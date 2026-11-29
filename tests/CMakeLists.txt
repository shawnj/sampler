add_executable(sampler_tests core_tests.cpp)
target_link_libraries(sampler_tests PRIVATE sampler_core)
add_test(NAME core_tests COMMAND sampler_tests)
