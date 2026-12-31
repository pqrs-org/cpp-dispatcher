#include <boost/ut.hpp>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <pqrs/dispatcher.hpp>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

extern char** environ;
namespace object_id_lifetime_test {
inline std::optional<pqrs::dispatcher::detail::object_id> global_id;
inline bool enabled{false};
struct late_allocation final {
  ~late_allocation() {
    if (enabled) {
      auto id = pqrs::dispatcher::detail::make_new_object_id();
      if (pqrs::dispatcher::detail::active_object_id_count() != 2) {
        std::abort();
      }
    }
  }
};
inline late_allocation allocate_during_exit;
inline void prepare() {
  global_id.emplace(pqrs::dispatcher::detail::make_new_object_id());
  enabled = true;
}
} // namespace object_id_lifetime_test

void run_object_id_test(const char* executable) {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "object_id.survives_global_destruction_and_late_allocation"_test = [&] {
    std::string command = std::filesystem::absolute(executable).string();
    std::string mode = "--object-id-exit";
    char* arguments[]{command.data(),
                      mode.data(),
                      nullptr};
    pid_t child{};
    expect(posix_spawn(&child,
                       command.c_str(),
                       nullptr,
                       nullptr,
                       arguments,
                       environ) == 0)
        << fatal;
    int status = 0;
    bool finished = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      if (waitpid(child,
                  &status,
                  WNOHANG) == child) {
        finished = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!finished) {
      kill(child,
           SIGKILL);
      waitpid(child,
              &status,
              0);
    }
    expect(finished);
    expect(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  };

  "object_id"_test = [] {
    std::cout << "object_id" << std::endl;

    auto active_object_id_count = pqrs::dispatcher::detail::active_object_id_count();
    int id1 = 0;

    {
      pqrs::dispatcher::detail::object_id object_id1(pqrs::dispatcher::detail::make_new_object_id());
      pqrs::dispatcher::detail::object_id object_id2(pqrs::dispatcher::detail::make_new_object_id());

      id1 = object_id1.get();

      expect(object_id2.get() == id1 + 1);
      expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count + 2);
    }

    expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count);

    {
      pqrs::dispatcher::detail::object_id object_id3(pqrs::dispatcher::detail::make_new_object_id());
      pqrs::dispatcher::detail::object_id object_id4(pqrs::dispatcher::detail::make_new_object_id());

      expect(object_id3.get() == id1 + 2);
      expect(object_id4.get() == id1 + 3);
      expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count + 2);
    }
  };

  "object_id.move"_test = [] {
    std::cout << "object_id.move" << std::endl;

    auto active_object_id_count = pqrs::dispatcher::detail::active_object_id_count();

    {
      auto object_id1 = pqrs::dispatcher::detail::make_new_object_id();
      auto value = object_id1.get();

      {
        pqrs::dispatcher::detail::object_id object_id2(std::move(object_id1));

        expect(object_id2.get() == value);
        expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count + 1);
      }

      expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count);
    }

    expect(pqrs::dispatcher::detail::active_object_id_count() == active_object_id_count);
  };
}
