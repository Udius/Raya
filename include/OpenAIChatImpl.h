// include/OpenAIChatImpl.h
#pragma once

#include "IOpenAIChat.h"
#include "common/ILogger.h"
#include <string>

class OpenAIChatImpl : public IOpenAIChat {
public:
    OpenAIChatImpl(const Endpoint& endpoint, const std::string& model, std::shared_ptr<common::ILogger> logger = nullptr);
    ~OpenAIChatImpl() override = default;

    ChatResponse chat(const Session& session, const std::vector<Tool>& tools = {}) override;

private:
    std::shared_ptr<common::ILogger> logger_;
    Endpoint endpoint_;
    std::string model_;
};