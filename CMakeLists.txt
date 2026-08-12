cmake_minimum_required(VERSION 3.10)
project(AIAgent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ------------------------------------------------------------------
# 1. Путь к локальной сборке TDLib (статическая линковка)
# ------------------------------------------------------------------
set(TDLIB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/tdlib")
set(TDLIB_INCLUDE_DIR "${TDLIB_ROOT}/include")

set(TDLIB_STATIC_LIBS
    -Wl,--start-group
    ${TDLIB_ROOT}/lib/libtde2e.a
    ${TDLIB_ROOT}/lib/libtdcore.a
    ${TDLIB_ROOT}/lib/libtdclient.a
    ${TDLIB_ROOT}/lib/libtdnet.a
    ${TDLIB_ROOT}/lib/libtddb.a
    ${TDLIB_ROOT}/lib/libtdsqlite.a
    ${TDLIB_ROOT}/lib/libtdutils.a
    ${TDLIB_ROOT}/lib/libtdactor.a
    ${TDLIB_ROOT}/lib/libtdmtproto.a
    ${TDLIB_ROOT}/lib/libtdapi.a
    ${TDLIB_ROOT}/lib/libtdjson_static.a
    -Wl,--end-group
)

add_definitions(-DTD_STATIC)

# ------------------------------------------------------------------
# 2. Поиск системных зависимостей
# ------------------------------------------------------------------
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(GTest REQUIRED)
find_package(toml11 REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenMP REQUIRED)
find_package(Faiss REQUIRED)
find_package(SQLite3 REQUIRED)

find_path(NLOHMANN_JSON_INCLUDE_DIR NAMES json.hpp PATH_SUFFIXES nlohmann)
if(NOT NLOHMANN_JSON_INCLUDE_DIR)
    message(FATAL_ERROR "nlohmann/json.hpp not found. Please install nlohmann-json3-dev")
endif()
include_directories(${NLOHMANN_JSON_INCLUDE_DIR})

# ------------------------------------------------------------------
# 3. Общая директория для заголовков проекта
# ------------------------------------------------------------------
include_directories(include)

# ------------------------------------------------------------------
# 4. Библиотеки проекта
# ------------------------------------------------------------------

add_library(telegram
    src/TelegramClient.cpp
    src/MockTelegramClient.cpp
    src/NetworkPing.cpp
)
target_include_directories(telegram PUBLIC include)
target_include_directories(telegram PRIVATE ${TDLIB_INCLUDE_DIR})
target_link_libraries(telegram
    ${TDLIB_STATIC_LIBS}
    ${OPENSSL_LIBRARIES}
    ${ZLIB_LIBRARIES}
    dl
    pthread
)

add_library(embedding
    src/EmbeddingClient.cpp
)
target_include_directories(embedding PUBLIC include)
target_link_libraries(embedding
    ${CURL_LIBRARIES}
)

add_library(core
    src/AgentMainLoop.cpp
    src/EchoMessageHandler.cpp
    src/LLMMessageHandler.cpp
    src/WorkingMemory.cpp
    src/OpenAIChatImpl.cpp
    src/ToolRegistry.cpp
    src/BuiltInTools.cpp
    src/UserOutput.cpp
    src/UserOutputConsole.cpp
    src/SelfModelManager.cpp
    src/AuthFlow.cpp
    src/PriorityResolver.cpp
)

target_include_directories(core PUBLIC include)
target_link_libraries(core
    embedding
    telegram
    config
    memory
    ${CURL_LIBRARIES}
)

add_library(config
    src/Config.cpp
)
target_include_directories(config PUBLIC include)
target_link_libraries(config
    toml11::toml11
)

add_library(memory
    src/memory/RAG/MemoryRecord.cpp
    src/memory/RAG/MemoryFacade.cpp
    src/memory/RAG/MemoryExtractor.cpp
    src/memory/RAG/sqlite/SqliteDatabase.cpp
    src/memory/RAG/sqlite/Transaction.cpp
    src/memory/RAG/sqlite/MigrationRunner.cpp
    src/memory/RAG/sqlite/Migrations.cpp
    src/memory/RAG/sqlite/MemoryStorage.cpp
    src/memory/RAG/sqlite/SqliteMemoryRecordRepository.cpp
    src/memory/RAG/sqlite/SqliteMemoryEvidenceRepository.cpp
    src/memory/RAG/sqlite/SqliteMemoryEntityLinkRepository.cpp
    src/memory/RAG/sqlite/SqliteMemoryLinkRepository.cpp
    src/memory/RAG/sqlite/SqliteRetrievalEngine.cpp
    src/memory/RAG/EmbeddingService.cpp
    src/memory/RAG/sqlite/SqliteMemoryEmbeddingRepository.cpp
)
target_include_directories(memory PUBLIC include)
target_link_libraries(memory PRIVATE SQLite::SQLite3 embedding)

# ------------------------------------------------------------------
# 5. Исполняемый файл приложения
# ------------------------------------------------------------------
add_executable(ai_agent src/main.cpp)

target_include_directories(ai_agent PRIVATE include src ${TDLIB_INCLUDE_DIR})

target_link_libraries(ai_agent
    core
    telegram
    memory
    config
    ${TDLIB_STATIC_LIBS}
    ${OPENSSL_LIBRARIES}
    ${ZLIB_LIBRARIES}
    ${CURL_LIBRARIES}
    dl
    pthread
)

target_include_directories(core PRIVATE ${CURL_INCLUDE_DIRS})
target_include_directories(ai_agent PRIVATE ${CURL_INCLUDE_DIRS})

# ------------------------------------------------------------------
# 6. Тесты - ОТКЛЮЧЕНЫ (obsolete)
# ------------------------------------------------------------------
# add_executable(event_tests
#     tests/EventQueueTests.cpp
#     tests/TelegramClientTests.cpp
#     tests/AgentMainLoopTests.cpp
# )
#
# target_include_directories(event_tests PRIVATE include src ${TDLIB_INCLUDE_DIR})
#
# target_link_libraries(event_tests
#     event_queue
#     telegram
#     core
#     config
#     ${TDLIB_STATIC_LIBS}
#     ${OPENSSL_LIBRARIES}
#     ${ZLIB_LIBRARIES}
#     dl
#     pthread
#     GTest::gtest
#     GTest::gtest_main
#     GTest::gmock
#     GTest::gmock_main
# )
#
# # ------------------------------------------------------------------
# # 7. CTest
# # ------------------------------------------------------------------
# enable_testing()
# add_test(NAME event_tests COMMAND event_tests)

# ------------------------------------------------------------------
# 7. Memory storage tests
# ------------------------------------------------------------------
enable_testing()

add_executable(memory_storage_tests
    tests/memory/SqliteMemoryStorageTests.cpp
)
target_include_directories(memory_storage_tests PRIVATE include)
target_link_libraries(memory_storage_tests
    memory
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME memory_storage_tests COMMAND memory_storage_tests)

# ------------------------------------------------------------------
# 8. Memory integration tests
# ------------------------------------------------------------------
add_executable(memory_integration_tests
    tests/memory/MemoryStorageIntegrationTests.cpp
)
target_include_directories(memory_integration_tests PRIVATE include)
target_link_libraries(memory_integration_tests
    memory
    GTest::gtest
    GTest::gtest_main
)
target_compile_definitions(memory_integration_tests PRIVATE
    MEMORY_PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
add_test(NAME memory_integration_tests COMMAND memory_integration_tests)

# ------------------------------------------------------------------
# 9. Memory retriever tests
# ------------------------------------------------------------------
add_executable(memory_retriever_tests
    tests/memory/MemoryRetrieverTests.cpp
)
target_include_directories(memory_retriever_tests PRIVATE include)
target_link_libraries(memory_retriever_tests
    memory
    SQLite::SQLite3
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME memory_retriever_tests COMMAND memory_retriever_tests)

# ------------------------------------------------------------------
# 10. Retrieval Engine Tests (new IMemoryRetriever interface)
# ------------------------------------------------------------------
add_executable(retrieval_engine_tests
    tests/memory/RetrievalEngineTests.cpp
)
target_include_directories(retrieval_engine_tests PRIVATE include)
target_link_libraries(retrieval_engine_tests
    memory
    SQLite::SQLite3
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME retrieval_engine_tests COMMAND retrieval_engine_tests)

# ------------------------------------------------------------------
# 12. Memory unit tests (MemoryRecord, MemoryLink, MemoryFacade, MemoryExtractor, EmbeddingService)
# ------------------------------------------------------------------
add_executable(memory_unit_tests
    tests/memory/MemoryRecordTests.cpp
    tests/memory/MemoryLinkTests.cpp
    tests/memory/MemoryFacadeTests.cpp
    tests/memory/MemoryExtractorTests.cpp
    tests/memory/EmbeddingServiceTests.cpp
)
target_include_directories(memory_unit_tests PRIVATE include)
target_link_libraries(memory_unit_tests
    memory
    embedding
    ${OPENSSL_LIBRARIES}
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME memory_unit_tests COMMAND memory_unit_tests)

# ------------------------------------------------------------------
# 13. E2E CLI utility — memory database operations
# ------------------------------------------------------------------
# This is NOT a CTest target. It is a standalone operator's tool
# for preparing a dedicated test database, adding records, and
# performing read-only retrieval.
#
# Usage:
#   ./memory_e2e init /tmp/e2e_test.db
#   ./memory_e2e add /tmp/e2e_test.db "Пользователь предпочитает кофе латте" preference ordinary
#   ./memory_e2e retrieve /tmp/e2e_test.db "Какой кофе я предпочитаю" 5
#   ./memory_e2e count /tmp/e2e_test.db
# ------------------------------------------------------------------
# ------------------------------------------------------------------
# 11. Phase 2 Retrieval Tests — REMOVED (old IMemoryRetriever interface)
# ------------------------------------------------------------------

# ------------------------------------------------------------------
# 14. E2E CLI utility — memory database operations
# ------------------------------------------------------------------
# This is NOT a CTest target. It is a standalone operator's tool
# for preparing a dedicated test database, adding records, and
# performing read-only retrieval.
#
# Usage:
#   ./memory_e2e init /tmp/e2e_test.db
#   ./memory_e2e add /tmp/e2e_test.db "Пользователь предпочитает кофе латте" preference ordinary
#   ./memory_e2e retrieve /tmp/e2e_test.db "Какой кофе я предпочитаю" 5
#   ./memory_e2e count /tmp/e2e_test.db
# ------------------------------------------------------------------
add_executable(memory_e2e src/memory_e2e.cpp)
target_include_directories(memory_e2e PRIVATE include)
target_link_libraries(memory_e2e
    embedding
    memory
    config
    ${CURL_LIBRARIES}
)