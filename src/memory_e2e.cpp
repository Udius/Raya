// memory_e2e.cpp — E2E CLI utility for memory database operations.
//
// Purpose:
//   - Create / initialize a dedicated test memory database
//   - Apply migrations
//   - Add records via MemoryFacade (write path)
//   - Perform read-only retrieval (no writes)
//   - Never touch the production database
//   - Never print memory contents to logs
//
// Usage:
//   memory_e2e <command> [args...]
//
// Commands:
//   init <db_path>                          — create/initialize database
//   add <db_path> <text> [kind] [sensitivity] — add a memory record
//   retrieve <db_path> <query> [max_results] — perform read-only retrieval
//   count <db_path>                         — count records (read-only)
//
// Example:
//   memory_e2e init /tmp/e2e_test.db
//   memory_e2e add /tmp/e2e_test.db "Пользователь предпочитает кофе латте" preference ordinary
//   memory_e2e retrieve /tmp/e2e_test.db "Какой кофе я предпочитаю" 5
//   memory_e2e count /tmp/e2e_test.db

#include "core/memory/sqlite/MemoryStorage.h"
#include "core/memory/MemoryTypes.h"
#include "common/ILogger.h"

#include <iostream>
#include <string>
#include <chrono>
#include <filesystem>
#include <cstdlib>

using namespace memory;

// ---- Local helpers (no dependency on LLMMessageHandler) ----

static const char* kindToString(MemoryKind v) {
    switch (v) {
        case MemoryKind::Fact: return "fact";
        case MemoryKind::Event: return "event";
        case MemoryKind::Preference: return "preference";
        case MemoryKind::Relationship: return "relationship";
        case MemoryKind::Experience: return "experience";
        case MemoryKind::Summary: return "summary";
        case MemoryKind::Hypothesis: return "hypothesis";
        case MemoryKind::Decision: return "decision";
    }
    return "unknown";
}

static const char* sensitivityToString(Sensitivity v) {
    switch (v) {
        case Sensitivity::Ordinary: return "ordinary";
        case Sensitivity::Personal: return "personal";
        case Sensitivity::Confidential: return "confidential";
    }
    return "unknown";
}

static MemoryKind parseKind(const std::string& s) {
    if (s == "fact") return MemoryKind::Fact;
    if (s == "event") return MemoryKind::Event;
    if (s == "preference") return MemoryKind::Preference;
    if (s == "relationship") return MemoryKind::Relationship;
    if (s == "experience") return MemoryKind::Experience;
    if (s == "summary") return MemoryKind::Summary;
    if (s == "hypothesis") return MemoryKind::Hypothesis;
    if (s == "decision") return MemoryKind::Decision;
    return MemoryKind::Fact;
}

static Sensitivity parseSensitivity(const std::string& s) {
    if (s == "confidential") return Sensitivity::Confidential;
    if (s == "personal") return Sensitivity::Personal;
    return Sensitivity::Ordinary;
}

static void printUsage(const char* prog) {
    std::cerr << "Usage:\n"
              << "  " << prog << " init <db_path>\n"
              << "  " << prog << " add <db_path> <text> [kind] [sensitivity]\n"
              << "  " << prog << " retrieve <db_path> <query> [max_results]\n"
              << "  " << prog << " count <db_path>\n";
}

// ---- Commands ----

static int cmdInit(const std::string& dbPath) {
    auto logger = std::make_shared<common::ConsoleLogger>(
        common::ConsoleLogger::fromString("error"));
    (void)logger;

    auto res = sqlite::MemoryStorage::open(dbPath);
    if (!res.ok()) {
        std::cerr << "ERROR: " << res.error().message << std::endl;
        return 1;
    }
    std::cout << "Database initialized: " << dbPath << std::endl;
    return 0;
}

static int cmdAdd(const std::string& dbPath, const std::string& text,
                  const std::string& kindStr, const std::string& sensStr) {
    auto logger = std::make_shared<common::ConsoleLogger>(
        common::ConsoleLogger::fromString("error"));
    (void)logger;

    auto storageRes = sqlite::MemoryStorage::open(dbPath);
    if (!storageRes.ok()) {
        std::cerr << "ERROR: " << storageRes.error().message << std::endl;
        return 1;
    }
    auto& storage = *storageRes.value();

    auto now = std::chrono::system_clock::now();
    auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();

    auto record = MemoryRecord::create(
        MemoryId("e2e-" + std::to_string(timestamp)),
        parseKind(kindStr),
        MemoryOrigin::UserStatement,
        text,
        0.85f,
        0.5f,
        parseSensitivity(sensStr),
        now, now,
        std::nullopt,
        "{}",
        1
    );

    if (!record.ok()) {
        std::cerr << "ERROR: " << record.error().message << std::endl;
        return 1;
    }

    auto createRes = storage.facade().createMemory(record.value());
    if (!createRes.ok()) {
        std::cerr << "ERROR: " << createRes.error().message << std::endl;
        return 1;
    }

    std::cout << "Record added: " << text << std::endl;
    return 0;
}

static int cmdRetrieve(const std::string& dbPath, const std::string& query,
                       int maxResults) {
    auto logger = std::make_shared<common::ConsoleLogger>(
        common::ConsoleLogger::fromString("error"));
    (void)logger;

    auto storageRes = sqlite::MemoryStorage::open(dbPath);
    if (!storageRes.ok()) {
        std::cerr << "ERROR: " << storageRes.error().message << std::endl;
        return 1;
    }
    auto& storage = *storageRes.value();

    auto res = storage.retriever().retrieve(query, maxResults, 4000);
    if (!res.ok()) {
        std::cerr << "ERROR: " << res.error().message << std::endl;
        return 1;
    }

    auto& ctx = res.value();
    std::cout << "Retrieved " << ctx.items.size() << " record(s):" << std::endl;
    for (const auto& item : ctx.items) {
        std::cout << "  - [" << kindToString(item.kind)
                  << "] " << item.text
                  << " (conf=" << item.confidence
                  << ", imp=" << item.importance
                  << ", sens=" << sensitivityToString(item.sensitivity)
                  << ")" << std::endl;
    }
    if (ctx.truncated) {
        std::cout << "  (truncated)" << std::endl;
    }
    return 0;
}

static int cmdCount(const std::string& dbPath) {
    auto logger = std::make_shared<common::ConsoleLogger>(
        common::ConsoleLogger::fromString("error"));
    (void)logger;

    auto storageRes = sqlite::MemoryStorage::open(dbPath);
    if (!storageRes.ok()) {
        std::cerr << "ERROR: " << storageRes.error().message << std::endl;
        return 1;
    }
    auto& storage = *storageRes.value();

    auto res = storage.retriever().retrieve("", 1000000, 4000);
    if (!res.ok()) {
        std::cerr << "ERROR: " << res.error().message << std::endl;
        return 1;
    }

    std::cout << "Total retrievable records: " << res.value().items.size() << std::endl;
    return 0;
}

// ---- Main ----

int main(int argc, char* argv[]) {
    if (argc < 2) {
        printUsage(argv[0]);
        return 1;
    }

    std::string command = argv[1];

    try {
        if (command == "init") {
            if (argc < 3) {
                std::cerr << "ERROR: missing db_path" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            return cmdInit(argv[2]);
        }
        else if (command == "add") {
            if (argc < 4) {
                std::cerr << "ERROR: missing args" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            return cmdAdd(argv[2], argv[3],
                          (argc > 4) ? argv[4] : "fact",
                          (argc > 5) ? argv[5] : "ordinary");
        }
        else if (command == "retrieve") {
            if (argc < 4) {
                std::cerr << "ERROR: missing args" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            return cmdRetrieve(argv[2], argv[3],
                               (argc > 4) ? std::atoi(argv[4]) : 5);
        }
        else if (command == "count") {
            if (argc < 3) {
                std::cerr << "ERROR: missing db_path" << std::endl;
                printUsage(argv[0]);
                return 1;
            }
            return cmdCount(argv[2]);
        }
        else {
            std::cerr << "ERROR: unknown command: " << command << std::endl;
            printUsage(argv[0]);
            return 1;
        }
    }
    catch (const std::exception& e) {
        std::cerr << "FATAL: " << e.what() << std::endl;
        return 1;
    }
}
