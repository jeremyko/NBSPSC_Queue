// Single Producer Single Consumer queue using a fixed-size ring buffer.
// Non-blocking operation. Requires C++11.
//
//  - Exactly one thread may call the producer functions
//    (Push / PreparePush / CommitPush), and exactly one thread may call the
//    consumer functions (Pop / CommitPop).
//  - Every slot holds a live T for the whole lifetime of the queue. Slots are
//    reused, so buffers owned by T (std::string, std::vector...) are recycled
//    instead of being reallocated. It also means that a consumed element keeps
//    its resources until the slot is overwritten; move the value out of the
//    slot before CommitPop() if they have to be released earlier.

#ifndef NBSPSC_QUEUE_HPP
#define NBSPSC_QUEUE_HPP

#include <atomic>
#include <cassert>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

const std::size_t CACHE_LINE_SIZE = 64;

///////////////////////////////////////////////////////////////////////////////
enum OPERATION_RESULT
{
    QUEUE_OK = 0,
    QUEUE_FULL,
    QUEUE_EMPTY
};

///////////////////////////////////////////////////////////////////////////////
template <typename T, int MAX_ARRAY_CNT>
class NBSPSC_Queue
{
    static_assert(MAX_ARRAY_CNT > 0, "MAX_ARRAY_CNT must be greater than 0");
    static_assert(std::is_default_constructible<T>::value,
                  "T must be default constructible");

    public:
        //-------------------------------------------------------------------
        NBSPSC_Queue()
            : write_index_(0), cached_read_index_(0),
              read_index_(0), cached_write_index_(0),
              slots_(new T[SLOT_CNT]()) {
        }
        NBSPSC_Queue(const NBSPSC_Queue&) = delete;
        NBSPSC_Queue& operator=(const NBSPSC_Queue&) = delete;

        //-------------------------------------------------------------------
        // Producer : one copy (or one move). When QUEUE_FULL is returned,
        // the argument is left untouched, so the call can simply be retried.
        OPERATION_RESULT Push(const T& queue_data) {
            return Assign(queue_data);
        }
        OPERATION_RESULT Push(T&& queue_data) {
            return Assign(std::move(queue_data));
        }
        //-------------------------------------------------------------------
        // Producer : zero copy. Get the next free slot, fill it in place, and
        // then publish it with CommitPush(). The slot still contains whatever
        // was stored there before, so every field has to be set.
        // Calling it again without CommitPush() returns the same slot.
        OPERATION_RESULT PreparePush(T** out_slot) {
            const std::size_t write_index =
                write_index_.load(std::memory_order_relaxed);
            if (IsFull(Next(write_index))) {
                return QUEUE_FULL;
            }
            *out_slot = &slots_[write_index];
            return QUEUE_OK;
        }
        // Only valid after PreparePush() returned QUEUE_OK, once per slot.
        void CommitPush() {
            const std::size_t next_index =
                Next(write_index_.load(std::memory_order_relaxed));
            assert(next_index != cached_read_index_ &&
                   "CommitPush() without a successful PreparePush()");
            write_index_.store(next_index, std::memory_order_release);
        }
        //-------------------------------------------------------------------
        // Consumer : zero copy. The element stays valid, and owned by the
        // consumer, until CommitPop().
        // Calling it again without CommitPop() returns the same element.
        OPERATION_RESULT Pop(T** out_data) {
            const std::size_t read_index =
                read_index_.load(std::memory_order_relaxed);
            if (read_index == cached_write_index_) {
                cached_write_index_ =
                    write_index_.load(std::memory_order_acquire);
                if (read_index == cached_write_index_) {
                    return QUEUE_EMPTY;
                }
            }
            *out_data = &slots_[read_index];
            return QUEUE_OK;
        }
        // Only valid after Pop() returned QUEUE_OK, once per element.
        void CommitPop() {
            const std::size_t read_index =
                read_index_.load(std::memory_order_relaxed);
            assert(read_index != cached_write_index_ &&
                   "CommitPop() without a successful Pop()");
            read_index_.store(Next(read_index), std::memory_order_release);
        }
        //-------------------------------------------------------------------
        int GetQueueTotalCapacity() const {
            return MAX_ARRAY_CNT;
        }

    private:
        // One slot is always left unused, to tell "full" from "empty".
        static constexpr std::size_t SLOT_CNT =
            static_cast<std::size_t>(MAX_ARRAY_CNT) + 1;

        static std::size_t Next(std::size_t index) {
            return index + 1 == SLOT_CNT ? 0 : index + 1;
        }
        //-------------------------------------------------------------------
        // The other thread's index is only re-read when the cached copy says
        // there is no room. A stale copy is safe: it can only under-report
        // the free space.
        bool IsFull(std::size_t next_index) {
            if (next_index == cached_read_index_) {
                cached_read_index_ =
                    read_index_.load(std::memory_order_acquire);
            }
            return next_index == cached_read_index_;
        }
        //-------------------------------------------------------------------
        template <typename U>
        OPERATION_RESULT Assign(U&& queue_data) {
            const std::size_t write_index =
                write_index_.load(std::memory_order_relaxed);
            const std::size_t next_index = Next(write_index);
            if (IsFull(next_index)) {
                return QUEUE_FULL;
            }
            slots_[write_index] = std::forward<U>(queue_data);
            write_index_.store(next_index, std::memory_order_release);
            return QUEUE_OK;
        }

        // Written by the producer only.
        alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> write_index_;
        alignas(CACHE_LINE_SIZE) std::size_t cached_read_index_;
        // Written by the consumer only.
        alignas(CACHE_LINE_SIZE) std::atomic<std::size_t> read_index_;
        alignas(CACHE_LINE_SIZE) std::size_t cached_write_index_;
        // Read only after construction.
        alignas(CACHE_LINE_SIZE) const std::unique_ptr<T[]> slots_;
};

#endif // NBSPSC_QUEUE_HPP
