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
void
connections::add(const std::shared_ptr<connection>& connection)
{
    const std::lock_guard lock(_mutex);

    connection->_connections = this;
    _opened.emplace(connection.get(), connection);
}

// --------------------------------------------------------------------------
void
connections::remove(connection* connection)
{
    const std::lock_guard lock(_mutex);

    _opened.erase(connection);
}

// --------------------------------------------------------------------------
void
connections::abandon_all()
{
    // Take the connections out of the list
    std::vector<std::shared_ptr<connection>> abandoned_connections;
    {
        const std::lock_guard lock(_mutex);
        for (const auto& [address, weak_connection] : _opened) {
            if (auto connection = weak_connection.lock()) {
                connection->_connections = nullptr;
                abandoned_connections.push_back(std::move(connection));
            }
        }
        _opened.clear();
    }

    // Close them without holding the lock: the user callbacks are called
    for (const auto& connection : abandoned_connections) {
        connection->abandon();
    }
}

}
