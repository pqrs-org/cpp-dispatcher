#include "dispatcher_test_access.hpp"
#include "test_wait.hpp"
#include <atomic>
#include <boost/ut.hpp>
#include <future>
#include <iostream>
#include <latch>
#include <pqrs/dispatcher.hpp>

namespace dispatcher_when_test {
class callback_time_source final : public pqrs::dispatcher::time_source {
public:
  explicit callback_time_source(std::function<pqrs::dispatcher::time_point()> callback)
      : callback_(std::move(callback)) {
  }

  pqrs::dispatcher::time_point now() override {
    return callback_();
  }

private:
  std::function<pqrs::dispatcher::time_point()> callback_;
};
} // namespace dispatcher_when_test

void run_dispatcher_when_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "dispatcher.invoke_during_clock_sample"_test = [] {
    using namespace std::chrono_literals;
    namespace dispatcher = pqrs::dispatcher;
    const auto deadline = dispatcher::time_point(1h);
    std::latch sampled(1);
    std::latch resume(1);
    bool first_sample = true;
    auto source = std::make_shared<dispatcher_when_test::callback_time_source>([&] {
      if (std::exchange(first_sample,
                        false)) {
        sampled.count_down();
        resume.wait();
        return dispatcher::time_point{};
      }
      return deadline;
    });

    std::promise<void> ran;
    auto result = ran.get_future();
    dispatcher::dispatcher d(source);
    auto id = dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          id));
    expect(dispatcher_test_access::enqueue(d,
                                           id, [&] {
                                             ran.set_value();
                                           },
                                           deadline));

    sampled.wait();
    d.invoke();
    resume.count_down();

    expect(result.wait_for(2s) == std::future_status::ready);
    expect(dispatcher_test_access::detach(d,
                                          id));
    d.terminate();
  };

  "dispatcher.clock_can_reenter_dispatcher"_test = [] {
    using namespace std::chrono_literals;
    namespace dispatcher = pqrs::dispatcher;
    const auto deadline = dispatcher::time_point(1h);
    const auto nested_id = dispatcher::detail::make_new_object_id();
    dispatcher::dispatcher* dispatcher_ptr = nullptr;
    std::atomic<bool> attach_once{true};
    auto source = std::make_shared<dispatcher_when_test::callback_time_source>([&] {
      if (attach_once.exchange(false)) {
        expect(dispatcher_test_access::attach(*dispatcher_ptr,
                                              nested_id));
      }
      return deadline;
    });
    dispatcher::dispatcher d(source);
    // The worker cannot sample the clock until work is enqueued below.
    dispatcher_ptr = &d;

    std::promise<void> ran;
    auto result = ran.get_future();
    auto id = dispatcher::detail::make_new_object_id();
    expect(dispatcher_test_access::attach(d,
                                          id));
    expect(dispatcher_test_access::enqueue(d,
                                           id, [&] {
                                             ran.set_value();
                                           },
                                           deadline));
    expect(result.wait_for(2s) == std::future_status::ready);
    expect(dispatcher_test_access::attached(d,
                                            nested_id));
    expect(dispatcher_test_access::detach(d,
                                          nested_id));
    expect(dispatcher_test_access::detach(d,
                                          id));
    d.terminate();
  };

  "dispatcher.when"_test = [] {
    std::cout << "dispatcher.when" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      std::string string;

      {
        pqrs::dispatcher::dispatcher d(time_source);

        auto object_id = pqrs::dispatcher::detail::make_new_object_id();
        expect(dispatcher_test_access::attach(d,
                                              object_id));

        time_source->set_now(pqrs::dispatcher::time_point(std::chrono::milliseconds(0)));

        expect(dispatcher_test_access::enqueue(d,
                                               object_id,
                                               [&string] {
                                                 string += "a";
                                               }));

        expect(dispatcher_test_access::enqueue(d,
                                               object_id,
                                               [&string] {
                                                 string += "b";
                                               }));

        auto wait_c = make_test_wait();
        expect(dispatcher_test_access::enqueue(d,
                                               object_id, [&string, wait_c] {
                                                 string += "c";
                                                 wait_c->notify();
                                               },
                                               pqrs::dispatcher::time_point(std::chrono::milliseconds(500))));

        auto wait_d = make_test_wait();
        expect(dispatcher_test_access::enqueue(d,
                                               object_id,
                                               [&string, wait_d] {
                                                 string += "d";
                                                 wait_d->notify();
                                               }));

        wait_d->wait_notice();
        expect(string == "abd");

        // Enqueue new entry while dispatcher is waiting.

        expect(dispatcher_test_access::enqueue(d,
                                               object_id, [&string] {
                                                 string += "e";
                                               },
                                               pqrs::dispatcher::time_point(std::chrono::milliseconds(100))));

        auto wait_f = make_test_wait();
        expect(dispatcher_test_access::enqueue(d,
                                               object_id, [&string, wait_f] {
                                                 string += "f";
                                                 wait_f->notify();
                                               },
                                               pqrs::dispatcher::time_point(std::chrono::milliseconds(200))));

        auto wait_g = make_test_wait();
        expect(dispatcher_test_access::enqueue(d,
                                               object_id, [&string, wait_g] {
                                                 string += "g";
                                                 wait_g->notify();
                                               },
                                               pqrs::dispatcher::time_point(std::chrono::milliseconds(600))));

        time_source->set_now(pqrs::dispatcher::time_point(std::chrono::milliseconds(200)));
        d.invoke();

        wait_f->wait_notice();
        expect(string == "abdef");

        time_source->set_now(pqrs::dispatcher::time_point(std::chrono::milliseconds(499)));
        d.invoke();

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        expect(string == "abdef");

        time_source->set_now(pqrs::dispatcher::time_point(std::chrono::milliseconds(500)));
        d.invoke();

        wait_c->wait_notice();
        expect(string == "abdefc");

        time_source->set_now(pqrs::dispatcher::time_point(std::chrono::milliseconds(600)));
        d.invoke();

        wait_g->wait_notice();
        expect(string == "abdefcg");

        expect(dispatcher_test_access::detach(d,
                                              object_id));
        d.terminate();
      }
    }
  };
}
