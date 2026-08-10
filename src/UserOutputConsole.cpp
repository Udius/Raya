#include "common/UserOutputConsole.h"

#include <iostream>
#include <streambuf>
#include <vector>
#include <fstream>
#include <thread>
#include <chrono>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <locale.h>

namespace common {

namespace {

const char* DEFAULT_FIFO_PATH = "/tmp/roya_user_output.fifo";

/**
 * @brief Удаляет FIFO если он существует.
 */
void removeFifo(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && S_ISFIFO(st.st_mode)) {
        unlink(path.c_str());
    }
}

/**
 * @brief Проверяет, запущен ли процесс с данным PID.
 */
bool isProcessRunning(pid_t pid) {
    return (pid > 0 && kill(pid, 0) == 0);
}

/**
 * @brief streambuf, который пишет в raw fd через write().
 */
class fd_streambuf : public std::streambuf {
public:
    explicit fd_streambuf(int fd) : fd_(fd) {}

protected:
    int_type overflow(int_type ch) override {
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            char c = traits_type::to_char_type(ch);
            if (write(fd_, &c, 1) != 1) {
                return traits_type::eof();
            }
        }
        return ch;
    }

    std::streamsize xsputn(const char* s, std::streamsize n) override {
        if (n <= 0) return 0;
        ssize_t written = write(fd_, s, static_cast<size_t>(n));
        return written > 0 ? written : 0;
    }

    int sync() override {
        // write() к fd — сразу, буферизации нет
        return 0;
    }

private:
    int fd_;
};

} // namespace

UserOutputConsole::UserOutputConsole()
    : fifo_path_(DEFAULT_FIFO_PATH)
{
    // 1. Удаляем старый FIFO если он есть
    removeFifo(fifo_path_);

    // 2. Создаём FIFO
    if (mkfifo(fifo_path_.c_str(), 0666) != 0) {
        std::cerr << "UserOutputConsole: failed to create FIFO: " << strerror(errno) << std::endl;
        return;
    }

    // 3. Проверяем X11
    const char* display = getenv("DISPLAY");
    const char* term = getenv("TERM");
    if (!display || !term || strlen(term) == 0) {
        std::cout << "UserOutputConsole: no X11 display, falling back to stdout" << std::endl;
        running_ = true;
        removeFifo(fifo_path_);
        return;
    }

    // 4. Запускаем терминал, который откроет FIFO для чтения.
    //    Создаём временный shell-скрипт для запуска терминала с FIFO.
    //    Пробуем несколько вариантов в порядке приоритета:
    //    1. Windows Terminal (wt.exe) — есть на Win11 по умолчанию, UTF-8 по умолчанию
    //    2. lxterm (автоматически выбирает uxterm для UTF-8)
    //    3. uxterm
    //    4. x-terminal-emulator
    //
    // Создаём shell-скрипт, который запускает cat FIFO
    std::string script_path = "/tmp/roya_open_fifo.sh";
    std::ofstream script(script_path);
    script << "#!/bin/bash\n";
    script << "exec cat " << fifo_path_ << "\n";
    script.close();
    chmod(script_path.c_str(), 0755);

    std::vector<std::string> term_commands = {
        // 1. uxterm с xft-шрифтом, чёрным фоном и белым текстом
        "uxterm -fn 'xft:DejaVu Sans Mono:size=12:antialias=true' -fg white -bg black -hold -title \"Raya User Output\" -e bash " + script_path,
        // 2. xterm с xft-шрифтом, чёрным фоном и белым текстом
        "xterm -fn 'xft:DejaVu Sans Mono:size=12:antialias=true' -fg white -bg black -hold -title \"Raya User Output\" -e bash " + script_path,
        // 3. lxterm (автоматически выбирает uxterm для UTF-8)
        "lxterm -hold -title \"Raya User Output\" -e bash " + script_path,
        // 4. x-terminal-emulator
        "x-terminal-emulator -e bash " + script_path
    };

    bool launched = false;
    for (const auto& cmd : term_commands) {
        pid_t child = fork();
        if (child < 0) {
            std::cerr << "UserOutputConsole: fork() failed: " << strerror(errno) << std::endl;
            continue;
        }

        if (child == 0) {
            // === Child process ===
            // Устанавливаем locale ДО закрытия fd — это критично для UTF-8
            setlocale(LC_ALL, "en_US.UTF-8");

            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }

            int max_fd = sysconf(_SC_OPEN_MAX);
            for (int fd = 3; fd < max_fd; ++fd) {
                close(fd);
            }

            execlp("bash", "bash", "-c", cmd.c_str(), nullptr);
            _exit(127);
        }

        // === Parent process ===
        std::this_thread::sleep_for(std::chrono::milliseconds(800));

        // Реап zombie если child уже exited
        int status;
        pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            // Не запустился, пробуем следующий
            continue;
        }

        // Запустился успешно!
        xterm_pid_str_ = std::to_string(child);
        launched = true;
        break;
    }

    if (!launched) {
        std::cerr << "UserOutputConsole: all terminal launches failed, falling back to stdout" << std::endl;
        removeFifo(fifo_path_);
        return;
    }

    // Открываем FIFO для записи с O_NONBLOCK.
    int fifo_fd = open(fifo_path_.c_str(), O_WRONLY | O_NONBLOCK);
    if (fifo_fd < 0) {
        std::cerr << "UserOutputConsole: failed to open FIFO: " << strerror(errno) << std::endl;
        kill(std::stoi(xterm_pid_str_), SIGTERM);
        removeFifo(fifo_path_);
        return;
    }

    fifo_fd_ = fifo_fd;
    running_ = true;
    std::cout << "UserOutputConsole: terminal launched (PID " << std::stoi(xterm_pid_str_) << "), FIFO fd=" << fifo_fd << std::endl;
}

UserOutputConsole::~UserOutputConsole() {
    if (xterm_pid_str_.empty()) return;

    pid_t pid = std::stoi(xterm_pid_str_);
    
    // Реап zombie если он есть
    int status;
    waitpid(pid, &status, WNOHANG);
    
    if (isProcessRunning(pid)) {
        kill(pid, SIGTERM);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (isProcessRunning(pid)) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, WNOHANG);
        }
    }

    if (fifo_fd_ >= 0) {
        close(fifo_fd_);
        fifo_fd_ = -1;
    }
    removeFifo(fifo_path_);
    
    // Удаляем временный скрипт
    std::remove("/tmp/roya_open_fifo.sh");
}

std::ostream& UserOutputConsole::stream() {
    if (fifo_fd_ < 0) {
        return std::cout; // Fallback на stdout
    }
    // Лень создавать streambuf каждый раз — используем thread_local
    thread_local fd_streambuf buf(fifo_fd_);
    thread_local std::ostream os(&buf);
    return os;
}

} // namespace common
