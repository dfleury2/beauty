#include "system_authorities.hpp"

#if BEAUTY_ENABLE_OPENSSL

#if defined(_WIN32)
#include <windows.h>
#include <wincrypt.h>
#endif

namespace beauty {

#if defined(_WIN32)
// --------------------------------------------------------------------------
// OpenSSL does not read the Windows certificate store by itself
// --------------------------------------------------------------------------
static void
load_windows_authorities(boost::asio::ssl::context& context)
{
    const HCERTSTORE windows_store = CertOpenSystemStoreW(0, L"ROOT");
    if (!windows_store) {
        return;
    }

    X509_STORE* authorities = SSL_CTX_get_cert_store(context.native_handle());
    PCCERT_CONTEXT windows_certificate = nullptr;
    while ((windows_certificate = CertEnumCertificatesInStore(windows_store, windows_certificate))) {
        const unsigned char* encoded = windows_certificate->pbCertEncoded;
        X509* certificate = d2i_X509(nullptr, &encoded, windows_certificate->cbCertEncoded);
        if (certificate) {
            X509_STORE_add_cert(authorities, certificate);
            X509_free(certificate);
        }
    }
    CertCloseStore(windows_store, 0);

    // A certificate may be refused, it must not be reported by the next TLS operation
    ERR_clear_error();
}
#endif

// --------------------------------------------------------------------------
void
load_system_authorities(boost::asio::ssl::context& context)
{
    // Without authorities, the servers are refused: no need to throw
    boost::system::error_code ec;
    context.set_default_verify_paths(ec);

#if defined(_WIN32)
    load_windows_authorities(context);
#endif
}

}

#endif
