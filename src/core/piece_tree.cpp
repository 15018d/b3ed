// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/piece_tree.hpp"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

#include "core/assert.hpp"

namespace b3ed {
namespace piece_tree_detail {

// Максимальная длина куска. Ограничивает линейный поиск '\n' внутри куска.
inline constexpr std::size_t kMaxPiece = std::size_t{2} * 1024;
// Размер чанка для набираемого текста.
inline constexpr std::size_t kChunkSize = std::size_t{64} * 1024;

struct Piece {
    const char* data = nullptr;
    uint32_t len = 0;
    uint32_t newlines = 0;
};

struct Node {
    Piece piece;
    uint32_t prio = 0;
    std::size_t bytes = 0;     // суммы по поддереву
    std::size_t newlines = 0;
    std::size_t count = 0;     // количество кусков
    std::shared_ptr<const Node> left, right;
};

// Append-only хранилище байт. Память чанков никогда не перемещается и не
// освобождается, пока жив хоть один снапшот, поэтому читатели работают с сырыми
// указателями без синхронизации: писатель пишет только в ещё никем не
// адресуемые байты после хвоста.
class Storage {
public:
    // Копирует s в хранилище непрерывно и возвращает указатель на копию.
    const char* append(std::string_view s) {
        if (cap_ - used_ < s.size()) new_chunk(std::max(kChunkSize, s.size()));
        char* p = cur_ + used_;
        std::memcpy(p, s.data(), s.size());
        used_ += s.size();
        return p;
    }
    // Забирает буфер строки без копирования. Хвост для дописывания не меняется.
    const char* adopt(std::string&& s) {
        owned_.push_back(std::make_unique<std::string>(std::move(s)));
        return owned_.back()->data();
    }
    bool is_tail(const char* end) const noexcept { return cur_ && end == cur_ + used_; }
    std::size_t remaining() const noexcept { return cap_ - used_; }

private:
    void new_chunk(std::size_t cap) {
        chunks_.push_back(std::make_unique_for_overwrite<char[]>(cap));
        cur_ = chunks_.back().get();
        used_ = 0;
        cap_ = cap;
    }

    std::vector<std::unique_ptr<char[]>> chunks_;
    // unique_ptr: адрес данных строки не должен меняться при росте вектора (SSO!).
    std::vector<std::unique_ptr<std::string>> owned_;
    char* cur_ = nullptr;
    std::size_t used_ = 0;
    std::size_t cap_ = 0;
};

}  // namespace piece_tree_detail

using namespace piece_tree_detail;
using NodePtr = std::shared_ptr<const Node>;

namespace {

std::size_t bytes(const NodePtr& n) { return n ? n->bytes : 0; }
std::size_t newlines(const NodePtr& n) { return n ? n->newlines : 0; }
std::size_t count(const NodePtr& n) { return n ? n->count : 0; }

uint32_t count_nl(const char* data, std::size_t len) {
    return static_cast<uint32_t>(std::count(data, data + len, '\n'));
}

// Индекс k-го (1-based) '\n' внутри куска.
std::size_t kth_newline(const Piece& p, std::size_t k) {
    // Пропускаем блоки по 64 байта векторизуемым подсчётом, внутри блока — побайтно.
    // Вызывать memchr на каждую строку в 2–10 раз медленнее.
    constexpr std::size_t kBlock = 64;
    std::size_t i = 0;
    for (; i + kBlock <= p.len; i += kBlock) {
        const auto c = static_cast<std::size_t>(std::count(p.data + i, p.data + i + kBlock, '\n'));
        if (c >= k) break;
        k -= c;
    }
    for (; i < p.len; ++i)
        if (p.data[i] == '\n' && --k == 0) return i;
    B3ED_ASSERT_MSG(false, "newline not found in piece");
    return p.len;
}

NodePtr make(const Piece& p, uint32_t prio, NodePtr l, NodePtr r) {
    auto n = std::make_shared<Node>();
    n->piece = p;
    n->prio = prio;
    n->bytes = bytes(l) + p.len + bytes(r);
    n->newlines = newlines(l) + p.newlines + newlines(r);
    n->count = count(l) + 1 + count(r);
    n->left = std::move(l);
    n->right = std::move(r);
    return n;
}

NodePtr merge(const NodePtr& a, const NodePtr& b) {
    if (!a) return b;
    if (!b) return a;
    if (a->prio > b->prio) return make(a->piece, a->prio, a->left, merge(a->right, b));
    return make(b->piece, b->prio, merge(a, b->left), b->right);
}

// Делит дерево на [0, pos) и [pos, end). Кусок на границе режется на два.
std::pair<NodePtr, NodePtr> split(const NodePtr& t, std::size_t pos) {
    if (!t) return {};
    if (pos == 0) return {nullptr, t};
    if (pos >= t->bytes) return {t, nullptr};

    const std::size_t lb = bytes(t->left);
    if (pos <= lb) {
        auto [l, r] = split(t->left, pos);
        return {std::move(l), make(t->piece, t->prio, std::move(r), t->right)};
    }
    const std::size_t piece_end = lb + t->piece.len;
    if (pos >= piece_end) {
        auto [l, r] = split(t->right, pos - piece_end);
        return {make(t->piece, t->prio, t->left, std::move(l)), std::move(r)};
    }
    const auto k = static_cast<uint32_t>(pos - lb);
    const Piece& p = t->piece;
    const Piece lp{p.data, k, count_nl(p.data, k)};
    const Piece rp{p.data + k, p.len - k, p.newlines - lp.newlines};
    return {make(lp, t->prio, t->left, nullptr), make(rp, t->prio, nullptr, t->right)};
}

const Node* rightmost(const NodePtr& t) {
    const Node* n = t.get();
    while (n && n->right) n = n->right.get();
    return n;
}

// Копия дерева, где последний кусок удлинён на extra байт (уже лежащих следом в Storage).
NodePtr extend_rightmost(const NodePtr& t, uint32_t extra, uint32_t extra_nl) {
    if (!t->right) {
        Piece p = t->piece;
        p.len += extra;
        p.newlines += extra_nl;
        return make(p, t->prio, t->left, nullptr);
    }
    return make(t->piece, t->prio, t->left, extend_rightmost(t->right, extra, extra_nl));
}

struct VisitRange {
    std::size_t begin, end;
    void* ctx;
    bool (*fn)(void*, std::string_view);

    // Возвращает false, если обход прерван.
    bool visit(const Node* n, std::size_t node_start) const {
        if (!n) return true;
        const std::size_t piece_start = node_start + bytes(n->left);
        const std::size_t piece_end = piece_start + n->piece.len;
        if (begin < piece_start && !visit(n->left.get(), node_start)) return false;
        const std::size_t lo = std::max(begin, piece_start);
        const std::size_t hi = std::min(end, piece_end);
        if (lo < hi && !fn(ctx, std::string_view(n->piece.data + (lo - piece_start), hi - lo)))
            return false;
        if (end > piece_end) return visit(n->right.get(), piece_end);
        return true;
    }
};

}  // namespace

// ---------------------------------------------------------------- TextSnapshot

TextSnapshot::TextSnapshot() = default;

std::size_t TextSnapshot::size() const noexcept { return bytes(root_); }
std::size_t TextSnapshot::line_count() const noexcept { return newlines(root_) + 1; }
std::size_t TextSnapshot::piece_count() const noexcept { return count(root_); }

std::size_t TextSnapshot::line_start(std::size_t line) const noexcept {
    if (line == 0) return 0;
    if (line >= line_count()) return size();
    std::size_t k = line;  // ищем k-й '\n', начало строки — сразу после него
    std::size_t base = 0;
    for (const Node* n = root_.get(); n;) {
        const std::size_t ln = newlines(n->left);
        if (k <= ln) {
            n = n->left.get();
            continue;
        }
        k -= ln;
        base += bytes(n->left);
        if (k <= n->piece.newlines) return base + kth_newline(n->piece, k) + 1;
        k -= n->piece.newlines;
        base += n->piece.len;
        n = n->right.get();
    }
    B3ED_ASSERT_MSG(false, "line index inconsistent");
    return size();
}

std::size_t TextSnapshot::line_end(std::size_t line) const noexcept {
    return line_end_from(line_start(line));
}

std::size_t TextSnapshot::line_end_from(std::size_t start) const noexcept {
    // Ищем первый '\n' от start; обычно он в том же куске, второй спуск по дереву не нужен.
    std::size_t pos = start;
    std::size_t found = size();
    for_each_chunk(start, size() - start, [&](std::string_view c) {
        if (const void* nl = std::memchr(c.data(), '\n', c.size())) {
            found = pos + static_cast<std::size_t>(static_cast<const char*>(nl) - c.data());
            return false;
        }
        pos += c.size();
        return true;
    });
    return found;
}

std::size_t TextSnapshot::line_of_offset(std::size_t offset) const noexcept {
    std::size_t off = std::min(offset, size());
    std::size_t acc = 0;  // число '\n' строго до off
    for (const Node* n = root_.get(); n;) {
        const std::size_t lb = bytes(n->left);
        if (off <= lb) {
            n = n->left.get();
            continue;
        }
        acc += newlines(n->left);
        off -= lb;
        if (off <= n->piece.len) return acc + count_nl(n->piece.data, off);
        acc += n->piece.newlines;
        off -= n->piece.len;
        n = n->right.get();
    }
    return acc;
}

void TextSnapshot::visit_chunks(std::size_t offset, std::size_t len, void* ctx,
                                ChunkFn fn) const {
    const std::size_t begin = std::min(offset, size());
    const std::size_t end = begin + std::min(len, size() - begin);
    if (begin == end) return;
    VisitRange{begin, end, ctx, fn}.visit(root_.get(), 0);
}

std::string TextSnapshot::substr(std::size_t offset, std::size_t len) const {
    std::string out;
    if (offset < size()) out.reserve(std::min(len, size() - offset));
    for_each_chunk(offset, len, [&](std::string_view c) {
        out.append(c);
        return true;
    });
    return out;
}

std::string TextSnapshot::line(std::size_t line) const {
    const std::size_t b = line_start(line);
    return substr(b, line_end_from(b) - b);
}

char TextSnapshot::at(std::size_t offset) const noexcept {
    B3ED_ASSERT(offset < size());
    for (const Node* n = root_.get(); n;) {
        const std::size_t lb = bytes(n->left);
        if (offset < lb) {
            n = n->left.get();
            continue;
        }
        offset -= lb;
        if (offset < n->piece.len) return n->piece.data[offset];
        offset -= n->piece.len;
        n = n->right.get();
    }
    return '\0';
}

// ------------------------------------------------------------------- PieceTree

PieceTree::PieceTree() { storage_ = std::make_shared<Storage>(); }

PieceTree::PieceTree(std::string_view initial) : PieceTree() {
    if (!initial.empty()) build(storage_->append(initial), initial.size());
}

PieceTree PieceTree::adopt(std::string&& text) {
    PieceTree t;
    const std::size_t size = text.size();
    if (size > 0) t.build(t.storage_->adopt(std::move(text)), size);
    return t;
}

void PieceTree::build(const char* data, std::size_t size) {
    // Режем исходный текст на куски по kMaxPiece (ограничивает поиск '\n' в куске).
    for (std::size_t pos = 0; pos < size; pos += kMaxPiece) {
        const auto len = static_cast<uint32_t>(std::min(kMaxPiece, size - pos));
        const Piece p{data + pos, len, count_nl(data + pos, len)};
        root_ = merge(root_, make(p, next_priority(), nullptr, nullptr));
    }
}

uint32_t PieceTree::next_priority() noexcept {
    // xorshift64*: детерминированно и достаточно случайно для treap.
    rng_ ^= rng_ >> 12;
    rng_ ^= rng_ << 25;
    rng_ ^= rng_ >> 27;
    return static_cast<uint32_t>((rng_ * 0x2545F4914F6CDD1Dull) >> 32);
}

void PieceTree::insert(std::size_t offset, std::string_view text) {
    B3ED_VERIFY(offset <= size());
    if (text.empty()) return;

    auto [l, r] = split(root_, offset);
    std::size_t pos = 0;

    // Быстрый путь при наборе текста: если кусок слева кончается ровно на хвосте
    // хранилища, дописываем байты следом и просто удлиняем кусок. Иначе каждая
    // напечатанная буква порождала бы новый кусок.
    if (const Node* last = rightmost(l)) {
        const Piece& p = last->piece;
        if (storage_->is_tail(p.data + p.len)) {
            const std::size_t n =
                std::min({text.size(), storage_->remaining(), kMaxPiece - p.len});
            if (n > 0) {
                const char* dst = storage_->append(text.substr(0, n));
                l = extend_rightmost(l, static_cast<uint32_t>(n), count_nl(dst, n));
                pos = n;
            }
        }
    }

    while (pos < text.size()) {
        const std::size_t n = std::min(kMaxPiece, text.size() - pos);
        const char* dst = storage_->append(text.substr(pos, n));
        const Piece p{dst, static_cast<uint32_t>(n), count_nl(dst, n)};
        l = merge(l, make(p, next_priority(), nullptr, nullptr));
        pos += n;
    }
    root_ = merge(l, r);
}

void PieceTree::erase(std::size_t offset, std::size_t len) {
    B3ED_VERIFY(offset <= size());
    len = std::min(len, size() - offset);
    if (len == 0) return;
    auto [a, rest] = split(root_, offset);
    auto [b, c] = split(rest, len);
    root_ = merge(a, c);
}

void PieceTree::restore(const TextSnapshot& snapshot) {
    B3ED_VERIFY_MSG(snapshot.storage_ == storage_ || !snapshot.root_,
                  "snapshot belongs to another PieceTree");
    root_ = snapshot.root_;
}

}  // namespace b3ed
