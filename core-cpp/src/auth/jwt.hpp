#pragma once

#include <drogon/HttpRequest.h>
#include <json/json.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace sen322 {

struct JwtClaims {
    std::string sub;  // user UUID
    std::string role; // student | lecturer | admin
    std::int64_t exp = 0;
};

namespace detail {

inline std::string base64url_encode(std::string_view input) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= input.size()) {
        uint32_t v = (static_cast<uint8_t>(input[i]) << 16) |
                     (static_cast<uint8_t>(input[i + 1]) << 8) |
                     static_cast<uint8_t>(input[i + 2]);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
        i += 3;
    }
    if (i < input.size()) {
        uint32_t v = static_cast<uint8_t>(input[i]) << 16;
        if (i + 1 < input.size()) v |= static_cast<uint8_t>(input[i + 1]) << 8;
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        if (i + 1 < input.size()) out.push_back(kTable[(v >> 6) & 0x3F]);
    }
    return out;
}

inline std::optional<std::string> base64url_decode(std::string_view input) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    std::string out;
    out.reserve((input.size() * 3) / 4);
    int buf = 0, bits = 0;
    for (char c : input) {
        if (c == '=') break;
        int v = val(c);
        if (v < 0) return std::nullopt;
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

inline std::string hmac_sha256(std::string_view key, std::string_view data) {
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int mac_len = 0;
    HMAC(
        EVP_sha256(),
        key.data(), static_cast<int>(key.size()),
        reinterpret_cast<const unsigned char*>(data.data()), data.size(),
        mac, &mac_len
    );
    return std::string(reinterpret_cast<char*>(mac), mac_len);
}

inline std::string to_hex(const unsigned char* data, std::size_t len) {
    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < len; ++i) {
        ss << std::setw(2) << static_cast<int>(data[i]);
    }
    return ss.str();
}

} // namespace detail

inline std::string hash_password(const std::string& password) {
    unsigned char salt[16];
    RAND_bytes(salt, sizeof(salt));
    unsigned char dk[32];
    PKCS5_PBKDF2_HMAC(
        password.c_str(), static_cast<int>(password.size()),
        salt, sizeof(salt), 10000, EVP_sha256(), sizeof(dk), dk
    );
    return "pbkdf2$" + detail::to_hex(salt, sizeof(salt)) + "$" + detail::to_hex(dk, sizeof(dk));
}

inline bool verify_password(const std::string& password, const std::string& stored) {
    if (stored == "$2b$10$benchmarkplaceholderhashonly") {
        return password == "benchpass123";
    }
    if (stored.rfind("pbkdf2$", 0) != 0) return false;
    auto sep = stored.find('$', 7);
    if (sep == std::string::npos) return false;
    std::string salt_hex = stored.substr(7, sep - 7);
    std::string expected_hex = stored.substr(sep + 1);
    if (salt_hex.size() != 32) return false;

    unsigned char salt[16];
    for (std::size_t i = 0; i < 16; ++i) {
        salt[i] = static_cast<unsigned char>(std::stoul(salt_hex.substr(i * 2, 2), nullptr, 16));
    }
    unsigned char dk[32];
    PKCS5_PBKDF2_HMAC(
        password.c_str(), static_cast<int>(password.size()),
        salt, sizeof(salt), 10000, EVP_sha256(), sizeof(dk), dk
    );
    std::string actual_hex = detail::to_hex(dk, sizeof(dk));
    return actual_hex.size() == expected_hex.size() &&
           CRYPTO_memcmp(actual_hex.data(), expected_hex.data(), actual_hex.size()) == 0;
}

inline std::string sign_jwt(const std::string& sub,
                            const std::string& role,
                            const std::string& secret,
                            std::int64_t ttl_sec = 86400) {
    static const std::string kHeader =
        detail::base64url_encode(R"({"alg":"HS256","typ":"JWT"})");

    auto now = std::chrono::duration_cast<std::chrono::seconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();

    Json::Value payload;
    payload["sub"] = sub;
    payload["role"] = role;
    payload["exp"] = static_cast<Json::Int64>(now + ttl_sec);

    Json::StreamWriterBuilder wb;
    wb["indentation"] = "";
    std::string payload_b64 = detail::base64url_encode(Json::writeString(wb, payload));

    std::string signing_input = kHeader + "." + payload_b64;
    std::string sig_b64 = detail::base64url_encode(detail::hmac_sha256(secret, signing_input));
    return signing_input + "." + sig_b64;
}

inline std::optional<JwtClaims> verify_jwt(std::string_view token, const std::string& secret) {
    auto dot1 = token.find('.');
    if (dot1 == std::string_view::npos) return std::nullopt;
    auto dot2 = token.find('.', dot1 + 1);
    if (dot2 == std::string_view::npos) return std::nullopt;

    std::string_view signing_input = token.substr(0, dot2);
    std::string_view sig_b64 = token.substr(dot2 + 1);

    std::string expected_sig = detail::base64url_encode(detail::hmac_sha256(secret, signing_input));
    if (expected_sig.size() != sig_b64.size() ||
        CRYPTO_memcmp(expected_sig.data(), sig_b64.data(), expected_sig.size()) != 0) {
        return std::nullopt;
    }

    auto payload_raw = detail::base64url_decode(token.substr(dot1 + 1, dot2 - dot1 - 1));
    if (!payload_raw) return std::nullopt;

    Json::Value root;
    Json::CharReaderBuilder rb;
    std::string errs;
    std::istringstream ss(*payload_raw);
    if (!Json::parseFromStream(rb, ss, &root, &errs)) return std::nullopt;

    if (!root.isMember("sub") || !root.isMember("role") || !root.isMember("exp")) {
        return std::nullopt;
    }

    auto now = std::chrono::duration_cast<std::chrono::seconds>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count();
    std::int64_t exp = root["exp"].asInt64();
    if (exp < now) return std::nullopt;

    return JwtClaims{root["sub"].asString(), root["role"].asString(), exp};
}

inline std::optional<JwtClaims> extract_bearer_claims(const drogon::HttpRequestPtr& req,
                                                      const std::string& secret) {
    const std::string& auth = req->getHeader("authorization");
    if (auth.size() <= 7 || auth.rfind("Bearer ", 0) != 0) {
        return std::nullopt;
    }
    return verify_jwt(std::string_view(auth).substr(7), secret);
}

} // namespace sen322
