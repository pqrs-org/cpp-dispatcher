#include "dispatcher_test_access.hpp"
#include "test_wait.hpp"
#include <atomic>
#include <boost/ut.hpp>
#include <csignal>
#include <iostream>
#include <pqrs/dispatcher.hpp>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

void run_dispatcher_detach_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "dispatcher.terminate_from_detached_capture_aborts"_test = [] {
    auto child = fork();
    if (child == 0) {
      auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
      pqrs::dispatcher::dispatcher d(time_source);
      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      if (!dispatcher_test_access::attach(d,
                                          object_id)) {
        _exit(1);
      }

      auto captured = std::shared_ptr<int>(new int, [&](int* value) {
        delete value;
        d.terminate();
      });
      if (!dispatcher_test_access::enqueue(d,
                                           object_id, [captured] {},
                                           pqrs::dispatcher::time_point(std::chrono::hours(1)))) {
        _exit(2);
      }
      captured.reset();
      dispatcher_test_access::detach(d,
                                     object_id, [] {});
      _exit(3);
    }

    expect(child > 0);
    if (child > 0) {
      int status = 0;
      expect(waitpid(child,
                     &status,
                     0) == child);
      expect(WIFSIGNALED(status));
      expect(WTERMSIG(status) == SIGABRT);
    }
  };

  "dispatcher.detach"_test = [] {
    std::cout << "dispatcher.detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                             }));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               ++count;
                                             }));

      // `detach` cancel queued functions.

      expect(dispatcher_test_access::detach(d,
                                            object_id));

      expect(count == 0);

      d.terminate();
    }
  };

  "dispatcher.detach_with_function"_test = [] {
    std::cout << "dispatcher.detach_with_function" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      expect(count == 0);

      dispatcher_test_access::detach(d,
                                     object_id,
                                     [&] {
                                       std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                       ++count;
                                     });

      expect(count == 1);

      d.terminate();
    }

    // Call `detach` in the dispatcher thread.

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               dispatcher_test_access::detach(d,
                                                                              object_id,
                                                                              [&] {
                                                                                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                                                                ++count;
                                                                              });
                                             }));

      expect(count == 0);

      std::this_thread::sleep_for(std::chrono::milliseconds(500));

      expect(count == 1);

      d.terminate();
    }

    // Wait detached function even if terminate starts concurrently after
    // detach begins in the dispatcher thread.

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      auto ready = make_test_wait();

      std::thread terminate_thread([&] {
        ready->wait_notice();
        d.terminate();
      });

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               dispatcher_test_access::detach(d,
                                                                              object_id,
                                                                              [&] {
                                                                                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                                                                ++count;
                                                                              });

                                               ready->notify();
                                             }));

      terminate_thread.join();

      expect(count == 1);
    }

    // Call `detach` frequently

    {
      pqrs::dispatcher::dispatcher d(time_source);

      for (int i = 0; i < 1000; ++i) {
        if (i % 10 == 0) {
          std::cout << "." << std::flush;
        }

        auto object_id = pqrs::dispatcher::detail::make_new_object_id();
        expect(dispatcher_test_access::attach(d,
                                              object_id));

        dispatcher_test_access::detach(d,
                                       object_id,
                                       [&] {
                                         std::this_thread::sleep_for(std::chrono::milliseconds(10));
                                       });
      }

      std::cout << std::endl;

      d.terminate();
    }
  };

  "dispatcher.cleanup_releases_captures_before_return"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          object_id));

    std::atomic<bool> released{false};
    auto captured = std::shared_ptr<int>(new int, [&](int* value) {
      released = true;
      delete value;
    });
    auto cleanup = [captured] {};
    captured.reset();

    expect(dispatcher_test_access::detach(d,
                                          object_id,
                                          std::move(cleanup)));
    expect(released.load());
    d.terminate();
  };

  "dispatcher.wait_current_running_function_in_detach"_test = [] {
    std::cout << "dispatcher.wait_current_running_function_in_detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&count] {
                                               std::this_thread::sleep_for(std::chrono::milliseconds(200));
                                               ++count;
                                             }));

      std::this_thread::sleep_for(std::chrono::milliseconds(100));

      expect(dispatcher_test_access::detach(d,
                                            object_id));

      expect(count == 1);

      d.terminate();
    }

    // Call `detach` in the dispatcher thread.

    {
      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id));

      auto detached = make_test_wait();

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               expect(dispatcher_test_access::detach(d,
                                                                                     object_id));
                                               detached->notify();
                                             }));

      detached->wait_notice();
      d.terminate();
    }
  };

  "dispatcher.detach_cancels_callback_pending_inside_wrapper"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    auto entered_wrapper = make_test_wait();
    auto resume_wrapper = make_test_wait();
    pqrs::dispatcher::dispatcher d(time_source, [&](const std::function<void()>& function) {
      entered_wrapper->notify();
      resume_wrapper->wait_notice();
      function();
    });

    auto object_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          object_id));
    bool callback_ran = false;
    expect(dispatcher_test_access::enqueue(d,
                                           object_id, [&] {
                                             callback_ran = true;
                                           }));
    entered_wrapper->wait_notice();

    bool detached = false;
    std::thread detach_thread([&] {
      detached = dispatcher_test_access::detach(d,
                                                object_id);
    });
    while (dispatcher_test_access::attached(d,
                                            object_id)) {
      std::this_thread::yield();
    }

    resume_wrapper->notify();
    detach_thread.join();
    d.terminate();
    expect(detached);
    expect(!callback_ran);
  };

  "dispatcher.duplicate_detach_does_not_wait"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          object_id));

    auto started = make_test_wait();
    auto release = make_test_wait();
    expect(dispatcher_test_access::enqueue(d,
                                           object_id, [=] {
                                             started->notify();
                                             release->wait_notice();
                                           }));
    started->wait_notice();

    bool first_detached = false;
    std::thread first([&] {
      first_detached = dispatcher_test_access::detach(d,
                                                      object_id);
    });
    while (dispatcher_test_access::attached(d,
                                            object_id)) {
      std::this_thread::yield();
    }

    bool duplicate_cleanup_ran = false;
    expect(!dispatcher_test_access::detach(d,
                                           object_id));
    expect(!dispatcher_test_access::detach(d,
                                           object_id, [&] {
                                             duplicate_cleanup_ran = true;
                                           }));

    release->notify();
    first.join();
    expect(first_detached);
    expect(!duplicate_cleanup_ran);
    d.terminate();
  };

  "dispatcher.detach_releases_captures_outside_lock"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::detail::make_new_object_id();
    auto blocker_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          object_id));
    expect(dispatcher_test_access::attach(d,
                                          blocker_id));

    auto started = make_test_wait();
    auto release = make_test_wait();
    expect(dispatcher_test_access::enqueue(d,
                                           blocker_id, [&, started, release] {
                                             expect(dispatcher_test_access::detach(d,
                                                                                   blocker_id));
                                             started->notify();
                                             release->wait_notice();
                                           }));
    started->wait_notice();

    std::atomic<bool> checked{false};
    auto captured = std::shared_ptr<int>(new int, [&](int* p) {
      checked = !dispatcher_test_access::attached(d,
                                                  object_id);
      delete p;
    });
    expect(dispatcher_test_access::enqueue(d,
                                           object_id, [captured] {}));
    captured.reset();

    expect(dispatcher_test_access::detach(d,
                                          object_id));
    expect(checked.load());
    release->notify();
    d.terminate();
  };

  "dispatcher.accepted_cleanup_finishes_during_termination"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto blocker_id = pqrs::dispatcher::detail::make_new_object_id();
    auto cleanup_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          blocker_id));
    expect(dispatcher_test_access::attach(d,
                                          cleanup_id));

    auto started = make_test_wait();
    auto release = make_test_wait();
    expect(dispatcher_test_access::enqueue(d,
                                           blocker_id, [&, started, release] {
                                             expect(dispatcher_test_access::detach(d,
                                                                                   blocker_id));
                                             started->notify();
                                             release->wait_notice();
                                           }));
    started->wait_notice();

    std::atomic<bool> cleaned{false};
    bool detached = false;
    std::thread detach_thread([&] {
      detached = dispatcher_test_access::detach(d,
                                                cleanup_id, [&] {
                                                  cleaned = true;
                                                });
    });

    while (!dispatcher_test_access::cleanup_queued(d)) {
      std::this_thread::yield();
    }

    std::thread terminate_thread([&] {
      d.terminate();
    });
    while (!dispatcher_test_access::stopping(d)) {
      std::this_thread::yield();
    }
    release->notify();
    detach_thread.join();
    terminate_thread.join();

    expect(detached);
    expect(cleaned.load());
  };

  "dispatcher.termination_waits_for_cleanup_reservation"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto blocker_id = pqrs::dispatcher::detail::make_new_object_id();
    auto cleanup_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          blocker_id));
    expect(dispatcher_test_access::attach(d,
                                          cleanup_id));

    auto worker_started = make_test_wait();
    auto release_worker = make_test_wait();
    expect(dispatcher_test_access::enqueue(d,
                                           blocker_id, [&, worker_started, release_worker] {
                                             expect(dispatcher_test_access::detach(d,
                                                                                   blocker_id));
                                             worker_started->notify();
                                             release_worker->wait_notice();
                                           }));
    worker_started->wait_notice();

    auto capture_released = make_test_wait();
    auto release_capture = make_test_wait();
    auto capture = std::shared_ptr<int>(new int, [=](int* value) {
      capture_released->notify();
      release_capture->wait_notice();
      delete value;
    });
    expect(dispatcher_test_access::enqueue(d,
                                           cleanup_id, [capture] {}));
    capture.reset();

    std::atomic<bool> cleanup_ran{false};
    std::atomic<bool> cleanup_on_worker{false};
    std::thread detach_thread([&] {
      expect(dispatcher_test_access::detach(d,
                                            cleanup_id, [&] {
                                              cleanup_on_worker = d.dispatcher_thread();
                                              cleanup_ran = true;
                                            }));
    });
    capture_released->wait_notice();

    std::thread terminate_thread([&] {
      d.terminate();
    });
    while (!dispatcher_test_access::stopping(d)) {
      std::this_thread::yield();
    }
    expect(!cleanup_ran.load());

    release_capture->notify();
    release_worker->notify();
    detach_thread.join();
    terminate_thread.join();
    expect(cleanup_ran.load());
    expect(cleanup_on_worker.load());
  };

  "dispatcher.cleanup_exception_propagates_to_detach_caller"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source, [](const std::function<void()>& function) {
      try {
        function();
      } catch (const std::runtime_error&) {
        // Ordinary callback exceptions can be handled by the wrapper.
      }
    });

    auto object_id = pqrs::dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          object_id));
    expect(throws<std::runtime_error>([&] {
      dispatcher_test_access::detach(d,
                                     object_id, [] {
                                       throw std::runtime_error("cleanup");
                                     });
    }));
    expect(!dispatcher_test_access::attached(d,
                                             object_id));

    expect(dispatcher_test_access::attach(d,
                                          object_id));
    expect(dispatcher_test_access::detach(d,
                                          object_id, [] {}));
    d.terminate();
  };
}
