#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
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

bool generateSelfSignedCert(const std::string& certPath, const std::string& keyPath, const std::string& commonName, int validDays) {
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
        }
    }

    KMS_LOG_INFO(std::string(kms::core::constants::APP_NAME) + " Certificate & Key Utility");
    KMS_LOG_INFO("Generating self-signed X.509 certificate for CN=" + commonName + " (valid " + std::to_string(validDays) + " days)...");

    bool ok = generateSelfSignedCert(certPath, keyPath, commonName, validDays);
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
