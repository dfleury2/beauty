#include <beauty/timer.hpp>

#include <algorithm>
#include <mutex>

namespace beauty
{
// --------------------------------------------------------------------------
void
timer::start()
{
    check_application();

    const std::lock_guard lock(_mutex);
    _stopped = false;
    _reset_count = _app.timers_reset_count;

    register_timer();

    rearm();
}

// --------------------------------------------------------------------------
void
timer::stop()
{
    std::unique_lock lock(_mutex);
    _stopped = true;
    _timer.cancel();
    lock.unlock();

    unregister_timer();
}

// --------------------------------------------------------------------------
void
timer::check_application()
{
    if (_app.is_stopped()) {
        return;
    }

    if (!_app.is_started()) {
        _app.start();
    }
}

// --------------------------------------------------------------------------
void
timer::register_timer()
{
    const std::lock_guard lock(_app.timers_mutex);

    bool found = false;
    for (auto& t : _app.timers) {
        if (t.get() == this) {
            found = true;
            break;
        }
    }
    if (!found) {
        _app.timers.push_back(shared_from_this());
    }
}

// --------------------------------------------------------------------------
void
timer::unregister_timer()
{
    // Destroyed after the unlock: the callback may own objects using other timers
    std::shared_ptr<timer> unregistered_timer;

    const std::lock_guard lock(_app.timers_mutex);

    const auto found = std::find_if(_app.timers.begin(), _app.timers.end(),
        [this](const auto& registered_timer) { return registered_timer.get() == this; });
    if (found != _app.timers.end()) {
        unregistered_timer = std::move(*found);
        _app.timers.erase(found);
    }
}

// --------------------------------------------------------------------------
void
timer::rearm()
{
    _timer.expires_after(_duration);

    _timer.async_wait([me = shared_from_this()](const boost::system::error_code& ec) {
        if (!ec) {
            // Before the callback, which may start the timer again
            me->unregister_timer();

            if (me->_cb()) {
                // Maybe stopped in the meantime, by the callback or by another thread
                const std::lock_guard lock(me->_mutex);
                if (me->_stopped) {
                    return;
                }

                // Registered first: an application stopped from now on will find this timer
                me->register_timer();
                if (me->_reset_count == me->_app.timers_reset_count) {
                    me->rearm();
                } else {
                    // Stopped during the callback
                    me->unregister_timer();
                }
            }
        }
    });
}

}
