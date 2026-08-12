#include "core/memory/RAG/MemoryLinks.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <gtest/gtest.h>

namespace mem = memory;

// ===========================================================================
// MemoryLink::create — success
// ===========================================================================

TEST(MemoryLinkCreate, ValidLinkSucceeds) {
    auto res = mem::MemoryLink::create(
        mem::MemoryId{"from-1"}, mem::MemoryId{"to-1"},
        mem::MemoryLinkType::Supports);
    ASSERT_TRUE(res.ok());
    auto& link = res.value();
    EXPECT_EQ(link.from().value(), "from-1");
    EXPECT_EQ(link.to().value(), "to-1");
    EXPECT_EQ(link.type(), mem::MemoryLinkType::Supports);
}

TEST(MemoryLinkCreate, AllLinkTypes) {
    mem::MemoryId from{"from-1"};
    mem::MemoryId to{"to-2"};
    for (auto type : {mem::MemoryLinkType::BasedOn, mem::MemoryLinkType::Supports,
                      mem::MemoryLinkType::Contradicts, mem::MemoryLinkType::Supersedes,
                      mem::MemoryLinkType::Summarizes, mem::MemoryLinkType::RelatedTo}) {
        auto res = mem::MemoryLink::create(from, to, type);
        ASSERT_TRUE(res.ok()) << "type=" << static_cast<int>(type);
        EXPECT_EQ(res.value().type(), type);
    }
}

TEST(MemoryLinkCreate, DifferentIdsAllowed) {
    // Any pair of different IDs should work.
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 5; ++j) {
            if (i == j) continue;
            auto res = mem::MemoryLink::create(
                mem::MemoryId{"from-" + std::to_string(i)},
                mem::MemoryId{"to-" + std::to_string(j)},
                mem::MemoryLinkType::BasedOn);
            ASSERT_TRUE(res.ok()) << "i=" << i << " j=" << j;
        }
    }
}

// ===========================================================================
// MemoryLink::create — self-link rejection
// ===========================================================================

TEST(MemoryLinkCreate, SelfLinkRejected) {
    mem::MemoryId id{"same-id"};
    auto res = mem::MemoryLink::create(id, id, mem::MemoryLinkType::BasedOn);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
    EXPECT_NE(res.error().message.find("self-link"), std::string::npos);
}

TEST(MemoryLinkCreate, SelfLinkRejected_AllTypes) {
    mem::MemoryId id{"same"};
    for (auto type : {mem::MemoryLinkType::BasedOn, mem::MemoryLinkType::Supports,
                      mem::MemoryLinkType::Contradicts, mem::MemoryLinkType::Supersedes,
                      mem::MemoryLinkType::Summarizes, mem::MemoryLinkType::RelatedTo}) {
        auto res = mem::MemoryLink::create(id, id, type);
        ASSERT_FALSE(res.ok());
        EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);
    }
}

// ===========================================================================
// MemoryLink — accessors
// ===========================================================================

TEST(MemoryLinkAccessors, AllFieldsAccessible) {
    auto res = mem::MemoryLink::create(
        mem::MemoryId{"f"}, mem::MemoryId{"t"},
        mem::MemoryLinkType::Contradicts);
    ASSERT_TRUE(res.ok());
    auto& link = res.value();
    EXPECT_EQ(link.from().value(), "f");
    EXPECT_EQ(link.to().value(), "t");
    EXPECT_EQ(link.type(), mem::MemoryLinkType::Contradicts);
}

// ===========================================================================
// MemoryEntityLink — basic structure
// ===========================================================================

TEST(MemoryEntityLink, StructureValid) {
    mem::MemoryEntityLink link{
        mem::MemoryId{"mem-1"}, mem::EntityId{"ent-1"},
        mem::EntityRole::Subject};
    EXPECT_EQ(link.memoryId.value(), "mem-1");
    EXPECT_EQ(link.entityId.value(), "ent-1");
    EXPECT_EQ(link.role, mem::EntityRole::Subject);
}

TEST(MemoryEntityLink, AllRoles) {
    for (auto role : {mem::EntityRole::Subject, mem::EntityRole::Object,
                      mem::EntityRole::Participant, mem::EntityRole::Location,
                      mem::EntityRole::Related}) {
        mem::MemoryEntityLink link{
            mem::MemoryId{"m"}, mem::EntityId{"e"}, role};
        EXPECT_EQ(link.role, role);
    }
}
