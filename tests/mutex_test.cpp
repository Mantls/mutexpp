#include "mutexp.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <latch>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace {

using namespace std::chrono_literals;

// ---- Compile-time properties --------------------------------------------

using IntMutex = mutexp::Mutex<int>;
using IntGuard = IntMutex::MutexGuard;

static_assert(std::is_same_v<decltype(std::declval<IntGuard &>().get()), int &>,
              "get() must return a reference to the guarded value");
static_assert(!std::is_copy_constructible_v<IntGuard>,
              "copying a guard would mean two owners of one lock");
static_assert(!std::is_copy_assignable_v<IntGuard>);

// ---- Single-threaded behaviour -------------------------------------------

TEST(MutexTest, GuardedValueIsValueInitialized) {
  mutexp::Mutex<int> guarded;
  EXPECT_EQ(guarded.lock().get(), 0);
}

TEST(MutexTest, ChangesPersistAcrossLocks) {
  mutexp::Mutex<std::unordered_map<std::string, int>> guarded;
  {
    auto guard = guarded.lock();
    auto &map = guard.get();
    map["a"] = 1;
    map["b"] = 2;
  }
  {
    auto guard = guarded.lock();
    const auto &map = guard.get();
    ASSERT_EQ(map.size(), 2u);
    EXPECT_EQ(map.at("a"), 1);
    EXPECT_EQ(map.at("b"), 2);
  }
}

TEST(MutexTest, GetReturnsSameObjectEachTime) {
  mutexp::Mutex<int> guarded;
  auto guard = guarded.lock();
  EXPECT_EQ(&guard.get(), &guard.get());
}

TEST(MutexTest, WorksWithMoveOnlyType) {
  mutexp::Mutex<std::unique_ptr<int>> guarded;
  guarded.lock().get() = std::make_unique<int>(42);

  auto guard = guarded.lock();
  ASSERT_NE(guard.get(), nullptr);
  EXPECT_EQ(*guard.get(), 42);
}

// If the guard did not unlock on destruction, the second lock() would
// deadlock on the same thread (and the test would hang).
TEST(MutexTest, GuardUnlocksWhenDestroyed) {
  mutexp::Mutex<int> guarded;
  {
    auto guard = guarded.lock();
  }
  {
    auto guard = guarded.lock();
  }
  SUCCEED();
}

TEST(MutexTest, GuardUnlocksWhenExceptionIsThrown) {
  mutexp::Mutex<int> guarded;
  EXPECT_THROW(
      {
        auto guard = guarded.lock();
        guard.get() = 7;
        throw std::runtime_error("boom");
      },
      std::runtime_error);

  // Would deadlock if the exception left the mutex locked.
  EXPECT_EQ(guarded.lock().get(), 7);
}

// ---- Multi-threaded behaviour --------------------------------------------

// While one thread holds the guard, another thread's lock() must wait.
TEST(MutexTest, LockBlocksWhileGuardIsHeld) {
  mutexp::Mutex<int> guarded;
  std::atomic<bool> acquired{false};
  std::latch thread_started{1};

  std::jthread other;
  {
    auto guard = guarded.lock();
    other = std::jthread([&] {
      thread_started.count_down();
      auto g = guarded.lock();
      acquired = true;
    });
    thread_started.wait();
    // Give the other thread time to reach lock(). A broken mutex would
    // let it through and set `acquired` well within this window.
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(acquired) << "lock() succeeded while the guard was held";
  }
  other.join();
  EXPECT_TRUE(acquired);
}

// Many threads incrementing a plain (non-atomic) int: only correct if every
// access is serialized. Run under the `tsan` preset to also catch races.
TEST(MutexTest, ConcurrentIncrementsAreNotLost) {
  constexpr int kThreads = 8;
  constexpr int kIterations = 10'000;

  mutexp::Mutex<int> guarded;
  std::latch start{kThreads};
  {
    std::vector<std::jthread> threads;
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&] {
        start.arrive_and_wait(); // maximize contention
        for (int i = 0; i < kIterations; ++i) {
          ++guarded.lock().get();
        }
      });
    }
  }
  EXPECT_EQ(guarded.lock().get(), kThreads * kIterations);
}

// A writer keeps an invariant (first == second) that is only temporarily
// broken while it holds the lock. Readers must never observe it broken.
TEST(MutexTest, ReadersNeverSeePartialWrites) {
  struct Pair {
    long first = 0;
    long second = 0;
  };
  constexpr int kWrites = 20'000;
  constexpr int kReaders = 4;

  mutexp::Mutex<Pair> guarded;
  std::atomic<bool> done{false};
  std::atomic<int> torn_reads{0};

  {
    std::vector<std::jthread> readers;
    for (int r = 0; r < kReaders; ++r) {
      readers.emplace_back([&] {
        while (!done) {
          auto guard = guarded.lock();
          const auto &p = guard.get();
          if (p.first != p.second) {
            ++torn_reads;
          }
        }
      });
    }

    std::jthread writer([&] {
      for (int i = 0; i < kWrites; ++i) {
        auto guard = guarded.lock();
        auto &p = guard.get();
        ++p.first;
        std::this_thread::yield(); // widen the window for a broken mutex
        ++p.second;
      }
      done = true;
    });
  }

  EXPECT_EQ(torn_reads, 0);
  auto guard = guarded.lock();
  EXPECT_EQ(guard.get().first, kWrites);
  EXPECT_EQ(guard.get().second, kWrites);
}

// A reader and a writer sharing a map: the reader must see the counter
// only ever increase, and the final value must account for every write.
TEST(MutexTest, ReaderSeesMonotonicWriterProgress) {
  constexpr int num_writes = 5'000;

  mutexp::Mutex<std::unordered_map<std::string, int>> guarded;
  guarded.lock().get()["count"] = 0;

  std::atomic<bool> done{false};
  std::atomic<bool> went_backwards{false};
  int reads = 0;

  {
    std::jthread reader([&] {
      int last = 0;
      while (!done) {
        const int current = guarded.lock().get().at("count");
        if (current < last) {
          went_backwards = true;
        }
        last = current;
        ++reads;
      }
    });
    std::jthread writer([&] {
      for (int i = 0; i < num_writes; ++i) {
        ++guarded.lock().get().at("count");
      }
      done = true;
    });
  }

  EXPECT_FALSE(went_backwards);
  EXPECT_GT(reads, 0);
  EXPECT_EQ(guarded.lock().get().at("count"), num_writes);
}

// ---- In-place construction / emplace -------------------------------------

// No default constructor, not copyable or movable: can only be built in place.
struct Pinned {
  explicit Pinned(int v, const char *n) noexcept : value{v}, name{n} {}
  Pinned(const Pinned &) = delete;
  Pinned &operator=(const Pinned &) = delete;

  int value;
  std::string_view name;
};

// Counts how often it is constructed, moved and destroyed.
struct Tracked {
  struct Counts {
    int constructed = 0;
    int moved = 0;
    int destroyed = 0;
  };

  Tracked(Counts &c, int v) noexcept : counts{&c}, value{v} { ++c.constructed; }
  Tracked(Tracked &&o) noexcept : counts{o.counts}, value{o.value} {
    ++counts->moved;
  }
  Tracked &operator=(Tracked &&o) noexcept {
    counts = o.counts;
    value = o.value;
    ++counts->moved;
    return *this;
  }
  ~Tracked() { ++counts->destroyed; }

  Counts *counts;
  int value;
};

// Constructor that can throw, so emplace must not destroy the old value first.
struct MayThrow {
  explicit MayThrow(int v) : value{v} {
    if (v < 0) {
      throw std::invalid_argument("negative");
    }
  }
  int value;
};

// Constructor that can throw, and no move assignment: can't be emplaced
// safely, so emplace() must not be callable.
struct MayThrowPinned {
  explicit MayThrowPinned(int) {}
  MayThrowPinned(const MayThrowPinned &) = delete;
  MayThrowPinned &operator=(const MayThrowPinned &) = delete;
};

template <typename M, typename... Args>
concept CanEmplace = requires(M &m, Args... args) { m.emplace(args...); };

static_assert(CanEmplace<mutexp::Mutex<Pinned>::MutexGuard, int, const char *>);
static_assert(!CanEmplace<mutexp::Mutex<Pinned>::MutexGuard, const char *>,
              "wrong argument types must be rejected");
// Constructing the std::string argument of a by-value parameter could throw
// too, so a pinned type taking one can't be emplaced either.
static_assert(!CanEmplace<mutexp::Mutex<MayThrowPinned>, int>);
static_assert(
    !std::is_convertible_v<std::in_place_t, mutexp::Mutex<std::string>>,
    "the in_place constructor should be explicit");

TEST(MutexEmplaceTest, InPlaceConstructorForwardsArguments) {
  mutexp::Mutex<std::string> guarded{std::in_place, 3u, 'x'};
  EXPECT_EQ(guarded.lock().get(), "xxx");
}

TEST(MutexEmplaceTest, InPlaceConstructorAcceptsInitializerList) {
  mutexp::Mutex<std::vector<int>> guarded{std::in_place, {1, 2, 3}};
  EXPECT_EQ(guarded.lock().get(), (std::vector<int>{1, 2, 3}));
}

TEST(MutexEmplaceTest, InPlaceConstructorDoesNotMove) {
  Tracked::Counts counts;
  {
    mutexp::Mutex<Tracked> guarded{std::in_place, counts, 5};
    EXPECT_EQ(guarded.lock().get().value, 5);
  }
  EXPECT_EQ(counts.constructed, 1);
  EXPECT_EQ(counts.moved, 0);
  EXPECT_EQ(counts.destroyed, 1);
}

TEST(MutexEmplaceTest, GuardsPinnedType) {
  mutexp::Mutex<Pinned> guarded{std::in_place, 1, "one"};
  {
    auto guard = guarded.lock();
    EXPECT_EQ(guard.get().value, 1);
    EXPECT_EQ(guard.get().name, "one");
  }

  guarded.lock().emplace(2, "two");
  auto guard = guarded.lock();
  EXPECT_EQ(guard.get().value, 2);
  EXPECT_EQ(guard.get().name, "two");
}

TEST(MutexEmplaceTest, GuardEmplaceReplacesValueInPlace) {
  Tracked::Counts counts;
  mutexp::Mutex<Tracked> guarded{std::in_place, counts, 1};

  auto guard = guarded.lock();
  auto *before = &guard.get();
  Tracked &result = guard.emplace(counts, 2);

  EXPECT_EQ(&result, before) << "emplace should reuse the same storage";
  EXPECT_EQ(&guard.get(), before);
  EXPECT_EQ(guard.get().value, 2);
  EXPECT_EQ(counts.constructed, 2);
  EXPECT_EQ(counts.moved, 0);
  EXPECT_EQ(counts.destroyed, 1) << "the old value must be destroyed";
}

TEST(MutexEmplaceTest, MutexEmplaceUnlocksAfterwards) {
  mutexp::Mutex<std::string> guarded{std::in_place, "old"};
  guarded.lock().emplace(2u, 'n');
  // Would deadlock if emplace() kept the lock.
  EXPECT_EQ(guarded.lock().get(), "nn");
}

TEST(MutexEmplaceTest, ThrowingConstructorLeavesOldValueIntact) {
  mutexp::Mutex<MayThrow> guarded{std::in_place, 1};

  EXPECT_THROW(guarded.lock().emplace(-1), std::invalid_argument);
  EXPECT_EQ(guarded.lock().get().value, 1);

  guarded.lock().emplace(2);
  EXPECT_EQ(guarded.lock().get().value, 2);
}

// Writers replace the whole string while readers check they never see a
// mix of two values. Run under the `tsan` preset to also catch races.
TEST(MutexEmplaceTest, ConcurrentEmplaceIsAtomic) {
  constexpr uint16_t num_writers = 4;
  constexpr uint16_t num_readers = 4;
  constexpr uint16_t num_writes = 2'000;
  constexpr std::size_t length = 64;

  mutexp::Mutex<std::string> guarded{std::in_place, length, 'a'};
  std::atomic<int> writers_left{num_writers};
  std::atomic<int> torn_reads{0};

  {
    std::vector<std::jthread> threads;
    for (int r = 0; r < num_readers; ++r) {
      threads.emplace_back([&] {
        while (writers_left > 0) {
          auto guard = guarded.lock();
          const auto &str = guard.get();
          if (str.size() != length ||
              str.find_first_not_of(str.front()) != std::string::npos) {
            ++torn_reads;
          }
        }
      });
    }
    for (int w = 0; w < num_writers; ++w) {
      threads.emplace_back([&, w] {
        const char c = static_cast<char>('b' + w);
        for (int i = 0; i < num_writes; ++i) {
          guarded.lock().emplace(length, c);
        }
        --writers_left;
      });
    }
  }

  EXPECT_EQ(torn_reads, 0);
}

// ---- try_lock ------------------------------------------------------------

static_assert(std::is_same_v<decltype(std::declval<IntMutex &>().try_lock()),
                             std::optional<IntGuard>>);

// Holds a guard on another thread until release(), so the test thread can
// call try_lock() on a mutex owned by someone else (calling it from the
// owning thread is undefined behaviour for std::mutex).
template <typename T> class HeldElsewhere {
public:
  explicit HeldElsewhere(mutexp::Mutex<T> &m)
      : m_thread{[this, &m] {
          auto guard = m.lock();
          m_locked.count_down();
          m_release.wait();
        }} {
    m_locked.wait();
  }
  HeldElsewhere(const HeldElsewhere &) = delete;
  HeldElsewhere &operator=(const HeldElsewhere &) = delete;
  ~HeldElsewhere() { release_and_join(); }

  // Returns once the other thread has dropped its guard.
  void release_and_join() {
    if (m_thread.joinable()) {
      m_release.count_down();
      m_thread.join();
    }
  }

private:
  std::latch m_locked{1};
  std::latch m_release{1};
  std::jthread m_thread; // declared last: starts after the latches exist
};

TEST(MutexTryLockTest, SucceedsWhenFree) {
  mutexp::Mutex<int> guarded{std::in_place, 1};

  auto guard = guarded.try_lock();
  ASSERT_TRUE(guard.has_value());
  EXPECT_EQ(guard->get(), 1);
  guard->get() = 2;
  guard.reset(); // unlocks

  EXPECT_EQ(guarded.lock().get(), 2);
}

TEST(MutexTryLockTest, WorksInIfStatement) {
  mutexp::Mutex<std::string> guarded{std::in_place, "hi"};
  if (auto guard = guarded.try_lock()) {
    guard->emplace(2u, 'x');
  } else {
    FAIL() << "try_lock on a free mutex failed";
  }
  EXPECT_EQ(guarded.lock().get(), "xx");
}

// If the adopted lock weren't released, the next lock() would deadlock.
TEST(MutexTryLockTest, GuardUnlocksWhenDestroyed) {
  mutexp::Mutex<int> guarded;
  {
    auto guard = guarded.try_lock();
    ASSERT_TRUE(guard.has_value());
  }
  {
    auto guard = guarded.lock();
  }
  EXPECT_TRUE(guarded.try_lock().has_value());
}

TEST(MutexTryLockTest, FailsWhileAnotherThreadHoldsGuard) {
  mutexp::Mutex<int> guarded;
  HeldElsewhere held{guarded};

  EXPECT_FALSE(guarded.try_lock().has_value());
  // A failed try_lock must not release the other thread's lock.
  EXPECT_FALSE(guarded.try_lock().has_value());

  held.release_and_join();
  EXPECT_TRUE(guarded.try_lock().has_value());
}

// Threads only touch the plain int when try_lock succeeds: the total must
// match the number of successes. Run under `tsan` to also catch races.
TEST(MutexTryLockTest, ConcurrentTryLockIsMutuallyExclusive) {
  constexpr uint16_t kThreads = 8;
  constexpr uint16_t kAttempts = 20'000;

  mutexp::Mutex<int> guarded;
  std::atomic<unsigned> successes{0};
  std::latch start{kThreads};
  {
    std::vector<std::jthread> threads;
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&] {
        unsigned mine = 0;
        start.arrive_and_wait();
        for (int i = 0; i < kAttempts; ++i) {
          if (auto guard = guarded.try_lock()) {
            ++guard->get();
            ++mine;
          }
        }
        successes += mine;
      });
    }
  }

  EXPECT_GT(successes, 0);
  EXPECT_EQ(guarded.lock().get(), successes.load());
}

} // namespace
