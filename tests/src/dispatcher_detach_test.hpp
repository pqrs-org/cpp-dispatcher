#include <atomic>
#include <boost/ut.hpp>
#include <iostream>
#include <pqrs/dispatcher.hpp>
#include <stdexcept>

void run_dispatcher_detach_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "dispatcher.detach"_test = [] {
    std::cout << "dispatcher.detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      expect(d.enqueue(
          object_id,
          [&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
          }));

      expect(d.enqueue(
          object_id,
          [&] {
            ++count;
          }));

      // `detach` cancel queued functions.

      expect(d.detach(object_id));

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

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      expect(count == 0);

      d.detach(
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

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      expect(d.enqueue(
          object_id,
          [&] {
            d.detach(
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

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      auto ready = pqrs::make_thread_wait();

      std::thread terminate_thread([&] {
        ready->wait_notice();
        d.terminate();
      });

      expect(d.enqueue(
          object_id,
          [&] {
            d.detach(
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

        auto object_id = pqrs::dispatcher::make_new_object_id();
        expect(d.attach(object_id));

        d.detach(
            object_id,
            [&] {
              std::this_thread::sleep_for(std::chrono::milliseconds(10));
            });
      }

      std::cout << std::endl;

      d.terminate();
    }
  };

  "dispatcher.wait_current_running_function_in_detach"_test = [] {
    std::cout << "dispatcher.wait_current_running_function_in_detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      expect(d.enqueue(
          object_id,
          [&count] {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            ++count;
          }));

      std::this_thread::sleep_for(std::chrono::milliseconds(100));

      expect(d.detach(object_id));

      expect(count == 1);

      d.terminate();
    }

    // Call `detach` in the dispatcher thread.

    {
      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(d.attach(object_id));

      expect(d.enqueue(
          object_id,
          [&] {
            expect(d.detach(object_id));
          }));

      d.terminate();
    }
  };

  "dispatcher.detach_releases_captures_outside_lock"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::make_new_object_id();
    auto blocker_id = pqrs::dispatcher::make_new_object_id();
    expect(d.attach(object_id));
    expect(d.attach(blocker_id));

    auto started = pqrs::make_thread_wait();
    auto release = pqrs::make_thread_wait();
    expect(d.enqueue(blocker_id, [=] {
      started->notify();
      release->wait_notice();
    }));
    started->wait_notice();

    std::atomic<bool> checked{false};
    auto captured = std::shared_ptr<int>(new int, [&](int* p) {
      checked = !d.attached(object_id);
      delete p;
    });
    expect(d.enqueue(object_id, [captured] {}));
    captured.reset();

    expect(d.detach(object_id));
    expect(checked.load());
    release->notify();
    d.terminate();
  };

  "dispatcher.accepted_cleanup_finishes_during_termination"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto blocker_id = pqrs::dispatcher::make_new_object_id();
    auto cleanup_id = pqrs::dispatcher::make_new_object_id();
    expect(d.attach(blocker_id));
    expect(d.attach(cleanup_id));

    auto started = pqrs::make_thread_wait();
    auto release = pqrs::make_thread_wait();
    expect(d.enqueue(blocker_id, [=] {
      started->notify();
      release->wait_notice();
    }));
    started->wait_notice();

    auto marker = std::make_shared<int>(0);
    std::atomic<bool> cleaned{false};
    bool detached = false;
    std::thread detach_thread([&] {
      detached = d.detach(cleanup_id, [&, marker] {
        cleaned = true;
      });
    });

    // Wait until the cleanup has been copied for queueing.
    while (marker.use_count() < 3) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    bool ordinary_task_ran = false;
    expect(d.enqueue(
        blocker_id,
        [&] {
          ordinary_task_ran = true;
        },
        pqrs::dispatcher::time_point{}));

    std::thread terminate_thread([&] {
      d.terminate();
    });
    while (d.attach(blocker_id)) {
      std::this_thread::yield();
    }
    release->notify();
    detach_thread.join();
    terminate_thread.join();

    expect(detached);
    expect(cleaned.load());
    expect(!ordinary_task_ran);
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

    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(d.attach(object_id));
    expect(throws<std::runtime_error>([&] {
      d.detach(object_id, [] {
        throw std::runtime_error("cleanup");
      });
    }));
    expect(!d.attached(object_id));

    expect(d.attach(object_id));
    expect(d.detach(object_id, [] {}));
    d.terminate();
  };

  "dispatcher.cleanup_reports_termination"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(d.attach(object_id));
    d.terminate();

    bool cleaned = false;
    expect(!d.detach(object_id, [&] {
      cleaned = true;
    }));
    expect(!cleaned);
    expect(!d.attached(object_id));
  };
}
