add_executable(gittools_tests
    Main.cpp
    CommitStoreTests.cpp
    CompressionTests.cpp
    ConfigTests.cpp
    DiffTests.cpp
    EditorFileTests.cpp
    EncodingTests.cpp
    ForgeRemoteTests.cpp
    GitTests.cpp
    WorkTreeTests.cpp
    ParserTests.cpp
    PlacementTests.cpp
    ProcessTests.cpp
    RebaseTests.cpp
    RowCacheTests.cpp
    TextSearchTests.cpp
    TextTests.cpp
    TranscriptTests.cpp
    UniqueHandleTests.cpp
)
if(GITTOOLS_FORGE)
    target_sources(gittools_tests PRIVATE ForgeTests.cpp ForgePullTests.cpp
        ForgeCheckTests.cpp ForgeIssueTests.cpp
        ForgeRedmineTests.cpp ForgeReviewTests.cpp)
endif()
gittools_configure_target(gittools_tests)
target_include_directories(gittools_tests SYSTEM PRIVATE "${doctest_SOURCE_DIR}")
target_compile_options(gittools_tests PRIVATE "$<$<CXX_COMPILER_ID:Clang>:-Wno-#warnings>")
target_compile_definitions(gittools_tests PRIVATE DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS)
target_link_libraries(gittools_tests PRIVATE gittools_core)
add_test(NAME gittools_tests COMMAND gittools_tests)
