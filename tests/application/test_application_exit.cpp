#include <beauty/application.hpp>

#include <chrono>
#include <cstdlib>
#include <thread>

// --------------------------------------------------------------------------
// The program ends inside a handler, which destroys the global application while
// the main thread still waits for it. Not a doctest one: it needs its own process,
// and must not be blocked (see the timeout of the test).
// --------------------------------------------------------------------------
int
main()
{
    constexpr int worker_count = 2;

    beauty::start(worker_count);
    beauty::post([] {
        constexpr auto main_wait_duration = std::chrono::milliseconds(100);

        // Let the main thread call wait()
        std::this_thread::sleep_for(main_wait_duration);
        std::exit(EXIT_SUCCESS);
    });
    beauty::wait();

    // Never reached, the program is already ended
    return EXIT_FAILURE;
}
