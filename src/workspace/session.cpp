// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/session.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>

#include "platform/content_digest.hpp"
#include "platform/fs.hpp"

namespace b3ed {
namespace {

constexpr std::size_t kMaxKeyLength = 128;

bool valid_key(std::string_view key) {
    if (key.empty() || key.size() > kMaxKeyLength) return false;
    return std::ranges::all_of(key, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

std::optional<LineEnding> parse_line_ending(std::string_view s) {
    for (const LineEnding e : {LineEnding::LF, LineEnding::CRLF, LineEnding::CR})
        if (to_string(e) == s) return e;
    return std::nullopt;
}

std::optional<Encoding> parse_encoding(std::string_view s) {
    for (const Encoding e : {Encoding::Utf8, Encoding::Utf16LE, Encoding::Utf16BE})
        if (to_string(e) == s) return e;
    return std::nullopt;
}

// Неотрицательное целое (индекс, смещение).
std::optional<std::size_t> as_index(const json::Value* v) {
    if (!v) return std::nullopt;
    const auto i = v->as_integer();
    if (!i || *i < 0) return std::nullopt;
    return static_cast<std::size_t>(*i);
}

std::optional<std::filesystem::path> as_path(const json::Value* v) {
    const std::string* s = v ? v->as_string() : nullptr;
    if (!s || s->empty()) return std::nullopt;
    return fs::from_utf8(*s);
}

double as_double(const json::Value* v, double fallback) {
    if (!v) return fallback;
    const auto d = v->as_number();
    return d && std::isfinite(*d) ? *d : fallback;
}

bool as_bool(const json::Value* v, bool fallback) {
    if (!v) return fallback;
    return v->as_bool().value_or(fallback);
}

void normalize_weights(SessionLayout& n) {
    const bool valid = n.weights.size() == n.children.size() &&
                       std::ranges::all_of(n.weights, [](double w) { return std::isfinite(w) && w > 0; });
    if (!valid) n.weights.assign(n.children.size(), 1.0);
    double sum = 0;
    for (const double w : n.weights) sum += w;
    for (double& w : n.weights) w /= sum;
}

// Ребёнок-одиночка заменяет узел; доли — нормированы.
void collapse(SessionLayout& n) {
    while (n.children.size() == 1) {
        SessionLayout only = std::move(n.children.front());
        n = std::move(only);
    }
    if (!n.leaf()) normalize_weights(n);
}

SessionLayout parse_layout(const json::Value& v) {
    SessionLayout n;
    n.row = as_bool(v.find("row"), true);
    if (const json::Value* children = v.find("children"); children && children->as_array()) {
        for (const json::Value& c : *children->as_array()) n.children.push_back(parse_layout(c));
        if (const json::Value* w = v.find("weights"); w && w->as_array())
            for (const json::Value& x : *w->as_array()) n.weights.push_back(as_double(&x, 0));
    }
    collapse(n);
    return n;
}

json::Value layout_to_json(const SessionLayout& n) {
    json::Object o;
    if (n.leaf()) return o;
    o.set("row", n.row);
    json::Array weights;
    for (const double w : n.weights) weights.emplace_back(w);
    o.set("weights", std::move(weights));
    json::Array children;
    for (const SessionLayout& c : n.children) children.push_back(layout_to_json(c));
    o.set("children", std::move(children));
    return o;
}

// Раскладка без листьев, для которых keep[i] == false (i — номер листа по порядку).
std::optional<SessionLayout> prune_layout(const SessionLayout& n, const std::vector<bool>& keep, std::size_t& leaf) {
    if (n.leaf()) {
        const bool k = leaf < keep.size() && keep[leaf];
        ++leaf;
        return k ? std::optional(n) : std::nullopt;
    }
    SessionLayout out;
    out.row = n.row;
    for (std::size_t i = 0; i < n.children.size(); ++i) {
        if (auto c = prune_layout(n.children[i], keep, leaf)) {
            out.children.push_back(std::move(*c));
            out.weights.push_back(i < n.weights.size() ? n.weights[i] : 1.0);
        }
    }
    if (out.children.empty()) return std::nullopt;
    collapse(out);
    return out;
}

// Ровный ряд из count листьев (раскладка из файла не подошла к группам).
SessionLayout flat_layout(std::size_t count) {
    SessionLayout n;
    if (count > 1) {
        n.children.resize(count);
        n.weights.assign(count, 1.0 / static_cast<double>(count));
    }
    return n;
}

json::Value history_json(const SearchHistory& history) {
    json::Object root; json::Array queries; json::Array replacements; json::Array locations;
    for (const auto& query : history.queries.entries()) {
        json::Object entry; entry.set("pattern", query.pattern); entry.set("regex", query.regex);
        entry.set("case_sensitive", query.case_sensitive); entry.set("whole_word", query.whole_word);
        queries.emplace_back(std::move(entry));
    }
    for (const auto& text : history.replacements.entries()) replacements.emplace_back(text);
    for (const auto& text : history.locations.entries()) locations.emplace_back(text);
    root.set("queries", std::move(queries)); root.set("replacements", std::move(replacements)); root.set("locations", std::move(locations));
    return root;
}
SearchHistory read_history(const json::Value* value) {
    SearchHistory history;
    if (!value || !value->is_object()) return history;
    std::vector<FindQuery> queries;
    if (const auto* field = value->find("queries"); field && field->as_array()) {
        for (const auto& entry : *field->as_array()) {
            const auto* pattern = entry.find("pattern");
            if (!pattern || !pattern->as_string()) continue;
            FindQuery query{*pattern->as_string(), as_bool(entry.find("regex"), false), as_bool(entry.find("case_sensitive"), false), as_bool(entry.find("whole_word"), false)};
            if (history_valid(query)) queries.push_back(std::move(query));
            if (queries.size() == RecentSearchInputs<FindQuery>::kLimit) break;
        }
    }
    history.queries.restore(std::move(queries));
    const auto strings = [&](std::string_view key) {
        std::vector<std::string> result;
        if (const auto* field = value->find(key); field && field->as_array())
            for (const auto& entry : *field->as_array()) {
                if (const auto* text = entry.as_string(); text && history_valid(*text)) result.push_back(*text);
                if (result.size() == RecentSearchInputs<std::string>::kLimit) break;
            }
        return result;
    };
    history.replacements.restore(strings("replacements")); history.locations.restore(strings("locations"));
    return history;
}

}  // namespace

std::size_t SessionLayout::leaf_count() const noexcept {
    if (leaf()) return 1;
    std::size_t n = 0;
    for (const SessionLayout& c : children) n += c.leaf_count();
    return n;
}

void prune_session(Session& s) {
    // Пустые группы — прочь (вместе с листьями раскладки).
    std::vector<bool> keep;
    keep.reserve(s.groups.size());
    for (const SessionGroup& g : s.groups) keep.push_back(!g.views.empty());
    if (std::ranges::find(keep, true) == keep.end()) {
        s.groups = {SessionGroup{}};
        s.layout = {};
        s.active_group = 0;
    } else if (std::ranges::find(keep, false) != keep.end()) {
        std::size_t leaf = 0;
        s.layout = prune_layout(s.layout, keep, leaf).value_or(SessionLayout{});
        std::size_t new_active = 0;
        std::vector<SessionGroup> groups;
        for (std::size_t i = 0; i < s.groups.size(); ++i) {
            if (!keep[i]) continue;
            if (i == s.active_group) new_active = groups.size();
            groups.push_back(std::move(s.groups[i]));
        }
        s.groups = std::move(groups);
        s.active_group = new_active;
    }
    // Буферы без видов — прочь; индексы в видах — заново.
    std::vector<bool> used(s.buffers.size(), false);
    for (const SessionGroup& g : s.groups)
        for (const SessionView& v : g.views)
            if (v.buffer < used.size()) used[v.buffer] = true;
    std::vector<std::size_t> remap(s.buffers.size(), 0);
    std::vector<SessionBuffer> buffers;
    for (std::size_t i = 0; i < s.buffers.size(); ++i) {
        if (!used[i]) continue;
        remap[i] = buffers.size();
        buffers.push_back(std::move(s.buffers[i]));
    }
    s.buffers = std::move(buffers);
    for (SessionGroup& g : s.groups)
        for (SessionView& v : g.views) v.buffer = remap[v.buffer];
}

json::Value session_to_json(const Session& s) {
    json::Object root;
    root.set("version", SessionStore::kFormatVersion);
    if (s.folder) root.set("folder", fs::to_utf8(*s.folder));
    json::Object sidebar;
    sidebar.set("visible", s.sidebar_visible);
    if (s.sidebar_width > 0) sidebar.set("width", s.sidebar_width);
    root.set("sidebar", std::move(sidebar));

    json::Array buffers;
    for (const SessionBuffer& b : s.buffers) {
        json::Object o;
        if (b.path) o.set("path", fs::to_utf8(*b.path));
        if (!b.syntax.empty()) o.set("syntax", b.syntax);
        if (const auto& u = b.unsaved) {
            json::Object t;
            t.set("key", u->key);
            t.set("line_ending", to_string(u->line_ending));
            t.set("encoding", to_string(u->encoding));
            t.set("bom", u->bom);
            if (u->disk_mtime) t.set("disk_mtime", *u->disk_mtime);
            if (u->disk_missing) t.set("disk_missing", true);
            if (u->disk_revision) t.set("disk_revision", *u->disk_revision);
            if (u->disk_digest) t.set("disk_digest", *u->disk_digest);
            o.set("unsaved", std::move(t));
        }
        buffers.emplace_back(std::move(o));
    }
    root.set("buffers", std::move(buffers));
    root.set("layout", layout_to_json(s.layout));

    json::Array groups;
    for (const SessionGroup& g : s.groups) {
        json::Array views;
        for (const SessionView& v : g.views) {
            json::Object o;
            o.set("buffer", static_cast<std::int64_t>(v.buffer));
            json::Array sels;
            for (const Selection& sel : v.selections)
                sels.emplace_back(json::Array{static_cast<std::int64_t>(sel.anchor), static_cast<std::int64_t>(sel.head)});
            o.set("selections", std::move(sels));
            if (v.primary != 0) o.set("primary", static_cast<std::int64_t>(v.primary));
            o.set("scroll", json::Array{v.scroll_row, v.scroll_column});
            views.emplace_back(std::move(o));
        }
        json::Object o;
        o.set("active", static_cast<std::int64_t>(g.active));
        o.set("views", std::move(views));
        groups.emplace_back(std::move(o));
    }
    root.set("groups", std::move(groups));
    root.set("active_group", static_cast<std::int64_t>(s.active_group));
    json::Array closed;
    for (const auto& p : s.recently_closed) closed.emplace_back(fs::to_utf8(p));
    root.set("recently_closed", std::move(closed));
    root.set("search_history", history_json(s.search_history));
    return root;
}

Result<Session> session_from_json(const json::Value& v, std::vector<std::string>& warnings) {
    if (!v.as_object()) return Error{0, "session: not a JSON object"};
    const auto version = v.find("version") ? v.find("version")->as_integer() : std::nullopt;
    if (!version || *version != SessionStore::kFormatVersion)
        return Error{0, std::format("session: unsupported format version (expected {})", SessionStore::kFormatVersion)};

    Session s;
    s.folder = as_path(v.find("folder"));
    s.search_history = read_history(v.find("search_history"));
    if (const json::Value* sidebar = v.find("sidebar")) {
        s.sidebar_visible = as_bool(sidebar->find("visible"), s.folder.has_value());
        s.sidebar_width = std::max(0.0, as_double(sidebar->find("width"), 0));
    }

    if (const json::Value* buffers = v.find("buffers"); buffers && buffers->as_array()) {
        for (const json::Value& b : *buffers->as_array()) {
            SessionBuffer out;
            out.path = as_path(b.find("path"));
            if (const json::Value* syntax = b.find("syntax"); syntax && syntax->as_string()) out.syntax = *syntax->as_string();
            if (const json::Value* u = b.find("unsaved")) {
                const json::Value* key = u->find("key");
                const std::string* k = key ? key->as_string() : nullptr;
                if (!k || !valid_key(*k)) {
                    warnings.emplace_back("session: unsaved text without a valid key is skipped");
                } else {
                    SessionText t;
                    t.key = *k;
                    const json::Value* le = u->find("line_ending");
                    const json::Value* enc = u->find("encoding");
                    t.line_ending = parse_line_ending(le && le->as_string() ? *le->as_string() : "").value_or(LineEnding::LF);
                    t.encoding = parse_encoding(enc && enc->as_string() ? *enc->as_string() : "").value_or(Encoding::Utf8);
                    t.bom = as_bool(u->find("bom"), false);
                    if (const json::Value* m = u->find("disk_mtime")) t.disk_mtime = m->as_integer();
                    t.disk_missing = as_bool(u->find("disk_missing"), false);
                    if (const auto* revision = u->find("disk_revision"); revision && revision->as_string() &&
                        revision->as_string()->size() <= 512)
                        t.disk_revision = *revision->as_string();
                    if (const auto* digest = u->find("disk_digest");
                        digest && digest->as_string() &&
                        fs::valid_content_digest(*digest->as_string()))
                        t.disk_digest = *digest->as_string();
                    out.unsaved = std::move(t);
                }
            }
            s.buffers.push_back(std::move(out));
        }
    }

    if (const json::Value* groups = v.find("groups"); groups && groups->as_array()) {
        std::size_t dropped = 0;
        for (const json::Value& g : *groups->as_array()) {
            SessionGroup out;
            const std::size_t active = as_index(g.find("active")).value_or(0);
            std::size_t index = 0;
            if (const json::Value* views = g.find("views"); views && views->as_array()) {
                for (const json::Value& view : *views->as_array()) {
                    const auto buffer = as_index(view.find("buffer"));
                    if (!buffer || *buffer >= s.buffers.size()) {
                        ++dropped;
                        ++index;
                        continue;
                    }
                    if (index == active) out.active = out.views.size();
                    ++index;
                    SessionView sv;
                    sv.buffer = *buffer;
                    if (const json::Value* sels = view.find("selections"); sels && sels->as_array()) {
                        for (const json::Value& sel : *sels->as_array()) {
                            const json::Array* pair = sel.as_array();
                            if (!pair || pair->size() != 2) continue;
                            const auto anchor = as_index(pair->data());
                            const auto head = as_index(std::next(pair->data()));
                            if (anchor && head) sv.selections.push_back(Selection::range(*anchor, *head));
                        }
                    }
                    sv.primary = std::min(as_index(view.find("primary")).value_or(0),
                                          sv.selections.empty() ? 0 : sv.selections.size() - 1);
                    const json::Value* scroll = view.find("scroll");
                    if (const json::Array* xy = scroll ? scroll->as_array() : nullptr; xy && xy->size() == 2) {
                        sv.scroll_row = std::max(0.0, as_double(xy->data(), 0));
                        sv.scroll_column = std::max(0.0, as_double(std::next(xy->data()), 0));
                    }
                    out.views.push_back(std::move(sv));
                }
            }
            s.groups.push_back(std::move(out));
        }
        if (dropped) warnings.push_back(std::format("session: {} tabs refer to unknown buffers", dropped));
    }
    if (s.groups.empty()) s.groups.emplace_back();
    s.active_group = std::min(as_index(v.find("active_group")).value_or(0), s.groups.size() - 1);

    if (const json::Value* layout = v.find("layout")) s.layout = parse_layout(*layout);
    if (s.layout.leaf_count() != s.groups.size()) {
        if (v.find("layout")) warnings.emplace_back("session: split layout does not match the groups, using a row");
        s.layout = flat_layout(s.groups.size());
    }

    if (const json::Value* closed = v.find("recently_closed"); closed && closed->as_array())
        for (const json::Value& p : *closed->as_array())
            if (auto path = as_path(&p)) s.recently_closed.push_back(std::move(*path));
    return s;
}

// ------------------------------------------------------- сессии папок

namespace {

std::string folder_key(const std::filesystem::path& folder) {
    std::error_code ec;
    const auto canonical = fs::canonical_path(folder);
    const std::filesystem::path abs = canonical ? *canonical
        : std::filesystem::absolute(folder, ec).lexically_normal();
    std::string path = fs::to_generic_utf8(abs);
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    // FNV-1a: стабилен между запусками и версиями (std::hash — нет).
    std::uint64_t h = 14695981039346656037ULL;
    for (const char c : path) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL;
    }
    std::string name = fs::to_utf8(fs::from_utf8(path).filename());  // без завершающего '/' — имя не пустое
    const auto keep = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
    };
    std::ranges::replace_if(name, [&](char c) { return !keep(c); }, '_');
    if (name.size() > 40) name.resize(40);
    return name.empty() ? std::format("{:016x}", h) : std::format("{:016x}-{}", h, name);
}

}  // namespace

std::filesystem::path session_dir(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder) {
    return state / "sessions" / (folder ? folder_key(*folder) : std::string("no-folder"));
}

std::optional<std::optional<std::filesystem::path>> read_last_session(const std::filesystem::path& state) {
    auto text = fs::read_file(state / "last.json");
    if (!text) return std::nullopt;
    auto v = json::parse(*text);
    if (!v || !v->as_object()) return std::nullopt;
    const json::Value* folder = v->find("folder");
    if (!folder) return std::nullopt;
    return std::optional<std::filesystem::path>(as_path(folder));
}

Status write_last_session(const std::filesystem::path& state, const std::optional<std::filesystem::path>& folder) {
    json::Object o;
    if (folder) {
        const auto canonical = fs::canonical_path(*folder);
        // После удаления алиаса/папки перезапуск должен найти тот же каталог с черновиками.
        o.set("folder", fs::to_utf8(canonical ? *canonical : *folder));
    } else {
        o.set("folder", nullptr);
    }
    std::error_code ec;
    std::filesystem::create_directories(state, ec);
    return fs::write_file_atomic(state / "last.json", json::write(o) + "\n");
}

void migrate_legacy_session(const std::filesystem::path& state) {
    const std::filesystem::path old = state / "session.json";
    std::error_code ec;
    if (!std::filesystem::exists(old, ec)) return;
    std::optional<std::filesystem::path> folder;
    if (auto text = fs::read_file(old)) {
        if (auto v = json::parse(*text); v && v->as_object()) folder = as_path(v->find("folder"));
    }
    const std::filesystem::path dir = session_dir(state, folder);
    std::filesystem::create_directories(dir, ec);
    if (std::filesystem::exists(dir / "session.json", ec)) return;  // уже перенесли (другое окно)
    std::filesystem::rename(old, dir / "session.json", ec);
    if (ec) return;
    if (std::filesystem::exists(state / "buffers", ec)) std::filesystem::rename(state / "buffers", dir / "buffers", ec);
    std::filesystem::remove(state / "session.lock", ec);
    if (!read_last_session(state)) (void)write_last_session(state, folder);
}

// ---------------------------------------------------------------- SessionStore

std::filesystem::path SessionStore::text_file(const std::string& key) const { return dir_ / "buffers" / (key + ".txt"); }

Result<std::optional<Session>> SessionStore::load(std::vector<std::string>& warnings,
                                                  const std::function<bool()>& cancelled,
                                                  bool require_backups) {
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped()) return Error{ECANCELED, "Session loading cancelled"};
    const std::filesystem::path file = session_file();
    std::error_code ec;
    const bool exists = std::filesystem::exists(file, ec);
    if (ec)
        return Error{
            ec.value(),
            std::format("cannot inspect '{}': {}", fs::to_utf8(file), ec.message()),
        };
    if (!exists) return std::optional<Session>{};
    auto snapshot = fs::read_file_snapshot(file, cancelled);
    if (!snapshot) return snapshot.error();
    auto text = std::move(snapshot->bytes);
    auto parsed = json::parse(text);
    if (!parsed) return Error{0, std::format("{}: {}", fs::to_utf8(file), parsed.error().message)};
    auto session = session_from_json(*parsed, warnings);
    if (!session)
        return Error{0, std::format("{}: {}", fs::to_utf8(file), session.error().message)};

    texts_.clear();
    for (SessionBuffer& b : session->buffers) {
        if (!b.unsaved) continue;
        if (stopped()) return Error{ECANCELED, "Session loading cancelled"};
        texts_.insert(b.unsaved->key);
        auto bytes = fs::read_file_snapshot(text_file(b.unsaved->key), cancelled);
        if (stopped()) return Error{ECANCELED, "Session loading cancelled"};
        if (!bytes) {
            if (require_backups) return bytes.error();
            warnings.push_back(std::format(
                "session: unsaved changes of {} are lost: {}",
                b.path ? fs::to_utf8(b.path->filename()) : std::string("an untitled file"),
                bytes.error().message));
            b.unsaved.reset();
            continue;
        }
        auto tree = PieceTree::adopt(std::move(bytes->bytes), cancelled);
        if (!tree) return tree.error();
        b.unsaved->text = tree->snapshot();
    }
    // Остатки прерванной записи: тексты, на которые сессия не ссылается.
    for (const auto& entry : std::filesystem::directory_iterator(dir_ / "buffers", ec)) {
        if (stopped()) return Error{ECANCELED, "Session loading cancelled"};
        const std::filesystem::path& p = entry.path();
        if (p.extension() == ".txt" && valid_key(fs::to_utf8(p.stem())) &&
            !texts_.contains(fs::to_utf8(p.stem())))
            std::filesystem::remove(p, ec);
    }
    last_json_ = std::move(text);
    return std::optional<Session>(std::move(*session));
}

Status SessionStore::save(const Session& s) {
    std::error_code ec;
    std::filesystem::create_directories(dir_ / "buffers", ec);
    if (ec) return Error{ec.value(), std::format("cannot create '{}': {}", fs::to_utf8(dir_ / "buffers"), ec.message())};

    std::set<std::string> referenced;
    for (const SessionBuffer& b : s.buffers) {
        if (!b.unsaved) continue;
        const SessionText& t = *b.unsaved;
        B3ED_VERIFY_MSG(valid_key(t.key), "session text key must be a plain file name");
        referenced.insert(t.key);
        if (texts_.contains(t.key)) continue;  // этот текст уже на диске
        auto file = fs::AtomicFile::create(text_file(t.key));
        if (!file) return Error{file.error()};
        Status st;
        t.text.for_each_chunk(0, t.text.size(), [&](std::string_view chunk) {
            st = file->write(chunk);
            return st.has_value();
        });
        if (!st) return st;
        if (auto c = file->commit(); !c) return c;
        texts_.insert(t.key);
    }

    std::string text = json::write(session_to_json(s));
    text.push_back('\n');
    if (text != last_json_) {
        if (auto st = fs::write_file_atomic(session_file(), text); !st) return st;
        last_json_ = std::move(text);
    }

    // Только теперь session.json на них не ссылается — удалять безопасно.
    for (auto it = texts_.begin(); it != texts_.end();) {
        if (referenced.contains(*it)) {
            ++it;
            continue;
        }
        std::filesystem::remove(text_file(*it), ec);
        it = texts_.erase(it);
    }
    return {};
}

// --------------------------------------------------------------- SessionWriter

SessionWriter::SessionWriter(std::filesystem::path dir, std::function<void()> wake)
    : wake_(std::move(wake)), store_(std::move(dir)), thread_([this](const std::stop_token& st) { run(st); }) {}

SessionWriter::~SessionWriter() {
    thread_.request_stop();
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();  // run() дописывает ожидающую сессию
}

Result<std::optional<Session>> SessionWriter::load(std::vector<std::string>& warnings) {
    const std::scoped_lock lock(io_mutex_);
    return store_.load(warnings);
}

void SessionWriter::submit(Session s) {
    {
        const std::scoped_lock lock(mutex_);
        pending_ = std::move(s);
        ++seq_;
    }
    cv_.notify_one();
}

Status SessionWriter::save_now(const Session& s) {
    std::uint64_t seq = 0;
    {
        const std::scoped_lock lock(mutex_);
        pending_.reset();  // эта сессия новее
        seq = ++seq_;
    }
    return write(s, seq);
}

std::optional<std::string> SessionWriter::take_error() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(error_, std::nullopt);
}

Status SessionWriter::write(const Session& s, std::uint64_t seq) {
    const std::scoped_lock lock(io_mutex_);
    if (seq < written_seq_) return {};  // уже записана более новая
    Status st = store_.save(s);
    if (st) written_seq_ = seq;
    return st;
}

void SessionWriter::run(const std::stop_token& stop) {
    for (;;) {
        std::optional<Session> s;
        std::uint64_t seq = 0;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, stop, [this] { return pending_.has_value(); });
            if (!pending_) return;  // остановка, писать нечего
            s = std::move(pending_);
            pending_.reset();
            seq = seq_;
        }
        if (const Status st = write(*s, seq); !st) {
            {
                const std::scoped_lock lock(mutex_);
                error_ = st.error().message;
            }
            if (wake_) wake_();
        }
    }
}

}  // namespace b3ed
