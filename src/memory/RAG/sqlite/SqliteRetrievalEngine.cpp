#include "core/memory/RAG/sqlite/SqliteRetrievalEngine.h"

#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <unordered_set>

namespace memory::sqlite {

namespace {

constexpr int TOP_LEXICAL_CANDIDATES = 30;
constexpr int MAX_MERGED_CANDIDATES  = 50;

// Check if a character is a control character that should be stripped.
static bool isDangerousControl(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    // U+0000–U+001F and U+007F–U+009F
    return (uc <= 0x1F) || (uc >= 0x7F && uc <= 0x9F);
}

} // namespace

SqliteRetrievalEngine::SqliteRetrievalEngine(Database& db,
                                             EmbeddingService* embeddingService,
                                             double alpha,
                                             int topKVector)
    : db_(db)
    , embeddingService_(embeddingService)
    , alpha_(alpha)
    , topKVector_(topKVector) {}

std::string SqliteRetrievalEngine::normaliseQuery(const std::string& text) {
    // Trim whitespace.
    auto begin = text.begin();
    while (begin != text.end() && std::isspace(static_cast<unsigned char>(*begin))) {
        ++begin;
    }
    auto end = text.end();
    while (end != begin && std::isspace(static_cast<unsigned char>(*(end - 1)))) {
        --end;
    }

    std::string trimmed(begin, end);
    if (trimmed.empty()) {
        return {};
    }

    // Strip dangerous control characters and escape FTS operators.
    // FTS operators: AND, OR, NOT, NEAR, *, "
    // Strategy: wrap each token in double quotes so the entire token is
    // matched literally, preventing operator interpretation.
    std::string result;
    result.reserve(trimmed.size() * 2);

    auto addToken = [&](const std::string& token) {
        if (token.empty()) return;
        if (!result.empty()) result += ' ';
        result += '"';
        for (char c : token) {
            if (c == '"') {
                result += "\"\""; // Escape double quotes.
            } else if (isDangerousControl(c)) {
                // Skip control characters.
                continue;
            } else {
                result += c;
            }
        }
        result += '"';
    };

    std::string currentToken;
    for (char c : trimmed) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            addToken(currentToken);
            currentToken.clear();
        } else {
            currentToken += c;
        }
    }
    addToken(currentToken);

    return result;
}

RetrievalCandidate SqliteRetrievalEngine::parseCandidate(sqlite3_stmt* stmt,
                                                           double lexical_score) {
    const unsigned char* idText = sqlite3_column_text(stmt, 0);
    if (!idText) {
        // Invalid row — return empty candidate that will be skipped
        return RetrievalCandidate{
            MemoryId("invalid"), std::string(), MemoryKind::Unknown,
            std::chrono::system_clock::now(), std::chrono::system_clock::now(),
            0.0f, 0.0f, Visibility::OwnerOnly, EntityId("0"),
            lexical_score, std::nullopt, ""};
    }
    MemoryId id(reinterpret_cast<const char*>(idText));

    auto kind = parseMemoryKind(reinterpret_cast<const char*>(
        sqlite3_column_text(stmt, 1)));
    // Default to Unknown if parse fails or kind is missing.
    if (!kind) {
        kind = MemoryKind::Unknown;
    }

    const unsigned char* textPtr = sqlite3_column_text(stmt, 2);
    std::string text;
    if (textPtr) {
        text = reinterpret_cast<const char*>(textPtr);
    }
    if (text.empty()) {
        // Skip empty text
        return RetrievalCandidate{
            MemoryId("invalid"), std::string(), MemoryKind::Unknown,
            std::chrono::system_clock::now(), std::chrono::system_clock::now(),
            0.0f, 0.0f, Visibility::OwnerOnly, EntityId("0"),
            lexical_score, std::nullopt, ""};
    }

    auto createdAt = msToTimestamp(sqlite3_column_int64(stmt, 3));
    auto observedAt = msToTimestamp(sqlite3_column_int64(stmt, 4));

    float importance = static_cast<float>(sqlite3_column_double(stmt, 5));
    float confidence = static_cast<float>(sqlite3_column_double(stmt, 6));

    auto visRaw = columnNullableText(stmt, 7);
    Visibility visibility = Visibility::OwnerOnly;
    if (visRaw) {
        auto vis = parseVisibility(visRaw->c_str());
        if (vis) {
            visibility = *vis;
        }
    }

    const unsigned char* ownerIdText = sqlite3_column_text(stmt, 8);
    std::string ownerIdStr;
    if (ownerIdText) {
        ownerIdStr = reinterpret_cast<const char*>(ownerIdText);
    }
    EntityId owner_id(ownerIdStr.empty() ? "0" : ownerIdStr);

    RetrievalCandidate candidate{
        std::move(id),
        std::move(text),
        *kind,
        createdAt,
        observedAt,
        importance,
        confidence,
        visibility,
        std::move(owner_id),
        lexical_score,
        std::nullopt,
        ""
    };

    return candidate;
}

double SqliteRetrievalEngine::cosineSimilarity(const std::vector<float>& a,
                                                const std::vector<float>& b) {
    if (a.size() != b.size() || a.empty()) return 0.0;

    double dot = 0.0, normA = 0.0, normB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * b[i];
        normA += static_cast<double>(a[i]) * a[i];
        normB += static_cast<double>(b[i]) * b[i];
    }

    if (normA == 0.0 || normB == 0.0) return 0.0;
    return dot / (std::sqrt(normA) * std::sqrt(normB));
}

void SqliteRetrievalEngine::minMaxNormalize(std::vector<double>& scores) {
    if (scores.empty()) return;

    double minVal = scores[0];
    double maxVal = scores[0];
    for (double s : scores) {
        minVal = std::min(minVal, s);
        maxVal = std::max(maxVal, s);
    }

    double range = maxVal - minVal;
    if (range == 0.0) {
        // All scores are the same — set to 1.0 if all equal, else 0.0
        for (double& s : scores) {
            s = (maxVal > 0.0) ? 1.0 : 0.0;
        }
    } else {
        for (double& s : scores) {
            s = (s - minVal) / range;
        }
    }
}

MemoryResult<RetrievalResult> SqliteRetrievalEngine::retrieve(
    const std::string& rawQuery,
    const EntityId& user_id) {

    // Step 1: Check for empty query.
    std::string trimmed = rawQuery;
    auto begin = trimmed.begin();
    while (begin != trimmed.end() && std::isspace(static_cast<unsigned char>(*begin))) {
        ++begin;
    }
    auto end = trimmed.end();
    while (end != begin && std::isspace(static_cast<unsigned char>(*(end - 1)))) {
        --end;
    }
    if (begin == end) {
        RetrievalResult result;
        result.mode = RetrievalMode::EmptyQuery;
        result.debug_info.channel_status = "fts5";
        return result;
    }

    // Step 2: Normalise query.
    std::string ftsQuery = normaliseQuery(rawQuery);
    if (ftsQuery.empty()) {
        RetrievalResult result;
        result.mode = RetrievalMode::EmptyQuery;
        result.debug_info.channel_status = "fts5";
        return result;
    }

    // Step 3: Initialize result.
    RetrievalResult result;
    result.mode = RetrievalMode::LexicalOnly;
    result.debug_info.channel_status = "fts5";
    result.debug_info.lexical_candidates = 0;
    result.debug_info.semantic_candidates = 0;

    // Step 4: Lexical search (FTS5) with access control.
    const char* lexicalSql =
        "SELECT r.id, r.kind, r.text, r.created_at, r.observed_at, "
        "       r.importance, r.confidence, r.visibility, r.owner_id, "
        "       f.rank "
        "FROM memory_records_fts f "
        "JOIN memory_records r ON r.rowid = f.rowid "
        "WHERE memory_records_fts MATCH ? "
        "  AND r.status = 'Active' "
        "  AND ("
        "    (r.visibility = 'OwnerOnly' AND r.owner_id = ?) "
        "    OR (r.visibility = 'SharedKnowledge')"
        ") "
        "ORDER BY f.rank "
        "LIMIT ?;";

    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db_.raw(), lexicalSql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        // FTS unavailable — degrade gracefully.
        result.mode = RetrievalMode::Unavailable;
        result.debug_info.channel_status = "fts5_error";
        return result;
    }
    Statement stmt(raw);

    // Bind parameters: ftsQuery, user_id, limit.
    sqlite3_bind_text(stmt.raw(), 1, ftsQuery.c_str(),
                      static_cast<int>(ftsQuery.size()), SQLITE_TRANSIENT);
    bindText(stmt.raw(), 2, user_id.value());
    sqlite3_bind_int(stmt.raw(), 3, TOP_LEXICAL_CANDIDATES);

    // Collect lexical candidates.
    std::vector<RetrievalCandidate> lexicalCandidates;
    std::vector<RetrievalCandidate*> lexicalPtrs;
    
    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            // Partial failure — return what we have so far.
            result.debug_info.channel_status = "fts5_partial";
            break;
        }

        double rank = sqlite3_column_double(stmt.raw(), 9);
        // FTS5 rank is negative; lexical_score = -rank (higher is better).
        double lexicalScore = -rank;

        auto candidate = parseCandidate(stmt.raw(), lexicalScore);

        // Defensive: reject empty text.
        if (candidate.text.empty()) {
            continue;
        }
        if (std::all_of(candidate.text.begin(), candidate.text.end(),
                        [](unsigned char c) { return std::isspace(c); })) {
            continue;
        }

        // Reserve upfront to prevent reallocation which would invalidate
        // pointers stored in lexicalPtrs (used later in merge/normalize steps).
        lexicalCandidates.reserve(lexicalCandidates.size() + 1);
        lexicalCandidates.push_back(std::move(candidate));
        lexicalPtrs.push_back(&lexicalCandidates.back());
        result.debug_info.lexical_candidates++;
    }

    // -----------------------------------------------------------------------
    // Step 5: Semantic search (if embedding service is available).
    // -----------------------------------------------------------------------
    std::vector<RetrievalCandidate> semanticCandidates;
    std::vector<RetrievalCandidate*> semanticPtrs;

    // scoredCandidates must outlive the if-block for merge logic.
    struct CandidateWithScore {
        RetrievalCandidate candidate;
        double similarity;
    };
    std::vector<CandidateWithScore> scoredCandidates;

    if (embeddingService_) {
        // Generate embedding for the query.
        auto embedRes = embeddingService_->generateEmbedding(rawQuery);
        if (embedRes.ok()) {
            const auto& queryEmbedding = embedRes.value();

            // Load all active memory records with embeddings.
            const char* semanticSql =
                "SELECT r.id, r.kind, r.text, r.created_at, r.observed_at, "
                "       r.importance, r.confidence, r.visibility, r.owner_id, "
                "       e.embedding "
                "FROM memory_embeddings e "
                "JOIN memory_records r ON r.id = e.memory_id "
                "WHERE ("
                "  (r.visibility = 'OwnerOnly' AND r.owner_id = ?) "
                "  OR (r.visibility = 'SharedKnowledge')"
                ") "
                "AND r.status = 'Active';";

            sqlite3_stmt* semStmtRaw = nullptr;
            rc = sqlite3_prepare_v2(db_.raw(), semanticSql, -1, &semStmtRaw, nullptr);
            if (rc == SQLITE_OK) {
                Statement semStmt(semStmtRaw);
                bindText(semStmt.raw(), 1, user_id.value());

                // Collect all embeddings and compute similarities.
                int semCount = 0;
                while (true) {
                    rc = sqlite3_step(semStmt.raw());
                    if (rc == SQLITE_DONE) break;
                    if (rc != SQLITE_ROW) break;
                    semCount++;

                    auto candidate = parseCandidate(semStmt.raw(), 0.0);
                    
                    // Skip invalid/empty candidates
                    if (candidate.text.empty()) {
                        continue;
                    }

                    auto embeddingOpt = columnBlobVector(semStmt.raw(), 9);
                    if (!embeddingOpt.has_value()) {
                        continue;
                    }

                    double sim = cosineSimilarity(queryEmbedding, *embeddingOpt);
                    if (sim > 0.0) { // Only keep positive similarities
                        scoredCandidates.push_back({std::move(candidate), sim});
                    }
                }

                // Sort by similarity descending and take top K.
                std::sort(scoredCandidates.begin(), scoredCandidates.end(),
                    [](const CandidateWithScore& a, const CandidateWithScore& b) {
                        return a.similarity > b.similarity;
                    });

                size_t takeCount = std::min(scoredCandidates.size(),
                                            static_cast<size_t>(topKVector_));

                // Reserve memory to prevent reallocation which would invalidate
                // pointers stored in semanticPtrs (used later in merge step).
                semanticCandidates.reserve(takeCount);
                for (size_t i = 0; i < takeCount; ++i) {
                    semanticCandidates.push_back(std::move(scoredCandidates[i].candidate));
                    semanticPtrs.push_back(&semanticCandidates.back());
                    result.debug_info.semantic_candidates++;
                }
            }
        }
        // If embedding generation fails, we simply skip semantic search
        // and fall back to lexical-only mode.
    }

    // -----------------------------------------------------------------------
    // Step 6: Merge candidates from both channels.
    // -----------------------------------------------------------------------
    if (!lexicalCandidates.empty() || !semanticCandidates.empty()) {
        // Determine mode.
        if (!lexicalCandidates.empty() && !semanticCandidates.empty()) {
            result.mode = RetrievalMode::Hybrid;
        } else if (!semanticCandidates.empty()) {
            result.mode = RetrievalMode::SemanticOnly;
        } else {
            result.mode = RetrievalMode::LexicalOnly;
        }

        // Normalize lexical scores.
        std::vector<double> lexScores;
        for (auto* c : lexicalPtrs) {
            lexScores.push_back(*c->lexical_score);
        }
        minMaxNormalize(lexScores);
        for (size_t i = 0; i < lexicalPtrs.size(); ++i) {
            *lexicalPtrs[i]->lexical_score = lexScores[i];
        }

        // Normalize semantic scores and merge.
        // Build a map of (memory_id -> similarity) from scoredCandidates
        // BEFORE moving candidates, so we have the correct raw values.
        std::unordered_map<std::string, double> semRawMap;
        for (const auto& sc : scoredCandidates) {
            semRawMap[sc.candidate.id.value()] = sc.similarity;
        }

        // Collect raw similarities for normalization.
        std::vector<double> semRawScores;
        semRawScores.reserve(semRawMap.size());
        for (const auto& sc : scoredCandidates) {
            semRawScores.push_back(sc.similarity);
        }
        minMaxNormalize(semRawScores);

        // Rebuild normalized score map with same ordering.
        std::unordered_map<std::string, double> semNormMap;
        for (size_t i = 0; i < scoredCandidates.size() && i < semRawScores.size(); ++i) {
            semNormMap[scoredCandidates[i].candidate.id.value()] = semRawScores[i];
        }

        // Create a set of all memory IDs from lexical candidates.
        std::unordered_set<std::string> lexicalIds;
        for (auto* c : lexicalPtrs) {
            lexicalIds.insert(c->id.value());
        }

        // Add semantic-only candidates and update hybrid candidates.
        for (auto* c : semanticPtrs) {
            auto it = semNormMap.find(c->id.value());
            double semNorm = (it != semNormMap.end()) ? it->second : 0.0;

            if (lexicalIds.find(c->id.value()) == lexicalIds.end()) {
                // Semantic-only: add a copy to lexicalCandidates.
                lexicalCandidates.push_back(*c);
                lexicalCandidates.back().lexical_score = semNorm;
                lexicalCandidates.back().semantic_score = semNorm;
            } else {
                // Hybrid candidate: combine lexical and semantic scores.
                auto& lexScore = *c->lexical_score;
                double hybridScore = alpha_ * lexScore + (1.0 - alpha_) * semNorm;
                c->lexical_score = hybridScore;
                c->semantic_score = semNorm;
            }
        }

        // Copy all candidates to result.
        result.candidates = std::move(lexicalCandidates);

        // Limit merged candidates.
        while (static_cast<int>(result.candidates.size()) > MAX_MERGED_CANDIDATES) {
            result.candidates.pop_back();
        }

        // Sort by score descending.
        std::sort(result.candidates.begin(), result.candidates.end(),
            [](const RetrievalCandidate& a, const RetrievalCandidate& b) {
                double scoreA = a.lexical_score.value_or(0.0);
                double scoreB = b.lexical_score.value_or(0.0);
                return scoreA > scoreB;
            });
    } else {
        result.mode = RetrievalMode::LexicalOnly;
    }

    result.debug_info.total_merged = static_cast<int>(result.candidates.size());

    return result;
}

} // namespace memory::sqlite
