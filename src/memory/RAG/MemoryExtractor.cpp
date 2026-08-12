#include "core/memory/RAG/MemoryExtractor.h"

#include "core/memory/RAG/MemoryEvidence.h"
#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/MemoryTypes.h"
#include "core/memory/RAG/sqlite/Transaction.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <nlohmann/json.hpp>

namespace memory {

namespace {

// ---------------------------------------------------------------------------
// Generate a random UUID v4 as a hex string (36 chars: 8-4-4-4-12).
// ---------------------------------------------------------------------------
std::string generateUUID() {
    static constexpr char chars[] = "0123456789abcdef";
    std::uint8_t data[16];
    if (RAND_bytes(data, sizeof(data)) != 1) {
        return "00000000-0000-4000-8000-000000000000";
    }

    // Set version 4 and variant bits
    data[6] = (data[6] & 0x0F) | 0x40;
    data[8] = (data[8] & 0x3F) | 0x80;

    std::string uuid;
    uuid.reserve(36);
    for (int i = 0; i < 16; ++i) {
        uuid.push_back(chars[(data[i] >> 4) & 0x0F]);
        uuid.push_back(chars[data[i] & 0x0F]);
        if (i == 3 || i == 5 || i == 7 || i == 9) {
            uuid.push_back('-');
        }
    }
    return uuid;
}

// ---------------------------------------------------------------------------
// Load the extraction prompt from ../prompts/extract_facts.md.
// ---------------------------------------------------------------------------
std::string loadExtractionPrompt() {
    std::ifstream file("../../prompts/extract_facts.md");
    if (!file.is_open()) {
        return "";
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// ---------------------------------------------------------------------------
// Parse JSON response from LLM.
// Expected format: JSON array of objects with fields:
//   text (string), confidence (float), importance (float)
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Sanitize JSON for parsing: fix LLM hallucinations that inject non-ASCII
// bytes into numeric fields. Examples:
//   "confidence":在华0.9  →  "confidence":0.9
//   "importance":–1.0     →  "importance":-1.0
//
// Strategy: scan character by character. Inside quoted strings (text fields),
// preserve all UTF-8 (Cyrillic, etc.). Outside strings (numeric fields),
// strip any non-ASCII byte. Also replace Unicode minus/dash with ASCII '-'.
// ---------------------------------------------------------------------------
static std::string sanitizeJsonForParsing(const std::string& json) {
    std::string out;
    out.reserve(json.size());
    bool inString = false;
    bool escape = false;

    for (size_t i = 0; i < json.size(); ++i) {
        char c = json[i];

        if (inString) {
            if (escape) {
                out.push_back(c);
                escape = false;
                continue;
            }
            if (c == '\\' || c == '"') {
                escape = (c == '\\');
                out.push_back(c);
                if (c == '"') {
                    inString = false;
                }
                continue;
            }
            // Inside string: preserve everything (Cyrillic, etc.)
            out.push_back(c);
            continue;
        }

        // Outside string: strip non-ASCII, fix Unicode minus/dash
        unsigned char uc = static_cast<unsigned char>(c);

        // Check for Unicode minus/dash sequences (3-byte UTF-8)
        if (uc == 0xE2 && i + 2 < json.size()) {
            unsigned char b1 = static_cast<unsigned char>(json[i + 1]);
            unsigned char b2 = static_cast<unsigned char>(json[i + 2]);
            // U+2013 en-dash: E2 80 93
            if (b1 == 0x80 && b2 == 0x93) {
                out.push_back('-');
                i += 2;
                continue;
            }
            // U+2014 em-dash: E2 80 94
            if (b1 == 0x80 && b2 == 0x94) {
                out.push_back('-');
                i += 2;
                continue;
            }
            // U+2212 minus sign: E2 88 92
            if (b1 == 0x88 && b2 == 0x92) {
                out.push_back('-');
                i += 2;
                continue;
            }
        }

        // Outside string: only keep ASCII (0x00–0x7F)
        if (uc <= 0x7F) {
            out.push_back(c);
        }
        // Non-ASCII outside strings is silently dropped.

        if (c == '"') {
            inString = true;
        }
    }
    return out;
}

std::vector<ExtractedFact> parseFactsJSON(const std::string& jsonStr) {
    std::vector<ExtractedFact> facts;

    // Strip markdown code fences if present
    std::string json = jsonStr;
    // Remove ```json ... ``` or ``` ... ```
    auto start = json.find('[');
    auto end = json.rfind(']');
    if (start != std::string::npos && end != std::string::npos && end > start) {
        json = json.substr(start, end - start + 1);
    }

    // Trim
    auto trimStart = json.find_first_not_of(" 	\n\r");
    auto trimEnd = json.find_last_not_of(" 	\n\r");
    if (trimStart == std::string::npos) {
        return facts;
    }
    json = json.substr(trimStart, trimEnd - trimStart + 1);

    // Sanitize: replace Unicode minus/dash with ASCII hyphen.
    json = sanitizeJsonForParsing(json);

    try {
        nlohmann::json parsed = nlohmann::json::parse(json, nullptr, false);
        if (!parsed.is_array()) {
            return facts;
        }

        for (const auto& item : parsed) {
            if (!item.is_object()) continue;
            if (!item.contains("text") || !item["text"].is_string()) continue;

            ExtractedFact fact;
            fact.text = item["text"].get<std::string>();

            if (item.contains("confidence") && item["confidence"].is_number()) {
                fact.confidence = static_cast<float>(item["confidence"].get<double>());
            } else {
                fact.confidence = 0.8f;
            }

            if (item.contains("importance") && item["importance"].is_number()) {
                fact.importance = static_cast<float>(item["importance"].get<double>());
            } else {
                fact.importance = 0.5f;
            }

            // Clamp values
            fact.confidence = std::max(0.0f, std::min(1.0f, fact.confidence));
            fact.importance = std::max(0.0f, std::min(1.0f, fact.importance));

            facts.push_back(std::move(fact));
        }
    } catch (const std::exception&) {
        // JSON parse error — return empty facts
    }

    return facts;
}

// ---------------------------------------------------------------------------
// Build the LLM prompt for fact extraction.
// ---------------------------------------------------------------------------
std::string buildExtractionPrompt(const std::string& userMessage,
                                   const std::string& agentResponse,
                                   const std::string& systemPrompt) {
    std::ostringstream prompt;
    prompt << systemPrompt << "\n\n";
    prompt << "---\n";
    prompt << "User message:\n";
    prompt << userMessage << "\n";
    if (!agentResponse.empty()) {
        prompt << "\nAgent response:\n";
        prompt << agentResponse << "\n";
    }
    prompt << "\nExtract facts from the user message. Return only the JSON array.";
    return prompt.str();
}

}  // namespace

// ---------------------------------------------------------------------------
// MemoryExtractor implementation
// ---------------------------------------------------------------------------

class MemoryExtractor : public IMemoryExtractor {
public:
    MemoryExtractor(IOpenAIChat* openAI,
                    MemoryFacade& facade,
                    std::shared_ptr<common::ILogger> logger,
                    uint32_t schemaVersion,
                    std::function<MemoryResult<void>(std::function<MemoryResult<void>()>)> transactionRunner)
        : openAI_(openAI)
        , facade_(facade)
        , logger_(std::move(logger))
        , schemaVersion_(schemaVersion)
        , transactionRunner_(std::move(transactionRunner)) {
        extractionPrompt_ = loadExtractionPrompt();
        if (extractionPrompt_.empty() && logger_) {
            logger_->warn("Extraction prompt not found at ../prompts/extract_facts.md — "
                          "using empty prompt");
        }
    }

    MemoryResult<std::vector<ExtractedFact>> extractAndStore(
            const std::string& userMessage,
            const std::string& agentResponse,
            const EntityId& userId) override {

        // 1. Validate inputs
        if (userMessage.empty()) {
            return MemoryResult<std::vector<ExtractedFact>>{std::vector<ExtractedFact>{}};
        }

        // 2. Call LLM for extraction
        std::string llmResponse;
        if (openAI_) {
            llmResponse = callLLMExtraction(userMessage, agentResponse);
            if (llmResponse.empty()) {
                if (logger_) {
                    logger_->warn("Fact extraction: LLM returned empty response");
                }
                return MemoryResult<std::vector<ExtractedFact>>{std::vector<ExtractedFact>{}};
            }
        } else {
            if (logger_) {
                logger_->warn("Fact extraction: IOpenAIChat not configured, skipping extraction");
            }
            return MemoryResult<std::vector<ExtractedFact>>{std::vector<ExtractedFact>{}};
        }

        // 3. Parse JSON
        auto facts = parseFactsJSON(llmResponse);
        if (facts.empty()) {
            if (logger_) {
                logger_->warn("Fact extraction: parseFactsJSON returned empty result. LLM response: " + llmResponse);
            }
            return MemoryResult<std::vector<ExtractedFact>>{std::vector<ExtractedFact>{}};
        }

        // 4. Save facts in a transaction
        auto now = std::chrono::system_clock::now();

        auto saveFacts = [&]() -> MemoryResult<void> {
            for (auto& fact : facts) {
                if (fact.text.empty()) continue;

                // Generate UUID for this fact
                std::string uuid = generateUUID();
                MemoryId memoryId{uuid};
                EvidenceId evidenceId{generateUUID()};

                // Create MemoryRecord
                auto recordRes = MemoryRecord::create(
                    uuid,
                    MemoryKind::Fact,
                    MemoryOrigin::UserStatement,
                    fact.text,
                    fact.confidence,
                    fact.importance,
                    Sensitivity::Personal,
                    Visibility::OwnerOnly,
                    userId.value(),
                    now,
                    now,
                    now,
                    std::nullopt,
                    "{}",  // attributesJson
                    schemaVersion_);

                if (!recordRes.ok()) {
                    if (logger_) {
                        logger_->error("Fact extraction: failed to create record: " +
                                      recordRes.error().message);
                    }
                    continue;
                }

                // Save record via facade
                auto createRes = facade_.createMemory(recordRes.value());
                if (!createRes.ok()) {
                    if (logger_) {
                        logger_->error("Fact extraction: failed to save record: " +
                                      createRes.error().message);
                    }
                    continue;
                }

                // Add evidence
                MemoryEvidence evidence{
                    evidenceId,
                    memoryId,
                    EvidenceType::Message,
                    ExternalRef{"chat:" + userId.value()},
                    fact.text,
                    now};

                auto evidenceRes = facade_.addEvidence(evidence);
                if (!evidenceRes.ok()) {
                    if (logger_) {
                        logger_->error("Fact extraction: failed to save evidence: " +
                                      evidenceRes.error().message);
                    }
                    // Evidence failure doesn't invalidate the memory record
                }
            }
            return MemoryResult<void>{};
        };

        // Execute in a transaction if a transaction runner is provided.
        MemoryResult<void> txResult;
        if (transactionRunner_) {
            txResult = transactionRunner_(saveFacts);
        } else {
            // Fallback: execute without transaction — partial saves may occur on error.
            txResult = saveFacts();
        }
        if (!txResult.ok()) {
            if (logger_) {
                logger_->error("Fact extraction: transaction failed: " +
                               txResult.error().message);
            }
            // Partial saves may have occurred — return what we managed to save
        }

        return MemoryResult<std::vector<ExtractedFact>>{std::move(facts)};
    }

private:
    std::string callLLMExtraction(const std::string& userMessage,
                                  const std::string& agentResponse) {
        if (!openAI_) return "";

        // Build extraction prompt
        std::string prompt = buildExtractionPrompt(
            userMessage, agentResponse, extractionPrompt_);

        // Build session with extraction system prompt
        IOpenAIChat::Session session;
        session.systemPrompt =
            "You are a JSON-only fact extraction assistant. "
            "Return ONLY a valid JSON array. "
            "DO NOT write any reasoning, analysis, or text in any language. "
            "DO NOT include markdown, explanations, or chain-of-thought. "
            "confidence and importance MUST be plain JSON numbers (e.g. 0.5, 0.9). "
            "If you are unsure of a number, use 0.5. "
            "Any text that is not valid JSON will be rejected.";
        session.messages.push_back({IOpenAIChat::Role::User, prompt, ""});

        try {
            auto response = openAI_->chat(session);
            if (response.has_tool_calls()) {
                // LLM called tools instead of responding with text — ignore
                return "";
            }
            return response.content;
        } catch (const std::exception& e) {
            if (logger_) {
                logger_->error("Fact extraction: LLM call failed: " + std::string(e.what()));
            }
            return "";
        }
    }

    IOpenAIChat* openAI_ = nullptr;
    MemoryFacade& facade_;
    std::shared_ptr<common::ILogger> logger_;
    uint32_t schemaVersion_;
    std::string extractionPrompt_;
    std::function<MemoryResult<void>(std::function<MemoryResult<void>()>)> transactionRunner_;
};

// ---------------------------------------------------------------------------
// Factory function (convenience)
// ---------------------------------------------------------------------------

std::shared_ptr<IMemoryExtractor> createMemoryExtractor(
    IOpenAIChat* openAI,
    MemoryFacade& facade,
    std::shared_ptr<common::ILogger> logger,
    uint32_t schemaVersion,
    std::function<MemoryResult<void>(std::function<MemoryResult<void>()>)> transactionRunner) {
    return std::make_shared<MemoryExtractor>(
        openAI, facade, std::move(logger), schemaVersion, std::move(transactionRunner));
}

} // namespace memory
