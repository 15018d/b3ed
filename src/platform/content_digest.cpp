// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "platform/content_digest.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>

namespace b3ed::fs {
struct ContentDigest::Impl {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context{EVP_MD_CTX_new(),
                                                                    EVP_MD_CTX_free};
};
ContentDigest::ContentDigest(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ContentDigest::ContentDigest(ContentDigest&&) noexcept = default;
ContentDigest& ContentDigest::operator=(ContentDigest&&) noexcept = default;
ContentDigest::~ContentDigest() = default;
Result<ContentDigest> ContentDigest::create() {
    auto impl = std::make_unique<Impl>();
    if (!impl->context || EVP_DigestInit_ex(impl->context.get(), EVP_sha256(), nullptr) != 1)
        return Error{0, "Cannot initialize file content digest"};
    return ContentDigest(std::move(impl));
}
Status ContentDigest::update(std::string_view bytes) {
    if (!impl_ || EVP_DigestUpdate(impl_->context.get(), bytes.data(), bytes.size()) != 1)
        return Error{0, "Cannot update file content digest"};
    return {};
}
Result<std::string> ContentDigest::finish() {
    std::array<unsigned char, EVP_MAX_MD_SIZE> bytes{};
    unsigned size = 0;
    if (!impl_ || EVP_DigestFinal_ex(impl_->context.get(), bytes.data(), &size) != 1 || size != 32)
        return Error{0, "Cannot finish file content digest"};
    impl_.reset();
    constexpr std::string_view hex = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (unsigned i = 0; i < size; ++i) {
        result += hex[bytes[i] >> 4U];
        result += hex[bytes[i] & 15U];
    }
    return result;
}
Result<std::string> content_digest(std::string_view bytes) {
    auto digest = ContentDigest::create();
    if (!digest) return digest.error();
    if (const auto status = digest->update(bytes); !status) return status.error();
    return digest->finish();
}
bool valid_content_digest(std::string_view digest) {
    return digest.size() == 64 && std::ranges::all_of(digest, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
}  // namespace b3ed::fs
