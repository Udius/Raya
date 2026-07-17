#pragma once

#include "core/WorkingMemory.h"
#include "common/ILogger.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <mutex>
#include <cstdint>

namespace core {

class WorkingMemoryManager {
public:
    explicit WorkingMemoryManager(const std::string& data_dir = "../data/chats");

    // Получить память для чата (создаёт пустую при первом обращении)
    WorkingMemory& get_memory(int64_t chatId);

    // Сохранить память чата на диск
    void save_memory(int64_t chatId);

    // Сохранить все загруженные памяти
    void save_all();

    // Загрузить память чата (вызывается автоматически при первом обращении,
    // но можно вызвать явно)
    void load_memory(int64_t chatId);

    // Получить путь к файлу памяти
    std::string file_path(int64_t chatId) const;

private:
    std::string data_dir_;
    std::unordered_map<int64_t, WorkingMemory> memories_;
    std::mutex mutex_;
    std::shared_ptr<common::ILogger> logger_;
};

} // namespace core
