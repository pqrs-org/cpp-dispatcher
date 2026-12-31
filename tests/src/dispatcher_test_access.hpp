#pragma once

#include <pqrs/dispatcher.hpp>

namespace pqrs::dispatcher::detail {
class dispatcher_test_access final {
public:
  static bool attach(dispatcher& d, const object_id& id) {
    return d.attach(id);
  }

  static bool attached(dispatcher& d, const object_id& id) {
    return d.attached(id);
  }

  static bool stopping(dispatcher& d) {
    std::lock_guard<std::mutex> lock(d.mutex_);
    return d.state_ != dispatcher::state::running;
  }

  static bool cleanup_queued(dispatcher& d) {
    std::lock_guard<std::mutex> lock(d.mutex_);
    return !d.cleanup_queue_.empty();
  }

  static bool detach(dispatcher& d, const object_id& id) {
    return d.detach(id);
  }

  static bool detach(dispatcher& d, const object_id& id, std::function<void()> cleanup) {
    return d.detach(id,
                    std::move(cleanup));
  }

  static bool enqueue(dispatcher& d,
                      const object_id& id,
                      std::function<void()> function,
                      time_point when = dispatcher::when_immediately()) {
    return d.enqueue(id,
                     std::move(function),
                     when);
  }
};
} // namespace pqrs::dispatcher::detail

using pqrs::dispatcher::detail::dispatcher_test_access;

template <typename T>
concept exposes_object_id_operations =
    requires(T& d,
             const pqrs::dispatcher::detail::object_id& id) { d.attach(id); } ||
    requires(T& d,
             const pqrs::dispatcher::detail::object_id& id) { d.attached(id); } ||
    requires(T& d,
             const pqrs::dispatcher::detail::object_id& id) { d.detach(id); } ||
    requires(T& d,
             const pqrs::dispatcher::detail::object_id& id) { d.detach(id, [] {}); } ||
    requires(T& d,
             const pqrs::dispatcher::detail::object_id& id) { d.enqueue(id, [] {}); };

static_assert(!exposes_object_id_operations<pqrs::dispatcher::dispatcher>);
