#include "debounced_task_test.hpp"
#include "dispatcher_client_constructor_exception_guard_test.hpp"
#include "dispatcher_detach_test.hpp"
#include "dispatcher_recursive_test.hpp"
#include "dispatcher_test.hpp"
#include "dispatcher_when_test.hpp"
#include "hardware_time_source_test.hpp"
#include "object_id_test.hpp"
#include "timer_test.hpp"
#include <string_view>

int main(int argc, char* argv[]) {
  if (argc == 2 && std::string_view(argv[1]) == "--shared-dispatcher-exit") {
    pqrs::dispatcher::extra::initialize_shared_dispatcher();
    return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--object-id-exit") {
    object_id_lifetime_test::prepare();
    return 0;
  }

  run_dispatcher_client_constructor_exception_guard_test();
  run_dispatcher_detach_test();
  run_dispatcher_recursive_test();
  run_dispatcher_test();
  run_dispatcher_when_test();
  run_hardware_time_source_test();
  run_object_id_test(argv[0]);
  run_debounced_task_test();
  run_timer_test();
  return 0;
}
