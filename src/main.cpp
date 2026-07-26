#include "config/Config.h"
#include "telegram/ITelegramClient.h"
#include "event/PriorityEventQueue.h"
#include "event/PriorityResolver.h"
#include "core/AgentMainLoop.h"
#include "core/EchoMessageHandler.h"
#include "core/LLMMessageHandler.h"
#include "core/RAGMemory.h"
#include "TelegramClient.h"
#include "OpenAIChatImpl.h"
#include "common/UserOutput.h"
#include "common/ILogger.h"
#include "core/SelfModelManager.h"
#include "EmbeddingClient.h"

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
std::atomic<bool> connected{false};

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

// Функция для выполнения в отдельном потоке – попытка подключения
void runConnect(std::shared_ptr<telegram::ITelegramClient> client,
                const telegram::TdConfig& tdConfig,
                std::shared_ptr<common::ILogger> logger) {
    while (!shutdownRequested.load()) {
        try {
            logger->info("Connecting to Telegram...");
            auto future = client->connect(tdConfig);
            auto status = future.wait_for(std::chrono::seconds(10));
            if (status == std::future_status::timeout) {
                logger->warn("Не удалось создать соединение с серверами телеграмм, проверьте соединение с интернетом");
                std::this_thread::sleep_for(std::chrono::seconds(5));
                continue;
            }
            if (status == std::future_status::ready) {
                future.get();
            }

            // Проверяем реальное подключение к серверам Telegram
            logger->info("Verifying connection to Telegram servers...");
            auto pingFuture = client->ping();
            auto pingStatus = pingFuture.wait_for(std::chrono::seconds(5));
            if (pingStatus == std::future_status::ready && pingFuture.get()) {
                logger->info("Connected successfully.");
                connected = true;
                break;
            } else {
                logger->warn("Не удалось создать соединение с серверами телеграмм, проверьте соединение с интернетом");
                std::this_thread::sleep_for(std::chrono::seconds(5));
                continue;
            }
        } catch (const std::exception& e) {
            logger->warn("Не удалось создать соединение с серверами телеграмм, проверьте соединение с интернетом");
            std::this_thread::sleep_for(std::chrono::seconds(5));
        }
    }
}

// Поток авторизации
void runAuthorization(std::shared_ptr<telegram::ITelegramClient> client,
                      std::shared_ptr<common::ILogger> logger,
                      std::atomic<bool>& shutdownRequested) {
    try {
        while (!shutdownRequested && client->getAuthState() != telegram::AuthState::LoggedIn) {
            auto state = client->getAuthState();
            logger->debug("Authorization state: " + std::to_string(static_cast<int>(state)));

            if (state == telegram::AuthState::LoggedOut || state == telegram::AuthState::WaitingForPhoneNumber) {
                std::cout << "Enter phone number (e.g. +79123456789): " << std::flush;
                std::string phone;
                std::cin >> phone;
                if (std::cin.eof() || std::cin.fail() || shutdownRequested) return;
                logger->info("Sending phone number...");
                auto future = client->login(phone);
                auto status = future.wait_for(std::chrono::seconds(30));
                if (status == std::future_status::timeout) {
                    logger->error("Login timeout");
                    return;
                }
                future.get();
            } else if (state == telegram::AuthState::WaitingForCode) {
                std::cout << "Enter auth code: " << std::flush;
                std::string code;
                std::cin >> code;
                if (std::cin.eof() || std::cin.fail() || shutdownRequested) return;
                logger->info("Sending authentication code...");
                auto future = client->setAuthCode(code);
                auto status = future.wait_for(std::chrono::seconds(30));
                if (status == std::future_status::timeout) {
                    logger->error("Authentication code timeout");
                    return;
                }
                future.get();
            } else if (state == telegram::AuthState::WaitingForPassword) {
                std::cout << "Enter 2FA password: " << std::flush;
                std::string password;
                std::cin >> password;
                if (std::cin.eof() || std::cin.fail() || shutdownRequested) return;
                logger->info("Sending 2FA password...");
                auto future = client->setPassword(password);
                auto status = future.wait_for(std::chrono::seconds(30));
                if (status == std::future_status::timeout) {
                    logger->error("2FA password timeout");
                    return;
                }
                future.get();
            } else if (state == telegram::AuthState::Error) {
                logger->error("Authentication error, please restart the application.");
                return;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        if (!shutdownRequested) {
            logger->info("Logged in successfully.");
        }
    } catch (const std::exception& e) {
        if (!shutdownRequested) {
            logger->error("Authorization error: " + std::string(e.what()));
        }
    }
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
            common::ConsoleLogger::fromString("info") // можно заменить на cfg.logging.level после загрузки
        );

        logger->info("Loading configuration...");
        auto cfg = config::load();
        // Обновляем уровень логирования из конфига
        logger = std::make_shared<common::ConsoleLogger>(
            common::ConsoleLogger::fromString(cfg.logging.level)
        );

        auto outputLevel = common::UserOutput::fromString(cfg.output.level);
        auto userOutput = std::make_shared<common::UserOutput>(outputLevel);
        auto selfModel = std::make_shared<core::SelfModelManager>();

        logger->info("Initializing Telegram client...");
        auto client = std::make_shared<telegram::TelegramClient>();
        client->setLogger(logger);

        telegram::TdConfig tdConfig;
        tdConfig.api_id = cfg.telegram.api_id;
        tdConfig.api_hash = cfg.telegram.api_hash;
        tdConfig.database_directory = cfg.telegram.database_directory;

        logger->info("Starting connection thread...");
        std::thread connectThread(runConnect, client, tdConfig, logger);

        if (shutdownRequested) {
            if (connectThread.joinable()) {
                connectThread.detach();
            }
            logger->info("Application terminated early.");
            return 0;
        }

        if (connectThread.joinable()) {
            connectThread.join();
        }

        if (!connected) {
            logger->error("Failed to connect to Telegram. Exiting.");
            return 1;
        }

        logger->info("Starting authorization...");
        std::thread authThread(runAuthorization, client, logger, std::ref(shutdownRequested));

        logger->info("Initializing event queue...");
        auto queue = std::make_shared<event::PriorityEventQueue>(logger);

        logger->info("Initializing priority resolver...");
        auto resolver = std::make_shared<event::PriorityResolver>();
        if (cfg.auth.papik_chat_id != 0) {
            resolver->setPapikChatId(cfg.auth.papik_chat_id);
            logger->info("Papik chat ID set to " + std::to_string(cfg.auth.papik_chat_id));
        }

        logger->info("Creating message handler...");
        // auto handler = std::make_shared<core::EchoMessageHandler>(logger);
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

        // Регистрируем инструменты
        auto toolRegistry = std::make_shared<core::ToolRegistry>();

        // Инструмент get_current_time
        toolRegistry->registerTool("get_current_time", [logger](const nlohmann::json& args) -> std::string {
            auto now = std::chrono::system_clock::now();
            std::time_t t = std::chrono::system_clock::to_time_t(now);
            std::tm tm = *std::localtime(&t);
            std::ostringstream oss;
            oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
            std::string result = oss.str();
            logger->debug("get_current_time returned: " + result);
            return result;
        });

        // Определяем список доступных инструментов для LLM
        std::vector<IOpenAIChat::Tool> availableTools;
        {
            IOpenAIChat::Tool tool;
            tool.type = "function";
            tool.function.name = "get_current_time";
            tool.function.description = "Get the current date and time in format YYYY-MM-DD HH:MM:SS";
            tool.function.parameters = nlohmann::json::object();
            tool.function.parameters["type"] = "object";
            tool.function.parameters["properties"] = nlohmann::json::object();
            tool.function.parameters["required"] = nlohmann::json::array();
            availableTools.push_back(tool);
        }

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

        // --- Создание RAG-памяти ---
        auto ragMemory = std::make_shared<core::RAGMemory>(
            "../data/rag/",
            embeddingClient,
            logger,
            userOutput,
            cfg.rag
        );
        ragMemory->load();
        logger->info("RAGMemory initialized, loaded " + std::to_string(ragMemory->size()) + " memory blocks");

        // --- Подключение LLM-клиента для консолидации (суммаризации) ---
        auto llmClientForRag = std::make_shared<OpenAIChatImpl>(
            IOpenAIChat::Endpoint{cfg.llm.endpoint, cfg.llm.api_key},
            cfg.rag.llm_summary_model,
            logger
        );
        ragMemory->set_llm_client(llmClientForRag);
        // --- Конец RAG ---

        // Создание обработчика с инструментами
        auto handler = std::make_shared<core::LLMMessageHandler>(
            openAI, logger, systemPrompt, cfg.llm.max_history_tokens,
            toolRegistry, availableTools, userOutput, selfModel,
            cfg.self_model.update_after_n_responses,
            cfg.features.rebuild_intent_cache,
            ragMemory
        );

        // Подключаем embeddingClient к WorkingMemory
        if (embeddingClient) {
            handler->getWorkingMemory()->set_embedding_client(embeddingClient);
            handler->getWorkingMemory()->set_rebuild_intent_cache(cfg.features.rebuild_intent_cache);
        }

        logger->info("Starting main agent loop...");
        core::AgentMainLoop loop(
            client, 
            queue, 
            handler, 
            resolver, 
            cfg.auth.papik_chat_id, 
            cfg.auth.chat_access_mode, 
            logger,
            userOutput
        );
        std::thread loopThread([&loop]() { loop.run(); });

        // Поток мониторинга соединения – переподключение при потере связи
        auto telegramApiId = cfg.telegram.api_id;
        auto telegramApiHash = cfg.telegram.api_hash;
        auto telegramDbDir = cfg.telegram.database_directory;
        std::thread monitorThread([client, logger,
                                    telegramApiId, telegramApiHash, telegramDbDir]() {
            int consecutive_failures = 0;
            while (!shutdownRequested.load()) {
                std::this_thread::sleep_for(std::chrono::seconds(10));
                if (shutdownRequested.load()) break;
                
                // Делаем реальный ping — проверяем связность с серверами
                try {
                    auto pingFuture = client->ping();
                    auto pingStatus = pingFuture.wait_for(std::chrono::seconds(5));
                    if (pingStatus == std::future_status::ready && pingFuture.get()) {
                        // Пинг успешен — сбрасываем счётчик ошибок
                        if (consecutive_failures > 0) {
                            logger->info("Connection recovered after ping check");
                        }
                        consecutive_failures = 0;
                    } else {
                        // Пинг не прошёл — увеличиваем счётчик
                        consecutive_failures++;
                        logger->info("Ping check failed (failure #" + std::to_string(consecutive_failures) + ")");
                        
                        // После 2 неудачных пингов — считаем связь потерянной
                        if (consecutive_failures >= 2) {
                            logger->warn("Соединение с Telegram потеряно, пробуем переподключиться...");
                            connected = false;
                            try {
                                telegram::TdConfig tdConfig;
                                tdConfig.api_id = telegramApiId;
                                tdConfig.api_hash = telegramApiHash;
                                tdConfig.database_directory = telegramDbDir;
                                auto future = client->connect(tdConfig);
                                auto status = future.wait_for(std::chrono::seconds(10));
                                if (status == std::future_status::ready) {
                                    future.get();
                                    logger->info("Переподключение к Telegram успешно.");
                                    connected = true;
                                    consecutive_failures = 0;
                                } else {
                                    logger->warn("Не удалось создать соединение с серверами телеграмм, проверьте соединение с интернетом");
                                }
                            } catch (const std::exception& e) {
                                logger->warn("Не удалось создать соединение с серверами телеграмм, проверьте соединение с интернетом");
                            }
                        }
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

        logger->info("Disconnecting Telegram client...");
        client->disconnect();

        loop.stop();
        if (loopThread.joinable()) {
            auto start = std::chrono::steady_clock::now();
            while (loopThread.joinable() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(2) &&
                   !signalShutdown.load()) {
                std::this_thread::sleep_for(std::chrono::seconds(30));
            }
            if (signalShutdown.load()) {
                logger->warn("Signal received, aborting thread wait.");
                loopThread.detach();
            } else if (loopThread.joinable()) {
                logger->warn("Loop thread did not stop after 30 sec, detaching.");
                loopThread.detach();
            } else {
                loopThread.join();
            }
        }

        if (authThread.joinable()) {
            auto start = std::chrono::steady_clock::now();
            while (authThread.joinable() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(1) &&
                   !signalShutdown.load()) {
                std::this_thread::sleep_for(std::chrono::seconds(30));
            }
            if (signalShutdown.load()) {
                logger->warn("Signal received, aborting thread wait.");
                loopThread.detach();
            } else if (authThread.joinable()) {
                logger->warn("Auth thread did not stop after 30 sec, detaching.");
                authThread.detach();
            } else {
                authThread.join();
            }
        }

        if (cmdThread.joinable()) {
            auto start = std::chrono::steady_clock::now();
            while (cmdThread.joinable() &&
                   std::chrono::steady_clock::now() - start < std::chrono::seconds(1) &&
                   !signalShutdown.load()) {
                std::this_thread::sleep_for(std::chrono::seconds(30));
            }
            if (signalShutdown.load()) {
                logger->warn("Signal received, aborting thread wait.");
                loopThread.detach();
            } else if (cmdThread.joinable()) {
                logger->warn("Command thread did not stop after 30 sec, detaching.");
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