#pragma once

#include <beauty/exception.hpp>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace beauty
{
// --------------------------------------------------------------------------
class attribute
{
public:
    attribute() = default;
    explicit attribute(std::string str) :
            _value(std::move(str))
    {}

    std::string as_string(const char* default_value = "") const noexcept
    { return as<std::string>(default_value); }

    // The numbers throw http_error::client::bad_request if the whole value is not a valid one
    int as_integer(int default_value = 0) const
    { return as<int>(default_value); }

    double as_double(double default_value = 0.0) const
    { return as<double>(default_value); }

    bool as_boolean(bool default_value = false) const
    {
        return as<bool>(default_value);
    }

    bool operator==(const char* other) const noexcept { return _value == other; }
    bool operator==(const std::string& other) const noexcept { return _value == other; }

private:
    template<typename Type>
    Type as(const Type& default_value = {}) const {
        if (_value.empty()) {
            return default_value;
        }

        if constexpr (std::is_same_v<Type, bool>) {
            return (_value == "1" || _value == "true" || _value == "yes");
        }
        else if constexpr (std::is_arithmetic_v<Type>) {
            return as_number<Type>();
        }
        else {
            return _value;
        }
    }

    template<typename Number>
    Number as_number() const {
        Number number{};
        std::size_t parsed_size = 0;
        try {
            if constexpr (std::is_floating_point_v<Number>) {
                number = std::stod(_value, &parsed_size);
            }
            else {
                number = std::stoi(_value, &parsed_size);
            }
        }
        catch (const std::logic_error&) {
            parsed_size = 0; // Not a number, or out of range
        }

        if (parsed_size != _value.size()) {
            throw http_error::client::bad_request("Invalid number in the request");
        }

        return number;
    }

private:
    std::string _value;
};

}
