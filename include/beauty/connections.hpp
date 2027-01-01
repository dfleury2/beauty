#pragma once

#include <beauty/export.hpp>

#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace beauty {
class connections;

// --------------------------------------------------------------------------
// HTTP or WebSocket connection of a server, it uses the routes of this server
// --------------------------------------------------------------------------
class BEAUTY_EXPORT connection {
public:
    connection() = default;
    virtual ~connection();

    connection(const connection&) = delete;
    connection& operator=(const connection&) = delete;

    // The routes are about to be destroyed: they must not be used afterwards
    virtual void abandon() = 0;

private:
    friend class connections;
    connections* _connections{nullptr}; // Null if not registered
};

// --------------------------------------------------------------------------
// Open connections of a server. They belong to the io_context, which may live
// longer than the server: they are only observed here.
// --------------------------------------------------------------------------
class BEAUTY_EXPORT connections {
public:
    // False if there are already max_count connections, or more: this one is not added
    bool add(const std::shared_ptr<connection>& connection, std::optional<std::size_t> max_count = {});
    void remove(connection* connection);
    [[nodiscard]] std::size_t size() const;

    // No handler of these connections must be running. Waits for the connections being destroyed
    // by other threads: they do not use this object afterwards.
    void abandon_all();

private:
    std::unordered_map<connection*, std::weak_ptr<connection>> _opened;
    mutable std::mutex _mutex; // Protects _opened: the connections are opened and closed by any worker
    std::condition_variable _connection_removed;
};

}
