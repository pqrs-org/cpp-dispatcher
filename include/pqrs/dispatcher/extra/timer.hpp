#pragma once

// (C) Copyright Takayama Fumihiko 2018.
// Distributed under the Boost Software License, Version 1.0.
// (See https://www.boost.org/LICENSE_1_0.txt)

// `pqrs::dispatcher::extra::timer` can be used safely in a multi-threaded environment.

#include "dispatcher_client.hpp"
#include <atomic>
#include <utility>

namespace pqrs::dispatcher::extra {

// Usage Note:
//
// We must not destroy a timer before dispatcher_client is detached.
// (It causes that dispatcher might access the released timer.)
// timer calls `abort` if you destroy timer while
// dispatcher_client is attached in order to avoid the above case.

class timer final {
public:
  timer(dispatcher_client& dispatcher_client) noexcept
      : dispatcher_client_(dispatcher_client) {
  }

  ~timer() {
    if (dispatcher_client_.attached()) {
      // Do not release timer before `dispatcher_client_` is detached.
      abort();
    }
  }

  // First, `function` is called once, and then `function` is called every interval specified by `interval`.
  // A zero or negative interval stops the timer.
  void start(std::function<void()> function,
             duration interval) {
    if (interval <= duration::zero()) {
      stop();
      return;
    }

    enabled_ = dispatcher_client_.enqueue_to_dispatcher([this, function = std::move(function), interval] {
      ++current_function_id_;
      function_ = function;
      interval_ = interval;

      call_function(current_function_id_);
    });
  }

  void stop() {
    enabled_ = false;

    dispatcher_client_.enqueue_to_dispatcher([this] {
      ++current_function_id_;
      function_ = nullptr;
      interval_ = duration::zero();
    });
  }

  [[nodiscard]] bool enabled() const {
    // `enabled_` represents the last requested state from the caller thread.
    return enabled_;
  }

  // Update the interval.
  // Any `function` call reserved before calling this method will be canceled, and the `function` will be called after `interval` duration.
  //
  // Special cases:
  // - A zero or negative interval stops the timer.
  // - If `interval` is same as the current interval, this method does nothing.
  // - While stopped, a positive interval is stored without scheduling callbacks.
  //   A subsequent `start` uses the interval passed to it.
  void set_interval(duration interval) {
    if (interval <= duration::zero()) {
      stop();
    } else {
      if (!dispatcher_client_.enqueue_to_dispatcher([this, interval] {
            if (interval_ == interval) {
              return;
            }

            ++current_function_id_;
            interval_ = interval;

            if (function_ && !enqueue(current_function_id_)) {
              enabled_ = false;
            }
          })) {
        enabled_ = false;
      }
    }
  }

private:
  // This method is executed in the dispatcher thread.
  void call_function(int function_id) {
    if (current_function_id_ != function_id || !function_) {
      return;
    }

    // Run the callback separately so it can destroy the timer safely.
    if (!dispatcher_client_.enqueue_to_dispatcher([function = function_] {
          function();
        })) {
      enabled_ = false;
      return;
    }

    if (!enqueue(function_id)) {
      enabled_ = false;
    }
  }

  bool enqueue(int function_id) {
    return dispatcher_client_.enqueue_to_dispatcher(
        [this, function_id] {
          call_function(function_id);
        },
        dispatcher_client_.when_now() + interval_);
  }

  dispatcher_client& dispatcher_client_;
  int current_function_id_{0};
  std::function<void()> function_;
  duration interval_{duration::zero()};

  std::atomic<bool> enabled_{false};
};
} // namespace pqrs::dispatcher::extra
