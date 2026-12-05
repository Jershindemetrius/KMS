#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/WinsockGuard.hpp"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace fs = std::filesystem;

#ifdef OPENSSL_FOUND
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

// Windows OpenSSL FILE* interop: PEM_write_* receives fopen() handles from
// this EXE's CRT, so OPENSSL_Uplink must be linked in (same pattern as
// tests/unit/test_main.cpp). Without it, cert generation aborts with
// "OPENSSL_Uplink: no OPENSSL_Applink" and leaves 0-byte outputs.
#if defined(_WIN32) && defined(OPENSSL_FOUND)
#include <openssl/applink.c>
#endif

namespace {

// Parse a --san argument of the form "dns:<name>" or "ip:<addr>".
// Returns false if the spec is malformed.
bool parseSan(const std::string& spec, int& genType, std::string& value) {
    if (spec.rfind("dns:", 0) == 0) {
        genType = GEN_DNS;
        value = spec.substr(4);
        return !value.empty();
    }
    if (spec.rfind("ip:", 0) == 0) {
        genType = GEN_IPADD;
        value = spec.substr(3);
        return !value.empty();
    }
    return false;
}

// Collect the machine's hostname plus all non-loopback IPv4 addresses as
// default subject alternative names.
std::vector<std::string> defaultSans() {
    std::vector<std::string> sans;
    kms::core::networking::WinsockGuard::ensureInitialized();

    char hostname[256] = {0};
    if (gethostname(hostname, sizeof(hostname)) == 0 && hostname[0] != '\0') {
        sans.push_back("dns:" + std::string(hostname));
    }

    addrinfo hints{};
    addrinfo* res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    const char* host = (hostname[0] != '\0') ? hostname : nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) == 0) {
        for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
            sockaddr_in* addr = reinterpret_cast<sockaddr_in*>(p->ai_addr);
            char ipBuf[INET_ADDRSTRLEN] = {0};
            if (inet_ntop(AF_INET, &addr->sin_addr, ipBuf, sizeof(ipBuf))) {
                std::string ip(ipBuf);
                if (ip.rfind("127.", 0) == 0) continue; // skip loopback
                sans.push_back("ip:" + ip);
            }
        }
        freeaddrinfo(res);
    }
    return sans;
}

} // namespace

bool generateSelfSignedCert(const std::string& certPath, const std::string& keyPath,
                            const std::string& commonName, int validDays,
                            const std::vector<std::string>& sans) {
    try {
        if (auto p = fs::path(certPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
        if (auto p = fs::path(keyPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
    } catch (...) {}

#ifdef OPENSSL_FOUND
    EVP_PKEY* pkey = EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", (size_t)2048);
    if (!pkey) return false;

    X509* x509 = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_getm_notBefore(x509), 0);
    X509_gmtime_adj(X509_getm_notAfter(x509), 86400L * validDays);
    X509_set_pubkey(x509, pkey);

    X509_NAME* name = const_cast<X509_NAME*>(X509_get_subject_name(x509));
    X509_NAME_add_entry_by_txt(name, "C", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("IN"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Karunya"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(commonName.c_str()), -1, -1, 0);
    X509_set_issuer_name(x509, name);

    if (X509_sign(x509, pkey, EVP_sha256()) == 0) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }

    // Subject Alternative Names: clients verify the certificate hostname/IP
    // against the host they connect to, so a cert with only a CN may fail
    // verification when reached by IP or an alternate DNS name.
    if (!sans.empty()) {
        GENERAL_NAMES* names = sk_GENERAL_NAME_new_null();
        if (!names) {
            X509_free(x509);
            EVP_PKEY_free(pkey);
            return false;
        }
        bool namesOk = true;
        for (const auto& san : sans) {
            int genType = 0;
            std::string value;
            if (!parseSan(san, genType, value)) {
                continue;
            }
            GENERAL_NAME* genName = GENERAL_NAME_new();
            if (!genName) {
                namesOk = false;
                break;
            }
            if (genType == GEN_DNS) {
                ASN1_IA5STRING* dns = ASN1_IA5STRING_new();
                if (!dns || ASN1_STRING_set(dns, value.data(), static_cast<int>(value.size())) <= 0) {
                    ASN1_IA5STRING_free(dns);
                    GENERAL_NAME_free(genName);
                    namesOk = false;
                    break;
                }
                genName->type = GEN_DNS;
                genName->d.dNSName = dns;
            } else if (genType == GEN_IPADD) {
                ASN1_OCTET_STRING* ipAddr = a2i_IPADDRESS(value.c_str());
                if (!ipAddr) {
                    GENERAL_NAME_free(genName);
                    namesOk = false;
                    break;
                }
                genName->type = GEN_IPADD;
                genName->d.iPAddress = ipAddr;
            }
            sk_GENERAL_NAME_push(names, genName);
        }
        if (namesOk) {
            // DER-encode the GENERAL_NAMES into an ASN1_OCTET_STRING for the
            // subjectAltName extension value.
            unsigned char* der = nullptr;
            int derLen = i2d_GENERAL_NAMES(names, &der);
            if (derLen > 0 && der) {
                ASN1_OCTET_STRING* octet = ASN1_OCTET_STRING_new();
                if (octet && ASN1_OCTET_STRING_set(octet, der, derLen) > 0) {
                    X509_EXTENSION* ext = X509_EXTENSION_create_by_NID(nullptr, NID_subject_alt_name, 0, octet);
                    if (ext) {
                        X509_add_ext(x509, ext, -1);
                        X509_EXTENSION_free(ext);
                    }
                }
                ASN1_OCTET_STRING_free(octet);
                OPENSSL_free(der);
            }
        }
        sk_GENERAL_NAME_free(names);
    }

    FILE* kf = fopen(keyPath.c_str(), "wb");
    if (!kf) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }
    PEM_write_PrivateKey(kf, pkey, nullptr, nullptr, 0, nullptr, nullptr);
    fclose(kf);

    FILE* cf = fopen(certPath.c_str(), "wb");
    if (!cf) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }
    PEM_write_X509(cf, x509);
    fclose(cf);

    X509_free(x509);
    EVP_PKEY_free(pkey);

    return fs::exists(certPath) && fs::exists(keyPath);
#else
    (void)commonName;
    (void)validDays;
    std::ofstream kf(keyPath);
    kf << "-----BEGIN PRIVATE KEY-----\nMockDevelopmentKeyOnly\n-----END PRIVATE KEY-----\n";
    kf.close();

    std::ofstream cf(certPath);
    cf << "-----BEGIN CERTIFICATE-----\nMockDevelopmentCertOnly\n-----END CERTIFICATE-----\n";
    cf.close();

    return fs::exists(certPath) && fs::exists(keyPath);
#endif
}

int main(int argc, char* argv[]) {
    std::string certPath = "configs/server.crt";
    std::string keyPath = "configs/server.key";
    std::string commonName = "kms-server.local";
    int validDays = 365;
    std::vector<std::string> sans; // empty => default to hostname + non-loopback IPv4

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--out-cert" && i + 1 < argc) {
            certPath = argv[++i];
        } else if (arg == "--out-key" && i + 1 < argc) {
            keyPath = argv[++i];
        } else if (arg == "--cn" && i + 1 < argc) {
            commonName = argv[++i];
        } else if (arg == "--days" && i + 1 < argc) {
            try {
                validDays = std::stoi(argv[++i]);
            } catch (...) {}
        } else if (arg == "--san" && i + 1 < argc) {
            sans.push_back(argv[++i]);
        }
    }

    // When no explicit --san is given, default to the machine's hostname plus
    // all of its current non-loopback IPv4 addresses, so clients connecting by
    // IP or hostname can verify the certificate.
    if (sans.empty()) {
        sans = defaultSans();
    }

    KMS_LOG_INFO(std::string(kms::core::constants::APP_NAME) + " Certificate & Key Utility");
    KMS_LOG_INFO("Generating self-signed X.509 certificate for CN=" + commonName + " (valid " + std::to_string(validDays) + " days)...");
    for (const auto& san : sans) {
        KMS_LOG_INFO("  SAN: " + san);
    }

    bool ok = generateSelfSignedCert(certPath, keyPath, commonName, validDays, sans);
    if (ok) {
        KMS_LOG_INFO("Certificate generated successfully: " + certPath);
        KMS_LOG_INFO("Private key generated successfully: " + keyPath);
        std::cout << "SUCCESS: Generated " << certPath << " and " << keyPath << std::endl;
        return 0;
    } else {
        KMS_LOG_ERROR("Failed to generate TLS certificate and key");
        std::cerr << "ERROR: Failed to generate certificate files" << std::endl;
        return 1;
    }
}
