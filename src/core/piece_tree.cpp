// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/piece_tree.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ranges>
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
        if (off <= n->piece.len) {
            // Для целого куска и для куска без переводов строк итог уже известен.
            // Это важно для частых позиций на длинных строках (результаты поиска).
            if (off == n->piece.len || n->piece.newlines == 0) return acc + n->piece.newlines;
            return acc + count_nl(n->piece.data, off);
        }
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

TextSnapshot::Chunk TextSnapshot::chunk_at(std::size_t offset) const noexcept {
    std::size_t base = 0;
    for (const Node* n = root_.get(); n;) {
        const std::size_t lb = bytes(n->left);
        if (offset < base + lb) {
            n = n->left.get();
            continue;
        }
        const std::size_t piece_start = base + lb;
        if (offset < piece_start + n->piece.len)
            return {std::string_view(n->piece.data, n->piece.len), piece_start};
        base = piece_start + n->piece.len;
        n = n->right.get();
    }
    return {{}, size()};
}

// ------------------------------------------------------------------- PieceTree

PieceTree::PieceTree() { storage_ = std::make_shared<Storage>(); }

PieceTree::PieceTree(std::string_view initial) : PieceTree() {
    if (!initial.empty()) B3ED_VERIFY(build(storage_->append(initial), initial.size()));
}

PieceTree PieceTree::adopt(std::string&& text) {
    return adopt(std::move(text), {}).value();
}
Result<PieceTree> PieceTree::adopt(std::string&& text, const std::function<bool()>& cancelled) {
    if (cancelled && cancelled()) return Error{ECANCELED, "Indexing cancelled"};
    PieceTree t;
    const std::size_t size = text.size();
    if (size > 0) {
        const auto status = t.build(t.storage_->adopt(std::move(text)), size, cancelled);
        if (!status) return status.error();
    }
    return t;
}

Status PieceTree::build(const char* data, std::size_t size,
                        const std::function<bool()>& cancelled) {
    // Режем исходный текст на куски по kMaxPiece (ограничивает поиск '\n' в куске).
    for (std::size_t pos = 0; pos < size; pos += kMaxPiece) {
        if (pos % 65536 == 0 && cancelled && cancelled())
            return Error{ECANCELED, "Indexing cancelled"};
        const auto len = static_cast<uint32_t>(std::min(kMaxPiece, size - pos));
        const Piece p{data + pos, len, count_nl(data + pos, len)};
        root_ = merge(root_, make(p, next_priority(), nullptr, nullptr));
    }
    return {};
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

void PieceTree::apply(std::span<const Edit> edits) {
    if (edits.empty()) return;

    // Модель стоимости (по замерам ed_editing_bench): точечная правка — два split и
    // merge, ~2·глубина аллокаций узлов с атомарными счётчиками; пересборка — O(1)
    // на кусок. Точечная правка дороже куска при пересборке примерно в 30 раз.
    constexpr std::size_t kPointEditCost = 32;
    if (edits.size() * kPointEditCost < piece_count() + kPointEditCost) {
        for (const Edit& e : std::views::reverse(edits)) {
            erase(e.offset, e.length);
            insert(e.offset, e.text);
        }
        return;
    }

    // 1. Куски в порядке следования и их смещения.
    std::vector<Piece> old;
    std::vector<std::size_t> starts;
    old.reserve(piece_count());
    starts.reserve(piece_count());
    {
        std::vector<const Node*> stack;
        std::size_t pos = 0;
        for (const Node* n = root_.get(); n || !stack.empty();) {
            while (n) {
                stack.push_back(n);
                n = n->left.get();
            }
            n = stack.back();
            stack.pop_back();
            old.push_back(n->piece);
            starts.push_back(pos);
            pos += n->piece.len;
            n = n->right.get();
        }
    }

    // 2. Новая последовательность кусков. Соседние куски, лежащие в хранилище
    //    подряд, склеиваются (в пределах kMaxPiece).
    std::vector<Piece> seq;
    seq.reserve(old.size() + (edits.size() * 2));
    const auto emit = [&](const Piece& p) {
        if (p.len == 0) return;
        if (!seq.empty()) {
            Piece& b = seq.back();
            if (b.data + b.len == p.data && b.len + p.len <= kMaxPiece) {
                b.len += p.len;
                b.newlines += p.newlines;
                return;
            }
        }
        seq.push_back(p);
    };
    const auto emit_old = [&](std::size_t from, std::size_t to) {
        if (from >= to) return;
        auto idx = static_cast<std::size_t>(std::ranges::upper_bound(starts, from) - starts.begin()) - 1;
        while (from < to) {
            const Piece& p = old[idx];
            const std::size_t a = from - starts[idx];
            const std::size_t b = std::min<std::size_t>(to - starts[idx], p.len);
            const bool whole = a == 0 && b == p.len;
            const auto len = static_cast<uint32_t>(b - a);
            emit({p.data + a, len, whole ? p.newlines : count_nl(p.data + a, len)});
            from = starts[idx] + b;
            ++idx;
        }
    };
    const auto emit_text = [&](std::string_view text) {
        for (std::size_t pos = 0; pos < text.size(); pos += kMaxPiece) {
            const std::size_t n = std::min(kMaxPiece, text.size() - pos);
            const char* dst = storage_->append(text.substr(pos, n));
            emit({dst, static_cast<uint32_t>(n), count_nl(dst, n)});
        }
    };
    std::size_t pos = 0;
    for (const Edit& e : edits) {
        emit_old(pos, e.offset);
        emit_text(e.text);
        pos = e.offset + e.length;
    }
    emit_old(pos, size());

    // 3. Уплотнение: если куски стали мелкими (типично после ввода на тысячах
    //    курсоров — по куску на курсор на каждое нажатие), дешевле скопировать текст
    //    подряд, чем держать миллион узлов. Старые байты остаются жить для снапшотов.
    constexpr std::size_t kMinAvgPiece = 64;
    std::size_t new_size = size();
    for (const Edit& e : edits) new_size = new_size - e.length + e.text.size();
    if (seq.size() > 16 && new_size / seq.size() < kMinAvgPiece) {
        std::string flat;
        flat.reserve(new_size);
        for (const Piece& p : seq) flat.append(p.data, p.len);
        seq.clear();
        const char* data = storage_->adopt(std::move(flat));
        for (std::size_t off = 0; off < new_size; off += kMaxPiece) {
            const auto len = static_cast<uint32_t>(std::min(kMaxPiece, new_size - off));
            seq.push_back({data + off, len, count_nl(data + off, len)});
        }
    }

    // 4. Сбалансированная сборка: merge половин — O(m) суммарно.
    const auto build = [&](auto&& self, std::size_t l, std::size_t r) -> NodePtr {
        if (l == r) return nullptr;
        if (r - l == 1) return make(seq[l], next_priority(), nullptr, nullptr);
        const std::size_t mid = l + ((r - l) / 2);
        return merge(self(self, l, mid), self(self, mid, r));
    };
    root_ = build(build, 0, seq.size());
}

void PieceTree::restore(const TextSnapshot& snapshot) {
    B3ED_VERIFY_MSG(snapshot.storage_ == storage_ || !snapshot.root_,
                  "snapshot belongs to another PieceTree");
    root_ = snapshot.root_;
}

}  // namespace b3ed
