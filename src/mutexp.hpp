// a Rust like Mutex that directly guard and wraps a T

#pragma once

#include <concepts>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace mutexp {

// T can be replaced in place by emplace() when its construction can't throw,
// or failing that, by move assignment.
template <typename T, typename... Args>
concept emplaceable_from = std::constructible_from<T, Args...> &&
                           (std::is_nothrow_constructible_v<T, Args...> ||
                            std::is_move_assignable_v<T>);

template <typename T> class Mutex {
  static_assert(!std::is_reference_v<T>, "Mutex cannot guard a reference");
  static_assert(!std::is_const_v<T>, "a const value needs no mutex");

  std::mutex m_mutex;
  T m_owned{};

public:
  class MutexGuard {
    std::scoped_lock<std::mutex> m_lock;
    T &m_guarded;

  public:
    // Locks `mutex`. Throws std::system_error if locking fails.
    explicit MutexGuard(std::mutex &mutex, T &guarded_t)
        : m_lock{mutex}, m_guarded{guarded_t} {}

    // Takes over a `mutex` this thread has already locked (e.g. via
    // try_lock()); unlocks it on destruction.
    explicit MutexGuard(std::adopt_lock_t, std::mutex &mutex,
                        T &guarded_t) noexcept
        : m_lock{std::adopt_lock, mutex}, m_guarded{guarded_t} {}

    [[nodiscard]] constexpr auto &get() noexcept { return m_guarded; }

    // Destroys the guarded value and constructs a new one from `args`,
    // while this guard holds the lock. Returns the new value.
    //
    // If constructing T can throw, the new value is built first and then
    // move-assigned, so on an exception the old value is left untouched.
    //
    // `args` must not refer to the current value (e.g. emplace(get())):
    // it is destroyed before the new one is constructed.
    template <typename... Args>
      requires emplaceable_from<T, Args...>
    T &emplace(Args &&...args) noexcept(
        std::is_nothrow_constructible_v<T, Args...>) {
      if constexpr (std::is_nothrow_constructible_v<T, Args...>) {
        std::destroy_at(std::addressof(m_guarded));
        std::construct_at(std::addressof(m_guarded),
                          std::forward<Args>(args)...);
      } else {
        m_guarded = T(std::forward<Args>(args)...);
      }
      return m_guarded;
    }
  };

  Mutex() = default;

  // Constructs the guarded value in place from `args`:
  //   Mutex<std::string> m{std::in_place, 3, 'x'};   // "xxx"
  // A Mutex can't be moved or copied, so this is the only way to guard a
  // type that has no default constructor.
  template <typename... Args>
    requires std::constructible_from<T, Args...>
  explicit Mutex(std::in_place_t, Args &&...args) noexcept(
      std::is_nothrow_constructible_v<T, Args...>)
      : m_owned(std::forward<Args>(args)...) {}

  //   Mutex<std::vector<int>> m{std::in_place, {1, 2, 3}};
  template <typename U, typename... Args>
    requires std::constructible_from<T, std::initializer_list<U> &, Args...>
  explicit Mutex(
      std::in_place_t, std::initializer_list<U> il,
      Args &&...args) noexcept(std::
                                   is_nothrow_constructible_v<
                                       T, std::initializer_list<U> &, Args...>)
      : m_owned(il, std::forward<Args>(args)...) {}

  Mutex(const Mutex &) = delete;
  Mutex &operator=(const Mutex &) = delete;

  [[nodiscard]] constexpr MutexGuard lock() {
    return MutexGuard{m_mutex, m_owned};
  }
  // Returns a guard if the mutex was free, std::nullopt if it is held.
  // Like std::mutex::try_lock, it may fail spuriously, and calling it from
  // the thread that already holds a guard is undefined behaviour.
  //
  [[nodiscard]] std::optional<MutexGuard> try_lock() {
    if (!m_mutex.try_lock()) {
      return std::nullopt;
    }
    return std::optional<MutexGuard>{std::in_place, std::adopt_lock, m_mutex,
                                     m_owned};
  }
};

} // namespace mutexp
