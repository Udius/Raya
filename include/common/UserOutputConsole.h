#pragma once

#include <string>
#include <memory>
#include <thread>
#include <atomic>

namespace common {

/**
 * @brief Открывает отдельное окно xterm с named pipe и возвращает поток для записи.
 *
 * При создании:
 *   1. Создаёт FIFO в /tmp/roya_user_output.fifo
 *   2. Открывает FIFO с O_CLOEXEC (fd закроется в child при exec)
 *   3. Запускает xterm -hold -e "cat /tmp/roya_user_output.fifo" через fork+exec
 *   4. Закрывает fd в родителе после fork
 *
 * При уничтожении:
 *   1. Завершает процесс xterm
 *   2. Закрывает FIFO
 *
 * Если xterm не запустился (нет X11, упал и т.д.) — stream() вернёт std::cout.
 */
class UserOutputConsole {
public:
    UserOutputConsole();
    ~UserOutputConsole();

    // Нельзя копировать, можно перемещать
    UserOutputConsole(const UserOutputConsole&) = delete;
    UserOutputConsole& operator=(const UserOutputConsole&) = delete;
    UserOutputConsole(UserOutputConsole&&) = default;
    UserOutputConsole& operator=(UserOutputConsole&&) = default;

    /**
     * @brief Возвращает std::ostream для записи выводимых сообщений.
     * Если xterm не запущен — возвращает std::cout.
     */
    std::ostream& stream();

private:
    void writeToFifo(const char* data, size_t len);

    std::string fifo_path_;
    int fifo_fd_ = -1;
    std::string xterm_pid_str_;
    std::atomic<bool> running_{false};
};

} // namespace common
