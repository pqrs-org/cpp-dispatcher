#include "dispatcher_test_access.hpp"
#include <boost/ut.hpp>
#include <iostream>
#include <pqrs/dispatcher.hpp>

namespace {
class recursive_detach_test final : public pqrs::dispatcher::dispatcher_client {
public:
  recursive_detach_test(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher)
      : dispatcher_client(weak_dispatcher) {
  }

  ~recursive_detach_test() override {
    detach_from_dispatcher([] {
    });
  }

  void f() {
    boost::ut::expect(enqueue_to_dispatcher([this] {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));

      detach_from_dispatcher([] {
      });
    }));
  }
};

class detach_from_dispatcher_test final : public pqrs::dispatcher::dispatcher_client {
public:
  detach_from_dispatcher_test(std::weak_ptr<pqrs::dispatcher::dispatcher> weak_dispatcher,
                              bool& cleanup_ran,
                              bool& cleanup_in_dispatcher_thread)
      : dispatcher_client(weak_dispatcher),
        cleanup_ran_(cleanup_ran),
        cleanup_in_dispatcher_thread_(cleanup_in_dispatcher_thread) {
  }

  void run_detach_in_dispatcher_thread() {
    boost::ut::expect(enqueue_to_dispatcher([this] {
      detach_from_dispatcher([this] {
        cleanup_in_dispatcher_thread_ = dispatcher_thread();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        cleanup_ran_ = true;
      });

      boost::ut::expect(cleanup_ran_);
    }));
  }

private:
  bool& cleanup_ran_;
  bool& cleanup_in_dispatcher_thread_;
};

void dispatcher_recursive_function(pqrs::dispatcher::dispatcher& d,
                                   const pqrs::dispatcher::detail::object_id& id,
                                   size_t& count) {
  ++count;
  if (count < 5) {
    boost::ut::expect(dispatcher_test_access::enqueue(d,
                                                      id,
                                                      [&d, &id, &count] {
                                                        dispatcher_recursive_function(d,
                                                                                      id,
                                                                                      count);
                                                      }));
  } else if (count == 5) {
    boost::ut::expect(dispatcher_test_access::enqueue(d,
                                                      id,
                                                      [] {
                                                        std::cout << "dispatcher_recursive_function finished" << std::endl;
                                                      }));
  }
}

class dispatcher_recursive_class final {
public:
  dispatcher_recursive_class(size_t& count)
      : count_(count),
        object_id_(pqrs::dispatcher::detail::make_new_object_id()) {
    time_source_ = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    dispatcher_ = std::make_unique<pqrs::dispatcher::dispatcher>(time_source_);

    boost::ut::expect(dispatcher_test_access::attach(*dispatcher_,
                                                     object_id_));
  }

  ~dispatcher_recursive_class() {
    boost::ut::expect(dispatcher_test_access::detach(*dispatcher_,
                                                     object_id_));
    dispatcher_->terminate();
    dispatcher_.reset();
  }

  void enqueue() {
    boost::ut::expect(dispatcher_test_access::enqueue(*dispatcher_,
                                                      object_id_,
                                                      [this] {
                                                        boost::ut::expect(dispatcher_test_access::enqueue(*dispatcher_,
                                                                                                          object_id_,
                                                                                                          [this] {
                                                                                                            ++count_;
                                                                                                            std::cout << "dispatcher_recursive_class finished" << std::endl;
                                                                                                          }));
                                                      }));
  }

private:
  size_t& count_;

  std::shared_ptr<pqrs::dispatcher::pseudo_time_source> time_source_;
  std::unique_ptr<pqrs::dispatcher::dispatcher> dispatcher_;
  pqrs::dispatcher::detail::object_id object_id_;
};
} // namespace

void run_dispatcher_recursive_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "dispatcher.recursive_detach"_test = [] {
    std::cout << "dispatcher.recursive_detach" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      auto d = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);

      std::vector<std::unique_ptr<recursive_detach_test>> objects;
      for (int i = 0; i < 10; ++i) {
        objects.push_back(std::make_unique<recursive_detach_test>(d));
        objects.back()->f();
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(500));

      objects.clear();

      d->terminate();
    }
  };

  "dispatcher_client.detach_from_dispatcher waits cleanup in dispatcher thread"_test = [] {
    std::cout << "dispatcher_client.detach_from_dispatcher waits cleanup in dispatcher thread" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      bool cleanup_ran = false;
      bool cleanup_in_dispatcher_thread = false;

      auto d = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);
      auto t = std::make_unique<detach_from_dispatcher_test>(d,
                                                             cleanup_ran,
                                                             cleanup_in_dispatcher_thread);

      t->run_detach_in_dispatcher_thread();

      std::this_thread::sleep_for(std::chrono::milliseconds(300));

      expect(cleanup_ran);
      expect(cleanup_in_dispatcher_thread);

      t.reset();
      d->terminate();
    }
  };

  "dispatcher.detach_recursive"_test = [] {
    std::cout << "dispatcher.detach_recursive" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    {
      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id1 = pqrs::dispatcher::detail::make_new_object_id();
      auto object_id2 = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id1));
      expect(dispatcher_test_access::attach(d,
                                            object_id2));

      dispatcher_test_access::detach(d,
                                     object_id1, [&] {
                                       expect(dispatcher_test_access::detach(d,
                                                                             object_id2));
                                     });

      d.terminate();
    }

    // Call `detach` in the queued function.

    {
      pqrs::dispatcher::dispatcher d(time_source);

      auto object_id1 = pqrs::dispatcher::detail::make_new_object_id();
      auto object_id2 = pqrs::dispatcher::detail::make_new_object_id();
      auto object_id3 = pqrs::dispatcher::detail::make_new_object_id();
      expect(dispatcher_test_access::attach(d,
                                            object_id1));
      expect(dispatcher_test_access::attach(d,
                                            object_id2));
      expect(dispatcher_test_access::attach(d,
                                            object_id3));

      expect(dispatcher_test_access::enqueue(d,
                                             object_id3,
                                             [&] {
                                               std::this_thread::sleep_for(std::chrono::milliseconds(100));

                                               expect(dispatcher_test_access::detach(d,
                                                                                     object_id2));
                                             }));

      std::this_thread::sleep_for(std::chrono::milliseconds(500));

      expect(dispatcher_test_access::detach(d,
                                            object_id1));
      expect(dispatcher_test_access::detach(d,
                                            object_id3));

      d.terminate();
    }
  };

  "dispatcher.recursive"_test = [] {
    std::cout << "dispatcher.recursive" << std::endl;

    auto time_source = std::make_shared<pqrs::dispatcher::pseudo_time_source>();

    // Call `enqueue` in dispatcher's thread.

    {
      size_t count = 0;

      {
        pqrs::dispatcher::dispatcher d(time_source);

        auto object_id = pqrs::dispatcher::detail::make_new_object_id();
        expect(dispatcher_test_access::attach(d,
                                              object_id));

        expect(dispatcher_test_access::enqueue(d,
                                               object_id,
                                               [&] {
                                                 dispatcher_recursive_function(d,
                                                                               object_id,
                                                                               count);
                                               }));

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        expect(dispatcher_test_access::detach(d,
                                              object_id));
        d.terminate();
      }

      expect(count == 5);
    }

    {
      size_t count = 0;

      {
        dispatcher_recursive_class dispatcher_recursive_class(count);

        dispatcher_recursive_class.enqueue();

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }

      expect(count == 1);
    }
  };
}
