#pragma once

// (C) Copyright Takayama Fumihiko 2018.
// Distributed under the Boost Software License, Version 1.0.
// (See https://www.boost.org/LICENSE_1_0.txt)

// `pqrs::dispatcher::extra::dispatcher_client` can be used safely in a multi-threaded environment.

#include "../dispatcher.hpp"
#include "shared_dispatcher.hpp"
#include <memory>
#include <utility>

namespace pqrs::dispatcher::extra {
class dispatcher_client {
  friend class dispatcher_client_constructor_exception_guard;

public:
  virtual ~dispatcher_client() {
    if (auto d = weak_dispatcher_.lock()) {
      if (d->attached(object_id_)) {
        // The derived class must detach before its members are destroyed.
        abort();
      }
    }
  }

  // Returns false if the dispatcher is unavailable, terminating, already
  // terminated, or this client is no longer attached.
  bool enqueue_to_dispatcher(std::function<void()> function,
                             time_point when = dispatcher::when_immediately()) const {
    if (auto d = weak_dispatcher_.lock()) {
      return d->enqueue(object_id_, std::move(function), when);
    }

    return false;
  }

  time_point when_now() const {
    if (auto d = weak_dispatcher_.lock()) {
      if (auto s = d->lock_weak_time_source()) {
        return s->now();
      }
    }

    return dispatcher::when_immediately();
  }

  [[nodiscard]] bool attached() const {
    if (auto d = weak_dispatcher_.lock()) {
      return d->attached(object_id_);
    }
    return false;
  }

  [[nodiscard]] bool dispatcher_thread() const {
    if (auto d = weak_dispatcher_.lock()) {
      return d->dispatcher_thread();
    }
    return false;
  }

protected:
  // A snapshot of enqueue availability. A later enqueue can still fail.
  [[nodiscard]] bool can_enqueue_to_dispatcher() const {
    if (auto d = weak_dispatcher_.lock()) {
      return d->can_enqueue(object_id_);
    }
    return false;
  }

  explicit dispatcher_client(std::weak_ptr<dispatcher> weak_dispatcher = get_shared_dispatcher())
      : weak_dispatcher_(std::move(weak_dispatcher)) {
    if (auto d = weak_dispatcher_.lock()) {
      // `attach` may fail if the dispatcher is terminating or already terminated.
      d->attach(object_id_);
    }
  }

  // Call one of the detach_from_dispatcher overloads in the derived
  // destructor, before member destruction begins. If the derived class
  // exposes an earlier shutdown path, it must keep the client alive and
  // coordinate destruction with completion of that detach. A repeated
  // call may return while the first detach is still in progress.
  void detach_from_dispatcher() const {
    if (auto d = weak_dispatcher_.lock()) {
      d->detach(object_id_);
    }
  }

  // Returns true if cleanup ran to completion. A false result can still mean
  // that the client was detached, but its cleanup could not be scheduled.
  bool detach_from_dispatcher(std::function<void()> function) const {
    if (auto d = weak_dispatcher_.lock()) {
      return d->detach(object_id_, std::move(function));
    }
    return false;
  }

  // Registration stays with the dispatcher selected at construction.
  const std::weak_ptr<dispatcher> weak_dispatcher_;

private:
  object_id object_id_{make_new_object_id()};
};
} // namespace pqrs::dispatcher::extra
