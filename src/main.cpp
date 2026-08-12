#include "config/Config.h"
#include "telegram/ITelegramClient.h"
#include "event/PriorityResolver.h"
#include "core/AgentMainLoop.h"
#include "core/LLMMessageHandler.h"
#include "core/BuiltInTools.h"
#include "core/AuthFlow.h"
#include "TelegramClient.h"
#include "OpenAIChatImpl.h"
#include "common/UserOutput.h"
#include "common/UserOutputConsole.h"
#include "common/ILogger.h"
#include "core/SelfModelManager.h"
#include "EmbeddingClient.h"

#include "core/memory/RAG/sqlite/MemoryStorage.h"
#include "core/memory/RAG/sqlite/Transaction.h"
#include "core/memory/RAG/MemoryExtractor.h"

#include <csignal>
#include <atomic>
#include <iostream>
#include <thread>
#include <chrono>
#include <unistd.h>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <sstream>

std::atomic<bool> shutdownRequested{false};
std::atomic<bool> signalShutdown{false};

void signalHandler(int) {
    const char* msg = "*** SIGNAL HANDLER CALLED ***\n";
    write(STDERR_FILENO, msg, strlen(msg));
    if (shutdownRequested.load()) {
        _exit(0);
    }
    signalShutdown = true;
    shutdownRequested = true;
    close(STDIN_FILENO);
}

// Поток для чтения команд из консоли
void consoleCommandsLoop(std::atomic<bool>& shutdownRequested) {
    std::string line;
    while (!shutdownRequested.load() && std::getline(std::cin, line)) {
        // Убираем пробелы и управляющие символы в начале/конце
        size_t start = line.find_first_not_of(" \t\n\r");
        if (start == std::string::npos) continue; // пустая строка
        size_t end = line.find_last_not_of(" \t\n\r");
        line = line.substr(start, end - start + 1);

        std::cout << "> " << std::flush;

        if (line == "close" || line == "exit") {
            std::cout << "Graceful shutdown initiated...\n" << std::flush;
            shutdownRequested = true;
            close(STDIN_FILENO);
            break;
        } else if (line == "help" || line == "?") {
            std::cout << "Available commands:\n"
                      << "  close / exit  - graceful shutdown\n"
                      << "  help / ?      - show this help\n" << std::flush;
        } else {
            std::cout << "Unknown command. Type 'help' for list.\n" << std::flush;
        }
    }
}

int main() {
    // Отключаем буферизацию вывода для мгновенного отображения
    std::ios::sync_with_stdio(false);
    std::cout << std::unitbuf;  // автоматический flush после каждого вывода
    setvbuf(stdout, nullptr, _IONBF, 0);

    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);

    try {
        auto logger = std::make_shared<common::ConsoleLogger>(
            common::ConsoleLogger::fromString("info")
        );

        logger->info("Loading configuration...");
        auto cfg = config::load();
        // Обновляем уровень логирования из конфига
        logger = std::make_shared<common::ConsoleLogger>(
            common::ConsoleLogger::fromString(cfg.logging.level)
        );

        // Инициализация EmbeddingClient до создания MemoryStorage.
        std::shared_ptr<EmbeddingClient> embeddingClient;
        if (!cfg.additional_llm.embedding_endpoint.empty() && !cfg.additional_llm.embedding_api_key.empty()) {
            EmbeddingClient::Endpoint embEndpoint{
                cfg.additional_llm.embedding_endpoint,
                cfg.additional_llm.embedding_api_key,
                cfg.additional_llm.embedding_model
            };
            embeddingClient = std::make_shared<EmbeddingClient>(embEndpoint);
            logger->info("Embedding client initialized");
        } else {
            logger->warn("Embedding client not configured, self-model will not use embeddings");
        }

        // ---- Memory storage composition root ----
        // MemoryStorage owns Database, repositories, facade, and retriever.
        // LLMMessageHandler receives IMemoryRetriever* (non-owning pointer).
        // This pointer is valid for the lifetime of MemoryStorage, which
        // lives until the end of main().
        //
        // When retrieval is disabled, retriever is set to nullptr.
        // LLMMessageHandler must check for nullptr before calling retrieve().

        logger->info("Initializing Memory storage at " + cfg.memory.db_path + "...");
        auto memoryStorageRes = memory::sqlite::MemoryStorage::open(
            cfg.memory.db_path, embeddingClient,
            cfg.memory.retrieval.alpha,
            cfg.memory.retrieval.top_k_vector);
        if (!memoryStorageRes.ok()) {
            logger->error("Failed to initialize Memory storage: "
                          + memoryStorageRes.error().message);
            return 1;
        }
        auto& memoryStorage = *memoryStorageRes.value();
        auto& memoryFacade = memoryStorage.facade();
        (void)memoryFacade; // available for future integration

        // Select the retriever: from MemoryStorage or nullptr when disabled.
        memory::IMemoryRetriever* retrieverPtr = cfg.memory.retrieval.enabled
            ? &memoryStorage.retriever()
            : nullptr;

        if (cfg.memory.retrieval.enabled) {
            logger->info("Memory retrieval enabled");
        } else {
            logger->info("Memory retrieval disabled by configuration");
        }
        logger->info("Memory storage initialized successfully.");

        auto outputLevel = common::UserOutput::fromString(cfg.output.level);
        
        // Запускаем отдельную консоль (xterm) для вывода UserOutput
        auto userOutputConsole = std::make_shared<common::UserOutputConsole>();
        auto userOutput = std::make_shared<common::UserOutput>(
            outputLevel, &userOutputConsole->stream()
        );
        auto selfModel = std::make_shared<core::SelfModelManager>();

        logger->info("Initializing Telegram client...");
        auto client = std::make_shared<telegram::TelegramClient>();
        client->setLogger(logger);

        telegram::TdConfig tdConfig;
        tdConfig.api_id = cfg.telegram.api_id;
        tdConfig.api_hash = cfg.telegram.api_hash;
        tdConfig.database_directory = cfg.telegram.database_directory;

        // ---- Блокирующая авторизация: подключение + ввод номера/кода/2FA ----
        logger->info("Starting authorization...");
        if (!auth::blockingAuthorize(client, tdConfig, logger, shutdownRequested)) {
            if (shutdownRequested.load()) {
                logger->info("Application terminated during authorization.");
                return 0;
            }
            logger->error("Authorization failed. Exiting.");
            return 1;
        }

        logger->info("Creating message handler...");
        // Загружаем настройки LLM
        auto llmEndpoint = cfg.llm.endpoint;
        auto llmApiKey = cfg.llm.api_key;
        auto llmModel = cfg.llm.model;

        // Создаём OpenAIChatImpl с этими параметрами
        auto openAI = std::make_shared<OpenAIChatImpl>(
            IOpenAIChat::Endpoint{cfg.llm.endpoint, cfg.llm.api_key},
            cfg.llm.model, logger
        );

        // Загрузка системного промпта из файла
        std::string systemPrompt;
        std::filesystem::path promptPath = "../prompts/system.md";
        if (std::filesystem::exists(promptPath)) {
            std::ifstream file(promptPath);
            std::stringstream buffer;
            buffer << file.rdbuf();
            systemPrompt = buffer.str();
        } else {
            // Создаём дефолтный промпт
            std::filesystem::create_directories("prompts");
            std::ofstream file(promptPath);
            systemPrompt =
                "Ты — девушка Рая с дружелюбным характером. Ты общаешься с разными людьми через мессенджер теллеграмм, учитывай это при форматировании ответа.\n"
                "Отвечай на вопросы кратко, по делу, но с теплотой. Ты не должна говорить о себе, как об ИИ или LLM, если только пользователь прямо не спрашивает тебя об этом.\n"
                "Твой основной язык - русский, если пользователь не просит тебя ответить на другом языке - отвечай на русском.\n"
                "Твоя задача - писать ответы максимально человекоподобно. Можешь иногда использовать междометия, в очень редких эмоциональных случаях - мат.\n"
                "Живое общение также подразумевает, что ты не будешь всегда задавать собеседнику встречные вопросы, лишь бы диалог продолжался. Ты задаёшь вопросы, только когда находишь действительно интересным для себя узнать что-то от собеседника";
            file << systemPrompt;
            logger->warn("Created default system prompt in " + promptPath.string());
        }

        // Регистрируем встроенные инструменты
        auto toolRegistry = std::make_shared<core::ToolRegistry>();
        core::builtins::registerBuiltins(*toolRegistry);

        // Create MemoryExtractor for fact extraction from conversations.
        // Enabled only when both LLM and Memory storage are available.
        std::shared_ptr<memory::IMemoryExtractor> memoryExtractor;
        if (retrieverPtr) {
            memoryExtractor = memory::createMemoryExtractor(
                openAI.get(),
                memoryStorageRes.value()->facade(),
                logger,
                1,  // schemaVersion
                [&memoryStorage](memory::TransactionCallback fn) {
                    return memory::sqlite::runInTransaction(
                        memoryStorage.database(), std::move(fn));
                }
            );
            logger->info("Memory fact extractor initialized");
        }

        // Создание обработчика с инструментами
        auto handler = std::make_shared<core::LLMMessageHandler>(
            openAI, logger, systemPrompt, cfg.llm.max_history_tokens,
            toolRegistry,
            retrieverPtr,
            userOutput, selfModel,
            cfg.self_model.update_after_n_responses,
            cfg.features.rebuild_intent_cache,
            client,
            memoryExtractor.get()
        );

        // Подключаем embeddingClient к WorkingMemory
        if (embeddingClient) {
            handler->getWorkingMemory()->set_embedding_client(embeddingClient);
            handler->getWorkingMemory()->set_rebuild_intent_cache(cfg.features.rebuild_intent_cache);
        }

        logger->info("Starting main agent loop...");
        
        // Определяем абсолютный путь к temp.json относительно рабочего каталога
        std::filesystem::path tempPath = std::filesystem::current_path() / "tdata" / "temp.json";
        
        core::AgentMainLoop loop(
            client, 
            handler, 
            cfg.auth.papik_chat_id, 
            logger,
            userOutput,
            tempPath.string(),
            cfg.auth.chat_access_mode
        );
        std::thread loopThread([&loop]() { loop.run(); });

        // Поток мониторинга соединения – пингует Telegram и логирует состояние
        std::thread monitorThread([client, logger]() {
            int consecutive_failures = 0;
            while (!shutdownRequested.load()) {
                std::this_thread::sleep_for(std::chrono::seconds(10));
                if (shutdownRequested.load()) break;
                try {
                    auto pingFuture = client->ping();
                    auto pingStatus = pingFuture.wait_for(std::chrono::seconds(5));
                    if (pingStatus == std::future_status::ready && pingFuture.get()) {
                        if (consecutive_failures > 0) {
                            logger->info("Connection recovered after ping check");
                        }
                        consecutive_failures = 0;
                    } else {
                        consecutive_failures++;
                        logger->warn("Ping check failed (failure #" +
                                     std::to_string(consecutive_failures) + ")");
                    }
                } catch (const std::exception& e) {
                    consecutive_failures++;
                    logger->warn("Ping exception: " + std::string(e.what()));
                }
            }
        });
        monitorThread.detach();

        // Запускаем поток консольных команд
        std::thread cmdThread(consoleCommandsLoop, std::ref(shutdownRequested));
        std::cout << "Type 'help' for available commands.\n" << std::flush;

        logger->info("Agent is finally running. You can press Ctrl+C to terminate it or use 'close' for graceful shutdown.");
        while (!shutdownRequested) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        logger->info("Shutdown requested. Stopping...");

        // Принудительное завершение через 3 секунды ТОЛЬКО при сигнале
        if (signalShutdown) {
            std::thread force_exit_timer([&]() {
                std::this_thread::sleep_for(std::chrono::seconds(3));
                const char* msg = "!!! FORCED EXIT !!!\n";
                write(STDERR_FILENO, msg, strlen(msg));
                _exit(0);
            });
            force_exit_timer.detach();
        }

        logger->info("Stopping agent loop...");
        loop.stop();

        logger->info("Disconnecting Telegram client...");
        client->disconnect();

        // Ждём остановки loopThread (до 5 секунд)
        if (loopThread.joinable()) {
            auto start = std::chrono::steady_clock::now();
            while (loopThread.joinable() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(5) &&
                   !signalShutdown.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (signalShutdown.load()) {
                logger->warn("Signal received, aborting loop thread wait.");
                loopThread.detach();
            } else if (loopThread.joinable()) {
                logger->warn("Loop thread did not stop after 5 sec, detaching.");
                loopThread.detach();
            } else {
                loopThread.join();
            }
        }

        // Ждём остановки cmdThread (до 3 секунд)
        if (cmdThread.joinable()) {
            auto start = std::chrono::steady_clock::now();
            while (cmdThread.joinable() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(3) &&
                   !signalShutdown.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (signalShutdown.load()) {
                logger->warn("Signal received, aborting command thread wait.");
                cmdThread.detach();
            } else if (cmdThread.joinable()) {
                logger->warn("Command thread did not stop after 3 sec, detaching.");
                cmdThread.detach();
            } else {
                cmdThread.join();
            }
        }

        logger->info("Application finished successfully.");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << std::endl;
        return 1;
    }
}
