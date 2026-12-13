#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>

// One-shot notification used by tests to coordinate threads.
class test_wait final {
public:
  void notify() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      notified_ = true;
    }
    cv_.notify_all();
  }

  void wait_notice() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] {
      return notified_;
    });
  }

private:
  std::mutex mutex_;
  std::condition_variable cv_;
  bool notified_{false};
};

inline std::shared_ptr<test_wait> make_test_wait() {
  return std::make_shared<test_wait>();
}
