// Load platform trust into the owning Http before any connection can use it.
#include "net_internal.h"
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

void net_roots(mbedtls_x509_crt *roots)
{
#if defined(_WIN32)
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return;
    PCCERT_CONTEXT cert = NULL;
    while ((cert = CertEnumCertificatesInStore(store, cert)))
        mbedtls_x509_crt_parse_der(roots, cert->pbCertEncoded, cert->cbCertEncoded);
    CertCloseStore(store, 0);
#elif defined(__ANDROID__)
    mbedtls_x509_crt_parse_path(roots, "/apex/com.android.conscrypt/cacerts");
    mbedtls_x509_crt_parse_path(roots, "/system/etc/security/cacerts");
#elif defined(__APPLE__)
    mbedtls_x509_crt_parse_file(roots, "/etc/ssl/cert.pem");
#else
    static const char *const files[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/ca-bundle.pem",
        "/etc/pki/tls/cacert.pem",
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
        "/etc/ssl/cert.pem"
    };
    for (int i = 0; i < COUNT(files); i++) {
        mbedtls_x509_crt_parse_file(roots, files[i]);
        if (roots->raw.p) break;
    }
#endif
}
