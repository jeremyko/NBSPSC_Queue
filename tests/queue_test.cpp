#include "NBSPSC_Queue.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

int CapacityFromAnotherTranslationUnit(); // include_twice.cpp

namespace {

template <typename Queue, typename T>
void ExpectPop(Queue& queue, const T& expected) {
    T* data = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.Pop(&data));
    EXPECT_EQ(expected, *data);
    queue.CommitPop();
}

// Counts how the payload travels through the queue.
struct Tracked {
    static int copies;
    static int moves;
    static void Reset() { copies = moves = 0; }

    int value;

    Tracked() : value(0) {}
    explicit Tracked(int v) : value(v) {}
    Tracked(const Tracked& o) : value(o.value) { ++copies; }
    Tracked(Tracked&& o) : value(o.value) { o.value = -1; ++moves; }
    Tracked& operator=(const Tracked& o) {
        value = o.value; ++copies; return *this;
    }
    Tracked& operator=(Tracked&& o) {
        value = o.value; o.value = -1; ++moves; return *this;
    }
};
int Tracked::copies = 0;
int Tracked::moves = 0;

struct ThrowOnCopy {
    int value;
    bool should_throw;
    ThrowOnCopy() : value(0), should_throw(false) {}
    ThrowOnCopy(const ThrowOnCopy&) = default;
    ThrowOnCopy& operator=(const ThrowOnCopy& o) {
        if (o.should_throw) { throw std::runtime_error("copy"); }
        value = o.value;
        should_throw = false;
        return *this;
    }
};

///////////////////////////////////////////////////////////////////////////////
// Basic behaviour
TEST(QueueTest, NewQueueIsEmpty) {
    NBSPSC_Queue<int, 4> queue;
    int* data = nullptr;
    EXPECT_EQ(QUEUE_EMPTY, queue.Pop(&data));
    EXPECT_EQ(nullptr, data);
}

TEST(QueueTest, ReportsCapacity) {
    const NBSPSC_Queue<int, 7> queue;
    EXPECT_EQ(7, queue.GetQueueTotalCapacity());
    EXPECT_EQ(3, CapacityFromAnotherTranslationUnit());
}

TEST(QueueTest, PopsInFifoOrder) {
    NBSPSC_Queue<int, 4> queue;
    for (int i = 0; i < 4; ++i) { ASSERT_EQ(QUEUE_OK, queue.Push(i)); }
    for (int i = 0; i < 4; ++i) { ExpectPop(queue, i); }
    int* data = nullptr;
    EXPECT_EQ(QUEUE_EMPTY, queue.Pop(&data));
}

TEST(QueueTest, PopWithoutCommitReturnsSameElement) {
    NBSPSC_Queue<int, 4> queue;
    queue.Push(1);
    queue.Push(2);
    int* first = nullptr;
    int* again = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.Pop(&first));
    ASSERT_EQ(QUEUE_OK, queue.Pop(&again));
    EXPECT_EQ(first, again);
    queue.CommitPop();
    ExpectPop(queue, 2);
}

TEST(QueueTest, SlotIsNotReusedBeforeCommitPop) {
    NBSPSC_Queue<int, 1> queue;
    queue.Push(1);
    int* data = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.Pop(&data));
    EXPECT_EQ(QUEUE_FULL, queue.Push(2));
    EXPECT_EQ(1, *data);
    queue.CommitPop();
    EXPECT_EQ(QUEUE_OK, queue.Push(2));
}

///////////////////////////////////////////////////////////////////////////////
// Capacity : must be exactly N wherever the indexes are in the ring. The
// original queue held N-1 elements after a wrap, and N=1 got stuck forever.
template <typename N>
class QueueCapacityTest : public ::testing::Test {};

typedef ::testing::Types<std::integral_constant<int, 1>,
                         std::integral_constant<int, 2>,
                         std::integral_constant<int, 3>,
                         std::integral_constant<int, 8>,
                         std::integral_constant<int, 10> > Capacities;
TYPED_TEST_SUITE(QueueCapacityTest, Capacities, );

TYPED_TEST(QueueCapacityTest, HoldsExactlyNAtEveryOffset) {
    const int N = TypeParam::value;
    NBSPSC_Queue<int, TypeParam::value> queue;
    int next = 0;
    for (int offset = 0; offset < 3 * (N + 1); ++offset) {
        const int first = next;
        for (int i = 0; i < N; ++i) {
            ASSERT_EQ(QUEUE_OK, queue.Push(next)) << "offset " << offset;
            ++next;
        }
        ASSERT_EQ(QUEUE_FULL, queue.Push(-1)) << "offset " << offset;
        for (int i = 0; i < N; ++i) { ExpectPop(queue, first + i); }
        int* data = nullptr;
        ASSERT_EQ(QUEUE_EMPTY, queue.Pop(&data)) << "offset " << offset;
        // shift the starting position by one
        ASSERT_EQ(QUEUE_OK, queue.Push(next));
        ExpectPop(queue, next);
        ++next;
    }
}

///////////////////////////////////////////////////////////////////////////////
// Copies
TEST(QueueCopyTest, PushLvalueCopiesOnce) {
    NBSPSC_Queue<Tracked, 4> queue;
    const Tracked item(5);
    Tracked::Reset();
    ASSERT_EQ(QUEUE_OK, queue.Push(item));
    EXPECT_EQ(1, Tracked::copies);
    EXPECT_EQ(0, Tracked::moves);
}

TEST(QueueCopyTest, PushRvalueNeverCopies) {
    NBSPSC_Queue<Tracked, 4> queue;
    Tracked::Reset();
    ASSERT_EQ(QUEUE_OK, queue.Push(Tracked(5)));
    EXPECT_EQ(0, Tracked::copies);
    EXPECT_EQ(1, Tracked::moves);
}

TEST(QueueCopyTest, InPlacePushAndPopNeitherCopyNorMove) {
    Tracked::Reset();
    NBSPSC_Queue<Tracked, 4> queue;
    for (int i = 0; i < 20; ++i) {
        Tracked* slot = nullptr;
        ASSERT_EQ(QUEUE_OK, queue.PreparePush(&slot));
        slot->value = i;
        queue.CommitPush();
        Tracked* data = nullptr;
        ASSERT_EQ(QUEUE_OK, queue.Pop(&data));
        EXPECT_EQ(slot, data);
        EXPECT_EQ(i, data->value);
        queue.CommitPop();
    }
    EXPECT_EQ(0, Tracked::copies);
    EXPECT_EQ(0, Tracked::moves);
}

TEST(QueueCopyTest, FailedPushLeavesArgumentUntouched) {
    NBSPSC_Queue<std::unique_ptr<int>, 1> queue;
    ASSERT_EQ(QUEUE_OK, queue.Push(std::unique_ptr<int>(new int(1))));
    std::unique_ptr<int> item(new int(2));
    ASSERT_EQ(QUEUE_FULL, queue.Push(std::move(item)));
    ASSERT_NE(nullptr, item);
    EXPECT_EQ(2, *item);
}

///////////////////////////////////////////////////////////////////////////////
// PreparePush / CommitPush
TEST(QueueInPlaceTest, SlotIsInvisibleUntilCommit) {
    NBSPSC_Queue<int, 4> queue;
    int* slot = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.PreparePush(&slot));
    *slot = 42;
    int* data = nullptr;
    EXPECT_EQ(QUEUE_EMPTY, queue.Pop(&data));
    queue.CommitPush();
    ExpectPop(queue, 42);
}

TEST(QueueInPlaceTest, PrepareWithoutCommitReturnsSameSlot) {
    NBSPSC_Queue<int, 4> queue;
    int* first = nullptr;
    int* again = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.PreparePush(&first));
    ASSERT_EQ(QUEUE_OK, queue.PreparePush(&again));
    EXPECT_EQ(first, again);
}

TEST(QueueInPlaceTest, FailsWhenFull) {
    NBSPSC_Queue<int, 2> queue;
    queue.Push(1);
    queue.Push(2);
    int* slot = nullptr;
    EXPECT_EQ(QUEUE_FULL, queue.PreparePush(&slot));
    EXPECT_EQ(nullptr, slot);
}

///////////////////////////////////////////////////////////////////////////////
// Element types
TEST(QueueTypeTest, NonTrivialType) {
    NBSPSC_Queue<std::string, 2> queue;
    for (int i = 0; i < 10; ++i) {
        const std::string text(100 + i, 'x');
        ASSERT_EQ(QUEUE_OK, queue.Push(text));
        ExpectPop(queue, text);
    }
}

TEST(QueueTypeTest, MoveOnlyType) {
    NBSPSC_Queue<std::unique_ptr<int>, 2> queue;
    ASSERT_EQ(QUEUE_OK, queue.Push(std::unique_ptr<int>(new int(7))));
    std::unique_ptr<int>* data = nullptr;
    ASSERT_EQ(QUEUE_OK, queue.Pop(&data));
    const std::unique_ptr<int> taken = std::move(*data);
    queue.CommitPop();
    EXPECT_EQ(7, *taken);
}

TEST(QueueTypeTest, Bool) { // std::vector<bool> storage could not support this
    NBSPSC_Queue<bool, 2> queue;
    ASSERT_EQ(QUEUE_OK, queue.Push(true));
    ASSERT_EQ(QUEUE_OK, queue.Push(false));
    ExpectPop(queue, true);
    ExpectPop(queue, false);
}

TEST(QueueTypeTest, ThrowingCopyDoesNotPublish) {
    NBSPSC_Queue<ThrowOnCopy, 2> queue;
    ThrowOnCopy bad;
    bad.should_throw = true;
    EXPECT_THROW(queue.Push(bad), std::runtime_error);
    ThrowOnCopy* data = nullptr;
    EXPECT_EQ(QUEUE_EMPTY, queue.Pop(&data));
    ThrowOnCopy good;
    good.value = 3;
    ASSERT_EQ(QUEUE_OK, queue.Push(good));
    ASSERT_EQ(QUEUE_OK, queue.Pop(&data));
    EXPECT_EQ(3, data->value);
}

TEST(QueueTypeTest, DestroysElements) {
    const std::shared_ptr<int> item = std::make_shared<int>(1);
    {
        NBSPSC_Queue<std::shared_ptr<int>, 3> queue;
        queue.Push(item);
        queue.Push(item);
        EXPECT_EQ(3, item.use_count());
    }
    EXPECT_EQ(1, item.use_count());
}

///////////////////////////////////////////////////////////////////////////////
// Two threads. Also meant to be run under ThreadSanitizer.
struct Message {
    std::uint64_t sequence;
    std::uint64_t body[7];
    std::string text;
    Message() : sequence(0), body() {}
};

void Fill(Message& message, std::uint64_t sequence) {
    message.sequence = sequence;
    for (std::uint64_t& word : message.body) { word = ~sequence; }
    message.text.assign(20 + sequence % 30, static_cast<char>('a' + sequence % 26));
}

bool IsIntact(const Message& message, std::uint64_t sequence) {
    if (message.sequence != sequence) { return false; }
    for (std::uint64_t word : message.body) {
        if (word != ~sequence) { return false; }
    }
    return message.text ==
        std::string(20 + sequence % 30, static_cast<char>('a' + sequence % 26));
}

template <int N>
void RunTwoThreads(std::uint64_t count) {
    NBSPSC_Queue<Message, N> queue;

    std::thread producer([&queue, count] {
        Message message;
        for (std::uint64_t i = 0; i < count; ++i) {
            // go through the three ways of pushing
            if (i % 3 == 0) {
                Message* slot = nullptr;
                while (queue.PreparePush(&slot) != QUEUE_OK) {
                    std::this_thread::yield();
                }
                Fill(*slot, i);
                queue.CommitPush();
            } else {
                Fill(message, i);
                while ((i % 3 == 1 ? queue.Push(message)
                                   : queue.Push(std::move(message))) != QUEUE_OK) {
                    std::this_thread::yield();
                }
            }
        }
    });

    std::uint64_t broken = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        Message* data = nullptr;
        while (queue.Pop(&data) != QUEUE_OK) { std::this_thread::yield(); }
        if (!IsIntact(*data, i)) { ++broken; }
        queue.CommitPop();
    }
    producer.join();

    EXPECT_EQ(0u, broken);
    Message* data = nullptr;
    EXPECT_EQ(QUEUE_EMPTY, queue.Pop(&data));
}

TEST(QueueThreadTest, Capacity1) { RunTwoThreads<1>(100000); }
TEST(QueueThreadTest, Capacity2) { RunTwoThreads<2>(200000); }
TEST(QueueThreadTest, Capacity10) { RunTwoThreads<10>(300000); }
TEST(QueueThreadTest, Capacity1024) { RunTwoThreads<1024>(300000); }

///////////////////////////////////////////////////////////////////////////////
#ifndef NDEBUG
TEST(QueueDeathTest, CommitWithoutElementAsserts) {
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    NBSPSC_Queue<int, 2> queue;
    EXPECT_DEATH(queue.CommitPop(), "");
    queue.Push(1);
    queue.Push(2);
    EXPECT_DEATH(queue.CommitPush(), "");
}
#endif

} // namespace
