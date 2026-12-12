#pragma once

// (C) Copyright Takayama Fumihiko 2018.
// Distributed under the Boost Software License, Version 1.0.
// (See https://www.boost.org/LICENSE_1_0.txt)

// The shared dispatcher can be used safely in a multi-threaded environment.

#include "../dispatcher.hpp"
#include <condition_variable>

namespace pqrs::dispatcher::extra::detail {
class shared_dispatcher final {
public:
  void initialize(dispatcher::execution_wrapper execution_wrapper = {}) {
    std::unique_lock<std::mutex> lock(mutex_);

    // A callback on the old worker must not wait for its own termination.
    if (terminating_ && dispatcher_->dispatcher_thread()) {
      return;
    }
    cv_.wait(lock, [this] {
      return !terminating_;
    });

    if (!time_source_) {
      time_source_ = std::make_shared<hardware_time_source>();
    }

    if (!dispatcher_) {
      dispatcher_ = std::make_shared<dispatcher>(time_source_,
                                                 std::move(execution_wrapper));
    }
  }

  void terminate() {
    std::unique_lock<std::mutex> lock(mutex_);

    if (terminating_ && dispatcher_->dispatcher_thread()) {
      return;
    }
    cv_.wait(lock, [this] {
      return !terminating_;
    });

    if (dispatcher_) {
      terminating_ = true;
      auto dispatcher = dispatcher_;
      lock.unlock();
      dispatcher->terminate();
      lock.lock();
      dispatcher_.reset();
      time_source_.reset();
      terminating_ = false;
      lock.unlock();
      cv_.notify_all();
      return;
    }

    if (time_source_) {
      time_source_.reset();
    }
  }

  [[nodiscard]] std::shared_ptr<dispatcher> get_dispatcher() const {
    std::lock_guard<std::mutex> lock(mutex_);

    return dispatcher_;
  }

  [[nodiscard]] static std::shared_ptr<shared_dispatcher> get_shared_dispatcher() {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);

    static std::shared_ptr<shared_dispatcher> p;
    if (!p) {
      p = std::make_shared<shared_dispatcher>();
    }

    return p;
  }

private:
  std::shared_ptr<time_source> time_source_;
  std::shared_ptr<dispatcher> dispatcher_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  bool terminating_{false};
};

} // namespace pqrs::dispatcher::extra::detail

namespace pqrs::dispatcher::extra {
inline void initialize_shared_dispatcher(dispatcher::execution_wrapper execution_wrapper = {}) {
  auto p = detail::shared_dispatcher::get_shared_dispatcher();
  p->initialize(std::move(execution_wrapper));
}

inline void terminate_shared_dispatcher() {
  auto p = detail::shared_dispatcher::get_shared_dispatcher();
  p->terminate();
}

[[nodiscard]] inline std::shared_ptr<dispatcher> get_shared_dispatcher() {
  auto p = detail::shared_dispatcher::get_shared_dispatcher();
  return p->get_dispatcher();
}
} // namespace pqrs::dispatcher::extra
