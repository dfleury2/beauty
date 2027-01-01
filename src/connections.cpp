#include <beauty/connections.hpp>

#include <vector>

namespace beauty {
// --------------------------------------------------------------------------
connection::~connection()
{
    if (_connections) {
        _connections->remove(this);
    }
}

// --------------------------------------------------------------------------
bool
connections::add(const std::shared_ptr<connection>& connection, std::optional<std::size_t> max_count)
{
    const std::lock_guard lock(_mutex);

    if (max_count && _opened.size() >= *max_count) {
        return false;
    }

    connection->_connections = this;
    _opened.emplace(connection.get(), connection);

    return true;
}

// --------------------------------------------------------------------------
void
connections::remove(connection* connection)
{
    const std::lock_guard lock(_mutex);

    _opened.erase(connection);
    _connection_removed.notify_all(); // Locked: abandon_all() may be waiting to destroy this object
}

// --------------------------------------------------------------------------
std::size_t
connections::size() const
{
    const std::lock_guard lock(_mutex);

    return _opened.size();
}

// --------------------------------------------------------------------------
void
connections::abandon_all()
{
    // Take the connections out of the list, except those already being destroyed
    std::vector<std::shared_ptr<connection>> abandoned_connections;
    {
        const std::lock_guard lock(_mutex);
        for (auto opened = _opened.begin(); opened != _opened.end();) {
            if (auto connection = opened->second.lock()) {
                connection->_connections = nullptr;
                abandoned_connections.push_back(std::move(connection));
                opened = _opened.erase(opened);
            }
            else {
                ++opened;
            }
        }
    }

    // Close them without holding the lock: the user callbacks are called
    for (const auto& connection : abandoned_connections) {
        connection->abandon();
    }

    // The others are removed by their destructor
    std::unique_lock lock(_mutex);
    _connection_removed.wait(lock, [this] { return _opened.empty(); });
}

}
