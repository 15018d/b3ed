// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// SHA-256 через системный CNG, без отдельной криптографической DLL.
#include "platform/windows.hpp"

// Заголовки SDK ниже требуют уже объявленных Win32-типов.
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <limits>

#include "platform/content_digest.hpp"

namespace b3ed::fs {
struct ContentDigest::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    ~Impl() {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }
};
ContentDigest::ContentDigest(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ContentDigest::ContentDigest(ContentDigest&&) noexcept = default;
ContentDigest& ContentDigest::operator=(ContentDigest&&) noexcept = default;
ContentDigest::~ContentDigest() = default;
Result<ContentDigest> ContentDigest::create() {
    auto impl = std::make_unique<Impl>();
    if (BCryptOpenAlgorithmProvider(&impl->algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptCreateHash(impl->algorithm, &impl->hash, nullptr, 0, nullptr, 0, 0) < 0)
        return Error{0, "Cannot initialize file content digest"};
    return ContentDigest(std::move(impl));
}
Status ContentDigest::update(std::string_view bytes) {
    if (!impl_) return Error{0, "File digest is already finished"};
    while (!bytes.empty()) {
        const auto size = static_cast<ULONG>(
            std::min<std::size_t>(bytes.size(), std::numeric_limits<ULONG>::max()));
        // SDK принимает PUCHAR, но BCryptHashData не изменяет вход.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        if (BCryptHashData(impl_->hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                           size, 0) < 0)
            return Error{0, "Cannot update file content digest"};
        bytes.remove_prefix(size);
    }
    return {};
}
Result<std::string> ContentDigest::finish() {
    std::array<unsigned char, 32> bytes{};
    if (!impl_ ||
        BCryptFinishHash(impl_->hash, bytes.data(), static_cast<ULONG>(bytes.size()), 0) < 0)
        return Error{0, "Cannot finish file content digest"};
    impl_.reset();
    constexpr std::string_view hex = "0123456789abcdef";
    std::string result;
    for (const auto byte : bytes) {
        result += hex[byte >> 4U];
        result += hex[byte & 15U];
    }
    return result;
}
Result<std::string> content_digest(std::string_view bytes) {
    auto hash = ContentDigest::create();
    if (!hash) return hash.error();
    if (const auto status = hash->update(bytes); !status) return status.error();
    return hash->finish();
}
bool valid_content_digest(std::string_view digest) {
    return digest.size() == 64 && std::ranges::all_of(digest, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
}  // namespace b3ed::fs
