# emtweaks, built against a Kyubu checkout: cmake -S <kyubu> -B build -DKYUBU_MODS=<this folder> (README.md).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  message(FATAL_ERROR "Build this mod through a Kyubu checkout: cmake -S <kyubu> -B build -DKYUBU_MODS=${CMAKE_CURRENT_SOURCE_DIR}")
endif()
kyubu_native_mod(gameplay-mods ${CMAKE_CURRENT_SOURCE_DIR} emtweaks emtweaks/src/main.cpp)

# The effects without the game: src/*.hpp have no game or Direct3D access (ctest name emtweaks_tests).
if(KYUBU_BUILD_TESTS)
  file(GLOB EMTWEAKS_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
  add_executable(emtweaks_tests ${EMTWEAKS_TESTS})
  target_include_directories(emtweaks_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/emtweaks/src ${TP}/doctest)
  target_compile_features(emtweaks_tests PRIVATE cxx_std_20)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(emtweaks_tests PRIVATE -msse2 -mfpmath=sse)   # the mod's own float math
  endif()
  target_link_libraries(emtweaks_tests PRIVATE ${KYUBU_STATIC_LINK})
  add_test(NAME emtweaks_tests COMMAND emtweaks_tests)
endif()
