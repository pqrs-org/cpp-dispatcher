#include "dispatcher_test_access.hpp"
#include <atomic>
#include <boost/ut.hpp>
#include <iostream>
#include <latch>
#include <pqrs/dispatcher.hpp>
#include <stdexcept>

void run_dispatcher_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "dispatcher"_test = [] {
    std::cout << "dispatcher" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      for (int i = 0; i < 10000; ++i) {
        pqrs::dispatcher::dispatcher d(time_source);
        d.terminate();
      }
    }

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(dispatcher_test_access::attach(d, object_id));

      expect(!d.dispatcher_thread());

      auto start = std::chrono::steady_clock::now();

      for (int i = 0; i < 10000; ++i) {
        expect(dispatcher_test_access::enqueue(d,
                                               object_id,
                                               [&d, &count, i] {
                                                 ++count;
                                                 if (i % 1000 == 0) {
                                                   std::cout << "." << std::flush;
                                                   std::this_thread::sleep_for(std::chrono::milliseconds(50));
                                                 }

                                                 expect(d.dispatcher_thread());
                                               }));
      }

      auto wait = pqrs::make_thread_wait();
      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [wait] {
                                               wait->notify();
                                             }));
      wait->wait_notice();

      auto elapsed = std::chrono::steady_clock::now() - start;
      expect(elapsed > std::chrono::milliseconds(400));

      expect(dispatcher_test_access::detach(d, object_id));
      d.terminate();
    }

    std::cout << std::endl;
  };

  "dispatcher.preserve_the_order_of_entries"_test = [] {
    std::cout << "dispatcher.preserve_the_order_of_entries" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      std::string text;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(dispatcher_test_access::attach(d, object_id));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               text += "a";
                                             }));
      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               text += "b";
                                             }));
      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [&] {
                                               text += "c";
                                             }));

      auto wait = pqrs::make_thread_wait();
      expect(dispatcher_test_access::enqueue(d,
                                             object_id,
                                             [wait] {
                                               wait->notify();
                                             }));
      wait->wait_notice();

      expect(dispatcher_test_access::detach(d, object_id));
      d.terminate();

      expect(text == "abc");
    }
  };

  "dispatcher.execution_wrapper"_test = [] {
    std::cout << "dispatcher.execution_wrapper" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    auto wrapper_finished = pqrs::make_thread_wait();
    std::atomic<bool> inside_wrapper{false};
    std::atomic<bool> captured_resource_released_inside_wrapper{false};
    std::atomic<bool> exception_caught_inside_wrapper{false};
    std::atomic<size_t> wrapper_count{0};
    std::atomic<size_t> function_count{0};

    pqrs::dispatcher::dispatcher d(
        time_source,
        [&](const std::function<void()>& function) {
          inside_wrapper = true;

          try {
            function();
          } catch (const std::runtime_error&) {
            exception_caught_inside_wrapper = inside_wrapper.load();
          }

          inside_wrapper = false;

          ++wrapper_count;
          wrapper_finished->notify();
        });

    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(dispatcher_test_access::attach(d, object_id));

    auto captured_resource = std::shared_ptr<int>(
        new int(0),
        [&](int* p) {
          captured_resource_released_inside_wrapper = inside_wrapper.load();
          delete p;
        });

    expect(dispatcher_test_access::enqueue(d,
                                           object_id,
                                           [&, captured_resource] {
                                             expect(inside_wrapper.load());
                                             ++function_count;
                                             throw std::runtime_error("test");
                                           }));
    captured_resource.reset();

    wrapper_finished->wait_notice();

    expect(wrapper_count.load() == 1);
    expect(function_count.load() == 1);
    expect(!inside_wrapper.load());
    expect(captured_resource_released_inside_wrapper.load());
    expect(exception_caught_inside_wrapper.load());

    expect(dispatcher_test_access::detach(d, object_id));
    d.terminate();
  };

  "shared_dispatcher.execution_wrapper"_test = [] {
    std::cout << "shared_dispatcher.execution_wrapper" << std::endl;

    auto wrapper_finished = pqrs::make_thread_wait();
    std::atomic<bool> inside_wrapper{false};
    std::atomic<size_t> wrapper_count{0};
    std::atomic<size_t> function_count{0};

    pqrs::dispatcher::extra::initialize_shared_dispatcher(
        [&](const std::function<void()>& function) {
          inside_wrapper = true;
          function();
          inside_wrapper = false;

          ++wrapper_count;
          wrapper_finished->notify();
        });

    auto d = pqrs::dispatcher::extra::get_shared_dispatcher();
    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(dispatcher_test_access::attach(*d, object_id));

    expect(dispatcher_test_access::enqueue(*d,
                                           object_id,
                                           [&] {
                                             expect(inside_wrapper.load());
                                             ++function_count;
                                           }));

    wrapper_finished->wait_notice();

    expect(wrapper_count.load() == 1);
    expect(function_count.load() == 1);
    expect(!inside_wrapper.load());

    expect(dispatcher_test_access::detach(*d, object_id));
    pqrs::dispatcher::extra::terminate_shared_dispatcher();
  };

  "shared_dispatcher.terminate_allows_worker_to_get_dispatcher"_test = [] {
    pqrs::dispatcher::extra::detail::shared_dispatcher shared;
    shared.initialize();
    auto d = shared.get_dispatcher();
    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(dispatcher_test_access::attach(*d, object_id));

    auto started = pqrs::make_thread_wait();
    auto release = pqrs::make_thread_wait();
    std::atomic<bool> worker_finished{false};
    expect(dispatcher_test_access::enqueue(*d, object_id, [&] {
      started->notify();
      release->wait_notice();
      worker_finished = shared.get_dispatcher() == d;
      shared.initialize();
    }));
    started->wait_notice();

    std::thread terminate_thread([&] {
      shared.terminate();
    });
    while (dispatcher_test_access::attach(*d, pqrs::dispatcher::make_new_object_id())) {
      std::this_thread::yield();
    }
    release->notify();
    terminate_thread.join();

    expect(worker_finished.load());
    expect(shared.get_dispatcher() == nullptr);
    shared.initialize();
    expect(shared.get_dispatcher() != d);
    shared.terminate();
  };

  "dispatcher.concurrent_terminate"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(dispatcher_test_access::attach(d, object_id));

    std::latch worker_started(1);
    std::latch release_worker(1);
    std::latch callers_ready(2);
    std::atomic<bool> worker_finished{false};
    expect(dispatcher_test_access::enqueue(d, object_id, [&] {
      worker_started.count_down();
      release_worker.wait();
      worker_finished = true;
    }));
    worker_started.wait();

    auto terminate = [&] {
      callers_ready.arrive_and_wait();
      d.terminate();
    };
    std::thread first(terminate);
    std::thread second(terminate);

    while (dispatcher_test_access::attach(d, object_id)) {
      std::this_thread::yield();
    }
    release_worker.count_down();
    first.join();
    second.join();

    expect(worker_finished.load());
  };

  "dispatcher.only_active_worker_is_dispatcher_thread"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    pqrs::dispatcher::dispatcher d(time_source);
    pqrs::dispatcher::dispatcher other(time_source);
    auto object_id = pqrs::dispatcher::make_new_object_id();
    expect(dispatcher_test_access::attach(d, object_id));

    auto checked = pqrs::make_thread_wait();
    expect(dispatcher_test_access::enqueue(d, object_id, [&] {
      expect(d.dispatcher_thread());
      expect(!other.dispatcher_thread());
      checked->notify();
    }));
    checked->wait_notice();
    d.terminate();

    for (int i = 0; i < 16; ++i) {
      std::thread caller([&] {
        const auto on_dispatcher = d.dispatcher_thread();
        if (expect(!on_dispatcher)) {
          d.terminate();
        }
      });
      caller.join();
    }
  };

  "dispatcher.destructor_releases_pending_captures_before_state"_test = [] {
    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    auto object_id = pqrs::dispatcher::make_new_object_id();
    auto d = std::make_unique<pqrs::dispatcher::dispatcher>(time_source);
    expect(dispatcher_test_access::attach(*d, object_id));

    bool released = false;
    auto captured = std::shared_ptr<int>(new int, [&, dispatcher = d.get()](int* p) {
      released = dispatcher_test_access::attached(*dispatcher, object_id) && dispatcher_test_access::detach(*dispatcher, object_id);
      delete p;
    });
    expect(dispatcher_test_access::enqueue(*d, object_id, [captured] {}, pqrs::dispatcher::time_point(std::chrono::hours(1))));
    captured.reset();
    d->terminate();
    d.reset();

    expect(released);
  };

  "dispatcher.ignore_enqueue_after_terminate"_test = [] {
    std::cout << "dispatcher.ignore_enqueue_after_terminate" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(dispatcher_test_access::attach(d, object_id));

      d.terminate();

      auto result = dispatcher_test_access::enqueue(d,
                                                    object_id,
                                                    [&count] {
                                                      ++count;
                                                    });

      std::this_thread::sleep_for(std::chrono::milliseconds(100));

      expect(!result);
      expect(count == 0);
    }
  };

  "dispatcher.ignore_enqueue_after_detach"_test = [] {
    std::cout << "dispatcher.ignore_enqueue_after_detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      size_t count = 0;

      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id = pqrs::dispatcher::make_new_object_id();
      expect(dispatcher_test_access::attach(d, object_id));

      expect(dispatcher_test_access::detach(d, object_id));

      auto result = dispatcher_test_access::enqueue(d,
                                                    object_id,
                                                    [&count] {
                                                      ++count;
                                                    });

      std::this_thread::sleep_for(std::chrono::milliseconds(100));

      expect(!result);
      expect(count == 0);

      d.terminate();
    }
  };

  "dispatcher.ignore_attach_after_terminate"_test = [] {
    std::cout << "dispatcher.ignore_attach_after_terminate" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      pqrs::dispatcher::dispatcher d(time_source);

      d.terminate();

      auto object_id = pqrs::dispatcher::make_new_object_id();
      auto result = dispatcher_test_access::attach(d, object_id);

      expect(!result);
      expect(!dispatcher_test_access::attached(d, object_id));
    }
  };
}
