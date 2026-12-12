#pragma once

// (C) Copyright Takayama Fumihiko 2018.
// Distributed under the Boost Software License, Version 1.0.
// (See https://www.boost.org/LICENSE_1_0.txt)

// `pqrs::dispatcher::dispatcher` can be used safely in a multi-threaded environment.

#include "object_id.hpp"
#include "time_source.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <pqrs/thread_wait.hpp>
#include <thread>
#include <utility>
#include <vector>

namespace pqrs::dispatcher {
class dispatcher final {
public:
  // `execution_wrapper` must invoke the supplied function exactly once,
  // synchronously, and return after the function has finished.
  using execution_wrapper = std::function<void(const std::function<void()>&)>;

  dispatcher(const dispatcher&) = delete;
  dispatcher& operator=(const dispatcher&) = delete;

  explicit dispatcher(std::weak_ptr<time_source> weak_time_source)
      : dispatcher(std::move(weak_time_source), {}) {
  }

  dispatcher(std::weak_ptr<time_source> weak_time_source,
             execution_wrapper execution_wrapper)
      : weak_time_source_(std::move(weak_time_source)),
        execution_wrapper_(std::move(execution_wrapper)) {
    worker_thread_id_wait_->wait_notice();
  }

  ~dispatcher() noexcept {
    if (worker_thread_.joinable()) {
      terminate();
    }

    // Release captures before destroying the state they may call back into.
    decltype(queue_) canceled_entries;
    canceled_entries.swap(queue_);
  }

  void set_weak_time_source(std::weak_ptr<time_source> value) {
    {
      std::lock_guard<std::mutex> lock(weak_time_source_mutex_);

      weak_time_source_ = value;
    }
    invoke();
  }

  std::shared_ptr<time_source> lock_weak_time_source() const {
    std::lock_guard<std::mutex> lock(weak_time_source_mutex_);

    return weak_time_source_.lock();
  }

  // Returns false if the dispatcher is terminating or already terminated.
  bool attach(const object_id& object_id) {
    std::scoped_lock lock(object_ids_mutex_, mutex_);

    if (exit_) {
      return false;
    }

    object_ids_.insert(object_id.get());
    return true;
  }

  bool detach(const object_id& object_id) {
    // Erase `object_id` from object_ids_ if exists.

    std::vector<std::unique_ptr<entry>> canceled_entries;

    {
      std::scoped_lock lock(object_ids_mutex_, mutex_);

      if (!object_ids_.contains(object_id.get())) {
        return false;
      }

      canceled_entries.reserve(queue_.size());
      object_ids_.erase(object_id.get());

      std::erase_if(queue_, [&](auto& e) {
        if (e->get_object_id_value() == object_id.get()) {
          canceled_entries.push_back(std::move(e));
          return true;
        }
        return false;
      });
    }

    // Captured objects may call back into the dispatcher when destroyed.
    canceled_entries.clear();

    if (!dispatcher_thread()) {
      // Wait the running function if the running function is owned by object_id.

      std::unique_lock<std::mutex> lock(running_function_object_id_mutex_);

      running_function_object_id_cv_.wait(lock, [this, &object_id] {
        return running_function_object_id_ != object_id.get();
      });
    }

    return true;
  }

  // Note:
  // - Returns true if the object was detached and `function` finished.
  //   Returns false if the object was already detached or termination prevented scheduling.
  // - Exceptions from cleanup propagate to the caller of detach.
  // - Do not wait (thread::join, etc.) in `function` in order to avoid a deadlock.
  // - If `detach` is called from the dispatcher thread, `function` is executed inline.
  //   In that case, `function` might still run even if `terminate()` starts concurrently after `detach` begins.
  bool detach(const object_id& object_id,
              std::function<void()> function) {
    if (!detach(object_id)) {
      return false;
    }

    if (dispatcher_thread()) {
      function();
      return true;
    }

    auto completion = std::make_shared<std::promise<void>>();
    auto result = completion->get_future();
    auto cleanup = std::make_unique<entry>(
        object_id_.get(),
        [completion, function] {
          try {
            function();
          } catch (...) {
            completion->set_exception(std::current_exception());
            return;
          }
          completion->set_value();
        },
        when_immediately());

    {
      std::lock_guard<std::mutex> lock(mutex_);

      if (exit_) {
        return false;
      }
      cleanup_queue_.push_back(std::move(cleanup));
    }

    cv_.notify_all();
    result.get();
    return true;
  }

  [[nodiscard]] bool attached(const object_id& object_id) {
    std::lock_guard<std::mutex> lock(object_ids_mutex_);

    return object_ids_.contains(object_id.get());
  }

  [[nodiscard]] bool dispatcher_thread() const noexcept {
    return std::this_thread::get_id() == worker_thread_id_;
  }

  void terminate() {
    // We should separate `~dispatcher` and `terminate` to ensure dispatcher exists until all jobs are processed.
    //
    // Example:
    // ----------------------------------------
    // class example final {
    // public:
    //   example() : object_id_(pqrs::dispatcher::make_new_object_id()) {
    //     dispatcher_ = std::make_unique<pqrs::dispatcher::dispatcher>();
    //     dispatcher_->attach(object_id_);
    //
    //     dispatcher_->enqueue(
    //         object_id_,
    //         [this] {
    //           // `dispatcher_` might be nullptr if we call `terminate` before `dispatcher_ = nullptr`.
    //           dispatcher_->enqueue(
    //               object_id_,
    //               [] {
    //                 std::cout << "hello" << std::endl;
    //               });
    //         });
    //
    //     dispatcher_->terminate(); // SEGV if comment out this line
    //     dispatcher_ = nullptr;
    //   }
    //
    // private:
    //   pqrs::dispatcher::object_id object_id_;
    //   std::unique_ptr<pqrs::dispatcher::dispatcher> dispatcher_;
    // };
    // ----------------------------------------

    if (dispatcher_thread()) {
      // Do not call pqrs::dispatcher::terminate in the dispatcher thread.
      abort();
    }

    std::lock_guard<std::mutex> termination_lock(termination_mutex_);

    if (worker_thread_.joinable()) {
      {
        std::lock_guard<std::mutex> lock(mutex_);

        exit_ = true;
      }

      cv_.notify_all();
      worker_thread_.join();
    }
  }

  // Note:
  // - Returns false if the dispatcher is terminating, already terminated, or `object_id` is not attached.
  // - Do not wait (thread::join, etc.) in `function` in order to avoid a deadlock.
  bool enqueue(const object_id& object_id,
               std::function<void()> function,
               time_point when = when_immediately()) {
    auto id = object_id.get();

    {
      std::scoped_lock lock(object_ids_mutex_, mutex_);

      if (!object_ids_.contains(id)) {
        return false;
      }

      if (exit_) {
        return false;
      }

      auto new_entry = std::make_unique<entry>(
          id,
          [this, id, function = std::move(function)] {
            // Check `id` is attached.

            {
              std::lock_guard<std::mutex> lock(object_ids_mutex_);

              if (!object_ids_.contains(id)) {
                return;
              }
            }

            // Execute `function`.

            function();
          },
          when);

      auto it = std::ranges::upper_bound(
          queue_,
          when,
          std::less<>{},
          [](const auto& e) {
            return e->get_when();
          });
      queue_.insert(it, std::move(new_entry));
    }

    cv_.notify_all();
    return true;
  }

  void invoke() noexcept {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ++time_update_count_;
    }
    cv_.notify_all();
  }

  static constexpr time_point when_immediately() noexcept {
    return time_point(duration(1));
  }

private:
  class entry final {
  public:
    entry(uint64_t object_id_value,
          std::function<void()> function,
          time_point when)
        : object_id_value_(object_id_value),
          function_(std::move(function)),
          when_(when) {
    }

    [[nodiscard]] uint64_t get_object_id_value() const noexcept {
      return object_id_value_;
    }

    [[nodiscard]] time_point get_when() const noexcept {
      return when_;
    }

    void call_function() const {
      function_();
    }

  private:
    uint64_t object_id_value_;
    std::function<void()> function_;
    time_point when_;
  };

  void run_worker() {
    worker_thread_id_ = std::this_thread::get_id();
    worker_thread_id_wait_->notify();

    while (true) {
      std::unique_ptr<entry> e;

      {
        std::unique_lock<std::mutex> lock(mutex_);

        cv_.wait(lock, [this] {
          return exit_ || !cleanup_queue_.empty() || !queue_.empty();
        });

        // Accepted cleanup functions must finish before terminate joins the worker.
        if (!cleanup_queue_.empty()) {
          e = std::move(cleanup_queue_.front());
          cleanup_queue_.pop_front();
        } else if (exit_) {
          break;
        } else {
          // A custom time source can call back into the dispatcher.
          const auto time_update_count = time_update_count_;
          lock.unlock();
          auto now = when_immediately();
          if (auto s = lock_weak_time_source()) {
            now = std::max(now, s->now());
          }
          lock.lock();

          // Recheck shutdown and queue state after sampling the clock. An
          // invoke during the sample can also make the sampled time stale.
          if (exit_ || !cleanup_queue_.empty() || queue_.empty() ||
              time_update_count_ != time_update_count) {
            continue;
          }
          auto when = queue_.front()->get_when();
          if (now < when) {
            cv_.wait_for(lock, when - now);
            continue;
          }
          e = std::move(queue_.front());
          queue_.pop_front();
        }
      }

      if (e) {
        // Set running_function_object_id_

        {
          std::lock_guard<std::mutex> lock(running_function_object_id_mutex_);

          running_function_object_id_ = e->get_object_id_value();
        }

        running_function_object_id_cv_.notify_all();

        // Run function

        const auto call_function = [&e] {
          try {
            e->call_function();
          } catch (...) {
            // Release resources captured by the entry inside execution_wrapper
            // before propagating the exception to it.
            e.reset();
            throw;
          }

          // Release resources captured by the entry inside execution_wrapper.
          e.reset();
        };

        if (execution_wrapper_) {
          execution_wrapper_(call_function);
        } else {
          call_function();
        }

        // Unset running_function_object_id_

        {
          std::lock_guard<std::mutex> lock(running_function_object_id_mutex_);

          running_function_object_id_ = std::nullopt;
        }

        running_function_object_id_cv_.notify_all();
      }
    }
  }

  std::weak_ptr<time_source> weak_time_source_;
  mutable std::mutex weak_time_source_mutex_;

  std::thread::id worker_thread_id_;
  std::shared_ptr<thread_wait> worker_thread_id_wait_{make_thread_wait()};

  std::deque<std::unique_ptr<entry>> queue_;
  std::deque<std::unique_ptr<entry>> cleanup_queue_;
  bool exit_{false};
  uint64_t time_update_count_{0};

  // Protects both queues, exit_, and time_update_count_.
  // Lock order: acquire object_ids_mutex_ before mutex_ if both are needed.
  std::mutex mutex_;

  std::condition_variable cv_;

  // `object_id_` is for a function after detach
  object_id object_id_{make_new_object_id()};
  std::unordered_set<uint64_t> object_ids_;
  std::mutex object_ids_mutex_;

  std::optional<uint64_t> running_function_object_id_;
  mutable std::mutex running_function_object_id_mutex_;
  std::condition_variable running_function_object_id_cv_;

  // This member must be initialized before worker_thread_ starts.
  execution_wrapper execution_wrapper_;

  // Serializes joining the worker without holding its queue mutex.
  std::mutex termination_mutex_;

  // Start the worker after all members it uses have been initialized.
  std::thread worker_thread_{[this] {
    run_worker();
  }};
};
} // namespace pqrs::dispatcher
