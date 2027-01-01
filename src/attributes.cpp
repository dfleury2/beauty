#include <beauty/attributes.hpp>
#include <beauty/utils.hpp>

namespace beauty
{
// --------------------------------------------------------------------------
attributes::attributes(const std::string& str, char sep)
{
    parse(str, sep);
}

// --------------------------------------------------------------------------
void
attributes::parse(std::string_view str, char sep)
{
    for(auto&& a : split(str, sep)) {
        // The value may also contain the separator
        const auto separator = a.find('=');
        if (separator != std::string_view::npos) {
            insert(beauty::unescape(std::string(a.substr(0, separator))), std::string(a.substr(separator + 1)));
        }
    }
}

// --------------------------------------------------------------------------
void
attributes::insert(std::string key, std::string value)
{
    _attributes.emplace(std::move(key), beauty::unescape(value));
}

// --------------------------------------------------------------------------
const attribute&
attributes::operator[](const std::string& key) const
{
    auto found_key = _attributes.find(key);
    if (found_key != _attributes.end()) {
        return found_key->second;
    }

    return EMPTY;
}

}
