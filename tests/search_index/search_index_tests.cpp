#include "vnm_terminal/internal/terminal_screen_model.h"
#include "vnm_terminal/internal/terminal_search.h"
#include "helpers/search_worker_barrier.h"
#include "helpers/test_check.h"

#include <QByteArray>
#include <QString>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <utility>
#include <vector>

namespace term = vnm_terminal::internal;

namespace {

using vnm_terminal::test_helpers::check;
using vnm_terminal::test_helpers::Search_worker_barrier;

// The published render snapshot is the oracle for search text. This is the
// transcription of searchable_projection_row, applied to the cells a snapshot
// actually emitted for one visible row.
term::Terminal_search_row_text expected_row_text_from_snapshot(
    const term::Terminal_render_snapshot& snapshot,
    int                                   snapshot_row)
{
    term::Terminal_search_row_text expected;
    int                            next_column = 0;
    for (const term::Terminal_render_cell& cell : snapshot.cells) {
        if (cell.position.row != snapshot_row ||
            cell.wide_continuation ||
            cell.text.is_empty())
        {
            continue;
        }

        while (next_column < cell.position.column) {
            expected.append_padding_column(next_column);
            ++next_column;
        }

        const int end_column = cell.position.column + std::max(1, cell.display_width);
        const QString cell_text = cell.text.to_qstring();
        expected.append_cell_text(cell_text, cell.position.column, end_column);
        next_column = std::max(next_column, end_column);
    }

    return expected;
}

QString describe_row_text(const term::Terminal_search_row_text& text)
{
    QString description = QStringLiteral("\"%1\" spans[").arg(text.view().toString());
    for (const term::terminal_search_column_span_t& span : text.spans) {
        description += QStringLiteral("%1:%2 ").arg(span.first_column).arg(span.end_column);
    }
    return description + QLatin1Char(']');
}

bool check_row_parity(
    const term::Terminal_search_row_text& expected,
    const term::Terminal_search_row_text& actual,
    const char*                           label,
    int                                   logical_row)
{
    if (expected.units == actual.units && expected.spans == actual.spans) {
        return true;
    }

    std::cerr << "FAIL: " << label << " logical row " << logical_row
        << " expected " << describe_row_text(expected).toUtf8().constData()
        << " actual "   << describe_row_text(actual).toUtf8().constData() << '\n';
    return false;
}

bool test_identity_spans_stay_implicit_until_needed()
{
    term::Terminal_search_row_text text;
    text.append_cell_text(QStringView(u"a"), 0, 1);
    text.append_cell_text(QStringView(u"b"), 1, 2);
    text.append_cell_text(QStringView(u"c"), 2, 3);
    bool ok = true;
    ok &= check(
        text.identity_spans && text.spans.empty() && text.view() == QStringView(u"abc"),
        "ordinary single-width search text keeps identity spans implicit");

    text.append_cell_text(QStringView(u"xy"), 3, 5);
    ok &= check(
        !text.identity_spans && text.spans.size() == text.units.size() &&
            text.spans[0] == term::terminal_search_column_span_t{0, 1} &&
            text.spans[2] == term::terminal_search_column_span_t{2, 3} &&
            text.spans[3] == term::terminal_search_column_span_t{3, 5} &&
            text.spans[4] == term::terminal_search_column_span_t{3, 5},
        "the first non-identity cell backfills exact spans for preceding text");
    return ok;
}

term::Terminal_search_source_row search_test_row(
    std::uint64_t identity,
    int           active_row,
    QStringView   text)
{
    term::Terminal_search_source_row row;
    row.retained_line_id = identity;
    row.content_generation = 1U;
    row.active_grid_row = active_row;
    row.text.source_width = 20;
    for (qsizetype column = 0; column < text.size(); ++column) {
        row.text.append_cell_text(text.mid(column, 1), static_cast<int>(column),
            static_cast<int>(column) + 1);
    }
    return row;
}

bool test_case_mode_rescans_and_preserves_unicode_cell_spans()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update source;
    source.identity.grid_size = {4, 20};
    source.identity.active_buffer_epoch = 1U;
    source.revision = 1U;
    source.reset_active_rows = true;
    source.active_rows.push_back(search_test_row(1U, 0, u"Alpha ALPHA alpha"));
    source.active_rows.push_back(search_test_row(2U, 1, u"k K"));
    auto wide_row = search_test_row(3U, 2, u"");
    wide_row.text.append_cell_text(QStringView(u"\u00c4"), 2, 4);
    source.active_rows.push_back(std::move(wide_row));
    source.active_rows.push_back(search_test_row(4U, 3, u"\u00c9x \u00e9X"));
    search.update_source(std::move(source));
    search.set_query(QStringLiteral("Alpha"), 0);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "case-sensitive search completes");
    ok &= check(search.result_state().match_count == 1,
        "terminal search retains exact matching by default");
    search.set_case_sensitive(false);
    search.set_case_sensitive(true);
    search.set_case_sensitive(false);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "latest case mode completes after rapid toggles");
    ok &= check(search.result_state().match_count == 3,
        "insensitive search rescans unchanged query and discards stale exact results");
    search.set_query(QStringLiteral("\u212a"), 0);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "Unicode query against Latin-1 cells completes");
    ok &= check(search.result_state().match_count == 2,
        "Kelvin sign matches both cases of Latin-1 k through Unicode case folding");
    search.set_query(QStringLiteral("\u00e4"), 2);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "insensitive wide-cell match completes");
    const auto match = search.current_match();
    ok &= check(match && match->first_column == 2 && match->column_count == 2,
        "insensitive Unicode matches retain the original cell span");
    search.set_query(QStringLiteral("\u00e9"), 3);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "insensitive Latin-1 match completes");
    const auto latin1_match = search.current_match();
    ok &= check(search.result_state().match_count == 2 && latin1_match &&
        latin1_match->first_column == 0 && latin1_match->column_count == 1,
        "insensitive Latin-1 matches retain exact single-column spans");
    search.set_query(QStringLiteral("\u00e9x"), 3);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "insensitive Latin-1 substring match completes");
    const auto latin1_substring_match = search.current_match();
    ok &= check(search.result_state().match_count == 2 && latin1_substring_match &&
        latin1_substring_match->first_column == 0 && latin1_substring_match->column_count == 2,
        "insensitive Latin-1 substrings retain exact column spans");
    return ok;
}

bool test_active_search_refresh_preserves_retained_prefix_and_navigation()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update initial;
    initial.identity.grid_size = {3, 20};
    initial.identity.active_buffer_epoch = 1U;
    initial.revision = 1U;
    initial.end_retained_ordinal = 1U;
    initial.reset_retained_rows = true;
    initial.reset_active_rows = true;
    initial.retained_rows.push_back(search_test_row(1U, -1, u"aa"));
    initial.active_rows.push_back(search_test_row(1U, 0, u"a"));
    initial.active_rows.push_back(search_test_row(2U, 1, u"a"));
    initial.active_rows.push_back(search_test_row(3U, 2, u"-"));
    search.update_source(initial);
    search.set_query(QStringLiteral("a"), 1);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "initial controller search completes");
    auto current = search.current_match();
    ok &= check(current.has_value() &&
        current->identity.match_ordinal_in_retained_line == 2 &&
        search.result_state().current_match == 3,
        "active continuation counts matching retained fragments in its identity");

    auto refresh = [&](int row, QStringView text) {
        term::Terminal_search_source_update update;
        update.identity = initial.identity;
        update.identity.content_basis.content_generation = ++initial.revision;
        update.revision = initial.revision;
        update.end_retained_ordinal = 1U;
        update.active_rows.push_back(search_test_row(
            row == 0 ? 1U : static_cast<std::uint64_t>(row + 1), row, text));
        search.update_source(std::move(update));
    };
    refresh(2, u"aa");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::MATCH, 6, 3},
        "active match insertion immediately preserves exact retained prefix and current index");
    current = search.current_match();
    ok &= check(current.has_value() && current->identity.match_ordinal_in_retained_line == 2,
        "active refresh preserves a shared-line match ordinal");
    ok &= check(search.select_previous() && search.result_state().current_match == 2,
        "navigation crosses from active results into retained history immediately");
    refresh(0, u"-");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::MATCH, 5, 2},
        "active removal cannot change a retained current match index");
    ok &= check(search.select_next() && search.result_state().current_match == 3,
        "navigation skips the removed active match");
    refresh(1, u"-");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::MATCH, 4, 3},
        "removing current active match selects the following row with exact count");
    refresh(2, u"-");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::MATCH, 2, 1},
        "removing the final active match wraps to the first retained match");

    search.set_query(QStringLiteral("missing"), 0);
    ok &= check(search.result_state().status == term::Terminal_search_result_status::SEARCHING &&
        !search.current_match().has_value(),
        "new queries never expose the prior query's retained or active matches");
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "replacement query completes");
    refresh(2, u"missing");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::MATCH, 1, 1},
        "same-query refresh can immediately create its first match");
    refresh(2, u"-");
    ok &= check(search.result_state() == term::terminal_search_result_state_t{
        term::Terminal_search_result_status::NO_MATCH, 0, 0},
        "same-query refresh immediately removes its final match");

    term::Terminal_search_source_update reflow;
    reflow.identity = initial.identity;
    reflow.identity.content_basis.grid_reflow_generation = 1U;
    reflow.revision = ++initial.revision;
    reflow.end_retained_ordinal = 1U;
    reflow.rescan_all_rows = true;
    search.update_source(std::move(reflow));
    ok &= check(search.result_state().status == term::Terminal_search_result_status::SEARCHING,
        "structural updates retain the asynchronous publication boundary");
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "structural refresh completes");
    return ok;
}

bool test_active_reset_preserves_retained_matches_with_history_changes()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update initial;
    initial.identity.grid_size           = {3, 20};
    initial.identity.active_buffer_epoch = 1U;
    initial.revision                     = 1U;
    initial.end_retained_ordinal         = 3U;
    initial.reset_retained_rows          = true;
    initial.reset_active_rows            = true;
    initial.retained_rows = {
        search_test_row(1U, -1, u"a"),
        search_test_row(2U, -1, u"a"),
        search_test_row(3U, -1, u"-"),
    };
    initial.active_rows = {
        search_test_row(4U, 0, u"a"),
        search_test_row(5U, 1, u"aa"),
        search_test_row(6U, 2, u"a"),
    };
    search.update_source(initial);
    search.set_query(QStringLiteral("a"), 1);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "search with retained and active matches completes");
    ok &= check(search.result_state().match_count == 6 &&
        search.result_state().current_match == 2,
        "initial search selects the requested retained row");
    const auto retained_anchor = search.current_match();

    term::Terminal_search_source_update replacement;
    replacement.identity               = initial.identity;
    replacement.revision               = 2U;
    replacement.first_retained_ordinal = 1U;
    replacement.end_retained_ordinal   = 4U;
    replacement.reset_active_rows      = true;
    replacement.retained_rows.push_back(search_test_row(7U, -1, u"aa"));
    replacement.active_rows = {
        search_test_row(8U,  0, u"-"),
        search_test_row(9U,  1, u"a"),
        search_test_row(10U, 2, u"-"),
    };
    search.update_source(replacement);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "active replacement with retained append and eviction completes");
    const auto current = search.current_match();
    ok &= check(
        retained_anchor && current && current->identity == retained_anchor->identity &&
            current->public_row == 0 && search.result_state().match_count == 4 &&
            search.result_state().current_match == 1,
        "retained match identity survives eviction while counts include appended and replaced rows");
    ok &= check(search.select_previous() && search.result_state().current_match == 4,
        "navigation wraps to the final replacement active match");

    {
        Search_worker_barrier barrier;
        if (!check(barrier.started(), "search worker barrier starts")) {
            return false;
        }

        // A source-origin change queues the first update. The following reset
        // supersedes that active row before the worker can consume either one.
        term::Terminal_search_source_update queued;
        queued.identity                      = replacement.identity;
        queued.identity.row_origin_generation = 1U;
        queued.revision                      = 3U;
        queued.first_retained_ordinal        = 1U;
        queued.end_retained_ordinal          = 4U;
        queued.active_rows.push_back(search_test_row(11U, 2, u"aa"));
        search.update_source(queued);

        term::Terminal_search_source_update shorter;
        shorter.identity               = queued.identity;
        shorter.identity.grid_size.rows = 1;
        shorter.revision               = 4U;
        shorter.first_retained_ordinal = 1U;
        shorter.end_retained_ordinal   = 4U;
        shorter.reset_active_rows      = true;
        shorter.active_rows.push_back(search_test_row(12U, 0, u"a"));
        search.update_source(std::move(shorter));
        barrier.release();
        ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
            "queued active mutation followed by a shorter replacement completes");
    }

    ok &= check(search.result_state().match_count == 4 &&
        search.result_state().current_match == 1,
        "shorter active replacement removes obsolete rows and preserves the retained prefix");
    ok &= check(search.select_previous(), "navigation reaches the shortened active grid");
    const auto shortened_match = search.current_match();
    ok &= check(shortened_match && shortened_match->identity.history_handle.row_sequence == 12U &&
        shortened_match->public_row == 3 && search.result_state().current_match == 4,
        "queued superseded rows cannot retain matches outside the replacement grid");
    return ok;
}

bool test_history_refresh_tracks_line_fragments_and_evicted_anchors()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update source;
    source.identity.grid_size           = {1, 20};
    source.identity.active_buffer_epoch = 1U;
    source.revision                     = 1U;
    source.end_retained_ordinal         = 3U;
    source.reset_retained_rows          = true;
    source.reset_active_rows            = true;
    source.retained_rows = {
        search_test_row(1U, -1, u"aa"),
        search_test_row(2U, -1, u"a"),
        search_test_row(3U, -1, u"a"),
    };
    source.active_rows = {search_test_row(3U, 0, u"aa")};
    search.update_source(source);
    search.set_query(QStringLiteral("a"), 3);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "search completes on an active continuation of a retained line");
    const auto anchor = search.current_match();

    source.reset_retained_rows    = false;
    source.revision               = 2U;
    source.first_retained_ordinal = 1U;
    source.end_retained_ordinal   = 4U;
    source.retained_rows = {search_test_row(3U, -1, u"aa")};
    source.active_rows   = {search_test_row(4U, 0, u"-")};
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "the active continuation scrolls into retained history");
    auto current = search.current_match();
    ok &= check(anchor && current && current->identity == anchor->identity &&
        current->identity.match_ordinal_in_retained_line == 1 && current->public_row == 2 &&
        search.result_state().current_match == 3 && search.result_state().match_count == 4,
        "the retired fragment retains its match after two earlier matches are evicted");

    ok &= check(search.select_previous() && search.select_previous(),
        "select the oldest retained match");
    source.revision               = 3U;
    source.first_retained_ordinal = 2U;
    source.retained_rows.clear();
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "the oldest retained match is evicted");
    current = search.current_match();
    ok &= check(current && current->identity.history_handle.row_sequence == 3U &&
        current->public_row == 0 && search.result_state().current_match == 1,
        "the first surviving match at the prior public row becomes current");

    ok &= check(search.select_previous(), "select the final match in the retained line");
    source.revision               = 4U;
    source.first_retained_ordinal = 3U;
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "eviction removes the first matching fragment of the retained line");
    current = search.current_match();
    ok &= check(current && current->identity.match_ordinal_in_retained_line == 0 &&
        current->public_row == 0 && current->first_column == 0 &&
        search.result_state().current_match == 1 && search.result_state().match_count == 2,
        "the lost ordinal wraps to the first match of the remaining fragment");
    return ok;
}

bool test_history_rewrite_invalidates_only_retained_anchors()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update source;
    source.identity.grid_size           = {1, 20};
    source.identity.active_buffer_epoch = 1U;
    source.revision                     = 1U;
    source.end_retained_ordinal         = 2U;
    source.reset_retained_rows          = true;
    source.reset_active_rows            = true;
    source.retained_rows = {
        search_test_row(11U, -1, u"a"),
        search_test_row(12U, -1, u"aa"),
    };
    source.active_rows = {search_test_row(13U, 0, u"aa")};
    search.update_source(source);
    search.set_query(QStringLiteral("a"), 1);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                    search.select_next() && search.result_state().current_match == 3,
        "select the second occurrence on the second retained row");

    ++source.revision;
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().current_match == 3,
        "recapturing an unchanged corpus preserves the occurrence");

    ++source.revision;
    source.retained_rewrite_end = source.end_retained_ordinal;
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().current_match == 2,
        "rewriting the ring selects the first occurrence at the prior row");
    ok &= check(search.select_previous() && search.select_previous() &&
                search.result_state().current_match == 5,
        "select the second occurrence on the active row");

    ++source.revision;
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().current_match == 5,
        "rewriting retained history preserves the active occurrence");
    return ok;
}

bool check_against_full_scan(
    term::Terminal_search_controller& search,
    term::Terminal_search_controller& full,
    int                               expected_count)
{
    if (!check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
               full.wait_for_completion_for_testing(std::chrono::seconds(5)),
            "both width refreshes complete") ||
        !check(search.result_state() == full.result_state() &&
               search.result_state().match_count == expected_count,
            "history refresh matches the full scan and the visible literal count"))
    {
        return false;
    }

    if (expected_count == 0) {
        return check(!search.current_match() && !search.select_next() && !search.select_previous(),
            "a fully clipped match is unavailable to navigation");
    }

    // Visit every occurrence, wrap and return to the original anchor.
    for (int step = 0; step < expected_count; ++step) {
        const auto actual   = search.current_match();
        const auto expected = full.current_match();
        if (!check(
                actual && expected && actual->identity == expected->identity &&
                actual->public_row   == expected->public_row                 &&
                actual->first_column == expected->first_column               &&
                actual->column_count == expected->column_count               &&
                search.result_state() == full.result_state(),
                "every match has the full scan's identity, coordinates and display index") ||
            !check(search.select_next() && full.select_next(), "forward navigation succeeds"))
        {
            return false;
        }
    }
    return check(search.select_previous() && full.select_previous() &&
                 search.result_state() == full.result_state() &&
                 search.select_next() && full.select_next(),
        "backward navigation after wrap agrees with the full scan");
}

bool test_retained_width_refresh_matches_full_scan()
{
    term::Terminal_search_controller search;
    term::Terminal_search_controller full;
    auto wide = search_test_row(12U, -1, u"aa");
    wide.text.append_cell_text(u"\u6f22\u0301", 2, 4);
    wide.text.append_cell_text(u"a", 4, 5);

    term::Terminal_search_source_update update;
    update.identity.grid_size           = {2, 20};
    update.identity.active_buffer_epoch = 1U;
    update.revision                     = 1U;
    update.first_retained_ordinal       = 7U;
    update.end_retained_ordinal         = 12U;
    update.reset_retained_rows          = true;
    update.reset_active_rows            = true;
    update.retained_rows = {
        search_test_row(11U, -1, u"aA"),
        search_test_row(12U, -1, u"a----a"),
        wide,
        search_test_row(13U, -1, u"aaaaaaaaaaaaaaaa"),
        search_test_row(14U, -1, u"----a"),
    };
    update.active_rows = {
        search_test_row(14U, 0, u"aa"),
        search_test_row(15U, 1, u"-"),
    };
    search.update_source(update);
    full.update_source(update);
    search.set_query(QStringLiteral("a"), 2);
    full.set_query(QStringLiteral("a"), 2);
    bool ok = check_against_full_scan(search, full, 25);
    const auto anchor = search.current_match();

    update.retained_rows.clear();
    update.reset_retained_rows = false;
    const auto resize = [
            &
        ](int columns)
        {
            ++update.revision;
            ++update.identity.content_basis.grid_reflow_generation;
            update.identity.grid_size.columns = columns;
            search.update_source(update);
            auto reference = update;
            reference.rescan_all_rows = true;
            full.update_source(std::move(reference));
        };
    resize(40);
    ok &= check(search.result_state().status == term::Terminal_search_result_status::SEARCHING &&
                !search.current_match() && !search.select_next(),
        "even an unclipped width change keeps results hidden until publication");
    ok &= check_against_full_scan(search, full, 25);
    resize(3);
    ok &= check_against_full_scan(search, full, 9);
    const auto shifted = search.current_match();
    ok &= check(anchor && shifted && anchor->identity == shifted->identity &&
                anchor->first_column == 0 && shifted->first_column == 1,
        "clipping an earlier fragment preserves the ordinal in its logical line");
    resize(5);
    ok &= check_against_full_scan(search, full, 13);
    resize(6);
    ok &= check_against_full_scan(search, full, 15);

    search.set_query(QStringLiteral("\u0301"), 0);
    full.set_query(QStringLiteral("\u0301"), 0);
    ok &= check_against_full_scan(search, full, 1);
    resize(3);
    ok &= check_against_full_scan(search, full, 0);
    resize(4);
    ok &= check_against_full_scan(search, full, 1);
    const auto revealed = search.current_match();
    ok &= check(revealed && revealed->public_row == 2 &&
                revealed->first_column == 2 && revealed->column_count == 2,
        "revealing a combining mark restores the entire wide cell");

    search.set_query(QStringLiteral("a"), 2);
    full.set_query(QStringLiteral("a"), 2);
    ok &= check_against_full_scan(search, full, 10);
    {
        Search_worker_barrier barrier;
        if (!check(barrier.started(), "queued reflow barrier starts")) {
            return false;
        }
        resize(20);
        ++update.first_retained_ordinal;
        ++update.end_retained_ordinal;
        ++update.identity.row_origin_generation;
        update.retained_rows = {search_test_row(16U, -1, u"aAaaa")};
        update.active_rows   = {search_test_row(17U, 0, u"-")};
        update.identity.grid_size.rows = 1;
        resize(3);
        barrier.release();
        ok &= check_against_full_scan(search, full, 8);
    }

    update.retained_rows.clear();
    search.set_case_sensitive(false);
    full.set_case_sensitive(false);
    resize(5);
    ok &= check_against_full_scan(search, full, 15);
    return ok;
}

bool test_unpublished_results_do_not_choose_a_search_anchor()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update source;
    source.identity.grid_size           = {2, 8};
    source.identity.active_buffer_epoch = 1U;
    source.revision                     = 1U;
    source.end_retained_ordinal         = 2U;
    source.reset_retained_rows          = true;
    source.reset_active_rows            = true;
    source.retained_rows = {
        search_test_row(11U, -1, u"a----a"),
        search_test_row(12U, -1, u"a"),
    };
    source.active_rows = {
        search_test_row(13U, 0, u"-"),
        search_test_row(14U, 1, u"a"),
    };
    search.update_source(source);
    search.set_query(QStringLiteral("a"), 2);
    bool ok = check(search.wait_for_idle_for_testing(std::chrono::seconds(5)) &&
                    !search.current_match() && !search.select_next(),
        "a fresh query stays private until accepted");

    ++source.revision;
    source.reset_retained_rows = false;
    source.retained_rows.clear();
    source.active_rows[0] = search_test_row(15U, 0, u"a");
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().match_count == 5 && search.result_state().current_match == 4,
        "a fresh query chooses the new earlier hit at the requested row");

    search.set_query(QStringLiteral("A"), 1);
    search.set_case_sensitive(false);
    ok &= check(search.wait_for_idle_for_testing(std::chrono::seconds(5)),
        "a case-insensitive query finishes before its completion is processed");
    ++source.revision;
    source.first_retained_ordinal = 1U;
    source.end_retained_ordinal   = 3U;
    source.retained_rows = {search_test_row(15U, -1, u"a")};
    source.active_rows = {
        search_test_row(14U, 0, u"a"),
        search_test_row(16U, 1, u"--a---a"),
    };
    search.update_source(source);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().match_count == 5 && search.result_state().current_match == 2,
        "eviction during a new query preserves its requested public row");

    ++source.revision;
    source.end_retained_ordinal = 5U;
    source.retained_rows = {
        search_test_row(14U, -1, u"a"),
        search_test_row(16U, -1, u"--a---a"),
    };
    source.active_rows = {
        search_test_row(17U, 0, u"-"),
        search_test_row(18U, 1, u"-"),
    };
    search.update_source(source);
    search.set_query(QStringLiteral("a"), 3);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.select_next() &&
                search.result_state().current_match == 5,
        "select the final retained occurrence in the accepted result");
    ++source.revision;
    source.identity.grid_size.columns = 4;
    source.retained_rows.clear();
    search.update_source(source);
    ok &= check(search.wait_for_idle_for_testing(std::chrono::seconds(5)),
        "a narrower projection completes without being accepted");
    Search_worker_barrier barrier;
    if (!check(barrier.started(), "block the worker before superseding the clipped result")) {
        return false;
    }
    ++source.revision;
    source.identity.grid_size.columns = 8;
    search.update_source(source);
    ok &= check(!search.process_completion() && !search.current_match(),
        "an obsolete completion cannot publish the clipped result");
    barrier.release();
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().match_count == 5 && search.result_state().current_match == 5,
        "a private fallback cannot replace the last accepted occurrence");
    const auto restored = search.current_match();
    ok &= check(restored && restored->public_row == 3 && restored->first_column == 6 &&
                restored->identity.history_handle.row_sequence == 16U &&
                restored->identity.match_ordinal_in_retained_line == 1,
        "the restored occurrence has the accepted line identity and column");
    Search_worker_barrier blocked;
    if (!check(blocked.started(), "block worker cleanup after source loss")) {
        return false;
    }
    search.set_source_unavailable(QStringLiteral("a"));
    ok &= check(!search.select_next() && !search.select_previous() && !search.current_match(),
        "source loss immediately disables navigation before worker cleanup");
    search.clear();
    ok &= check(!search.select_next() && !search.select_previous() && !search.current_match(),
        "clearing a query immediately disables navigation before worker cleanup");
    ++source.revision;
    source.identity.active_buffer       = term::Terminal_buffer_id::ALTERNATE;
    source.identity.active_buffer_epoch = 2U;
    source.active_rows = {
        search_test_row(16U, 0, u"aAaa"),
        search_test_row(17U, 1, u"-"),
    };
    search.update_source(source);
    search.set_query(QStringLiteral("a"), 0);
    search.set_case_sensitive(true);
    ok &= check(!search.process_completion() && !search.current_match(),
        "the old completion cannot serve the replacement buffer and case mode");
    blocked.release();
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                search.result_state().match_count == 3 && search.result_state().current_match == 1 &&
                search.select_next() && search.result_state().current_match == 2,
        "navigation begins at the first replacement-buffer hit and skips the uppercase cell");
    const auto replacement = search.current_match();
    ok &= check(replacement && replacement->identity.buffer_id == term::Terminal_buffer_id::ALTERNATE &&
                replacement->identity.active_buffer_epoch == 2U && replacement->first_column == 2,
        "the new case mode and buffer epoch own the replacement occurrence");
    return ok;
}

bool test_opening_query_tracks_its_requested_row_during_appends()
{
    term::Terminal_search_source_update source;
    source.identity.grid_size           = {1, 8};
    source.identity.active_buffer_epoch = 1U;
    source.revision                     = 1U;
    source.end_retained_ordinal         = 6U;
    source.reset_retained_rows          = true;
    source.reset_active_rows            = true;
    source.retained_rows = {
        search_test_row(11U, -1, u"a"),
        search_test_row(12U, -1, u"aaa"),
        search_test_row(13U, -1, u"-"),
        search_test_row(14U, -1, u"aa"),
        search_test_row(15U, -1, u"-"),
        search_test_row(16U, -1, u"a"),
    };
    source.active_rows = {search_test_row(17U, 0, u"-")};

    term::Terminal_search_source_update appended;
    appended.identity             = source.identity;
    appended.revision             = 2U;
    appended.end_retained_ordinal = 8U;
    appended.reset_active_rows    = true;
    appended.retained_rows = {
        search_test_row(17U, -1, u"-"),
        search_test_row(18U, -1, u"aa"),
    };
    appended.active_rows = {search_test_row(19U, 0, u"a")};

    bool ok = true;
    const int first_matches[] = {1, 2, 5, 5, 7, 7, 8};
    for (int preferred = 0; preferred <= 6; ++preferred) {
        term::Terminal_search_controller search;
        search.update_source(source);
        search.set_query(QStringLiteral("a"), preferred);
        ok &= check(search.wait_for_idle_for_testing(std::chrono::seconds(5)),
            "the opening query finishes before the appended rows arrive");
        search.update_source(appended);
        ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)) &&
                    search.result_state().match_count == 10 &&
                    search.result_state().current_match == first_matches[preferred],
            "an unaccepted result selects the first hit at or after each requested row");
    }
    return ok;
}

bool test_reflow_during_continuous_history_updates()
{
    term::Terminal_search_controller search;
    term::Terminal_search_controller full;
    term::Terminal_search_source_update source;
    source.identity.grid_size           = {1, 8};
    source.identity.active_buffer_epoch = 1U;
    source.revision                     = 1U;
    source.end_retained_ordinal         = 128U;
    source.reset_retained_rows          = true;
    source.reset_active_rows            = true;
    for (std::uint64_t id = 1U; id <= source.end_retained_ordinal; ++id) {
        source.retained_rows.push_back(search_test_row(id, -1, u"aa----aa"));
    }
    source.active_rows = {search_test_row(129U, 0, u"aaaa")};
    search.update_source(source);
    full.update_source(source);
    search.set_query(QStringLiteral("aa"), 120);
    full.set_query(QStringLiteral("aa"), 120);
    bool ok = check_against_full_scan(search, full, 258);
    const auto anchor = search.current_match();

    // Let the worker coalesce or interrupt any number of intermediate scans.
    // The full scan sees only the final, independently assembled window.
    source.reset_retained_rows = false;
    for (int step = 0; step < 48; ++step) {
        ++source.revision;
        ++source.identity.row_origin_generation;
        ++source.identity.content_basis.grid_reflow_generation;
        ++source.first_retained_ordinal;
        ++source.end_retained_ordinal;
        source.identity.grid_size.columns = step % 2 == 0 ? 8 : 4;
        source.retained_rows = {search_test_row(source.end_retained_ordinal, -1, u"aaaa")};
        source.active_rows   = {search_test_row(source.end_retained_ordinal + 1U, 0, u"aaaa")};
        search.update_source(source);
    }
    source.reset_retained_rows = true;
    source.retained_rows.clear();
    for (auto id = source.first_retained_ordinal + 1U; id <= source.end_retained_ordinal; ++id) {
        source.retained_rows.push_back(search_test_row(id, -1, id <= 128U ? u"aa----aa" : u"aaaa"));
    }
    full.update_source(std::move(source));
    ok &= check_against_full_scan(search, full, 178);
    const auto current = search.current_match();
    ok &= check(anchor && current && current->identity == anchor->identity &&
                current->public_row == 72 && search.result_state().current_match == 73,
        "the surviving match follows all evictions and the final clipped projection");
    return ok;
}

bool test_active_reset_keeps_structural_search_invalidation()
{
    term::Terminal_search_controller search;
    term::Terminal_search_source_update initial;
    initial.identity.grid_size           = {2, 20};
    initial.identity.active_buffer_epoch = 1U;
    initial.revision                     = 1U;
    initial.end_retained_ordinal         = 1U;
    initial.reset_retained_rows          = true;
    initial.reset_active_rows            = true;
    initial.retained_rows.push_back(search_test_row(1U, -1, u"----a"));
    initial.active_rows = {
        search_test_row(2U, 0, u"-"),
        search_test_row(3U, 1, u"-"),
    };
    search.update_source(initial);
    search.set_query(QStringLiteral("a"), 0);
    bool ok = check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "width-sensitive retained search completes");
    ok &= check(search.result_state().match_count == 1,
        "wide retained projection includes the rightmost match");

    term::Terminal_search_source_update narrow;
    narrow.identity                   = initial.identity;
    narrow.identity.grid_size.columns = 3;
    narrow.revision                   = 2U;
    narrow.end_retained_ordinal       = 1U;
    narrow.reset_active_rows          = true;
    narrow.active_rows                = initial.active_rows;
    search.update_source(narrow);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "active replacement at a narrower width completes");
    ok &= check(search.result_state().match_count == 0,
        "width changes rescan retained matches outside the new projection");

    term::Terminal_search_source_update alternate;
    alternate.identity                     = initial.identity;
    alternate.identity.active_buffer       = term::Terminal_buffer_id::ALTERNATE;
    alternate.identity.active_buffer_epoch = 2U;
    alternate.revision                     = 3U;
    alternate.end_retained_ordinal         = 1U;
    alternate.reset_active_rows            = true;
    alternate.active_rows = {
        search_test_row(4U, 0, u"aa"),
        search_test_row(5U, 1, u"-"),
    };
    search.update_source(alternate);
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "alternate source replacement completes");
    ok &= check(search.result_state().match_count == 2,
        "alternate source contains only active matches");

    alternate.revision             = 4U;
    alternate.end_retained_ordinal = 2U;
    alternate.retained_rows.push_back(search_test_row(6U, -1, u"aaaa"));
    alternate.active_rows[0] = search_test_row(7U, 0, u"a");
    search.update_source(std::move(alternate));
    ok &= check(search.wait_for_completion_for_testing(std::chrono::seconds(5)),
        "alternate reset with hidden primary history changes completes");
    ok &= check(search.result_state().match_count == 1,
        "retained primary rows cannot enter alternate search during active replacement");
    return ok;
}

// Walks every viewport position of the primary buffer, so every retained row is
// compared against the snapshot that publishes it.
bool check_primary_parity_over_history(
    const term::Terminal_screen_model& model,
    const char*                        label)
{
    bool ok = true;
    const term::Terminal_render_snapshot tail = model.render_snapshot(1U);
    const int scrollback_rows = tail.viewport.scrollback_rows;
    const int visible_rows    = tail.viewport.visible_rows;
    term::Terminal_search_row_text actual;

    for (int offset = 0; offset <= scrollback_rows; ++offset) {
        term::Terminal_render_snapshot_request request;
        request.sequence          = static_cast<std::uint64_t>(offset) + 2U;
        request.viewport          = tail.viewport;
        request.viewport.offset_from_tail = offset;
        request.viewport_changed  = true;
        const term::Terminal_render_snapshot snapshot = model.render_snapshot(request);

        for (int row = 0; row < visible_rows; ++row) {
            const int logical_row = scrollback_rows - offset + row;
            ok &= check(
                model.search_row_text(term::Terminal_buffer_id::PRIMARY, logical_row, actual),
                label);
            ok &= check_row_parity(
                expected_row_text_from_snapshot(snapshot, row),
                actual,
                label,
                logical_row);
            ok &= check(
                !actual.identity_spans ||
                    std::all_of(
                        actual.spans.begin(),
                        actual.spans.end(),
                        [&](const term::terminal_search_column_span_t& span) {
                            const std::int32_t index = static_cast<std::int32_t>(
                                &span - actual.spans.data());
                            return span.first_column == index && span.end_column == index + 1;
                        }),
                "identity_spans agrees with the recorded spans");
        }
    }

    ok &= check(
        !model.search_row_text(
            term::Terminal_buffer_id::PRIMARY,
            scrollback_rows + visible_rows,
            actual),
        "search_row_text rejects a logical row past the backing range");
    return ok;
}

term::Terminal_screen_model make_model(int rows, int columns, int scrollback_limit)
{
    term::Terminal_screen_model_config config;
    config.grid_size        = term::terminal_grid_size_t{rows, columns};
    config.scrollback_limit = scrollback_limit;
    return term::Terminal_screen_model(config);
}

// One row per emitted line, chosen so the retained history covers every text
// shape the snapshot builder can emit.
QByteArray parity_fixture_bytes()
{
    QByteArray bytes;
    bytes += QByteArrayLiteral("plain ascii\r\n");
    bytes += QByteArrayLiteral("0123456789abcdef\r\n");
    bytes += QByteArrayLiteral("ab\x1b[10Gxy\r\n");
    bytes += QByteArrayLiteral("tail\r\n");
    bytes += QString::fromUtf8("\xE6\xBC\xA2\xE5\xAD\x97 ok").toUtf8() + QByteArrayLiteral("\r\n");
    bytes += QByteArrayLiteral("\x1b[15G") +
        QString::fromUtf8("\xE6\xBC\xA2").toUtf8() + QByteArrayLiteral("\r\n");
    bytes += QString::fromUtf8("e\xCC\x81 combined").toUtf8() + QByteArrayLiteral("\r\n");
    bytes += QString::fromUtf8("\xF0\x9D\x84\x9E clef").toUtf8() + QByteArrayLiteral("\r\n");
    bytes += QByteArrayLiteral("\x1b[38;2;12;200;90mstyled\x1b[0m rest\r\n");
    bytes += QByteArrayLiteral(
        "\x1b]8;;https://vnm-terminal.example.invalid/doc\x1b\\link\x1b]8;;\x1b\\ after\r\n");
    bytes += QByteArrayLiteral("last visible\r\n");
    return bytes;
}

// The parity comparison is only worth what the fixture covers, so the shapes
// that make it interesting are asserted rather than assumed. A run of two or
// more spaces before further text can only come from the gap padding, because
// no fixture line writes consecutive spaces.
bool check_fixture_covers_every_text_shape(const term::Terminal_screen_model& model)
{
    bool wide_cell          = false;
    bool padded_gap         = false;
    bool combining_sequence = false;
    bool surrogate_pair     = false;
    term::Terminal_search_row_text text;
    for (int logical_row = 0; logical_row < model.scrollback_size(); ++logical_row) {
        if (!model.search_row_text(term::Terminal_buffer_id::PRIMARY, logical_row, text)) {
            continue;
        }

        padded_gap = padded_gap || text.view().contains(QStringView(u"  "));
        for (std::size_t unit = 1U; unit < text.spans.size(); ++unit) {
            const term::terminal_search_column_span_t span = text.spans[unit];
            wide_cell = wide_cell || span.end_column - span.first_column > 1;
            if (text.spans[unit - 1U] != span) {
                continue;
            }

            if (QChar::isHighSurrogate(text.units[unit - 1U])) {
                surrogate_pair = true;
            }
            else {
                combining_sequence = true;
            }
        }
    }

    return check(wide_cell, "the parity fixture retains a wide cell") &&
        check(padded_gap, "the parity fixture retains a padded interior gap") &&
        check(combining_sequence, "the parity fixture retains a combining sequence") &&
        check(surrogate_pair, "the parity fixture retains a non-BMP scalar");
}

bool test_search_row_text_matches_published_snapshot_rows()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 16, 64);
    (void)model.ingest(parity_fixture_bytes());
    const term::terminal_retained_history_diagnostics_t diagnostics =
        model.retained_history_diagnostics();
    ok &= check(
        diagnostics.payload_kind_prefix_plain_ascii_rows > 0U &&
        diagnostics.payload_kind_generic_compact_rows    > 0U,
        "the parity fixture retains both retained-history payload kinds");
    ok &= check_fixture_covers_every_text_shape(model);
    ok &= check_primary_parity_over_history(model, "search row text parity at the seeded width");

    term::Terminal_screen_model widened = make_model(4, 16, 64);
    (void)widened.ingest(parity_fixture_bytes());
    (void)widened.resize(term::terminal_grid_size_t{4, 24});
    ok &= check_primary_parity_over_history(
        widened,
        "search row text parity for retained rows narrower than the live grid");

    term::Terminal_screen_model narrowed = make_model(4, 16, 64);
    (void)narrowed.ingest(parity_fixture_bytes());
    (void)narrowed.resize(term::terminal_grid_size_t{4, 10});
    ok &= check_primary_parity_over_history(
        narrowed,
        "search row text parity for retained rows wider than the live grid");

    term::Terminal_screen_model alternate = make_model(4, 16, 64);
    (void)alternate.ingest(parity_fixture_bytes());
    (void)alternate.ingest(QByteArrayLiteral("\x1b[?1049halternate ") +
        QString::fromUtf8("\xE6\xBC\xA2").toUtf8() + QByteArrayLiteral("\r\nsecond"));
    const term::Terminal_render_snapshot alternate_snapshot = alternate.render_snapshot(1U);
    ok &= check(
        alternate_snapshot.viewport.active_buffer == term::Terminal_buffer_id::ALTERNATE,
        "the alternate fixture publishes from the alternate buffer");
    term::Terminal_search_row_text actual;
    for (int row = 0; row < alternate_snapshot.viewport.visible_rows; ++row) {
        ok &= check(
            alternate.search_row_text(term::Terminal_buffer_id::ALTERNATE, row, actual),
            "search_row_text serves every alternate-buffer row");
        ok &= check_row_parity(
            expected_row_text_from_snapshot(alternate_snapshot, row),
            actual,
            "search row text parity on the alternate buffer",
            row);
    }

    return ok;
}

bool test_retained_history_ordinal_range_tracks_appends_and_evictions()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(3, 8, 6);

    const auto range_is_contiguous = [&](const char* label) {
        const term::terminal_retained_history_ordinal_range_t range =
            model.retained_history_ordinal_range();
        return check(
            range.end_ordinal - range.first_ordinal ==
                static_cast<std::uint64_t>(model.scrollback_size()),
            label);
    };

    ok &= range_is_contiguous("an empty retained history reports an empty ordinal range");

    (void)model.ingest(QByteArrayLiteral("row-a\r\nrow-b\r\nrow-c\r\n"));
    ok &= range_is_contiguous("appends keep the ordinal range contiguous");
    const term::terminal_retained_history_ordinal_range_t after_appends =
        model.retained_history_ordinal_range();
    ok &= check(after_appends.first_ordinal == 0U,
        "the first retained ordinal starts at zero");

    (void)model.ingest(QByteArrayLiteral(
        "row-d\r\nrow-e\r\nrow-f\r\nrow-g\r\nrow-h\r\nrow-i\r\n"));
    ok &= range_is_contiguous("evictions keep the ordinal range contiguous");
    const term::terminal_retained_history_ordinal_range_t after_evictions =
        model.retained_history_ordinal_range();
    ok &= check(
        after_evictions.first_ordinal > after_appends.first_ordinal &&
        after_evictions.end_ordinal   > after_appends.end_ordinal,
        "eviction advances the live ordinal window forward");

    (void)model.set_scrollback_limit(2);
    ok &= range_is_contiguous("a scrollback-limit reduction keeps the range contiguous");
    const term::terminal_retained_history_ordinal_range_t after_limit =
        model.retained_history_ordinal_range();
    ok &= check(
        after_limit.first_ordinal >= after_evictions.first_ordinal &&
        after_limit.end_ordinal   == after_evictions.end_ordinal,
        "a scrollback-limit reduction drops only the oldest ordinals");

    (void)model.ingest(QByteArrayLiteral("\x1b[3J"));
    const term::terminal_retained_history_ordinal_range_t after_clear =
        model.retained_history_ordinal_range();
    ok &= check(model.scrollback_size() == 0, "CSI 3 J clears retained history");
    ok &= check(
        after_clear.first_ordinal == after_clear.end_ordinal &&
        after_clear.end_ordinal   <  after_limit.end_ordinal,
        "a retained-history clear resets the ordinal spine rather than advancing it");
    return ok;
}

}

int main()
{
    bool ok = true;
    ok &= test_identity_spans_stay_implicit_until_needed();
    ok &= test_case_mode_rescans_and_preserves_unicode_cell_spans();
    ok &= test_active_search_refresh_preserves_retained_prefix_and_navigation();
    ok &= test_active_reset_preserves_retained_matches_with_history_changes();
    ok &= test_history_refresh_tracks_line_fragments_and_evicted_anchors();
    ok &= test_history_rewrite_invalidates_only_retained_anchors();
    ok &= test_retained_width_refresh_matches_full_scan();
    ok &= test_unpublished_results_do_not_choose_a_search_anchor();
    ok &= test_opening_query_tracks_its_requested_row_during_appends();
    ok &= test_reflow_during_continuous_history_updates();
    ok &= test_active_reset_keeps_structural_search_invalidation();
    ok &= test_search_row_text_matches_published_snapshot_rows();
    ok &= test_retained_history_ordinal_range_tracks_appends_and_evictions();

    if (!ok) {
        std::cerr << "search index tests failed\n";
        return 1;
    }

    std::cout << "search index tests passed\n";
    return 0;
}
