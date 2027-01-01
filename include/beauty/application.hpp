#pragma once

#include <beauty/certificate.hpp>
#include <beauty/export.hpp>

#include <boost/asio.hpp>

#if BEAUTY_ENABLE_OPENSSL
#include <boost/asio/ssl.hpp>
#endif

#include <vector>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <optional>
#include <atomic>

namespace asio = boost::asio;

namespace beauty {
class timer;

// --------------------------------------------------------------------------
class BEAUTY_EXPORT application {
public:
    application();
    explicit application(asio::io_context& ioc);

#if BEAUTY_ENABLE_OPENSSL
    explicit application(certificates&& c);
    application(asio::io_context& ioc, certificates&& c);
#endif

    // Never destroy an application inside one of its handlers: its thread still uses it afterwards.
    // The global one, see Instance(), allows a handler to call exit().
    ~application();

    application(const application&) = delete;
    application& operator=(const application&) = delete;
    application(application&&) = delete;
    application& operator=(application&&) = delete;

    // Start the thread pool, running the event loop, not blocking. When a handler starts the
    // application again after a stop, the other handlers wait for the end of the running ones.
    void start(int concurrency = 1);

    bool is_started() const { return _state == State::started; }
    bool is_stopped() const { return _state == State::stopped; }

    // Stop the event loop, reset wil cancel all current operations (timers).
    // Wait for the end of the running handlers, except when called from one of them.
    void stop(bool reset = true);

    // Run the event loop in the current thread, blocking. An exception of a handler ends it.
    void run();

    // Wait for the application to be stopped, blocking
    void wait() const;

    void post(std::function<void()>);

    asio::io_context& ioc() { return is_ioc_owner() ? _ioc: *_ioc_external; }
    bool is_ioc_owner() const noexcept { return !_ioc_external; }

#if BEAUTY_ENABLE_OPENSSL
    // Used by the servers
    asio::ssl::context& ssl_context() { return _ssl_context; }

    // Used by the clients: only the servers with a certificate signed by an authority of the
    // system are accepted. Must be configured before the first request:
    //  - load_verify_file() to accept another authority, or a self-signed certificate
    //  - set_verify_mode(asio::ssl::verify_none) to accept any server, without any security
    asio::ssl::context& client_ssl_context();
#endif
    bool is_ssl_activated() const {
#if BEAUTY_ENABLE_OPENSSL
        return (bool)_certificates;
#else
        return false;
#endif
    }

    // Sets thread name prefix for threads started by start().
    // Only has effect before start() is called.
    void set_thread_name_prefix(const std::string& prefix) { _thread_name_prefix = prefix; }

    static application& Instance();
#if BEAUTY_ENABLE_OPENSSL
    static application& Instance(certificates&& c);
#endif

    std::vector<std::shared_ptr<timer>> timers;
        // Need for cancellation, to be improved...
    std::mutex timers_mutex;
        // Protects timers: they can be started from any thread
    std::atomic<std::size_t> timers_reset_count{0};
        // Changed when stop() cancels the timers, for those running their callback

private:
    bool is_worker() const { return _work.get_executor().running_in_this_thread(); }
    bool is_ending() const { return _active_threads > 0 && (is_stopped() || _next_concurrency > 0); }
    void wait_workers() const;
    void start_workers(int concurrency);
    bool end_active_thread(); // True if the event loop is started again

private:
    asio::io_context            _ioc;
    asio::io_context*           _ioc_external{nullptr};
    asio::executor_work_guard<asio::io_context::executor_type> _work;
#if BEAUTY_ENABLE_OPENSSL
    static asio::ssl::context make_ssl_context(asio::ssl::context::method method);

    asio::ssl::context          _ssl_context{make_ssl_context(asio::ssl::context::tls_server)};
    asio::ssl::context          _client_ssl_context{make_ssl_context(asio::ssl::context::tls_client)};
    std::once_flag              _client_ssl_context_flag; // Initialized when needed
    void load_certificates(asio::ssl::context& context);
    std::optional<certificates> _certificates;
#endif

    // Ended by wait_workers(), which is also called by wait() const
    mutable std::vector<std::thread> _threads;

    enum class State { waiting, started, stopped };
    std::atomic<State> _state{State::waiting}; // Three State allows a good ioc.restart
    mutable std::mutex _state_mutex; // Protects the members below, _threads and the changes of state.
                                     // Never held to wait for a handler.
    mutable std::condition_variable _state_changed;
    int                _active_threads{0}; // Threads of start() and run() which may still run a handler
    int                _next_concurrency{0}; // Workers to start once the active threads are ended, if any

    std::string _thread_name_prefix = "beauty:wkr_";
};

// --------------------------------------------------------------------------
// Singleton direct access
// --------------------------------------------------------------------------
BEAUTY_EXPORT void start(int concurrency = 1);
BEAUTY_EXPORT bool is_started();
BEAUTY_EXPORT void run();
BEAUTY_EXPORT void wait();
BEAUTY_EXPORT void stop();
BEAUTY_EXPORT void post(std::function<void()>);
}
