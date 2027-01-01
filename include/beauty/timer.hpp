#pragma once

#include <beauty/application.hpp>
#include <beauty/export.hpp>

#include <boost/asio.hpp>

#include <chrono>
#include <memory>
#include <mutex>
#include <functional>

namespace beauty
{
using duration = std::chrono::steady_clock::duration;
using timer_cb = std::function<bool()>;

// Not through an int: in milliseconds, it only holds 24 days
inline duration to_duration(double seconds)
{
    return std::chrono::duration_cast<duration>(std::chrono::duration<double>(seconds));
}

// --------------------------------------------------------------------------
class BEAUTY_EXPORT timer : public std::enable_shared_from_this<timer>
{
public:
    template<typename Callback>
    timer(const beauty::duration& d, Callback&& cb, bool repeat = false) :
        timer(beauty::application::Instance(), d, std::forward<Callback>(cb), repeat)
    {}

    // The application must live longer than the timer
    template<typename Callback>
    timer(beauty::application& app, const beauty::duration& d, Callback&& cb, bool repeat = false) :
        _app(app),
        _timer(_app.ioc()),
        _duration(d),
        _repeat(repeat)
    {
        if constexpr(std::is_same_v<decltype(cb()), bool>) {
            _cb = std::forward<Callback>(cb);
        } else {
            _cb = [c = std::forward<Callback>(cb), repeat]() {
                    c();
                    return repeat;
               };
        }
    }

    void start();
    void stop();

private:
    void check_application();
    void register_timer();
    void unregister_timer();
    void rearm(); // With _mutex locked
    void rearm_after_callback();

private:
    beauty::application&    _app;
    std::mutex              _mutex; // Protects _timer, _stopped and _reset_count
    asio::steady_timer      _timer;
    bool                    _stopped = false;
    std::size_t             _reset_count = 0; // Of the application, when started
    duration                _duration;
    bool                    _repeat; // Used when the callback ends with an exception
    timer_cb                _cb;
};

// --------------------------------------------------------------------------
// Timers of an explicit application, it must live longer than the returned timer
// --------------------------------------------------------------------------
template<typename Callback>
std::shared_ptr<beauty::timer>
after(application& app, const duration& d, Callback&& cb, bool repeat = false)
{
    auto timer = std::make_shared<beauty::timer>(app, d, std::forward<Callback>(cb), repeat);
    timer->start();
    return timer;
}

template<typename Callback>
std::shared_ptr<beauty::timer>
after(application& app, double seconds, Callback&& cb, bool repeat = false)
{
    return after(app, to_duration(seconds), std::forward<Callback>(cb), repeat);
}

template<typename Callback>
std::shared_ptr<beauty::timer>
repeat(application& app, const duration& d, Callback&& cb)
{
    return after(app, d, std::forward<Callback>(cb), true);
}

template<typename Callback>
std::shared_ptr<beauty::timer>
repeat(application& app, double seconds, Callback&& cb)
{
    return after(app, seconds, std::forward<Callback>(cb), true);
}

// --------------------------------------------------------------------------
// Timers of the global application
// --------------------------------------------------------------------------
template<typename Callback>
std::shared_ptr<beauty::timer>
after(const duration& d, Callback&& cb, bool repeat = false)
{
    return after(application::Instance(), d, std::forward<Callback>(cb), repeat);
}

template<typename Callback>
std::shared_ptr<beauty::timer>
after(double seconds, Callback&& cb, bool repeat = false)
{
    return after(to_duration(seconds), std::forward<Callback>(cb), repeat);
}

template<typename Callback>
std::shared_ptr<beauty::timer>
repeat(const duration& d, Callback&& cb)
{
    return after(d, std::forward<Callback>(cb), true);
}

template<typename Callback>
std::shared_ptr<beauty::timer>
repeat(double seconds, Callback&& cb)
{
    return after(seconds, std::forward<Callback>(cb), true);
}

}
