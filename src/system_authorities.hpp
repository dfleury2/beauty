#pragma once

#if BEAUTY_ENABLE_OPENSSL

#include <boost/asio/ssl.hpp>

namespace beauty {

// Trust the certificate authorities of the system
void load_system_authorities(boost::asio::ssl::context& context);

}

#endif
