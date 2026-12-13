#include "vnm_terminal/internal/terminal_search.h"
#include "vnm_terminal/internal/hierarchical_profiler.h"

#include <QByteArray>
#include <QHash>
#include <QLatin1StringMatcher>
#include <QLatin1StringView>
#include <QStringView>
#include <QThreadPool>
#include <QVarLengthArray>
#include <Qt>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

namespace vnm_terminal::internal {

namespace {

struct search_match_span_t
{
    int first_column = 0;
    int column_count = 0;
};

// Keep the common single occurrence in the match row itself.
using Search_match_spans = QVarLengthArray<search_match_span_t, 1>;

struct search_match_row_key_t
{
    bool          active_grid = false;
    std::uint64_t position = 0U;

    friend bool operator==(
        const search_match_row_key_t&,
        const search_match_row_key_t&) = default;

    friend bool operator<(
        const search_match_row_key_t& left,
        const search_match_row_key_t& right)
    {
        return left.active_grid != right.active_grid
            ? left.active_grid < right.active_grid
            : left.position < right.position;
    }
};

struct Search_match_row
{
    terminal_history_handle_t history_handle;
    Search_match_spans        spans;
    int                       first_match_ordinal_in_retained_line = 0;

    auto line_identity() const
    {
        return std::pair{history_handle.byte_sequence, history_handle.content_generation};
    }
};

using Search_match_rows = std::map<search_match_row_key_t, Search_match_row>;

struct Search_corpus_row
{
    std::uint64_t            retained_line_id = 0U;
    std::uint64_t            content_generation = 0U;
    QByteArray               identity_latin1_text;
    std::unique_ptr<Terminal_search_row_text>
                              projection;
    std::int32_t             source_width = 0;

    // A compact Latin-1 row may need only gap metadata for narrower grids.
    const Terminal_search_row_text* utf16_text() const
    {
        return projection && !projection->units.empty() ? projection.get() : nullptr;
    }
};

struct Search_query_text
{
    QStringView utf16;
    QByteArray  latin1;
    bool        latin1_exact = false;
    Qt::CaseSensitivity case_sensitivity = Qt::CaseSensitive;

    // The matcher borrows immutable latin1 storage, shared by query copies and moves.
    std::optional<QLatin1StringMatcher> latin1_matcher;
};

struct Search_corpus
{
    std::deque<Search_corpus_row> primary_retained_rows;
    std::vector<Search_corpus_row> primary_active_rows;
    std::vector<Search_corpus_row> alternate_active_rows;
    std::uint64_t                           first_retained_ordinal = 0U;
    std::uint64_t                           end_retained_ordinal = 0U;
    // Eviction can leave the bound conservative until history empties.
    int                                     retained_width_bound = 0;
    terminal_search_source_identity_t       identity;
    bool                                    initialized = false;
};

Search_corpus_row make_search_corpus_row(Terminal_search_source_row& source)
{
    Search_corpus_row row;
    row.retained_line_id  = source.retained_line_id;
    row.content_generation = source.content_generation;
    row.source_width       = source.text.source_width;

    const bool latin1_identity = source.text.identity_spans &&
        std::all_of(
            source.text.units.begin(),
            source.text.units.end(),
            [](char16_t code_unit) { return code_unit <= 0x00ffU; });
    if (!latin1_identity) {
        row.projection =
            std::make_unique<Terminal_search_row_text>(std::move(source.text));
        return row;
    }

    row.identity_latin1_text = QStringView(
        source.text.units.data(),
        static_cast<qsizetype>(source.text.units.size())).toLatin1();
    if (!source.text.padding_runs.empty()) {
        row.projection = std::make_unique<Terminal_search_row_text>();
        row.projection->padding_runs = std::move(source.text.padding_runs);
    }
    return row;
}

Search_query_text make_search_query_text(const QString& query, bool case_sensitive)
{
    Search_query_text text;
    text.utf16 = QStringView(query);
    text.case_sensitivity = case_sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    text.latin1_exact = std::all_of(
        query.cbegin(),
        query.cend(),
        [](QChar code_unit) { return code_unit.unicode() <= 0x00ffU; });
    if (text.latin1_exact) {
        text.latin1 = query.toLatin1();
        if (!case_sensitive && query.size() > 1) {
            text.latin1_matcher.emplace(
                QLatin1StringView(text.latin1.constData(), text.latin1.size()),
                text.case_sensitivity);
        }
    }
    return text;
}

qsizetype searchable_unit_count(const Search_corpus_row& row, int column_count)
{
    const auto* complex   = row.utf16_text();
    const qsizetype units = complex
        ? static_cast<qsizetype>(complex->units.size())
        : row.identity_latin1_text.size();
    if (column_count >= row.source_width) {
        return units;
    }

    qsizetype count = std::min(units, static_cast<qsizetype>(std::max(0, column_count)));
    if (!row.projection) {
        return count;
    }

    // All units of a cell carry its exclusive end. The first end beyond
    // the grid excludes the entire clipped cell, including combining units.
    if (!row.projection->identity_spans) {
        const auto& spans = row.projection->spans;
        const auto end    = std::ranges::upper_bound(
            spans, column_count, std::less<>{}, &terminal_search_column_span_t::end_column);
        count = end - spans.begin();
    }

    // A gap contributes spaces only if the following cell survived clipping.
    // A written space is an occupied cell and can itself keep a gap interior.
    const auto& runs = row.projection->padding_runs;
    const auto gap   = std::ranges::lower_bound(
        runs, count, std::less<>{}, &terminal_search_padding_run_t::end_unit);
    return gap != runs.end() && gap->first_unit < count ? gap->first_unit : count;
}

Search_match_spans search_row(
    const Search_corpus_row& row,
    const Search_query_text& query,
    qsizetype                unit_count)
{
    Search_match_spans matches;
    const auto* complex = row.utf16_text();
    if (!complex && query.case_sensitivity == Qt::CaseSensitive) {
        if (!query.latin1_exact || query.latin1.isEmpty() || query.latin1.size() > unit_count) {
            return matches;
        }

        const char* const text_begin = row.identity_latin1_text.constData();
        const char* const text_end   = text_begin + unit_count;
        const char* search_from      = text_begin;
        while (search_from <= text_end - query.latin1.size()) {
            const char* const found = std::search(
                search_from,
                text_end,
                query.latin1.cbegin(),
                query.latin1.cend());
            if (found == text_end) {
                break;
            }
            const int first_column = static_cast<int>(found - text_begin);
            matches.push_back({
                first_column,
                static_cast<int>(query.latin1.size()),
            });
            search_from = found + std::max<qsizetype>(1, query.latin1.size());
        }
        return matches;
    }

    // Keep Qt's UTF-16 character search for a one-code-unit query. Non-Latin-1
    // queries also need that path to retain case folds such as U+212A to k.
    const bool use_latin1_matcher = complex == nullptr && query.latin1_matcher.has_value();
    const QLatin1StringView latin1_view(
        row.identity_latin1_text.constData(), complex ? 0 : unit_count);
    const QString latin1_text = complex == nullptr && !use_latin1_matcher
        ? QString::fromLatin1(row.identity_latin1_text.constData(), unit_count)
        : QString();
    const QStringView text = complex != nullptr
        ? QStringView(complex->units.data(), unit_count)
        : QStringView(latin1_text);
    if (query.utf16.isEmpty() || query.utf16.size() > unit_count) {
        return matches;
    }

    qsizetype search_from = 0;
    while (search_from <= unit_count - query.utf16.size()) {
        const qsizetype found = use_latin1_matcher
            ? query.latin1_matcher->indexIn(latin1_view, search_from)
            : text.indexOf(query.utf16, search_from, query.case_sensitivity);
        if (found < 0) {
            break;
        }

        const qsizetype last = found + query.utf16.size() - 1;
        const int first_column = complex == nullptr || complex->identity_spans
            ? static_cast<int>(found)
            : complex->spans[static_cast<std::size_t>(found)].first_column;
        const int end_column = complex == nullptr || complex->identity_spans
            ? static_cast<int>(last) + 1
            : complex->spans[static_cast<std::size_t>(last)].end_column;
        matches.push_back({first_column, std::max(1, end_column - first_column)});
        search_from = found + std::max<qsizetype>(1, query.utf16.size());
    }
    return matches;
}

// Scans visit new rows in key order. Only rows already in the result need
// a lookup. A change in count invalidates the ordinals of later fragments.
bool store_row_matches(
    Search_match_rows&       matches,
    search_match_row_key_t   key,
    const Search_corpus_row& row,
    Search_match_spans       spans,
    bool                     may_replace)
{
    const auto position = may_replace ? matches.lower_bound(key) : matches.end();
    const bool found    = position != matches.end() && position->first == key;
    if (spans.empty()) {
        if (found) {
            matches.erase(position);
        }
        return found;
    }

    const auto handle = terminal_history_handle_from_retained_identity(
        row.retained_line_id, row.content_generation);
    if (!found) {
        matches.emplace_hint(position, key, Search_match_row{handle, std::move(spans), 0});
        return true;
    }

    auto& previous           = position->second;
    const bool count_changed = previous.spans.size() != spans.size();
    previous.history_handle  = handle;
    previous.spans           = std::move(spans);
    return count_changed;
}

}

struct Terminal_search_controller::Shared_state
    : std::enable_shared_from_this<Terminal_search_controller::Shared_state>
{
    struct Desired_work
    {
        QString                           query;
        terminal_search_source_identity_t source_identity;
        std::uint64_t                     query_generation = 0U;
        std::uint64_t                     source_revision = 0U;
        std::uint64_t                     scan_generation = 0U;
        std::int64_t                      preferred_public_row = 0;
        bool                              source_available = false;
        bool                              case_sensitive = true;
    };

    struct Corpus_changes
    {
        std::set<int>                changed_active_rows;
        std::optional<std::uint64_t> retained_rewrite_end;
        bool                         reset_active_rows = false;
        bool                         rescan_all = false;
    };

    struct refresh_anchor_t
    {
        terminal_search_match_identity_t identity;
        std::int64_t                     public_row = 0;
        bool                             retained = false;
        std::uint64_t                    retained_rewrite_end = 0U;
    };

    enum class Publication
    {
        PENDING,
        READY,
        ACCEPTED,
    };

    struct Result
    {
        Search_match_rows                     matches;
        terminal_search_source_identity_t     source_identity;
        QString                               query;
        std::optional<search_match_row_key_t> current_row;
        int                                   current_row_match_ordinal = 0;
        int                                   match_count = 0;
        int                                   retained_match_count = 0;
        QHash<std::pair<std::uint64_t, std::uint64_t>, int>
                                              retained_match_ordinals;
        int                                   current_match_number = 0;
        std::uint64_t                         first_retained_ordinal = 0U;
        std::uint64_t                         end_retained_ordinal = 0U;
        std::uint64_t                         query_generation = 0U;
        std::uint64_t                         source_revision = 0U;
        Publication                           publication = Publication::PENDING;
    };

    explicit Shared_state(std::function<void()> notifier)
    :
        completion_notifier(std::move(notifier))
    {}

    bool refresh_active_rows(
        Desired_work                         desired,
        Terminal_search_source_update&       update)
    {
        std::lock_guard<std::mutex> command_lock(command_mutex);
        if (closed || work_scheduled || !pending_source_updates.empty() ||
            !worker_matches_valid || update.reset_retained_rows ||
            update.rescan_all_rows || !update.retained_rows.empty())
        {
            return false;
        }

        std::lock_guard<std::mutex> corpus_lock(corpus_mutex);
        std::lock_guard<std::mutex> result_lock(result_mutex);
        const auto& previous = corpus.identity;
        const auto& next = update.identity;
        if (!corpus.initialized || result.publication != Publication::ACCEPTED ||
            result.source_identity != previous ||
            result.query != desired.query ||
            result.query_generation != desired.query_generation ||
            previous.active_buffer != next.active_buffer ||
            previous.active_buffer_epoch != next.active_buffer_epoch ||
            previous.row_origin_generation != next.row_origin_generation ||
            previous.content_basis.grid_reflow_generation !=
                next.content_basis.grid_reflow_generation ||
            !grid_sizes_match(previous.grid_size, next.grid_size) ||
            corpus.first_retained_ordinal != update.first_retained_ordinal ||
            corpus.end_retained_ordinal != update.end_retained_ordinal)
        {
            return false;
        }

        auto& active_rows = next.active_buffer == Terminal_buffer_id::PRIMARY
            ? corpus.primary_active_rows
            : corpus.alternate_active_rows;
        std::set<int> changed_rows;
        for (const auto& row : update.active_rows) {
            if (row.active_grid_row < 0 ||
                static_cast<std::size_t>(row.active_grid_row) >= active_rows.size())
            {
                return false;
            }
            changed_rows.insert(row.active_grid_row);
        }
        if (update.reset_active_rows && changed_rows.size() != active_rows.size()) {
            return false;
        }

        // Idle ownership makes this a bounded publication transaction: neither
        // stale row handles nor a worker's temporarily detached result escape.
        const auto refresh_anchor = refresh_anchor_for_result(result);
        desired.scan_generation =
            scan_generation.fetch_add(1U, std::memory_order_acq_rel) + 1U;
        const Search_query_text query = make_search_query_text(desired.query, desired.case_sensitive);
        for (auto& source_row : update.active_rows) {
            const auto index = static_cast<std::size_t>(source_row.active_grid_row);
            active_rows[index] = make_search_corpus_row(source_row);
            const auto& row = active_rows[index];
            store_row_matches(
                result.matches,
                {true, index},
                row,
                search_row(row, query, searchable_unit_count(row, next.grid_size.columns)),
                true);
        }
        corpus.identity = next;
        finish_result(result, desired, refresh_anchor, result.end_retained_ordinal);
        desired_work = std::move(desired);
        return true;
    }

    void request(
        Desired_work                             desired,
        std::optional<Terminal_search_source_update> update = std::nullopt)
    {
        bool schedule = false;
        {
            std::lock_guard<std::mutex> lock(command_mutex);
            if (closed) {
                return;
            }
            // Appends, prefix evictions and dirty rows can catch up from a
            // completed scan. Cancelling for each one starves a new query
            // whenever output arrives faster than a full history pass.
            const auto& previous = desired_work.source_identity;
            const auto& next     = desired.source_identity;
            const bool can_catch_up =
                update && !update->reset_retained_rows && !update->rescan_all_rows &&
                desired_work.source_available && desired.source_available         &&
                desired_work.query_generation == desired.query_generation         &&
                previous.active_buffer        == next.active_buffer               &&
                previous.active_buffer_epoch  == next.active_buffer_epoch         &&
                previous.content_basis.grid_reflow_generation ==
                    next.content_basis.grid_reflow_generation                      &&
                grid_sizes_match(previous.grid_size, next.grid_size);
            desired.scan_generation = can_catch_up
                ? desired_work.scan_generation
                : scan_generation.fetch_add(1U, std::memory_order_acq_rel) + 1U;
            desired_work = std::move(desired);
            if (update.has_value()) {
                pending_source_updates.push_back(std::move(*update));
            }
            if (!work_scheduled) {
                work_scheduled = true;
                schedule = true;
            }
        }
        if (schedule) {
            const std::shared_ptr<Shared_state> self = shared_from_this();
            QThreadPool::globalInstance()->start([self] { self->drain(); });
        }
    }

    void close()
    {
        {
            std::lock_guard<std::mutex> lock(command_mutex);
            closed = true;
            pending_source_updates.clear();
            completion_notifier = {};
            scan_generation.fetch_add(1U, std::memory_order_acq_rel);
        }
        idle.notify_all();
    }

    bool wait_until_idle(std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(command_mutex);
        return idle.wait_for(lock, timeout, [this] { return !work_scheduled || closed; });
    }

    std::optional<terminal_search_match_t> current_match() const
    {
        std::lock_guard<std::mutex> lock(result_mutex);
        return current_match_locked();
    }

    std::optional<std::vector<terminal_history_handle_t>> source_row_handles(
        const terminal_search_source_identity_t& source_identity,
        std::int64_t                             first_public_row,
        int                                      row_count) const
    {
        if (first_public_row < 0 || row_count <= 0) {
            return std::nullopt;
        }

        std::lock_guard<std::mutex> lock(corpus_mutex);
        if (!corpus.initialized || corpus.identity != source_identity) {
            return std::nullopt;
        }

        const std::size_t retained_rows = corpus.identity.active_buffer ==
                Terminal_buffer_id::PRIMARY
            ? corpus.primary_retained_rows.size()
            : 0U;
        const std::vector<Search_corpus_row>& active_rows =
            corpus.identity.active_buffer == Terminal_buffer_id::PRIMARY
                ? corpus.primary_active_rows
                : corpus.alternate_active_rows;
        const std::uint64_t first = static_cast<std::uint64_t>(first_public_row);
        const std::uint64_t count = static_cast<std::uint64_t>(row_count);
        const std::uint64_t total =
            static_cast<std::uint64_t>(retained_rows + active_rows.size());
        if (first > total || count > total - first) {
            return std::nullopt;
        }

        std::vector<terminal_history_handle_t> handles;
        handles.reserve(static_cast<std::size_t>(row_count));
        for (std::uint64_t offset = 0U; offset < count; ++offset) {
            const std::uint64_t public_row = first + offset;
            const Search_corpus_row& row = public_row < retained_rows
                ? corpus.primary_retained_rows[static_cast<std::size_t>(public_row)]
                : active_rows[static_cast<std::size_t>(public_row - retained_rows)];
            handles.push_back(terminal_history_handle_from_retained_identity(
                row.retained_line_id,
                row.content_generation));
        }
        return handles;
    }

    terminal_search_result_state_t committed_result_state() const
    {
        std::lock_guard<std::mutex> lock(result_mutex);
        return {
            result.matches.empty()
                ? Terminal_search_result_status::NO_MATCH
                : Terminal_search_result_status::MATCH,
            result.match_count,
            result.current_match_number,
        };
    }

    bool completion_matches(
        std::uint64_t                           query_generation,
        std::uint64_t                           source_revision,
        const terminal_search_source_identity_t& source_identity)
    {
        std::lock_guard<std::mutex> lock(result_mutex);
        if (result.publication      != Publication::READY ||
            result.query_generation != query_generation   ||
            result.source_revision  != source_revision    ||
            result.source_identity  != source_identity)
        {
            return false;
        }
        result.publication = Publication::ACCEPTED;
        return true;
    }

    bool select_match(bool forward)
    {
        VNM_TERMINAL_PROFILE_SCOPE("Terminal_search_controller::select_match");
        std::lock_guard<std::mutex> lock(result_mutex);
        if (result.matches.empty()) {
            return false;
        }

        auto row = result.current_row.has_value()
            ? result.matches.find(*result.current_row)
            : result.matches.end();
        if (row == result.matches.end()) {
            row = forward ? result.matches.begin() : std::prev(result.matches.end());
            result.current_row = row->first;
            result.current_row_match_ordinal = forward
                ? 0
                : static_cast<int>(row->second.spans.size()) - 1;
            result.current_match_number = forward ? 1 : result.match_count;
            return true;
        }

        const int row_match_count = static_cast<int>(row->second.spans.size());
        if (forward
                ? result.current_row_match_ordinal + 1 < row_match_count
                : result.current_row_match_ordinal > 0)
        {
            result.current_row_match_ordinal += forward ? 1 : -1;
        }
        else {
            if (forward) {
                if (++row == result.matches.end()) {
                    row = result.matches.begin();
                }
                result.current_row_match_ordinal = 0;
            }
            else {
                row = row == result.matches.begin()
                    ? std::prev(result.matches.end())
                    : std::prev(row);
                result.current_row_match_ordinal =
                    static_cast<int>(row->second.spans.size()) - 1;
            }
            result.current_row = row->first;
        }

        result.current_match_number = forward
            ? (result.current_match_number < result.match_count
                ? result.current_match_number + 1
                : 1)
            : (result.current_match_number > 1
                ? result.current_match_number - 1
                : result.match_count);
        return true;
    }

    std::vector<Terminal_render_search_match_span> spans_for_snapshot(
        const Terminal_render_snapshot& snapshot,
        std::uint64_t                   active_buffer_epoch,
        terminal_grid_size_t            native_grid_size) const
    {
        std::lock_guard<std::mutex> lock(result_mutex);
        std::vector<Terminal_render_search_match_span> spans;
        if (result.matches.empty() ||
            result.source_identity.active_buffer != snapshot.viewport.active_buffer ||
            result.source_identity.active_buffer_epoch != active_buffer_epoch       ||
            result.source_identity.row_origin_generation !=
                snapshot.metadata.row_origin_generation                            ||
            !grid_sizes_match(result.source_identity.grid_size, native_grid_size))
        {
            return spans;
        }

        const std::int64_t scrollback_rows = static_cast<std::int64_t>(
            result.end_retained_ordinal - result.first_retained_ordinal);
        for (int viewport_row = 0;
             viewport_row < static_cast<int>(snapshot.visible_line_provenance.size());
             ++viewport_row)
        {
            const Terminal_render_line_provenance& provenance =
                snapshot.visible_line_provenance[static_cast<std::size_t>(viewport_row)];
            const bool active_grid =
                snapshot.viewport.active_buffer == Terminal_buffer_id::ALTERNATE ||
                provenance.logical_row >= scrollback_rows;
            const std::uint64_t position = active_grid
                ? static_cast<std::uint64_t>(
                    snapshot.viewport.active_buffer == Terminal_buffer_id::ALTERNATE
                        ? provenance.logical_row
                        : provenance.logical_row - scrollback_rows)
                : result.first_retained_ordinal +
                    static_cast<std::uint64_t>(provenance.logical_row);
            const auto match_row = result.matches.find({active_grid, position});
            if (match_row == result.matches.end()) {
                continue;
            }

            const terminal_history_handle_t history_handle =
                terminal_history_handle_from_retained_identity(
                    provenance.retained_line_id,
                    provenance.content_generation);
            if (match_row->second.history_handle != history_handle) {
                continue;
            }
            for (int ordinal = 0;
                 ordinal < static_cast<int>(match_row->second.spans.size());
                 ++ordinal)
            {
                const search_match_span_t match = match_row->second.spans[ordinal];
                spans.push_back({
                    viewport_row,
                    match.first_column,
                    match.column_count,
                    result.current_row == match_row->first &&
                        result.current_row_match_ordinal == ordinal,
                });
            }
        }
        return spans;
    }

    mutable std::mutex                       command_mutex;
    std::condition_variable                  idle;
    std::vector<Terminal_search_source_update> pending_source_updates;
    Desired_work                             desired_work;
    std::atomic<std::uint64_t>               scan_generation{0U};
    std::function<void()>                    completion_notifier;
    bool                                     work_scheduled = false;
    bool                                     closed = false;

    Search_corpus                            corpus;
    mutable std::mutex                       corpus_mutex;
    QString                                  worker_query;
    std::uint64_t                            worker_query_generation = 0U;
    bool                                     worker_matches_valid = false;
    // A worker can finish and restart before the owner processes its
    // completion. Only an accepted result can replace this anchor.
    std::optional<refresh_anchor_t>           worker_anchor;

    mutable std::mutex                       result_mutex;
    Result                                   result;

private:
    void discard_result_on_worker()
    {
        Result discarded;
        {
            std::lock_guard<std::mutex> lock(result_mutex);
            discarded = std::move(result);
            result = {};
        }
    }

    void drain()
    {
        for (;;) {
            Desired_work desired;
            std::vector<Terminal_search_source_update> updates;
            {
                std::lock_guard<std::mutex> lock(command_mutex);
                if (closed) {
                    work_scheduled = false;
                    idle.notify_all();
                    return;
                }
                desired = desired_work;
                updates = std::move(pending_source_updates);
                pending_source_updates.clear();
            }

            {
                std::lock_guard<std::mutex> corpus_lock(corpus_mutex);
                const bool same_query =
                    worker_query == desired.query &&
                    worker_query_generation == desired.query_generation;
                const Corpus_changes changes = apply_updates(
                    std::move(updates), same_query && worker_matches_valid);
                if (desired.query.isEmpty() || !desired.source_available) {
                    worker_anchor.reset();
                    worker_query = desired.query;
                    worker_query_generation = desired.query_generation;
                    worker_matches_valid = false;
                }
                else {
                    const auto& source = desired.source_identity;
                    const bool same_buffer = !worker_anchor ||
                        (worker_anchor->identity.buffer_id           == source.active_buffer &&
                         worker_anchor->identity.active_buffer_epoch == source.active_buffer_epoch);
                    if (!same_query || !same_buffer) {
                        worker_anchor.reset();
                    }
                    if (!run_scan(desired, changes, worker_anchor)) {
                        worker_matches_valid = false;
                    }
                }
            }
            if (desired.query.isEmpty() || !desired.source_available) {
                discard_result_on_worker();
            }

            std::function<void()> notify;
            bool done = false;
            {
                std::lock_guard<std::mutex> lock(command_mutex);
                if (closed) {
                    work_scheduled = false;
                    idle.notify_all();
                    return;
                }
                if (desired.scan_generation == desired_work.scan_generation &&
                    desired.source_revision == desired_work.source_revision &&
                    pending_source_updates.empty())
                {
                    work_scheduled = false;
                    if (!desired.query.isEmpty() && desired.source_available) {
                        std::lock_guard<std::mutex> result_lock(result_mutex);
                        result.publication = Publication::READY;
                        notify = completion_notifier;
                    }
                    done = true;
                    idle.notify_all();
                }
            }
            if (notify) {
                notify();
            }
            if (done) {
                return;
            }
        }
    }

    Corpus_changes apply_updates(std::vector<Terminal_search_source_update> updates, bool reuse_matches)
    {
        Corpus_changes changes;
        // The published corpus must stay current even with search closed. Only
        // a continuing query needs the changed rows for an incremental scan.
        changes.rescan_all = !reuse_matches;
        for (Terminal_search_source_update& update : updates) {
            const auto& previous = corpus.identity;
            const auto& next     = update.identity;
            const bool reflowed  =
                previous.grid_size.columns != next.grid_size.columns ||
                previous.content_basis.grid_reflow_generation != next.content_basis.grid_reflow_generation;
            changes.rescan_all =
                changes.rescan_all                                        ||
                update.rescan_all_rows                                    ||
                previous.active_buffer != next.active_buffer              ||
                previous.active_buffer_epoch != next.active_buffer_epoch  ||
                (reflowed && !update.reset_active_rows);
            if (!corpus.initialized || update.reset_retained_rows) {
                if (update.retained_rewrite_end.has_value()) {
                    changes.retained_rewrite_end = update.retained_rewrite_end;
                }
                corpus.primary_retained_rows.clear();
                corpus.first_retained_ordinal = update.first_retained_ordinal;
                corpus.end_retained_ordinal = update.first_retained_ordinal;
                changes.rescan_all = true;
            }

            while (!corpus.primary_retained_rows.empty() &&
                   corpus.first_retained_ordinal < update.first_retained_ordinal)
            {
                corpus.primary_retained_rows.pop_front();
                ++corpus.first_retained_ordinal;
            }
            corpus.first_retained_ordinal = update.first_retained_ordinal;
            if (corpus.primary_retained_rows.empty()) {
                corpus.retained_width_bound = 0;
            }

            for (Terminal_search_source_row& row : update.retained_rows) {
                // A short row sealed on a wide grid stays complete down to
                // its last occupied cell, including that cell's full width.
                const int used_columns = row.text.spans.empty()
                    ? static_cast<int>(row.text.units.size())
                    : row.text.spans.back().end_column;
                corpus.retained_width_bound = std::max(corpus.retained_width_bound, used_columns);
                corpus.primary_retained_rows.push_back(
                    make_search_corpus_row(row));
            }
            corpus.end_retained_ordinal = update.end_retained_ordinal;

            std::vector<Search_corpus_row>& active_rows =
                update.identity.active_buffer == Terminal_buffer_id::PRIMARY
                    ? corpus.primary_active_rows
                    : corpus.alternate_active_rows;
            if (update.reset_active_rows) {
                active_rows.clear();
                active_rows.resize(static_cast<std::size_t>(
                    std::max(0, update.identity.grid_size.rows)));
                changes.reset_active_rows = true;
                changes.changed_active_rows.clear();
            }
            for (Terminal_search_source_row& row : update.active_rows) {
                if (row.active_grid_row < 0 ||
                    row.active_grid_row >= update.identity.grid_size.rows)
                {
                    changes.rescan_all = true;
                    continue;
                }
                const std::size_t active_index =
                    static_cast<std::size_t>(row.active_grid_row);
                if (active_index >= active_rows.size()) {
                    changes.rescan_all = true;
                    continue;
                }
                if (!changes.rescan_all && !changes.reset_active_rows) {
                    changes.changed_active_rows.insert(row.active_grid_row);
                }
                active_rows[active_index] = make_search_corpus_row(row);
            }
            corpus.identity = update.identity;
            corpus.initialized = true;
        }
        return changes;
    }

    bool run_scan(
        const Desired_work&              desired,
        const Corpus_changes&            changes,
        std::optional<refresh_anchor_t>& refresh_anchor)
    {
        const auto cancelled = [&] {
            return scan_generation.load(std::memory_order_acquire) != desired.scan_generation;
        };

        // SEARCHING hides the previous result. Take it off the publication
        // lock before replacing rows or releasing a dense query's storage.
        Result completed;
        {
            std::lock_guard<std::mutex> lock(result_mutex);
            const auto& previous = result.source_identity;
            const auto& next     = desired.source_identity;
            if (result.publication == Publication::ACCEPTED) {
                refresh_anchor.reset();
                if (result.query                 == desired.query            &&
                    result.query_generation      == desired.query_generation &&
                    previous.active_buffer       == next.active_buffer       &&
                    previous.active_buffer_epoch == next.active_buffer_epoch)
                {
                    refresh_anchor = refresh_anchor_for_result(result);
                }
            }
            result.publication = Publication::PENDING;
            // A formerly active match can have retired on either side of a
            // rewrite. Keep the boundary and fallback row across cancellation.
            if (refresh_anchor && changes.retained_rewrite_end.has_value()) {
                refresh_anchor->retained_rewrite_end = *changes.retained_rewrite_end;
                if (refresh_anchor->retained) {
                    refresh_anchor->identity.history_handle = {};
                }
            }
            if (cancelled()) {
                return false;
            }
            std::swap(result, completed);
        }
        if (changes.rescan_all) {
            completed = {};
        }
        else
        if (changes.reset_active_rows) {
            completed.matches.erase(completed.matches.lower_bound({true, 0U}), completed.matches.end());
        }

        const auto query           = make_search_query_text(desired.query, desired.case_sensitive);
        const int columns          = desired.source_identity.grid_size.columns;
        const int previous_columns = completed.source_identity.grid_size.columns;
        auto prefix_end            = evict_retained_matches(completed);
        const auto scan_row = [
                &
            ](
                const Search_corpus_row& row,
                search_match_row_key_t   key,
                bool                     may_replace)
            {
                if (cancelled()) {
                    return false;
                }

                const qsizetype units = searchable_unit_count(row, columns);
                // A surviving ordinal still owns the same sealed row, including
                // its handle and complete column map. Width can only change
                // how many units of that immutable prefix are searchable.
                if (may_replace && !key.active_grid &&
                    units == searchable_unit_count(row, previous_columns))
                {
                    return true;
                }

                const bool count_changed = store_row_matches(
                    completed.matches, key, row, search_row(row, query, units), may_replace);
                if (may_replace && !key.active_grid && count_changed) {
                    prefix_end = 0U;
                }
                return true;
            };

        const bool primary = desired.source_identity.active_buffer == Terminal_buffer_id::PRIMARY;
        if (primary) {
            // Compare the committed and final widths, even when several
            // resizes, appends or evictions were coalesced by the worker.
            const bool may_clip =
                previous_columns != columns &&
                std::min(previous_columns, columns) < corpus.retained_width_bound;
            const auto first = may_clip
                ? corpus.first_retained_ordinal
                : std::max(corpus.first_retained_ordinal, completed.end_retained_ordinal);
            for (auto ordinal = first; ordinal < corpus.end_retained_ordinal; ++ordinal) {
                const auto index = static_cast<std::size_t>(ordinal - corpus.first_retained_ordinal);
                if (!scan_row(
                        corpus.primary_retained_rows[index],
                        {false, ordinal},
                        ordinal < completed.end_retained_ordinal))
                {
                    return false;
                }
            }
        }

        const auto& active_rows = primary ? corpus.primary_active_rows : corpus.alternate_active_rows;
        if (changes.rescan_all || changes.reset_active_rows) {
            for (std::size_t index = 0U; index < active_rows.size(); ++index) {
                if (!scan_row(active_rows[index], {true, index}, false)) {
                    return false;
                }
            }
        }
        else {
            for (int active_row : changes.changed_active_rows) {
                const auto index = static_cast<std::size_t>(active_row);
                if (!scan_row(active_rows[index], {true, index}, true)) {
                    return false;
                }
            }
        }
        if (cancelled()) {
            return false;
        }

        finish_result(completed, desired, refresh_anchor, prefix_end);
        {
            std::lock_guard<std::mutex> lock(result_mutex);
            if (cancelled()) {
                return false;
            }
            std::swap(result, completed);
        }
        worker_query            = desired.query;
        worker_query_generation = desired.query_generation;
        worker_matches_valid    = true;
        return true;
    }

    // Eviction preserves per-line ordinals unless it takes a matching
    // fragment of a line with other matching fragments.
    std::uint64_t evict_retained_matches(Result& completed) const
    {
        std::uint64_t prefix_end = completed.end_retained_ordinal;
        auto row = completed.matches.begin();
        while (row != completed.matches.end() && !row->first.active_grid &&
               row->first.position < corpus.first_retained_ordinal)
        {
            const int count = static_cast<int>(row->second.spans.size());
            const auto line = completed.retained_match_ordinals.find(row->second.line_identity());
            line.value() -= count;
            if (line.value() == 0) {
                completed.retained_match_ordinals.erase(line);
            }
            else {
                prefix_end = 0U;
            }
            completed.retained_match_count -= count;
            completed.current_match_number -= count;
            row = completed.matches.erase(row);
        }
        return prefix_end;
    }

    void finish_result(
        Result&                                completed,
        const Desired_work&                    desired,
        const std::optional<refresh_anchor_t>& refresh_anchor,
        std::uint64_t                          prefix_end = 0U)
    {
        completed.source_identity = desired.source_identity;
        completed.query = desired.query;
        completed.query_generation = desired.query_generation;
        completed.source_revision = desired.source_revision;
        completed.first_retained_ordinal = corpus.first_retained_ordinal;
        completed.end_retained_ordinal = corpus.end_retained_ordinal;
        if (prefix_end == 0U) {
            completed.retained_match_count = 0;
            completed.retained_match_ordinals.clear();
            const auto matching_lines = std::min(
                completed.matches.size(), corpus.primary_retained_rows.size());
            if (matching_lines > 0U) {
                completed.retained_match_ordinals.reserve(static_cast<qsizetype>(matching_lines));
            }
        }
        const int prefix_count = completed.retained_match_count;
        completed.match_count = prefix_count;
        std::map<std::pair<std::uint64_t, std::uint64_t>, int> next_match_ordinals;
        const auto first_row = completed.matches.lower_bound({false, prefix_end});
        for (auto match_row = first_row; match_row != completed.matches.end(); ++match_row) {
            auto& [key, row] = *match_row;
            const auto line = row.line_identity();
            int* ordinal = nullptr;
            if (key.active_grid) {
                auto [position, inserted] = next_match_ordinals.try_emplace(line, 0);
                if (inserted) {
                    position->second = completed.retained_match_ordinals.value(line);
                }
                ordinal = &position->second;
            }
            else {
                ordinal = &completed.retained_match_ordinals[line];
                completed.retained_match_count += static_cast<int>(row.spans.size());
            }
            int& next_match_ordinal = *ordinal;
            row.first_match_ordinal_in_retained_line = next_match_ordinal;
            next_match_ordinal += static_cast<int>(row.spans.size());
            completed.match_count += static_cast<int>(row.spans.size());
        }

        // A private pass can have picked a provisional match. Reuse an
        // eviction-adjusted index only for the exact accepted occurrence.
        const bool has_identity = refresh_anchor &&
            terminal_history_handle_has_identity(refresh_anchor->identity.history_handle);
        if (has_identity && completed.current_row && !completed.current_row->active_grid &&
            completed.current_row->position >= completed.first_retained_ordinal          &&
            completed.current_row->position >= refresh_anchor->retained_rewrite_end       &&
            completed.current_row->position < prefix_end)
        {
            const auto current = current_match_for_result(completed);
            if (current && current->identity == refresh_anchor->identity) {
                return;
            }
        }

        completed.current_row.reset();
        completed.current_row_match_ordinal = 0;
        completed.current_match_number = 0;
        if (has_identity) {
            int number = prefix_count;
            for (auto match_row = first_row; match_row != completed.matches.end(); ++match_row) {
                const auto& [key, row] = *match_row;
                const int row_match_count = static_cast<int>(row.spans.size());
                const int match_ordinal =
                    refresh_anchor->identity.match_ordinal_in_retained_line -
                    row.first_match_ordinal_in_retained_line;
                if ((key.active_grid || key.position >= refresh_anchor->retained_rewrite_end) &&
                    row.history_handle == refresh_anchor->identity.history_handle &&
                    match_ordinal >= 0 && match_ordinal < row_match_count)
                {
                    completed.current_row = key;
                    completed.current_row_match_ordinal = match_ordinal;
                    completed.current_match_number = number + match_ordinal + 1;
                    break;
                }
                number += row_match_count;
            }
        }
        if (!completed.current_row.has_value() && !completed.matches.empty()) {
            const std::int64_t preferred_public_row = refresh_anchor.has_value()
                ? refresh_anchor->public_row
                : desired.preferred_public_row;
            // Both ends of the retained prefix have known display indices.
            // An opening query near the tail can now be inside that prefix
            // after appends. Count back from the tail instead of walking it all.
            const auto prefix_rows = prefix_count > 0
                ? static_cast<std::int64_t>(prefix_end - completed.first_retained_ordinal)
                : 0;
            const bool from_front = preferred_public_row <= prefix_rows / 2;
            auto selected = from_front ? completed.matches.begin() : first_row;
            int number = from_front ? 1 : prefix_count + 1;
            while (selected != completed.matches.begin()) {
                const auto previous = std::prev(selected);
                if (public_row_for_key(completed, previous->first) < preferred_public_row) {
                    break;
                }
                selected = previous;
                number -= static_cast<int>(selected->second.spans.size());
            }
            while (selected != completed.matches.end() &&
                   public_row_for_key(completed, selected->first) <
                       preferred_public_row)
            {
                number += static_cast<int>(selected->second.spans.size());
                ++selected;
            }
            if (selected == completed.matches.end()) {
                selected = completed.matches.begin();
                number = 1;
            }
            completed.current_row = selected->first;
            completed.current_row_match_ordinal = 0;
            completed.current_match_number = number;
        }
    }

    static std::int64_t public_row_for_key(
        const Result&          completed,
        search_match_row_key_t key)
    {
        if (!key.active_grid) {
            return static_cast<std::int64_t>(
                key.position - completed.first_retained_ordinal);
        }
        const std::int64_t active_row = static_cast<std::int64_t>(key.position);
        return completed.source_identity.active_buffer == Terminal_buffer_id::PRIMARY
            ? static_cast<std::int64_t>(
                completed.end_retained_ordinal -
                    completed.first_retained_ordinal) + active_row
            : active_row;
    }

    static std::optional<terminal_search_match_t> current_match_for_result(
        const Result& completed)
    {
        if (!completed.current_row.has_value()) {
            return std::nullopt;
        }
        const auto row = completed.matches.find(*completed.current_row);
        if (row == completed.matches.end() ||
            completed.current_row_match_ordinal < 0 ||
            completed.current_row_match_ordinal >=
                static_cast<int>(row->second.spans.size()))
        {
            return std::nullopt;
        }

        const search_match_span_t span = row->second.spans[completed.current_row_match_ordinal];
        return terminal_search_match_t{
            {
                completed.source_identity.active_buffer,
                completed.source_identity.active_buffer_epoch,
                row->second.history_handle,
                row->second.first_match_ordinal_in_retained_line +
                    completed.current_row_match_ordinal,
            },
            public_row_for_key(completed, row->first),
            span.first_column,
            span.column_count,
        };
    }

    static std::optional<refresh_anchor_t> refresh_anchor_for_result(const Result& completed)
    {
        const auto match = current_match_for_result(completed);
        if (!match) {
            return std::nullopt;
        }
        return refresh_anchor_t{match->identity, match->public_row, !completed.current_row->active_grid};
    }

    std::optional<terminal_search_match_t> current_match_locked() const
    {
        return current_match_for_result(result);
    }
};

Terminal_search_controller::Terminal_search_controller(
    std::function<void()> completion_notifier)
:
    m_shared(std::make_shared<Shared_state>(std::move(completion_notifier)))
{
}

Terminal_search_controller::~Terminal_search_controller()
{
    m_shared->close();
}

void Terminal_search_controller::clear()
{
    m_query.clear();
    ++m_query_generation;
    m_searching = false;
    request_current_query();
}

void Terminal_search_controller::set_source_unavailable(QString query)
{
    m_query = std::move(query);
    ++m_query_generation;
    m_source_available = false;
    m_searching = false;
    request_current_query();
}

void Terminal_search_controller::set_query(
    QString      query,
    std::int64_t preferred_public_row)
{
    if (query == m_query && m_source_available) {
        return;
    }

    m_query = std::move(query);
    m_preferred_public_row = preferred_public_row;
    ++m_query_generation;
    m_searching = m_source_available && !m_query.isEmpty();
    request_current_query();
}

void Terminal_search_controller::set_case_sensitive(bool case_sensitive)
{
    if (m_case_sensitive == case_sensitive) {
        return;
    }
    m_case_sensitive = case_sensitive;
    ++m_query_generation;
    m_searching = m_source_available && !m_query.isEmpty();
    request_current_query();
}

void Terminal_search_controller::update_source(Terminal_search_source_update update)
{
    const bool can_refresh = m_source_available && !m_searching && !m_query.isEmpty();
    m_source_identity = update.identity;
    m_source_revision = update.revision;
    m_source_available = true;
    if (!m_query.isEmpty()) {
        m_searching = true;
    }

    Shared_state::Desired_work desired;
    desired.query                   = m_query;
    desired.case_sensitive          = m_case_sensitive;
    desired.source_identity         = m_source_identity;
    desired.query_generation        = m_query_generation;
    desired.source_revision         = m_source_revision;
    desired.preferred_public_row    = m_preferred_public_row;
    desired.source_available        = m_source_available;
    if (can_refresh && m_shared->refresh_active_rows(desired, update)) {
        m_searching = false;
        return;
    }
    m_shared->request(std::move(desired), std::move(update));
}

bool Terminal_search_controller::process_completion()
{
    if (!m_searching) {
        return false;
    }
    if (!m_shared->completion_matches(
            m_query_generation,
            m_source_revision,
            m_source_identity))
    {
        return false;
    }

    m_searching = false;
    return true;
}

bool Terminal_search_controller::wait_for_completion_for_testing(
    std::chrono::milliseconds timeout)
{
    if (!m_shared->wait_until_idle(timeout)) {
        return false;
    }
    return process_completion() ||
        (!m_searching && m_source_available && !m_query.isEmpty());
}

bool Terminal_search_controller::wait_for_idle_for_testing(
    std::chrono::milliseconds timeout)
{
    return m_shared->wait_until_idle(timeout);
}

terminal_search_result_state_t Terminal_search_controller::result_state() const
{
    if (m_query.isEmpty()) {
        return {};
    }
    if (!m_source_available) {
        return {Terminal_search_result_status::SOURCE_UNAVAILABLE, 0, 0};
    }
    if (m_searching) {
        return {Terminal_search_result_status::SEARCHING, 0, 0};
    }
    return m_shared->committed_result_state();
}

std::optional<terminal_search_match_t> Terminal_search_controller::current_match() const
{
    return !m_searching && m_source_available && !m_query.isEmpty()
        ? m_shared->current_match()
        : std::nullopt;
}

std::optional<std::vector<terminal_history_handle_t>>
Terminal_search_controller::source_row_handles(
    std::int64_t first_public_row,
    int          row_count) const
{
    return !m_searching && m_source_available && !m_query.isEmpty()
        ? m_shared->source_row_handles(
            m_source_identity,
            first_public_row,
            row_count)
        : std::nullopt;
}

bool Terminal_search_controller::select_next()
{
    return !m_searching && m_source_available && !m_query.isEmpty() && m_shared->select_match(true);
}

bool Terminal_search_controller::select_previous()
{
    return !m_searching && m_source_available && !m_query.isEmpty() && m_shared->select_match(false);
}

std::vector<Terminal_render_search_match_span>
Terminal_search_controller::spans_for_snapshot(
    const Terminal_render_snapshot& snapshot,
    std::uint64_t                   active_buffer_epoch) const
{
    return !m_searching && m_source_available && !m_query.isEmpty()
        ? m_shared->spans_for_snapshot(snapshot, active_buffer_epoch, snapshot.grid_size)
        : std::vector<Terminal_render_search_match_span>{};
}

std::vector<Terminal_render_search_match_span>
Terminal_search_controller::spans_for_row_coverage(
    const Terminal_render_snapshot& source,
    std::uint64_t                   active_buffer_epoch) const
{
    return !m_searching && m_source_available && !m_query.isEmpty() &&
            render_snapshot_row_coverage_is_coherent(source)
        ? m_shared->spans_for_snapshot(*source.row_coverage_snapshot,
            active_buffer_epoch, source.grid_size)
        : std::vector<Terminal_render_search_match_span>{};
}

void Terminal_search_controller::request_current_query()
{
    Shared_state::Desired_work desired;
    desired.query                   = m_query;
    desired.case_sensitive          = m_case_sensitive;
    desired.source_identity         = m_source_identity;
    desired.query_generation        = m_query_generation;
    desired.source_revision         = m_source_revision;
    desired.preferred_public_row    = m_preferred_public_row;
    desired.source_available        = m_source_available;
    m_shared->request(std::move(desired));
}

}
