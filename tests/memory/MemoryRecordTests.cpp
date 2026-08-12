#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <gtest/gtest.h>

#include <chrono>

namespace mem = memory;

// ===========================================================================
// Helpers
// ===========================================================================

static auto makeTimestamp() {
    return std::chrono::system_clock::now();
}

static auto makeEarlier() {
    return makeTimestamp() - std::chrono::hours(1);
}

static auto makeLater() {
    return makeTimestamp() + std::chrono::hours(1);
}

static std::string makeId(const std::string& v) { return v; }
static std::string makeOwner(const std::string& v) { return v; }

// ===========================================================================
// MemoryRecord::create — success cases
// ===========================================================================

TEST(MemoryRecordCreate, ValidRecordSucceeds) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "Hello world", 0.8f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    EXPECT_EQ(r.id().value(), "r1");
    EXPECT_EQ(r.kind(), mem::MemoryKind::Fact);
    EXPECT_EQ(r.origin(), mem::MemoryOrigin::UserStatement);
    EXPECT_EQ(r.text(), "Hello world");
    EXPECT_FLOAT_EQ(r.confidence(), 0.8f);
    EXPECT_FLOAT_EQ(r.importance(), 0.5f);
    EXPECT_EQ(r.sensitivity(), mem::Sensitivity::Ordinary);
    EXPECT_EQ(r.visibility(), mem::Visibility::OwnerOnly);
    EXPECT_EQ(r.owner_id().value(), "u1");
    EXPECT_EQ(r.status(), mem::MemoryStatus::Active);
    EXPECT_EQ(r.schemaVersion(), 1u);
}

TEST(MemoryRecordCreate, TemporalScopeIsPreserved) {
    auto now = makeTimestamp();
    auto earlier = now - std::chrono::hours(24);
    mem::TemporalScope ts;
    ts.start = earlier;
    ts.end = now;
    ts.precision = mem::TimePrecision::Day;

    auto res = mem::MemoryRecord::create(
        makeId("r-ts"), mem::MemoryKind::Event, mem::MemoryOrigin::DirectObservation,
        "Event text", 0.9f, 0.7f, mem::Sensitivity::Personal,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, ts, R"({"key":"value","num":42})", 2);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    ASSERT_TRUE(r.temporalScope().has_value());
    EXPECT_TRUE(r.temporalScope()->start.has_value());
    EXPECT_TRUE(r.temporalScope()->end.has_value());
    EXPECT_EQ(r.temporalScope()->precision, mem::TimePrecision::Day);
    EXPECT_EQ(r.attributesJson(), R"({"key":"value","num":42})");
}

TEST(MemoryRecordCreate, TextIsTrimmed) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r-trim"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "  spaced text  ", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    EXPECT_EQ(res.value().text(), "spaced text");
}

TEST(MemoryRecordCreate, AllMemoryKindsRoundTrip) {
    auto now = makeTimestamp();
    for (auto kind : {mem::MemoryKind::Fact, mem::MemoryKind::Event,
                      mem::MemoryKind::Preference, mem::MemoryKind::Relationship,
                      mem::MemoryKind::Experience, mem::MemoryKind::Summary,
                      mem::MemoryKind::Hypothesis, mem::MemoryKind::Decision}) {
        auto res = mem::MemoryRecord::create(
            makeId("r-k"), kind, mem::MemoryOrigin::UserStatement,
            "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
            mem::Visibility::OwnerOnly, makeOwner("u1"),
            now, now, now, std::nullopt, "{}", 1);
        ASSERT_TRUE(res.ok()) << "kind=" << static_cast<int>(kind);
        EXPECT_EQ(res.value().kind(), kind);
    }
}

TEST(MemoryRecordCreate, AllOriginsRoundTrip) {
    auto now = makeTimestamp();
    for (auto origin : {mem::MemoryOrigin::UserStatement,
                        mem::MemoryOrigin::DirectObservation,
                        mem::MemoryOrigin::ModelInference,
                        mem::MemoryOrigin::Imported,
                        mem::MemoryOrigin::SystemGenerated}) {
        auto res = mem::MemoryRecord::create(
            makeId("r-o"), mem::MemoryKind::Fact, origin,
            "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
            mem::Visibility::OwnerOnly, makeOwner("u1"),
            now, now, now, std::nullopt, "{}", 1);
        ASSERT_TRUE(res.ok());
        EXPECT_EQ(res.value().origin(), origin);
    }
}

TEST(MemoryRecordCreate, AllSensitivitiesRoundTrip) {
    auto now = makeTimestamp();
    for (auto sens : {mem::Sensitivity::Ordinary, mem::Sensitivity::Personal,
                      mem::Sensitivity::Confidential}) {
        auto res = mem::MemoryRecord::create(
            makeId("r-s"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
            "text", 0.5f, 0.5f, sens,
            mem::Visibility::OwnerOnly, makeOwner("u1"),
            now, now, now, std::nullopt, "{}", 1);
        ASSERT_TRUE(res.ok());
        EXPECT_EQ(res.value().sensitivity(), sens);
    }
}

TEST(MemoryRecordCreate, AllVisibilitiesRoundTrip) {
    auto now = makeTimestamp();
    for (auto vis : {mem::Visibility::OwnerOnly, mem::Visibility::SharedKnowledge,
                      mem::Visibility::RayaOnly}) {
        auto res = mem::MemoryRecord::create(
            makeId("r-v"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
            "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
            vis, makeOwner("u1"),
            now, now, now, std::nullopt, "{}", 1);
        ASSERT_TRUE(res.ok());
        EXPECT_EQ(res.value().visibility(), vis);
    }
}

// ===========================================================================
// MemoryRecord::create — validation failures
// ===========================================================================

TEST(MemoryRecordCreate, EmptyIdRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        "", mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, EmptyOwnerIdRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, "",
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, EmptyTextRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, WhitespaceTextRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "   \t\n  ", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ConfidenceOutOfRangeLow) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", -0.1f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ConfidenceOutOfRangeHigh) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 1.1f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ImportanceOutOfRangeLow) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, -0.1f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ImportanceOutOfRangeHigh) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 1.1f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ZeroSchemaVersionRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 0);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, CreatedAfterUpdatedRejected) {
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        later, now, now, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, ObservedAfterUpdatedRejected) {
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, later, std::nullopt, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, TemporalEndBeforeStartRejected) {
    auto now = makeTimestamp();
    auto earlier = now - std::chrono::hours(24);
    mem::TemporalScope ts;
    ts.start = now;
    ts.end = earlier;
    ts.precision = mem::TimePrecision::Day;

    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Event, mem::MemoryOrigin::DirectObservation,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, ts, "{}", 1);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
}

TEST(MemoryRecordCreate, BoundaryValuesAllowed) {
    auto now = makeTimestamp();
    // confidence=0, importance=0
    auto res1 = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.0f, 0.0f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res1.ok());
    // confidence=1, importance=1
    auto res2 = mem::MemoryRecord::create(
        makeId("r2"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 1.0f, 1.0f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res2.ok());
}

// ===========================================================================
// MemoryRecord::reconstitute
// ===========================================================================

TEST(MemoryRecordReconstitute, AllFieldsRestored) {
    auto now = makeTimestamp();
    auto earlier = now - std::chrono::hours(24);
    auto r = mem::MemoryRecord::reconstitute(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        mem::MemoryStatus::Retracted, "recovered text", 0.8f, 0.5f,
        mem::Sensitivity::Ordinary, mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    EXPECT_EQ(r.id().value(), "r1");
    EXPECT_EQ(r.text(), "recovered text");
    EXPECT_EQ(r.status(), mem::MemoryStatus::Retracted);
}

// ===========================================================================
// MemoryRecord::transitionTo — valid transitions
// ===========================================================================

TEST(MemoryRecordTransition, ActiveToSuperseded) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto later = now + std::chrono::hours(1);
    EXPECT_TRUE(r.markSuperseded(later).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Superseded);
}

TEST(MemoryRecordTransition, ActiveToRetracted) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto later = now + std::chrono::hours(1);
    EXPECT_TRUE(r.retract(later).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Retracted);
}

TEST(MemoryRecordTransition, ActiveToArchived) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto later = now + std::chrono::hours(1);
    EXPECT_TRUE(r.archive(later).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Archived);
}

TEST(MemoryRecordTransition, SupersededToArchived) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);
    EXPECT_TRUE(r.markSuperseded(t1).ok());
    EXPECT_TRUE(r.archive(t2).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Archived);
}

TEST(MemoryRecordTransition, RetractedToArchived) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);
    EXPECT_TRUE(r.retract(t1).ok());
    EXPECT_TRUE(r.archive(t2).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Archived);
}

TEST(MemoryRecordTransition, IdempotentSameStatus) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto later = now + std::chrono::hours(1);
    EXPECT_TRUE(r.markSuperseded(later).ok());
    // Repeated call with same status should succeed (idempotent).
    EXPECT_TRUE(r.markSuperseded(later).ok());
}

// ===========================================================================
// MemoryRecord::transitionTo — invalid transitions
// ===========================================================================

TEST(MemoryRecordTransition, ArchivedToAnyRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);
    EXPECT_TRUE(r.archive(t1).ok());
    EXPECT_FALSE(r.markSuperseded(t2).ok());
    EXPECT_FALSE(r.retract(t2).ok());
    EXPECT_FALSE(r.archive(t2).ok());
}

TEST(MemoryRecordTransition, SupersededToActiveRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);
    EXPECT_TRUE(r.markSuperseded(t1).ok());
    // Can't go back to Active via retract or archive.
    EXPECT_FALSE(r.retract(t2).ok());
}

TEST(MemoryRecordTransition, RetractedToActiveRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);
    EXPECT_TRUE(r.retract(t1).ok());
    EXPECT_FALSE(r.markSuperseded(t2).ok());
}

// ===========================================================================
// MemoryRecord::transitionTo — updatedAt constraint
// ===========================================================================

TEST(MemoryRecordTransition, UpdatedAtBeforeCurrentRejected) {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        makeId("r1"), mem::MemoryKind::Fact, mem::MemoryOrigin::UserStatement,
        "text", 0.5f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, makeOwner("u1"),
        now, now, now, std::nullopt, "{}", 1);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    auto earlier = now - std::chrono::hours(1);
    EXPECT_FALSE(r.markSuperseded(earlier).ok());
    EXPECT_EQ(r.status(), mem::MemoryStatus::Active);
}

// ===========================================================================
// MemoryRecord — accessor tests
// ===========================================================================

TEST(MemoryRecordAccessors, AllFieldsAccessible) {
    auto now = makeTimestamp();
    mem::TemporalScope ts;
    ts.start = now;
    ts.precision = mem::TimePrecision::Exact;
    auto res = mem::MemoryRecord::create(
        makeId("r-acc"), mem::MemoryKind::Event, mem::MemoryOrigin::DirectObservation,
        "accessible", 0.9f, 0.7f, mem::Sensitivity::Confidential,
        mem::Visibility::SharedKnowledge, makeOwner("u-acc"),
        now, now, now, ts, R"({"a":1})", 3);
    ASSERT_TRUE(res.ok());
    auto& r = res.value();
    EXPECT_EQ(r.id().value(), "r-acc");
    EXPECT_EQ(r.kind(), mem::MemoryKind::Event);
    EXPECT_EQ(r.origin(), mem::MemoryOrigin::DirectObservation);
    EXPECT_EQ(r.status(), mem::MemoryStatus::Active);
    EXPECT_EQ(r.text(), "accessible");
    EXPECT_FLOAT_EQ(r.confidence(), 0.9f);
    EXPECT_FLOAT_EQ(r.importance(), 0.7f);
    EXPECT_EQ(r.sensitivity(), mem::Sensitivity::Confidential);
    EXPECT_EQ(r.visibility(), mem::Visibility::SharedKnowledge);
    EXPECT_EQ(r.owner_id().value(), "u-acc");
    EXPECT_EQ(r.attributesJson(), R"({"a":1})");
    EXPECT_EQ(r.schemaVersion(), 3u);
    EXPECT_TRUE(r.temporalScope().has_value());
    EXPECT_EQ(r.temporalScope()->precision, mem::TimePrecision::Exact);
}
