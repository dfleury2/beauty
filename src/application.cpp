#include <beauty/application.hpp>

#include <beauty/timer.hpp>
#include <beauty/utils.hpp>

#include "system_authorities.hpp"

#include <boost/asio.hpp>

#include <algorithm>
#include <iostream>
#include <memory>
#include <utility>

namespace {
// --------------------------------------------------------------------------
struct application_deleter
{
    void operator()(beauty::application* app) const
    {
        // The program ends with a call to exit() inside a handler: the workers, and maybe
        // the main thread, still use the application. Its memory is released by the system.
        if (app->ioc().get_executor().running_in_this_thread()) {
            app->stop(false);
            return;
        }

        delete app;
    }
};

std::once_flag flag;
std::unique_ptr<beauty::application, application_deleter> g_application;
}

namespace beauty {
// --------------------------------------------------------------------------
application::application() :
        _work(asio::make_work_guard(_ioc))
{
#if BEAUTY_ENABLE_OPENSSL
    _ssl_context.set_verify_mode(asio::ssl::verify_none);
#endif
}

// --------------------------------------------------------------------------
application::application(asio::io_context& ioc) :
        _ioc_external(&ioc),
        _work(asio::make_work_guard(*_ioc_external))
{
#if BEAUTY_ENABLE_OPENSSL
    _ssl_context.set_verify_mode(asio::ssl::verify_none);
#endif
}

#if BEAUTY_ENABLE_OPENSSL
// --------------------------------------------------------------------------
application::application(certificates&& c) :
        _work(asio::make_work_guard(_ioc)),
        _certificates(std::move(c))
{
    load_certificates(_ssl_context);
}

// --------------------------------------------------------------------------
application::application(asio::io_context& ioc, certificates&& c) :
        _ioc_external(&ioc),
        _work(asio::make_work_guard(*_ioc_external)),
        _certificates(std::move(c))
{
    load_certificates(_ssl_context);
}
#endif

// --------------------------------------------------------------------------
application::~application()
{
    stop(false);

    // The remaining timers use the io_context, they must be destroyed before it
    timers.clear();

    // Only when destroyed by a handler: a worker cannot wait for itself
    for (auto& worker : _threads) {
        worker.detach();
    }
}

// --------------------------------------------------------------------------
void
application::start(int concurrency)
{
    if (!is_ioc_owner()) {
        return;
    }

    std::unique_lock lock(_state_mutex);

    // Wait for the previous workers without the lock, their handlers may need it
    while (is_stopped() && !_threads.empty() && !is_worker()) {
        lock.unlock();
        wait_workers();
        lock.lock();
    }

    // Prevent to run twice
    if (is_started()) {
        return;
    }

    // Usually called by a handler: the last active thread will start the workers
    const int worker_count = std::max(1, concurrency);
    if (is_ending()) {
        _next_concurrency = worker_count;
        _state = State::started;
        _state_changed.notify_all();
        return;
    }

    if (is_stopped()) {
        // The application was started before, we need
        // to restart the ioc cleanly
        ioc().restart();
    }
    _state = State::started;
    _state_changed.notify_all();

    start_workers(worker_count);
}

// --------------------------------------------------------------------------
// Run the I/O service on the requested number of threads
// --------------------------------------------------------------------------
void
application::start_workers(int concurrency)
{
    for (int worker = 0; worker < concurrency; ++worker) {
        int id = ++_active_threads;
        _threads.emplace_back([this, id] {
            beauty::thread_set_name(_thread_name_prefix + std::to_string(id));

            for(;;) {
                try {
                    ioc().run();
                    break;
                }
                catch(const std::exception& ex) {
                    std::cout << "worker error: " << ex.what() << std::endl;
                }
                catch(...) {
                    std::cout << "worker error: unknown exception" << std::endl;
                }
            }

            end_active_thread();
        });
    }
}

// --------------------------------------------------------------------------
void
application::stop(bool reset)
{
    if (!is_ioc_owner()) {
        return;
    }

    // Destroyed after the unlock: the callbacks may own objects using the application
    std::vector<std::shared_ptr<timer>> stopped_timers;

    std::unique_lock lock(_state_mutex);
    if (is_stopped()) {
        // Maybe stopped by a handler, which did not wait
        lock.unlock();
        return wait_workers();
    }
    _state = State::stopped;
    _next_concurrency = 0;
    _state_changed.notify_all();

    if (reset) {
        // Before taking the list, see timer::rearm()
        ++timers_reset_count;

        // Take the timers out of the list, the I/O threads can still register new ones
        {
            const std::lock_guard timers_lock(timers_mutex);
            stopped_timers.swap(timers);
        }

        // Cancel them without holding the lock
        for (const auto& stopped_timer : stopped_timers) {
            stopped_timer->stop();
        }
    }

    ioc().stop();
    lock.unlock();

    wait_workers();
}

// --------------------------------------------------------------------------
void
application::wait_workers() const
{
    // A handler is run by a worker, it would wait for itself
    if (is_worker()) {
        return;
    }

    // Another thread may start the application again, with new workers
    std::unique_lock lock(_state_mutex);
    _state_changed.wait(lock, [this] { return !is_stopped() || _active_threads == 0; });
    if (!is_stopped()) {
        return;
    }

    // No more handler, only the end of the threads
    for (auto& worker : _threads) {
        worker.join();
    }
    _threads.clear();
}

// --------------------------------------------------------------------------
bool
application::end_active_thread()
{
    // Notified with the lock: the application may be destroyed just after
    const std::lock_guard lock(_state_mutex);
    --_active_threads;
    const bool is_started_again = _next_concurrency > 0;

    // The event loop can only be restarted once nobody uses it anymore
    if (is_started_again && _active_threads == 0) {
        // Only the end of the previous workers, this one cannot wait for itself
        const auto ended_workers = std::partition(_threads.begin(), _threads.end(),
            [](const std::thread& worker) { return worker.get_id() == std::this_thread::get_id(); });
        std::for_each(ended_workers, _threads.end(), [](std::thread& worker) { worker.join(); });
        _threads.erase(ended_workers, _threads.end());

        ioc().restart();
        start_workers(std::exchange(_next_concurrency, 0));
    }
    _state_changed.notify_all();

    return is_started_again;
}

// --------------------------------------------------------------------------
void
application::run()
{
    if (!is_ioc_owner()) return;

    // Again each time a handler stops then starts the application
    bool is_started_again = false;
    do {
        {
            // The event loop cannot be restarted while the previous handlers are running
            std::unique_lock lock(_state_mutex);
            if (!is_worker()) {
                _state_changed.wait(lock, [this] { return !is_ending(); });
            }

            if (is_stopped()) {
                if (is_started_again) {
                    return; // Stopped since then
                }
                ioc().restart();
            }
            _state = State::started;
            ++_active_threads;
            _state_changed.notify_all();
        }

        // Run
        try {
            ioc().run();
        }
        catch(...) {
            end_active_thread();
            throw;
        }
        is_started_again = end_active_thread();
    } while (is_started_again);
}

// --------------------------------------------------------------------------
void
application::wait() const
{
    if (!is_ioc_owner()) return;

    std::unique_lock lock(_state_mutex);
    _state_changed.wait(lock, [this] { return is_stopped(); });
    lock.unlock();

    wait_workers();
}

// --------------------------------------------------------------------------
void
application::post(std::function<void()> fct)
{
    boost::asio::post(ioc().get_executor(), std::move(fct));
}

// --------------------------------------------------------------------------
application&
application::Instance()
{
    std::call_once(flag, [] {
        g_application.reset(new application);
    });
    return *g_application;
}

#if BEAUTY_ENABLE_OPENSSL
// --------------------------------------------------------------------------
asio::ssl::context
application::make_ssl_context(asio::ssl::context::method method)
{
    asio::ssl::context context{method};

    // Only TLS 1.2 and later, the previous versions are not secure anymore
    context.set_options(asio::ssl::context::no_sslv2 | asio::ssl::context::no_sslv3
        | asio::ssl::context::no_tlsv1 | asio::ssl::context::no_tlsv1_1);

    return context;
}

// --------------------------------------------------------------------------
asio::ssl::context&
application::client_ssl_context()
{
    std::call_once(_client_ssl_context_flag, [this] {
        // The servers may ask for the certificate of the client
        if (_certificates) {
            load_certificates(_client_ssl_context);
        }

        load_system_authorities(_client_ssl_context);
        _client_ssl_context.set_verify_mode(asio::ssl::verify_peer);
    });

    return _client_ssl_context;
}

// --------------------------------------------------------------------------
void
application::load_certificates(asio::ssl::context& context)
{
    if (!_certificates->password.empty()) {
        context.set_password_callback(
            [pwd = _certificates->password](std::size_t, asio::ssl::context_base::password_purpose)
            {
                return pwd;
            });
    }

    auto options = asio::ssl::context::default_workarounds | asio::ssl::context::no_sslv2;
    if (!_certificates->temporary_dh.empty()) {
        options |= asio::ssl::context::single_dh_use;
    }

    context.set_options(options);

    if (!_certificates->certificat_chain.empty()) {
        context.use_certificate_chain(
                asio::buffer(
                        _certificates->certificat_chain.data(),
                        _certificates->certificat_chain.size()));
    }

    if (!_certificates->private_key.empty()) {
        context.use_private_key(
                asio::buffer(_certificates->private_key.data(), _certificates->private_key.size()),
                asio::ssl::context::file_format::pem);
    }

    if (!_certificates->temporary_dh.empty()) {
        context.use_tmp_dh(
                asio::buffer(_certificates->temporary_dh.data(), _certificates->temporary_dh.size()));
    }

    if (_certificates->certificat_chain.empty() || _certificates->private_key.empty()) {
        context.set_verify_mode(asio::ssl::verify_none);
    }
}

// --------------------------------------------------------------------------
application&
application::Instance(certificates&& c)
{
    std::call_once(flag, [cert = std::move(c)]() mutable {
        g_application.reset(new application(std::move(cert)));
    });
    return *g_application;
}
#endif

// --------------------------------------------------------------------------
void
start(int concurrency)
{
    application::Instance().start(concurrency);
}

// --------------------------------------------------------------------------
void
run()
{
    application::Instance().run();
}

// --------------------------------------------------------------------------
void
wait()
{
    application::Instance().wait();
}

// --------------------------------------------------------------------------
void
stop()
{
    application::Instance().stop();
}

// --------------------------------------------------------------------------
void
post(std::function<void()> fct)
{
    application::Instance().post(std::move(fct));
}

// --------------------------------------------------------------------------
bool is_started()
{
    return application::Instance().is_started();
}

}
