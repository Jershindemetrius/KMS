#include "MacOSCredentialStore.hpp"
#include "core/logging/Logger.hpp"
#include <string>

#ifdef __APPLE__
#include <Security/Security.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace kms::platform::macos {

namespace {
const char* kKMSKeychainService = "KMS Agent";

std::string makeCFString(const std::string& str) {
    return str;
}
} // anonymous namespace

std::string MacOSCredentialStore::makeServiceKey(const std::string& key) {
    return std::string(kKMSKeychainService) + "." + key;
}

core::Result<void> MacOSCredentialStore::storeSecret(const std::string& key, const std::string& secret) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<void>::err("Secret key cannot be empty");
    }

#ifdef __APPLE__
    CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, makeServiceKey(key).c_str(), kCFStringEncodingUTF8);
    CFStringRef account = CFStringCreateWithCString(kCFAllocatorDefault, "KMS_Agent", kCFStringEncodingUTF8);
    CFDataRef valueData = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(secret.data()), static_cast<CFIndex>(secret.size()));

    // First, try to update existing item
    CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryAddValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionaryAddValue(query, kSecAttrService, service);
    CFDictionaryAddValue(query, kSecAttrAccount, account);

    CFMutableDictionaryRef attributes = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryAddValue(attributes, kSecValueData, valueData);
    CFDictionaryAddValue(attributes, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);

    OSStatus status = SecItemUpdate(query, attributes);

    if (status == errSecItemNotFound) {
        // Item doesn't exist, add it
        CFMutableDictionaryRef addQuery = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFDictionaryAddValue(addQuery, kSecClass, kSecClassGenericPassword);
        CFDictionaryAddValue(addQuery, kSecAttrService, service);
        CFDictionaryAddValue(addQuery, kSecAttrAccount, account);
        CFDictionaryAddValue(addQuery, kSecValueData, valueData);
        CFDictionaryAddValue(addQuery, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);

        status = SecItemAdd(addQuery, nullptr);
        CFRelease(addQuery);
    }

    CFRelease(query);
    CFRelease(attributes);
    CFRelease(service);
    CFRelease(account);
    CFRelease(valueData);

    if (status != errSecSuccess) {
        KMS_LOG_WARN("macOS Keychain storeSecret failed for key '" + key + "' (OSStatus: " + std::to_string(status) + ")");
        return core::Result<void>::err("Keychain store failed (OSStatus: " + std::to_string(status) + ")");
    }

    KMS_LOG_INFO("Credential '" + key + "' securely stored in macOS Keychain (service: " + std::string(kKMSKeychainService) + ")");
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Keychain credential store is only supported on macOS");
#endif
}

core::Result<std::string> MacOSCredentialStore::retrieveSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<std::string>::err("Secret key cannot be empty");
    }

#ifdef __APPLE__
    CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, makeServiceKey(key).c_str(), kCFStringEncodingUTF8);
    CFStringRef account = CFStringCreateWithCString(kCFAllocatorDefault, "KMS_Agent", kCFStringEncodingUTF8);

    CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryAddValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionaryAddValue(query, kSecAttrService, service);
    CFDictionaryAddValue(query, kSecAttrAccount, account);
    CFDictionaryAddValue(query, kSecReturnData, kCFBooleanTrue);
    CFDictionaryAddValue(query, kSecMatchLimit, kSecMatchLimitOne);

    CFTypeRef result = nullptr;
    OSStatus status = SecItemCopyMatching(query, &result);

    CFRelease(query);
    CFRelease(service);
    CFRelease(account);

    if (status == errSecItemNotFound) {
        return core::Result<std::string>::err("Secret not found: " + key);
    }
    if (status != errSecSuccess) {
        KMS_LOG_WARN("macOS Keychain retrieveSecret failed for key '" + key + "' (OSStatus: " + std::to_string(status) + ")");
        return core::Result<std::string>::err("Keychain retrieve failed (OSStatus: " + std::to_string(status) + ")");
    }

    CFDataRef valueData = static_cast<CFDataRef>(result);
    CFIndex length = CFDataGetLength(valueData);
    const UInt8* bytes = CFDataGetBytePtr(valueData);

    std::string secret(reinterpret_cast<const char*>(bytes), static_cast<size_t>(length));
    CFRelease(valueData);

    return core::Result<std::string>::ok(secret);
#else
    return core::Result<std::string>::err("Keychain credential store is only supported on macOS");
#endif
}

core::Result<void> MacOSCredentialStore::deleteSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return core::Result<void>::err("Secret key cannot be empty");
    }

#ifdef __APPLE__
    CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, makeServiceKey(key).c_str(), kCFStringEncodingUTF8);
    CFStringRef account = CFStringCreateWithCString(kCFAllocatorDefault, "KMS_Agent", kCFStringEncodingUTF8);

    CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryAddValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionaryAddValue(query, kSecAttrService, service);
    CFDictionaryAddValue(query, kSecAttrAccount, account);

    OSStatus status = SecItemDelete(query);

    CFRelease(query);
    CFRelease(service);
    CFRelease(account);

    if (status != errSecSuccess && status != errSecItemNotFound) {
        KMS_LOG_WARN("macOS Keychain deleteSecret failed for key '" + key + "' (OSStatus: " + std::to_string(status) + ")");
        return core::Result<void>::err("Keychain delete failed (OSStatus: " + std::to_string(status) + ")");
    }

    KMS_LOG_INFO("Credential '" + key + "' deleted from macOS Keychain");
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Keychain credential store is only supported on macOS");
#endif
}

bool MacOSCredentialStore::hasSecret(const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key.empty()) {
        return false;
    }

#ifdef __APPLE__
    CFStringRef service = CFStringCreateWithCString(kCFAllocatorDefault, makeServiceKey(key).c_str(), kCFStringEncodingUTF8);
    CFStringRef account = CFStringCreateWithCString(kCFAllocatorDefault, "KMS_Agent", kCFStringEncodingUTF8);

    CFMutableDictionaryRef query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryAddValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionaryAddValue(query, kSecAttrService, service);
    CFDictionaryAddValue(query, kSecAttrAccount, account);
    CFDictionaryAddValue(query, kSecReturnData, kCFBooleanFalse);
    CFDictionaryAddValue(query, kSecMatchLimit, kSecMatchLimitOne);

    OSStatus status = SecItemCopyMatching(query, nullptr);

    CFRelease(query);
    CFRelease(service);
    CFRelease(account);

    return (status == errSecSuccess);
#else
    return false;
#endif
}

} // namespace kms::platform::macos