#include "test_wait.hpp"
#include <boost/ut.hpp>
#include <iostream>
#include <pqrs/dispatcher.hpp>

namespace {
class timer_test final : public pqrs::dispatcher::dispatcher_client {
public:
  timer_test(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
             size_t& count,
             std::chrono::milliseconds duration,
             std::function<void()> function,
             bool start_on_construct = true)
      : dispatcher_client(weak_dispatcher),
        count_(count),
        timer_(*this) {
    if (start_on_construct) {
      start(duration,
            function);
    }
  }

  ~timer_test() override {
    timer_.stop();

    detach_from_dispatcher([] {
    });
  }

  void stop() {
    timer_.stop();
  }

  void start(std::chrono::milliseconds duration,
             std::function<void()> function) {
    timer_.start(
        [this, function] {
          ++count_;
          function();
        },
        duration);
  }

  void start_empty(std::chrono::milliseconds duration) {
    timer_.start({},
                 duration);
  }

  bool enabled() const {
    return timer_.enabled();
  }

  void set_interval(pqrs::dispatcher::duration interval) {
    timer_.set_interval(interval);
  }

  void wait_at(pqrs::dispatcher::time_point when) {
    auto done = make_test_wait();
    auto enqueued = enqueue_to_dispatcher([done] {
      done->notify();
    },
                                          when);
    boost::ut::expect(enqueued);
    if (enqueued) {
      done->wait_notice();
    }
  }

private:
  size_t& count_;
  pqrs::dispatcher::extra::timer timer_;
};
} // namespace

void run_timer_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;
  using namespace std::chrono_literals;

  "dispatcher.timer stops for an empty function"_test = [] {
    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    auto d = std::make_shared<dispatcher::dispatcher>(clock);
    size_t calls = 0;
    timer_test t(d,
                 calls,
                 5ms, [] {},
                 false);

    auto fired = make_test_wait();
    t.start(5ms, [fired] {
      fired->notify();
    });
    fired->wait_notice();
    expect(t.enabled());
    expect(calls == 1u);

    t.start_empty(5ms);
    expect(!t.enabled());
    t.wait_at(dispatcher::time_point(10ms));

    clock->set_now(dispatcher::time_point(100ms));
    d->invoke();
    t.wait_at(dispatcher::time_point(100ms));
    expect(calls == 1u);
  };

  "dispatcher.timer stores interval while stopped"_test = [] {
    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    std::atomic<unsigned int> worker_calls{0};
    auto d = std::make_shared<dispatcher::dispatcher>(clock, [&](const std::function<void()>& function) {
      ++worker_calls;
      function();
    });
    size_t calls = 0;
    timer_test t(d,
                 calls,
                 1ms, [] {},
                 false);

    t.set_interval(1ms);
    t.wait_at(dispatcher::time_point(10ms));
    const auto calls_before_advancing = worker_calls.load();
    clock->set_now(dispatcher::time_point(20ms));
    t.wait_at(dispatcher::time_point(20ms));
    expect(worker_calls.load() == calls_before_advancing + 1u);
    expect(!t.enabled());
    expect(calls == 0u);

    auto fired = make_test_wait();
    t.start(5ms, [fired] {
      fired->notify();
    });
    fired->wait_notice();
    expect(t.enabled());
    expect(calls == 1u);
  };

  "dispatcher.timer stops for nonpositive intervals"_test = [] {
    namespace dispatcher = pqrs::dispatcher;
    for (auto interval : {0ms,
                          -1ms}) {
      auto clock = std::make_shared<dispatcher::pseudo_time_source>();
      clock->set_now(dispatcher::time_point(10ms));
      auto d = std::make_shared<dispatcher::dispatcher>(clock);
      size_t calls = 0;
      auto fired = make_test_wait();
      {
        timer_test t(d,
                     calls,
                     100ms, [fired] {
                       fired->notify();
                     });
        fired->wait_notice();

        t.set_interval(interval);
        expect(!t.enabled());
        t.start(interval, [] {});
        expect(!t.enabled());

        t.wait_at(dispatcher::time_point(10ms));
      }
      d->terminate();
      expect(calls == 1u);
    }
  };

  "dispatcher.timer interval change cancels a pending periodic callback"_test = [] {
    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    auto periodic_selected = make_test_wait();
    auto resume_periodic = make_test_wait();
    unsigned int worker_calls = 0;
    auto d = std::make_shared<dispatcher::dispatcher>(clock, [&](const std::function<void()>& function) {
      // The start command and initial callback run before the first tick.
      if (++worker_calls == 3) {
        periodic_selected->notify();
        resume_periodic->wait_notice();
      }
      function();
    });

    size_t calls = 0;
    auto fired = make_test_wait();
    timer_test t(d,
                 calls,
                 5ms, [fired] {
                   fired->notify();
                 });
    fired->wait_notice();

    clock->set_now(dispatcher::time_point(15ms));
    d->invoke();
    periodic_selected->wait_notice();
    t.set_interval(100ms);
    resume_periodic->notify();
    t.wait_at(dispatcher::time_point(15ms));
    expect(calls == 1u);

    clock->set_now(dispatcher::time_point(114ms));
    t.wait_at(dispatcher::time_point(114ms));
    expect(calls == 1u);

    clock->set_now(dispatcher::time_point(115ms));
    t.wait_at(dispatcher::time_point(115ms));
    expect(calls == 2u);
  };

  "dispatcher.timer"_test = [] {
    std::cout << "dispatcher.timer" << std::endl;

    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    auto d = std::make_shared<dispatcher::dispatcher>(clock);
    size_t count = 0;
    auto t = std::make_unique<timer_test>(d,
                                          count,
                                          100ms, [] {},
                                          false);

    t->start(100ms, [] {});
    expect(t->enabled());
    t->wait_at(dispatcher::time_point(10ms));
    expect(count == 1u);

    for (auto now : {110ms,
                     210ms,
                     310ms}) {
      clock->set_now(dispatcher::time_point(now));
      d->invoke();
      t->wait_at(dispatcher::time_point(now));
    }
    expect(count == 4u);

    t->stop();
    expect(!t->enabled());
    t->wait_at(dispatcher::time_point(310ms));
    clock->set_now(dispatcher::time_point(410ms));
    d->invoke();
    t->wait_at(dispatcher::time_point(410ms));
    expect(count == 4u);

    t.reset();
    d->terminate();
  };

  "dispatcher.timer (destroy timer itself in callback)"_test = [] {
    std::cout << "dispatcher.timer (destroy timer itself in callback)" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::hardware_time_source>();
    auto d = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);
    size_t count = 0;
    auto start_returned = make_test_wait();
    auto destroyed = make_test_wait();
    auto t = std::make_shared<timer_test>(d,
                                          count,
                                          std::chrono::milliseconds(100), [] {},
                                          false);

    t->start(std::chrono::milliseconds(100), [&] {
      start_returned->wait_notice();
      t.reset();
      destroyed->notify();
    });
    start_returned->notify();
    destroyed->wait_notice();

    d->terminate();
    expect(count == 1_i);
  };

  "dispatcher.timer can release its owner when replacing a callback"_test = [] {
    namespace dispatcher = pqrs::dispatcher;
    for (bool restart : {false,
                         true}) {
      auto clock = std::make_shared<dispatcher::pseudo_time_source>();
      auto d = std::make_shared<dispatcher::dispatcher>(clock);
      size_t calls = 0;
      size_t control_calls = 0;
      timer_test control(d,
                         control_calls,
                         1h, [] {},
                         false);
      auto timer = std::make_shared<timer_test>(d,
                                                calls,
                                                1h, [] {},
                                                false);
      auto weak_timer = std::weak_ptr(timer);

      auto fired = make_test_wait();
      timer->start(1h, [timer, fired] {
        fired->notify();
      });
      fired->wait_notice();

      auto blocked = make_test_wait();
      auto release = make_test_wait();
      expect(control.enqueue_to_dispatcher([blocked, release] {
        blocked->notify();
        release->wait_notice();
      }));
      blocked->wait_notice();

      if (restart) {
        timer->start(1h, [] {});
      } else {
        timer->stop();
      }
      timer.reset();
      expect(!weak_timer.expired());

      auto drained = make_test_wait();
      expect(control.enqueue_to_dispatcher([drained] {
        drained->notify();
      }));
      release->notify();
      drained->wait_notice();

      expect(weak_timer.expired());
      expect(calls == 1u);
    }
  };

  "dispatcher.timer (stop timer immediately)"_test = [] {
    std::cout << "dispatcher.timer (stop timer immediately)" << std::endl;

    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    auto d = std::make_shared<dispatcher::dispatcher>(clock);
    size_t count = 0;
    auto t = std::make_unique<timer_test>(d,
                                          count,
                                          100ms, [] {},
                                          false);

    t->start(100ms, [] {});
    t->stop();
    t->wait_at(dispatcher::time_point(10ms));
    expect(count == 1_i);

    clock->set_now(dispatcher::time_point(110ms));
    d->invoke();
    t->wait_at(dispatcher::time_point(110ms));
    expect(count == 1_i);

    t.reset();
    d->terminate();
  };

  "dispatcher.timer (set_interval)"_test = [] {
    std::cout << "dispatcher.timer (set_interval)" << std::endl;

    namespace dispatcher = pqrs::dispatcher;
    auto clock = std::make_shared<dispatcher::pseudo_time_source>();
    clock->set_now(dispatcher::time_point(10ms));
    auto d = std::make_shared<dispatcher::dispatcher>(clock);
    size_t count = 0;
    auto t = std::make_unique<timer_test>(d,
                                          count,
                                          10s, [] {},
                                          false);

    t->start(10s, [] {});
    t->wait_at(dispatcher::time_point(10ms));
    expect(count == 1_i);

    t->set_interval(100ms);
    t->wait_at(dispatcher::time_point(10ms));
    for (auto now : {110ms,
                     210ms,
                     310ms}) {
      clock->set_now(dispatcher::time_point(now));
      d->invoke();
      t->wait_at(dispatcher::time_point(now));
    }
    expect(count == 4u);

    t->stop();
    t->wait_at(dispatcher::time_point(310ms));
    clock->set_now(dispatcher::time_point(10010ms));
    d->invoke();
    t->wait_at(dispatcher::time_point(10010ms));
    expect(count == 4u);

    t.reset();
    d->terminate();
  };

  "dispatcher.timer (ignore start after terminate)"_test = [] {
    std::cout << "dispatcher.timer (ignore start after terminate)" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::hardware_time_source>();

    {
      size_t count = 0;

      auto d = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);

      d->terminate();

      auto t = std::make_shared<timer_test>(d,
                                            count,
                                            std::chrono::milliseconds(100), [] {},
                                            false);

      t->start(std::chrono::milliseconds(100), [] {});

      expect(!t->enabled());
      expect(count == 0_ul);
    }
  };
}
