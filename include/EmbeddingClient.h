#pragma once

#include <string>
#include <vector>

class EmbeddingClient {
public:
    struct Endpoint {
        std::string baseUrl;
        std::string bearerKey;
        std::string model;
    };

    EmbeddingClient(const Endpoint& endpoint);
    virtual ~EmbeddingClient();

    /// Возвращает вектор эмбеддинга для переданного текста
    virtual std::vector<float> embed(const std::string& text);

    /// Возвращает размерность вектора (количество float-компонент).
    int dimension() const;

private:
    Endpoint endpoint_;
};