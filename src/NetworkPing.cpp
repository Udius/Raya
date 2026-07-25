// src/NetworkPing.cpp
#include "NetworkPing.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

#include <vector>
#include <string>
#include <chrono>

namespace net {

// Серверы Telegram DC
static const std::vector<std::string> DC_SERVERS = {
    "149.154.167.40:443",   // dc1
    "149.154.167.91:443",   // dc2
    "149.154.167.140:443",  // dc3
    "149.154.167.168:443",  // dc4
    "91.108.56.132:443",    // dc5
};

bool pingTelegramDc(int timeout_sec) {
    for (const auto& dc : DC_SERVERS) {
        auto colon_pos = dc.find(':');
        if (colon_pos == std::string::npos) continue;
        
        std::string host = dc.substr(0, colon_pos);
        int port = std::stoi(dc.substr(colon_pos + 1));
        
        // Создаём TCP socket
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) continue;
        
        // Устанавливаем non-blocking режим
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        
        // Заполняем структуру адреса
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        
        if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
            close(fd);
            continue;
        }
        
        // Пытаемся подключиться (non-blocking)
        int ret = connect(fd, (struct sockaddr*)&addr, sizeof(addr));
        
        if (ret < 0 && errno != EINPROGRESS) {
            close(fd);
            continue;
        }
        
        // Ждём завершения подключения через select
        if (ret < 0) {
            fd_set write_set;
            FD_ZERO(&write_set);
            FD_SET(fd, &write_set);
            
            struct timeval tv;
            tv.tv_sec = timeout_sec;
            tv.tv_usec = 0;
            
            int select_ret = select(fd + 1, nullptr, &write_set, nullptr, &tv);
            
            if (select_ret <= 0) {
                close(fd);
                continue;
            }
            
            // Проверяем есть ли ошибка
            int err = 0;
            socklen_t err_len = sizeof(err);
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len);
            
            if (err != 0) {
                close(fd);
                continue;
            }
        }
        
        // Подключение успешно
        close(fd);
        return true;
    }
    
    return false;
}

} // namespace net
