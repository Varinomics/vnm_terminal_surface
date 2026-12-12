#include "vnm_terminal/internal/terminal_screen_model.h"
#include "vnm_terminal/internal/terminal_history_ring.h"
#include "vnm_terminal/internal/terminal_repaint_recovery.h"
#include "helpers/primary_backing_observation.h"
#include "helpers/primary_backing_test_config.h"
#include "helpers/test_check.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace term = vnm_terminal::internal;

namespace {

static_assert(!std::is_copy_constructible_v<term::Terminal_screen_model>);
static_assert(!std::is_copy_assignable_v<term::Terminal_screen_model>);
static_assert(std::is_move_constructible_v<term::Terminal_screen_model>);
static_assert(std::is_move_assignable_v<term::Terminal_screen_model>);

using vnm_terminal::test_helpers::check;
using vnm_terminal::test_helpers::Primary_backing_observation_classification;
using vnm_terminal::test_helpers::Primary_backing_boundary;
using vnm_terminal::test_helpers::Scrollback_delta_observer;
using vnm_terminal::test_helpers::Scrollback_delta_operation_annotation;
using vnm_terminal::test_helpers::recovery_disabled_primary_backing_screen_model_config;
using vnm_terminal::test_helpers::scrollback_rows_delta;

[[noreturn]] void fail_required_value(const char* message)
{
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

QByteArray bytes_from_hex(const char* hex)
{
    return QByteArray::fromHex(QByteArray(hex));
}

term::Terminal_screen_model make_model(
    int    rows = 4,
    int    columns = 8,
    int    scrollback_limit = 8)
{
    return term::Terminal_screen_model({
        term::terminal_grid_size_t{rows, columns},
        scrollback_limit,
        4,
    });
}

term::Terminal_screen_model make_recovery_disabled_primary_backing_model(
    int    rows,
    int    columns,
    int    scrollback_limit)
{
    term::Terminal_screen_model_config config;
    config.grid_size        = term::terminal_grid_size_t{rows, columns};
    config.scrollback_limit = scrollback_limit;
    config.tab_width        = 4;
    return term::Terminal_screen_model(
        recovery_disabled_primary_backing_screen_model_config(config));
}

term::Terminal_screen_model make_recovery_enabled_primary_repaint_model(
    int    rows,
    int    columns,
    int    scrollback_limit)
{
    term::Terminal_screen_model_config config;
    config.grid_size                                = term::terminal_grid_size_t{rows, columns};
    config.scrollback_limit                         = scrollback_limit;
    config.tab_width                                = 4;
    config.recover_scrollback_from_primary_repaints = true;
    return term::Terminal_screen_model(config);
}

QByteArray visible_row_write_stream(
    std::initializer_list<QByteArray>  rows,
    bool                               cursor_hidden)
{
    QByteArray stream;
    if (cursor_hidden) {
        stream += QByteArrayLiteral("\x1b[?25l");
    }

    int row_number = 1;
    for (const QByteArray& row : rows) {
        stream += QByteArrayLiteral("\x1b[");
        stream += QByteArray::number(row_number);
        stream += QByteArrayLiteral(";1H");
        stream += row;
        stream += QByteArrayLiteral("\x1b[K");
        ++row_number;
    }

    if (cursor_hidden) {
        stream += QByteArrayLiteral("\x1b[?25h");
    }
    return stream;
}

QByteArray home_repaint_stream(std::span<const QByteArray> rows)
{
    QByteArray stream = QByteArrayLiteral("\x1b[?25l\x1b[m\x1b[H");
    for (std::size_t index = 0; index < rows.size(); ++index) {
        stream += rows[index];
        stream += QByteArrayLiteral("\x1b[K");
        if (index + 1U < rows.size()) {
            stream += QByteArrayLiteral("\r\n");
        }
    }
    stream += QByteArrayLiteral("\x1b[?25h");
    return stream;
}

QByteArray styled_hyperlink_row_bytes(
    const QByteArray& text,
    const QByteArray& uri)
{
    QByteArray row;
    row += QByteArrayLiteral("\x1b[43m");
    row += QByteArrayLiteral("\x1b]8;id=retained;");
    row += uri;
    row += QByteArrayLiteral("\x1b\\");
    row += text;
    row += QByteArrayLiteral("\x1b]8;;\x1b\\");
    row += QByteArrayLiteral("\x1b[0m");
    return row;
}

int diagnostic_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::DIAGNOSTIC) {
            ++count;
        }
    }
    return count;
}

const term::Parser_payload_diagnostic& first_diagnostic(
    const term::Terminal_screen_model_result& result)
{
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::DIAGNOSTIC) {
            return std::get<term::Parser_payload_diagnostic>(action.payload);
        }
    }

    fail_required_value("expected diagnostic action");
}

bool dirty_rows_equal(
    const term::Terminal_screen_model_result&  result,
    std::initializer_list<int>                 rows,
    const char*                                label)
{
    return check(result.dirty_rows == std::vector<int>(rows), label);
}

bool dirty_rows_equal(
    const term::Terminal_screen_model_result&  result,
    const std::vector<int>&                    rows,
    const char*                                label)
{
    return check(result.dirty_rows == rows, label);
}

bool primary_backing_delta_matches(
    const term::terminal_backing_delta_t& delta,
    term::Terminal_backing_delta_kind     kind,
    int                                   scrollback_rows_before,
    int                                   scrollback_rows_after,
    int                                   appended_scrollback_rows,
    int                                   evicted_scrollback_rows,
    int                                   discarded_scrollback_rows = 0)
{
    return delta.kind                     == kind                       &&
        delta.buffer_id                   == term::Terminal_buffer_id::PRIMARY &&
        delta.scrollback_rows_before      == scrollback_rows_before     &&
        delta.scrollback_rows_after       == scrollback_rows_after      &&
        delta.appended_scrollback_rows    == appended_scrollback_rows   &&
        delta.evicted_scrollback_rows     == evicted_scrollback_rows    &&
        delta.discarded_scrollback_rows   == discarded_scrollback_rows;
}

bool single_primary_backing_delta_equal(
    const std::vector<term::terminal_backing_delta_t>& deltas,
    term::Terminal_backing_delta_kind                  kind,
    int                                                scrollback_rows_before,
    int                                                scrollback_rows_after,
    int                                                appended_scrollback_rows,
    int                                                evicted_scrollback_rows,
    const char*                                        label)
{
    return check(deltas.size() == 1U &&
            primary_backing_delta_matches(
                deltas.front(),
                kind,
                scrollback_rows_before,
                scrollback_rows_after,
                appended_scrollback_rows,
                evicted_scrollback_rows),
        label);
}

bool grid_size_equal(
    term::terminal_grid_size_t left,
    term::terminal_grid_size_t right)
{
    return left.rows == right.rows && left.columns == right.columns;
}

term::terminal_selection_source_identity_t selection_source_for_model(
    const term::Terminal_screen_model& model,
    std::uint64_t                     session_epoch = 7U)
{
    term::terminal_selection_source_identity_t source;
    source.source_content_basis  = {11U, 13U};
    source.anchor_domain         = model.active_buffer_id() ==
            term::Terminal_buffer_id::PRIMARY
        ? term::Terminal_selection_anchor_domain::PRIMARY_BACKING
        : term::Terminal_selection_anchor_domain::ALTERNATE_ACTIVE_GRID;
    source.session_epoch         = session_epoch;
    source.buffer_id             = model.active_buffer_id();
    source.grid_reflow_basis     = 13U;
    source.row_origin_generation = 17U;
    source.grid_size             = model.grid_size();
    source.viewport_mapping.active_buffer   = model.active_buffer_id();
    source.viewport_mapping.visible_rows    = model.grid_size().rows;
    source.viewport_mapping.scrollback_rows = model.scrollback_size();
    return source;
}

term::terminal_selection_visual_lease_t selection_lease_for_range(
    const term::Terminal_screen_model&             model,
    term::Terminal_selection_range                 range,
    term::terminal_selection_source_identity_t     source)
{
    term::terminal_selection_visual_lease_t lease;
    lease.source_content_basis  = source.source_content_basis;
    lease.anchor_domain         = source.anchor_domain;
    lease.session_epoch         = source.session_epoch;
    lease.buffer_id             = source.buffer_id;
    lease.grid_reflow_basis     = source.grid_reflow_basis;
    lease.row_origin_generation = source.row_origin_generation;
    lease.grid_size             = source.grid_size;
    lease.viewport_mapping      = source.viewport_mapping;
    lease.selected_range        = range;
    lease.anchor                = range.start;
    lease.extent                = range.end;
    lease.selected_lines = model.selection_line_leases(source.buffer_id, range);
    return lease;
}

std::vector<term::terminal_selection_line_successor_t> continuity_successors(
    const term::Terminal_screen_model_result& result)
{
    std::vector<term::terminal_selection_line_successor_t> successors;
    if (!result.selection_continuity.has_value()) {
        return successors;
    }
    for (const auto& [old_retained_line_id, entries] :
        result.selection_continuity->successors_by_old_retained_line_id)
    {
        static_cast<void>(old_retained_line_id);
        successors.insert(successors.end(), entries.begin(), entries.end());
    }
    return successors;
}

const term::terminal_selection_line_successor_t* successor_for_old_handle(
    const term::Terminal_screen_model_result& result,
    term::terminal_history_handle_t           old_handle)
{
    if (!result.selection_continuity.has_value()) {
        return nullptr;
    }
    const auto found =
        result.selection_continuity->successors_by_old_retained_line_id.find(
            old_handle.row_sequence);
    if (found ==
            result.selection_continuity->successors_by_old_retained_line_id.end() ||
        found->second.size() != 1U ||
        found->second.front().old_handle != old_handle)
    {
        return nullptr;
    }
    return &found->second.front();
}

bool single_active_grid_backing_delta_equal(
    const std::vector<term::terminal_backing_delta_t>& deltas,
    term::Terminal_backing_delta_kind                  kind,
    term::terminal_grid_size_t                         grid_size_before,
    term::terminal_grid_size_t                         grid_size_after,
    const char*                                        label)
{
    return check(deltas.size() == 1U                        &&
            deltas.front().kind == kind                      &&
            deltas.front().buffer_id == term::Terminal_buffer_id::PRIMARY &&
            deltas.front().active_buffer_before ==
                term::Terminal_buffer_id::PRIMARY           &&
            deltas.front().active_buffer_after ==
                term::Terminal_buffer_id::PRIMARY           &&
            grid_size_equal(deltas.front().grid_size_before, grid_size_before) &&
            grid_size_equal(deltas.front().grid_size_after,  grid_size_after),
        label);
}

bool active_grid_backing_delta_matches(
    const term::terminal_backing_delta_t& delta,
    term::Terminal_backing_delta_kind     kind,
    term::Terminal_buffer_id              active_buffer,
    term::terminal_grid_size_t            grid_size_before,
    term::terminal_grid_size_t            grid_size_after)
{
    return delta.kind                 == kind          &&
        delta.buffer_id               == active_buffer &&
        delta.active_buffer_before    == active_buffer &&
        delta.active_buffer_after     == active_buffer &&
        grid_size_equal(delta.grid_size_before, grid_size_before) &&
        grid_size_equal(delta.grid_size_after,  grid_size_after);
}

bool single_mode_transition_backing_delta_equal(
    const std::vector<term::terminal_backing_delta_t>& deltas,
    term::Terminal_buffer_id                           active_buffer_before,
    term::Terminal_buffer_id                           active_buffer_after,
    const char*                                        label)
{
    return check(deltas.size() == 1U &&
            deltas.front().kind == term::Terminal_backing_delta_kind::MODE_TRANSITIONED &&
            deltas.front().active_buffer_before == active_buffer_before &&
            deltas.front().active_buffer_after  == active_buffer_after,
        label);
}

int appended_scrollback_rows_in_backing_deltas(
    const std::vector<term::terminal_backing_delta_t>& deltas)
{
    int rows = 0;
    for (const term::terminal_backing_delta_t& delta : deltas) {
        rows += delta.appended_scrollback_rows;
    }
    return rows;
}

int evicted_scrollback_rows_in_backing_deltas(
    const std::vector<term::terminal_backing_delta_t>& deltas)
{
    int rows = 0;
    for (const term::terminal_backing_delta_t& delta : deltas) {
        rows += delta.evicted_scrollback_rows;
    }
    return rows;
}

int discarded_scrollback_rows_in_backing_deltas(
    const std::vector<term::terminal_backing_delta_t>& deltas)
{
    int rows = 0;
    for (const term::terminal_backing_delta_t& delta : deltas) {
        rows += delta.discarded_scrollback_rows;
    }
    return rows;
}

std::vector<int> row_range(int row_count)
{
    std::vector<int> rows;
    rows.reserve(static_cast<std::size_t>(row_count));
    for (int row = 0; row < row_count; ++row) {
        rows.push_back(row);
    }
    return rows;
}

bool snapshot_valid(const term::Terminal_screen_model& model, std::uint64_t sequence)
{
    return term::validate_render_snapshot(model.render_snapshot(sequence)).status ==
        term::Terminal_render_snapshot_status::OK;
}

term::Terminal_render_snapshot_request request_for_model(
    const term::Terminal_screen_model&     model,
    std::uint64_t                          sequence,
    int                                    offset_from_tail = 0)
{
    term::Terminal_viewport_state viewport;
    viewport.active_buffer = model.active_buffer_id();
    viewport.visible_rows  = model.grid_size().rows;
    viewport.scrollback_rows =
        model.active_buffer_id() == term::Terminal_buffer_id::PRIMARY
            ? model.scrollback_size()
            : 0;
    viewport.offset_from_tail = offset_from_tail;
    viewport.follow_tail      = offset_from_tail == 0;

    term::Terminal_render_snapshot_request request;
    request.sequence = sequence;
    request.viewport = viewport;
    return request;
}

QString snapshot_row_text(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row)
{
    QString text;
    for (int column = 0; column < snapshot.grid_size.columns; ++column) {
        QString cell_text = QStringLiteral(" ");
        for (const term::Terminal_render_cell& cell : snapshot.cells) {
            if (cell.position.row == row && cell.position.column == column) {
                cell_text = cell.text.to_qstring();
                break;
            }
        }
        text += cell_text;
    }

    while (!text.isEmpty() && text.back() == QChar(u' ')) {
        text.chop(1);
    }
    return text;
}

bool snapshot_has_hyperlink_uri(
    const term::Terminal_render_snapshot& snapshot,
    const QByteArray&                     uri)
{
    return std::any_of(
        snapshot.hyperlinks.begin(),
        snapshot.hyperlinks.end(),
        [&](const term::Terminal_render_hyperlink_metadata& hyperlink) {
            return hyperlink.uri == uri;
        });
}

std::size_t snapshot_hyperlink_uri_count(
    const term::Terminal_render_snapshot& snapshot,
    std::span<const QByteArray>           uris)
{
    std::size_t count = 0U;
    for (const QByteArray& uri : uris) {
        if (snapshot_has_hyperlink_uri(snapshot, uri)) {
            ++count;
        }
    }
    return count;
}

bool contains_id(
    const std::vector<std::uint64_t>& ids,
    std::uint64_t                     target)
{
    for (std::uint64_t id : ids) {
        if (id == target) {
            return true;
        }
    }
    return false;
}

std::uint64_t max_retained_line_id(const std::vector<std::uint64_t>& ids)
{
    std::uint64_t max_id = 0U;
    for (std::uint64_t id : ids) {
        max_id = std::max(max_id, id);
    }
    return max_id;
}

term::Terminal_retained_line_provenance primary_retained_line_provenance(
    const term::Terminal_screen_model& model,
    int                                logical_row)
{
    return model.retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        logical_row);
}

term::Terminal_retained_line_provenance alternate_retained_line_provenance(
    const term::Terminal_screen_model& model,
    int                                logical_row)
{
    return model.retained_line_provenance_for_testing(
        term::Terminal_buffer_id::ALTERNATE,
        logical_row);
}

std::uint64_t primary_retained_line_id(
    const term::Terminal_screen_model& model,
    int                                logical_row)
{
    return primary_retained_line_provenance(model, logical_row).retained_line_id;
}

std::uint64_t alternate_retained_line_id(
    const term::Terminal_screen_model& model,
    int                                logical_row)
{
    return alternate_retained_line_provenance(model, logical_row).retained_line_id;
}

std::uint64_t primary_retained_line_generation(
    const term::Terminal_screen_model& model,
    int                                logical_row)
{
    return primary_retained_line_provenance(model, logical_row).content_generation;
}

std::vector<std::uint64_t> primary_retained_line_ids(
    const term::Terminal_screen_model& model)
{
    std::vector<std::uint64_t> ids;
    const int retained_row_count = model.scrollback_size() + model.grid_size().rows;
    ids.reserve(static_cast<std::size_t>(retained_row_count));
    for (int logical_row = 0; logical_row < retained_row_count; ++logical_row) {
        ids.push_back(primary_retained_line_id(model, logical_row));
    }
    return ids;
}

struct primary_backing_model_summary_t
{
    term::terminal_grid_size_t      grid_size;
    term::terminal_grid_position_t  cursor;
    term::Terminal_buffer_id        active_buffer = term::Terminal_buffer_id::PRIMARY;
    int                             scrollback_rows = 0;
    std::vector<QString>            visible_rows;
    std::vector<std::uint64_t>      primary_retained_line_ids;
};

primary_backing_model_summary_t primary_backing_model_summary(
    const term::Terminal_screen_model& model)
{
    primary_backing_model_summary_t summary;
    summary.grid_size                 = model.grid_size();
    summary.cursor                    = model.cursor_position();
    summary.active_buffer             = model.active_buffer_id();
    summary.scrollback_rows           = model.scrollback_size();
    summary.primary_retained_line_ids = primary_retained_line_ids(model);
    summary.visible_rows.reserve(static_cast<std::size_t>(summary.grid_size.rows));
    for (int row = 0; row < summary.grid_size.rows; ++row) {
        summary.visible_rows.push_back(model.row_text(row));
    }
    return summary;
}

bool primary_backing_model_summaries_equal(
    const primary_backing_model_summary_t& left,
    const primary_backing_model_summary_t& right)
{
    return
        left.grid_size.rows             == right.grid_size.rows             &&
        left.grid_size.columns          == right.grid_size.columns          &&
        left.cursor.row                 == right.cursor.row                 &&
        left.cursor.column              == right.cursor.column              &&
        left.active_buffer              == right.active_buffer              &&
        left.scrollback_rows            == right.scrollback_rows            &&
        left.visible_rows               == right.visible_rows               &&
        left.primary_retained_line_ids  == right.primary_retained_line_ids;
}

bool check_primary_retained_line_ids_unique(
    const term::Terminal_screen_model& model,
    const char*                        label)
{
    bool ok = true;
    std::vector<std::uint64_t> ids;
    const int retained_row_count = model.scrollback_size() + model.grid_size().rows;
    ids.reserve(static_cast<std::size_t>(retained_row_count));
    for (int logical_row = 0; logical_row < retained_row_count; ++logical_row) {
        const term::Terminal_retained_line_provenance provenance =
            primary_retained_line_provenance(model, logical_row);
        ok &= check(provenance.retained_line_id != 0U, label);
        ok &= check(!contains_id(ids, provenance.retained_line_id), label);
        ids.push_back(provenance.retained_line_id);
    }
    return ok;
}

bool check_alternate_screen_retained_line_ids_unique(
    const term::Terminal_screen_model& model,
    const char*                        label)
{
    bool ok = true;
    std::vector<std::uint64_t> ids;
    ids.reserve(static_cast<std::size_t>(model.grid_size().rows));
    for (int logical_row = 0; logical_row < model.grid_size().rows; ++logical_row) {
        const term::Terminal_retained_line_provenance provenance =
            alternate_retained_line_provenance(model, logical_row);
        ok &= check(provenance.retained_line_id != 0U, label);
        ok &= check(!contains_id(ids, provenance.retained_line_id), label);
        ids.push_back(provenance.retained_line_id);
    }
    return ok;
}

std::vector<term::Terminal_reply> replies_in(
    const term::Terminal_screen_model_result& result)
{
    std::vector<term::Terminal_reply> replies;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::TERMINAL_REPLY) {
            replies.push_back(std::get<term::Terminal_reply>(action.payload));
        }
    }
    return replies;
}

std::vector<term::Parser_notification> notifications_in(
    const term::Terminal_screen_model_result& result)
{
    std::vector<term::Parser_notification> notifications;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::NOTIFICATION) {
            notifications.push_back(std::get<term::Parser_notification>(action.payload));
        }
    }
    return notifications;
}

const term::Terminal_reply& reply_at(
    const std::vector<term::Terminal_reply>&   replies,
    std::size_t                                index)
{
    if (index >= replies.size()) {
        fail_required_value("expected terminal reply");
    }

    return replies[index];
}

const term::Terminal_render_cell& cell_at(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row,
    int                                    column)
{
    for (const term::Terminal_render_cell& cell : snapshot.cells) {
        if (cell.position.row == row && cell.position.column == column) {
            return cell;
        }
    }

    fail_required_value("expected render cell");
}

const term::Terminal_render_cell* cell_at_or_null(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row,
    int                                    column)
{
    for (const term::Terminal_render_cell& cell : snapshot.cells) {
        if (cell.position.row == row && cell.position.column == column) {
            return &cell;
        }
    }

    return nullptr;
}

bool check_cell_background_palette(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row,
    int                                    column,
    std::uint16_t                          palette_index,
    const char*                            label)
{
    bool ok = true;
    const term::Terminal_render_cell* cell = cell_at_or_null(snapshot, row, column);
    ok &= check(cell != nullptr, label);
    if (cell == nullptr) {
        return false;
    }

    ok &= check(static_cast<std::size_t>(cell->style_id) < snapshot.styles.size(), label);
    if (static_cast<std::size_t>(cell->style_id) >= snapshot.styles.size()) {
        return false;
    }

    const term::Terminal_text_style& style =
        snapshot.styles[static_cast<std::size_t>(cell->style_id)];
    ok &= check(
        style.background.kind == term::Terminal_color_ref_kind::PALETTE_INDEX &&
            style.background.palette_index == palette_index,
        label);
    return ok;
}

bool check_row_background_palette(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row,
    int                                    first_column,
    int                                    column_count,
    std::uint16_t                          palette_index,
    const char*                            label)
{
    bool ok = true;
    for (int column = first_column; column < first_column + column_count; ++column) {
        ok &= check_cell_background_palette(snapshot, row, column, palette_index, label);
    }
    return ok;
}

bool test_cursor_addressing_and_split_csi()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(3, 5);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("A\x1b[2;3HB"));
    ok &= check(diagnostic_count(result) == 0, "CUP has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("A"), "CUP leaves first row");
    ok &= check(model.row_text(1) == QStringLiteral("  B"), "CUP writes addressed row");
    ok &= check(model.cursor_position().row == 1 && model.cursor_position().column == 3,
        "CUP cursor advances after write");

    result  = model.ingest(QByteArray("\x1b[", 2));
    ok     &= check(diagnostic_count(result) == 0, "split CSI prefix waits");
    ok     &= check(model.cursor_position().row == 1 && model.cursor_position().column == 3,
        "split CSI prefix does not move cursor");

    result  = model.ingest(QByteArrayLiteral("3;99HC"));
    ok     &= check(diagnostic_count(result) == 0, "split CUP completes");
    ok     &= check(model.row_text(2) == QStringLiteral("    C"), "CUP clamps column");
    ok     &= check(model.cursor_position().row == 2 && model.cursor_position().column == 4,
        "CUP clamps cursor position");
    ok     &= check(snapshot_valid(model, 10U), "CUP snapshot validates");

    term::Terminal_screen_model relative_model = make_model(3, 5);
    result  = relative_model.ingest(QByteArrayLiteral("\x1b[2;2H\x1b[CX\x1b[2DY\x1b[BZ\x1b[2AC"));
    ok     &= check(diagnostic_count(result) == 0, "relative cursor movement has no diagnostics");
    ok     &= check(relative_model.row_text(0) == QStringLiteral("   C"),
        "relative CUU/CUF/CUB writes first row");
    ok     &= check(relative_model.row_text(1) == QStringLiteral(" YX"),
        "relative CUF/CUB writes middle row");
    ok     &= check(relative_model.row_text(2) == QStringLiteral("  Z"),
        "relative CUD writes lower row");
    ok     &= check(relative_model.cursor_position().row == 0 &&
        relative_model.cursor_position().column == 4,
        "relative cursor movement leaves cursor after final write");

    term::Terminal_screen_model scroll_region_relative_model = make_model(5, 5);
    result  = scroll_region_relative_model.ingest(
        QByteArrayLiteral("\x1b[2;4r\x1b[2;3H\x1b[10AX\x1b[4;1H\x1b[10BY"));
    ok     &= check(diagnostic_count(result) == 0,
        "scroll-region relative cursor movement has no diagnostics");
    ok     &= check(scroll_region_relative_model.row_text(1) == QStringLiteral("  X"),
        "CUU stops at the scroll-region top margin");
    ok     &= check(scroll_region_relative_model.row_text(3) == QStringLiteral("Y"),
        "CUD stops at the scroll-region bottom margin");

    term::Terminal_screen_model outside_region_relative_model = make_model(5, 5);
    result  = outside_region_relative_model.ingest(
        QByteArrayLiteral("\x1b[2;4r\x1b[1;1H\x1b[10BZ"));
    ok     &= check(diagnostic_count(result) == 0,
        "outside-scroll-region relative cursor movement has no diagnostics");
    ok     &= check(outside_region_relative_model.row_text(4) == QStringLiteral("Z"),
        "CUD outside the scroll region still clamps to the screen");

    term::Terminal_screen_model horizontal_model = make_model(2, 5);
    result  = horizontal_model.ingest(QByteArrayLiteral("abcde\x1b[2;3H\x1b[GZ\x1b[999GY"));
    ok     &= check(diagnostic_count(result) == 0, "CHA has no diagnostics");
    ok     &= check(horizontal_model.row_text(0) == QStringLiteral("abcde"),
        "CHA preserves previous row content");
    ok     &= check(horizontal_model.row_text(1) == QStringLiteral("Z   Y"),
        "CHA addresses absolute columns on the current row");
    ok     &= check(horizontal_model.cursor_position().row == 1 &&
        horizontal_model.cursor_position().column == 4,
        "CHA clamps the target column");

    term::Terminal_screen_model hvp_model = make_model(3, 5);
    result  = hvp_model.ingest(QByteArrayLiteral("\x1b[2;2fZ"));
    ok     &= check(diagnostic_count(result) == 0, "HVP has no diagnostics");
    ok     &= check(hvp_model.row_text(1) == QStringLiteral(" Z"), "HVP writes addressed row");
    ok     &= dirty_rows_equal(result, {0, 1}, "HVP dirties old and new cursor rows");
    ok     &= check(snapshot_valid(hvp_model, 11U), "HVP snapshot validates");

    term::Terminal_screen_model direct_model = make_model(3, 5);
    direct_model.apply_action(
        term::make_csi_dispatch_action({2, 3}, QByteArrayLiteral("H")));
    direct_model.ingest(QByteArrayLiteral("Q"));
    ok &= check(direct_model.row_text(1) == QStringLiteral("  Q"),
        "direct CSI action carries parameters");

    term::Terminal_screen_model c0_model = make_model(3, 5);
    result  = c0_model.ingest(QByteArrayLiteral("A\x1b[\n"));
    ok     &= check(diagnostic_count(result) == 0, "split CSI with C0 waits after executing C0");
    result  = c0_model.ingest(QByteArrayLiteral("qB"));
    ok     &= check(diagnostic_count(result) == 1, "CSI with C0 emits unsupported final diagnostic");
    ok     &= check(c0_model.row_text(0) == QStringLiteral("A"),
        "CSI C0 preserves text before line feed");
    ok     &= check(c0_model.row_text(1) == QStringLiteral(" B"),
        "CSI C0 executes line feed while collecting CSI");
    ok     &= check(snapshot_valid(c0_model, 12U), "CSI C0 snapshot validates");

    return ok;
}

bool test_scrollback_growth_observer_seam()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_disabled_primary_backing_model(2, 4, 4);
    Scrollback_delta_observer observer(false);

    term::Terminal_screen_model helper_contract_model = make_model(2, 4, 4);
    helper_contract_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc"));
    Scrollback_delta_observer recovery_observer(true);
    const auto helper_contract = recovery_observer.observe(
        helper_contract_model,
        Primary_backing_boundary::SCROLLBACK_CLEAR,
        Scrollback_delta_operation_annotation::CLEAR_SCROLLBACK,
        [&] {
            return helper_contract_model.ingest(QByteArrayLiteral("\x1b[3J"));
        });
    ok &= check(helper_contract.boundary_annotation == Primary_backing_boundary::SCROLLBACK_CLEAR &&
        helper_contract.operation_annotation ==
            Scrollback_delta_operation_annotation::CLEAR_SCROLLBACK &&
        helper_contract.classification_annotation ==
            Primary_backing_observation_classification::TEST_ONLY &&
        helper_contract.recovery_enabled_annotation,
        "observer seam preserves caller-supplied helper annotations");

    auto check_allowed_growth_source = [&](const QByteArray& bytes,
        int expected_cursor_column,
        const char* label) {
        bool source_ok = true;

        term::Terminal_screen_model source_model =
            make_recovery_disabled_primary_backing_model(2, 4, 4);
        Scrollback_delta_observer source_observer(false);

        source_model.ingest(QByteArrayLiteral("aa\r\nbb"));
        const std::vector<std::uint64_t> pre_source_ids =
            primary_retained_line_ids(source_model);
        const std::uint64_t pre_max_line_id = max_retained_line_id(pre_source_ids);

        source_ok &= check(source_model.scrollback_size() == 0, label);
        source_ok &= check(pre_source_ids.size() == 2U, label);

        const auto observation = source_observer.observe(
            source_model,
            Primary_backing_boundary::INGEST,
            Scrollback_delta_operation_annotation::TERMINAL_SCROLL,
            [&] {
                return source_model.ingest(bytes);
            });
        const std::vector<std::uint64_t> post_source_ids =
            primary_retained_line_ids(source_model);

        source_ok &= check(scrollback_rows_delta(observation) == 1, label);
        source_ok &= check(observation.result_scrollback_rows == observation.scrollback_rows_after,
            label);
        source_ok &= single_primary_backing_delta_equal(
            observation.backing_deltas,
            term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
            0,
            1,
            1,
            0,
            label);
        source_ok &= check(!observation.recovery_enabled_annotation, label);
        source_ok &= check(source_model.scrollback_size() == 1, label);
        source_ok &= check(source_model.row_text(0) == QStringLiteral("bb"), label);
        source_ok &= check(source_model.row_text(1).isEmpty(), label);
        source_ok &= check(source_model.cursor_position().row == 1 &&
            source_model.cursor_position().column == expected_cursor_column,
            label);
        source_ok &= check(post_source_ids.size() == pre_source_ids.size() + 1U, label);
        if (pre_source_ids.size() == 2U && post_source_ids.size() == 3U) {
            source_ok &= check(post_source_ids[0] == pre_source_ids[0], label);
            source_ok &= check(post_source_ids[1] == pre_source_ids[1], label);
            source_ok &= check(post_source_ids[2] > pre_max_line_id, label);
        }
        source_ok &= check_primary_retained_line_ids_unique(source_model, label);

        return source_ok;
    };

    ok &= check_allowed_growth_source(
        QByteArrayLiteral("\n"),
        2,
        "LF is an allowed retained-history growth source");
    ok &= check_allowed_growth_source(
        QByteArrayLiteral("\x1b" "D"),
        2,
        "IND is an allowed retained-history growth source");
    ok &= check_allowed_growth_source(
        QByteArrayLiteral("\x1b" "E"),
        0,
        "NEL is an allowed retained-history growth source");
    ok &= check_allowed_growth_source(
        QByteArrayLiteral("\r\n"),
        0,
        "CRLF overflow is an allowed retained-history growth source");

    const auto terminal_scroll = observer.observe(
        model,
        Primary_backing_boundary::INGEST,
        Scrollback_delta_operation_annotation::TERMINAL_SCROLL,
        [&] {
            return model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc"));
        });
    ok &= check(scrollback_rows_delta(terminal_scroll) == 1,
        "terminal scroll observation records retained-history growth");
    ok &= check(terminal_scroll.result_scrollback_rows == terminal_scroll.scrollback_rows_after,
        "terminal scroll observation records the model result row count");
    ok &= single_primary_backing_delta_equal(
        terminal_scroll.backing_deltas,
        term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
        0,
        1,
        1,
        0,
        "terminal scroll observation records the backing append delta");
    ok &= check(terminal_scroll.active_buffer_before == term::Terminal_buffer_id::PRIMARY &&
        terminal_scroll.active_buffer_after == term::Terminal_buffer_id::PRIMARY,
        "terminal scroll observation records primary buffer ownership");
    ok &= check(model.row_text(0) == QStringLiteral("bb"),
        "terminal scroll leaves the first visible row");
    ok &= check(model.row_text(1) == QStringLiteral("cc"),
        "terminal scroll leaves the second visible row");

    const auto repaint = observer.observe(
        model,
        Primary_backing_boundary::INGEST,
        Scrollback_delta_operation_annotation::REPAINT,
        [&] {
            return model.ingest(QByteArrayLiteral("\x1b[1;1Hdd\x1b[K\x1b[2;1Hee\x1b[K"));
        });
    ok &= check(scrollback_rows_delta(repaint) == 0,
        "repaint-shaped observation does not record retained-history growth");
    ok &= check(repaint.result_scrollback_rows == terminal_scroll.scrollback_rows_after,
        "repaint-shaped observation preserves retained-history count");
    ok &= check(repaint.backing_deltas.empty(),
        "repaint-shaped observation has no backing storage delta");
    ok &= check(model.row_text(0) == QStringLiteral("dd"),
        "repaint-shaped observation rewrites the first visible row");
    ok &= check(model.row_text(1) == QStringLiteral("ee"),
        "repaint-shaped observation rewrites the second visible row");

    const auto clear = observer.observe(
        model,
        Primary_backing_boundary::SCROLLBACK_CLEAR,
        Scrollback_delta_operation_annotation::CLEAR_SCROLLBACK,
        [&] {
            return model.ingest(QByteArrayLiteral("\x1b[3J"));
        });
    ok &= check(scrollback_rows_delta(clear) == -1,
        "scrollback clear observation records retained-history removal");
    ok &= check(clear.scrollback_rows_after == 0,
        "scrollback clear observation records the cleared retained-history count");
    ok &= check(clear.evicted_scrollback_rows == clear.scrollback_rows_before,
        "scrollback clear observation records evicted retained-history rows");
    ok &= single_primary_backing_delta_equal(
        clear.backing_deltas,
        term::Terminal_backing_delta_kind::PRIMARY_HISTORY_CLEARED,
        clear.scrollback_rows_before,
        0,
        0,
        clear.scrollback_rows_before,
        "scrollback clear observation records the backing clear delta");

    const auto empty_clear = observer.observe(
        model,
        Primary_backing_boundary::SCROLLBACK_CLEAR,
        Scrollback_delta_operation_annotation::CLEAR_SCROLLBACK,
        [&] {
            return model.ingest(QByteArrayLiteral("\x1b[3J"));
        });
    ok &= single_primary_backing_delta_equal(
        empty_clear.backing_deltas,
        term::Terminal_backing_delta_kind::BACKING_UNCHANGED,
        0,
        0,
        0,
        0,
        "empty scrollback clear records an explicit backing no-op delta");

    const term::Terminal_screen_model_result erase_visible_result =
        model.ingest(QByteArrayLiteral("\x1b[2J"));
    ok &= check(erase_visible_result.backing_deltas.empty(),
        "ED2 visible clear has no backing storage delta");

    const term::Terminal_screen_model_result resize_result =
        model.resize(term::terminal_grid_size_t{3, 4});
    ok &= single_active_grid_backing_delta_equal(
        resize_result.backing_deltas,
        term::Terminal_backing_delta_kind::ACTIVE_GRID_RESIZED,
        term::terminal_grid_size_t{2, 4},
        term::terminal_grid_size_t{3, 4},
        "row-count resize records an active-grid backing delta");

    const term::Terminal_screen_model_result reflow_result =
        model.resize(term::terminal_grid_size_t{3, 6});
    ok &= single_active_grid_backing_delta_equal(
        reflow_result.backing_deltas,
        term::Terminal_backing_delta_kind::COLUMN_REFLOWED,
        term::terminal_grid_size_t{3, 4},
        term::terminal_grid_size_t{3, 6},
        "column-count resize records a column-reflow backing delta");

    const term::Terminal_screen_model_result alternate_enter =
        model.ingest(QByteArrayLiteral("\x1b[?47h"));
    ok &= single_mode_transition_backing_delta_equal(
        alternate_enter.backing_deltas,
        term::Terminal_buffer_id::PRIMARY,
        term::Terminal_buffer_id::ALTERNATE,
        "alternate-screen enter records a mode-transition backing delta");

    const term::Terminal_screen_model_result alternate_leave =
        model.ingest(QByteArrayLiteral("\x1b[?47l"));
    ok &= single_mode_transition_backing_delta_equal(
        alternate_leave.backing_deltas,
        term::Terminal_buffer_id::ALTERNATE,
        term::Terminal_buffer_id::PRIMARY,
        "alternate-screen leave records a mode-transition backing delta");

    return ok;
}

bool test_primary_repaint_recovery_accepts_distinct_shift()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    const term::Terminal_screen_model_result result =
        model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
        }, true));

    ok &= check(model.scrollback_size() == 1,
        "recovery accepts one provable shifted repaint row");
    ok &= check(result.scrollback_rows == 1,
        "recovery result reports recovered retained row");
    ok &= check(result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                0,
                1,
                1,
                0),
        "recovery emits a primary-history append delta");
    ok &= check(result.recovery_proposals.size() == 1U &&
            result.recovery_proposals[0].reason ==
                term::Terminal_recovery_proposal_reason::PRIMARY_REPAINT_SHIFTED_VISIBLE_ROWS &&
            result.recovery_proposals[0].status ==
                term::Terminal_recovery_proposal_status::ACCEPTED &&
            result.recovery_proposals[0].provenance_source ==
                term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT &&
            result.recovery_proposals[0].candidate_visible_rows == 4 &&
            result.recovery_proposals[0].recovered_row_count == 1 &&
            result.recovery_proposals[0].matched_prefix_rows == 3 &&
            result.recovery_proposals[0].unmatched_tail_rows == 0 &&
            result.recovery_proposals[0].visible_row_identity_ambiguous,
        "recovery records accepted proposal metadata");
    const std::vector<term::terminal_selection_line_successor_t> successors =
        continuity_successors(result);
    ok &= check(result.selection_continuity.has_value() &&
            successors.size() == 4U &&
            result.selection_continuity->survivor_proofs.size() == 4U &&
            std::all_of(
                result.selection_continuity->survivor_proofs.begin(),
                result.selection_continuity->survivor_proofs.end(),
                [](const term::terminal_selection_survivor_proof_t& proof) {
                    return proof.result ==
                        term::Terminal_selection_survivor_proof_result::EXACT;
                }),
        "full recovery publishes exact recovered-copy and matched-survivor proofs");
    ok &= check(model.row_text(0) == QStringLiteral("bb") &&
            model.row_text(1) == QStringLiteral("cc") &&
            model.row_text(2) == QStringLiteral("dd") &&
            model.row_text(3) == QStringLiteral("ee"),
        "recovery keeps the repainted active grid");
    ok &= check(primary_retained_line_provenance(model, 0).source ==
            term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT,
        "recovery stamps recovered retained-row provenance");
    ok &= check(primary_retained_line_provenance(model, 1).source ==
            term::Terminal_retained_line_provenance_source::TERMINAL_STORAGE,
        "recovery keeps repainted active rows on terminal-storage provenance");

    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 80U, 1));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0) == QStringLiteral("aa") &&
            snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("bb") &&
            snapshot_row_text(scrollback_snapshot, 2) == QStringLiteral("cc") &&
            snapshot_row_text(scrollback_snapshot, 3) == QStringLiteral("dd"),
        "recovery exposes the recovered row through primary backing");

    const term::Terminal_screen_model_result non_recovery_result =
        model.ingest(QByteArrayLiteral("z"));
    ok &= check(non_recovery_result.recovery_proposals.empty(),
        "recovery proposal metadata clears on later non-recovery ingest");

    return ok;
}

bool test_primary_repaint_recovery_accepts_anchored_footer_continuation()
{
    bool ok = true;

    // This normalized 28-row fixture preserves the captured blankness and row
    // equality geometry: 14 meaningful shifted-prefix rows (13 distinct), one
    // rewritten seam row, and four distinct meaningful rows in the anchored
    // nine-row footer.
    const std::array<QByteArray, 28> captured_before = {
        QByteArrayLiteral(""),
        QByteArrayLiteral("running-one"),
        QByteArrayLiteral("running-two"),
        QByteArrayLiteral(""),
        QByteArrayLiteral("completed-one"),
        QByteArrayLiteral("completed-two"),
        QByteArrayLiteral("completed-three"),
        QByteArrayLiteral(""),
        QByteArrayLiteral("summary-lines"),
        QByteArrayLiteral("elapsed-time"),
        QByteArrayLiteral(""),
        QByteArrayLiteral(""),
        QByteArrayLiteral("command-one"),
        QByteArrayLiteral("command-two"),
        QByteArrayLiteral("command-three"),
        QByteArrayLiteral("command-result"),
        QByteArrayLiteral("revision"),
        QByteArrayLiteral("summary-lines"),
        QByteArrayLiteral("command-detail"),
        QByteArrayLiteral(""),
        QByteArrayLiteral("active-task"),
        QByteArrayLiteral(""),
        QByteArrayLiteral("working-status"),
        QByteArrayLiteral(""),
        QByteArrayLiteral(""),
        QByteArrayLiteral("prompt"),
        QByteArrayLiteral(""),
        QByteArrayLiteral("model-footer"),
    };

    std::array<QByteArray, 28> episode_seed;
    episode_seed[0] = QByteArrayLiteral("previous-output");
    std::copy_n(captured_before.begin(), 27, episode_seed.begin() + 1);

    std::array<QByteArray, 28> captured_after;
    std::copy_n(captured_before.begin() + 1, 18, captured_after.begin());
    captured_after[18] = QByteArrayLiteral("new-command-detail");
    std::copy(
        captured_before.begin() + 19,
        captured_before.end(),
        captured_after.begin() + 19);

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(28, 40, 64);
    model.ingest(home_repaint_stream(episode_seed));

    const term::Terminal_screen_model_result first_recovery =
        model.ingest(home_repaint_stream(captured_before));
    ok &= check(first_recovery.recovery_proposals.size() == 1U &&
            first_recovery.recovery_proposals[0].status ==
                term::Terminal_recovery_proposal_status::ACCEPTED &&
            first_recovery.recovery_proposals[0].matched_prefix_rows == 27 &&
            first_recovery.recovery_proposals[0].unmatched_tail_rows == 0 &&
            model.scrollback_size() == 1,
        "anchored-footer fixture first establishes one accepted repaint episode");

    const term::Terminal_screen_model_result continued_recovery =
        model.ingest(home_repaint_stream(captured_after));
    ok &= check(continued_recovery.recovery_proposals.size() == 1U &&
            continued_recovery.recovery_proposals[0].matched_prefix_rows == 18 &&
            continued_recovery.recovery_proposals[0].unmatched_tail_rows == 9 &&
            continued_recovery.recovery_proposals[0].anchored_suffix_rows == 9 &&
            continued_recovery.recovery_attempts.size() == 1U &&
            continued_recovery.recovery_attempts[0].reason ==
                term::Terminal_recovery_attempt_reason::PARTIAL_ANCHORED_SHIFT_MATCH &&
            QString::fromLatin1(term::terminal_recovery_attempt_reason_token(
                continued_recovery.recovery_attempts[0].reason)) ==
                    QStringLiteral("partial-anchored-shift-match") &&
            continued_recovery.scrollback_rows == 2 &&
            model.scrollback_size() == 2,
        "anchored-footer continuation records the body, seam, and footer geometry");

    const std::vector<term::terminal_selection_line_successor_t> successors =
        continuity_successors(continued_recovery);
    const bool anchored_footer_successor = std::any_of(
        successors.begin(),
        successors.end(),
        [](const term::terminal_selection_line_successor_t& successor) {
            return successor.old_logical_row == 21 &&
                successor.final_logical_row == 22;
        });
    const bool seam_has_successor = std::any_of(
        successors.begin(),
        successors.end(),
        [](const term::terminal_selection_line_successor_t& successor) {
            return successor.final_logical_row == 20;
        });
    ok &= check(successors.size() == 28U &&
            anchored_footer_successor &&
            !seam_has_successor,
        "anchored-footer recovery maps shifted body and same-coordinate footer but not seam");

    term::Terminal_screen_model content_invalidated_model =
        make_recovery_enabled_primary_repaint_model(28, 40, 64);
    content_invalidated_model.ingest(home_repaint_stream(episode_seed));
    content_invalidated_model.ingest(home_repaint_stream(captured_before));
    content_invalidated_model.ingest(QByteArrayLiteral("x"));
    content_invalidated_model.ingest(QByteArrayLiteral(
        "\x1b[28;1Hmodel-footer\x1b[K"));
    const term::Terminal_screen_model_result content_invalidated_recovery =
        content_invalidated_model.ingest(home_repaint_stream(captured_after));
    ok &= check(content_invalidated_model.scrollback_size() == 1 &&
            content_invalidated_recovery.recovery_proposals.empty(),
        "ordinary content mutation ends anchored repaint episode continuity");

    term::Terminal_screen_model margin_invalidated_model =
        make_recovery_enabled_primary_repaint_model(28, 40, 64);
    margin_invalidated_model.ingest(home_repaint_stream(episode_seed));
    margin_invalidated_model.ingest(home_repaint_stream(captured_before));
    margin_invalidated_model.ingest(QByteArrayLiteral("\x1b[2;28r\x1b[r"));
    const term::Terminal_screen_model_result margin_invalidated_recovery =
        margin_invalidated_model.ingest(home_repaint_stream(captured_after));
    ok &= check(margin_invalidated_model.scrollback_size() == 1 &&
            margin_invalidated_recovery.recovery_proposals.empty(),
        "scroll-region change ends anchored repaint episode continuity");

    return ok;
}

// Busy-waits across the next wall-clock millisecond boundary so a follow-up
// stamp provably differs from `reference_ms`. Stamps have millisecond
// resolution, so without this an unwanted restamp in the same millisecond
// would be indistinguishable from a preserved stamp.
void wait_for_wall_clock_after_ms(qint64 reference_ms)
{
    while (QDateTime::currentMSecsSinceEpoch() <= reference_ms) {
    }
}

bool test_selection_attachment_follows_multiple_successors_in_one_ingest()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    const term::terminal_selection_source_identity_t source =
        selection_source_for_model(model);
    const term::Terminal_selection_range range{{1, 0}, {1, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t lease =
        selection_lease_for_range(model, range, source);
    const term::terminal_history_handle_t original_handle =
        lease.selected_lines.front().history_handle;

    QByteArray two_repaints = visible_row_write_stream({
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
    }, true);
    two_repaints += visible_row_write_stream({
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
        QByteArrayLiteral("ff"),
    }, true);
    const term::Terminal_screen_model_result result = model.ingest(two_repaints);

    const term::terminal_selection_line_successor_t* first =
        successor_for_old_handle(result, original_handle);
    const term::terminal_selection_line_successor_t* second = first == nullptr
        ? nullptr
        : successor_for_old_handle(result, first->final_handle);
    ok &= check(first != nullptr && second != nullptr,
        "one publication exposes both links of a repaint successor chain");

    const term::Terminal_selection_attachment_resolution resolution =
        model.resolve_selection_attachment(lease, source, result);
    ok &= check(resolution.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            resolution.translated_lease.has_value() &&
            resolution.translated_lease->selected_lines.size() == 1U &&
            second != nullptr &&
            resolution.translated_lease->selected_lines.front().history_handle ==
                second->final_handle,
        "selection attachment follows H0 to H1 to the retained H2 handle");
    // Landing on the right handle is not enough: the walk must also account for
    // the rows the chain moved through, or a wrong accumulated delta would
    // translate the range onto a different line than the handle names.
    ok &= check(resolution.old_logical_rows == std::vector<int>({1}) &&
            resolution.final_logical_rows == std::vector<int>({1}) &&
            resolution.row_deltas == std::vector<int>({0}) &&
            resolution.translated_lease->selected_range == range,
        "the chained translation reports the rows the chain actually moved through");
    ok &= check(result.recovery_proposals.size() == 2U &&
            model.scrollback_size() == 2,
        "both repaint recoveries are committed in the same ingest");
    ok &= check(model.row_text(0) == QStringLiteral("cc"),
        "the twice-recovered viewport starts at the second recovery's first row");

    // The intermediate relation is not retained, but its redundant row_delta is
    // still part of the capability contract. Reject a chain whose row fields do
    // not agree rather than silently trusting whichever representation the
    // consumer happened to use.
    term::Terminal_screen_model_result inconsistent = result;
    auto inconsistent_first = inconsistent.selection_continuity->
        successors_by_old_retained_line_id.find(original_handle.row_sequence);
    ok &= check(inconsistent_first != inconsistent.selection_continuity->
            successors_by_old_retained_line_id.end() &&
            inconsistent_first->second.size() == 1U,
        "the malformed-chain fixture finds the intermediate successor");
    if (inconsistent_first != inconsistent.selection_continuity->
            successors_by_old_retained_line_id.end() &&
        inconsistent_first->second.size() == 1U)
    {
        ++inconsistent_first->second.front().row_delta;
        ok &= check(model.resolve_selection_attachment(lease, source, inconsistent).status ==
                term::Terminal_selection_attachment_resolution_status::
                    INCONSISTENT_ROW_DELTA,
            "selection attachment rejects an inconsistent intermediate row delta");
    }

    return ok;
}

bool test_primary_repaint_recovery_preserves_successors_above_unchanged_blank_tail()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(16, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    const term::terminal_selection_source_identity_t source =
        selection_source_for_model(model);
    const term::Terminal_selection_range range{{2, 0}, {2, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t lease =
        selection_lease_for_range(model, range, source);
    const term::terminal_history_handle_t original_handle =
        lease.selected_lines.front().history_handle;

    QByteArray two_repaints = QByteArrayLiteral("\x1b[?2026h");
    two_repaints += visible_row_write_stream({
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
    }, true);
    two_repaints += visible_row_write_stream({
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
        QByteArrayLiteral("ff"),
    }, true);
    two_repaints += QByteArrayLiteral("\x1b[?2026l");
    const term::Terminal_screen_model_result result = model.ingest(two_repaints);

    const term::terminal_selection_line_successor_t* first =
        successor_for_old_handle(result, original_handle);
    const term::terminal_selection_line_successor_t* second = first == nullptr
        ? nullptr
        : successor_for_old_handle(result, first->final_handle);
    ok &= check(first != nullptr && second != nullptr,
        "synchronized repaints above unchanged blank rows preserve both cc successors");
    const term::Terminal_selection_attachment_resolution resolution =
        model.resolve_selection_attachment(lease, source, result);
    ok &= check(resolution.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            resolution.translated_lease.has_value() &&
            resolution.translated_lease->selected_lines.size() == 1U &&
            second != nullptr &&
            resolution.translated_lease->selected_lines.front().history_handle ==
                second->final_handle &&
            resolution.translated_lease->selected_range == range &&
            resolution.old_logical_rows == std::vector<int>({2}) &&
            resolution.final_logical_rows == std::vector<int>({2}),
        "selection above an unchanged blank tail follows original cc through both repaints");
    ok &= check(model.scrollback_size() == 2 &&
            result.recovery_proposals.size() == 2U &&
            model.row_text(0) == QStringLiteral("cc") &&
            model.row_text(2) == QStringLiteral("ee") &&
            model.row_text(4).isEmpty() &&
            model.row_text(15).isEmpty(),
        "recovery above unchanged blank rows retains aa and bb without changing the active frame");

    return ok;
}

bool test_primary_repaint_recovery_preserves_row_content_stamps()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    std::vector<qint64> written_stamps;
    for (int row = 0; row < 4; ++row) {
        written_stamps.push_back(
            primary_retained_line_provenance(model, row).content_stamp_ms);
    }
    ok &= check(
        std::all_of(
            written_stamps.begin(),
            written_stamps.end(),
            [](qint64 stamp) { return stamp > 0; }),
        "stamp fixture rows carry write stamps");

    wait_for_wall_clock_after_ms(
        *std::max_element(written_stamps.begin(), written_stamps.end()));

    const qint64 repaint_start_ms = QDateTime::currentMSecsSinceEpoch();
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
    }, true));
    const qint64 repaint_end_ms = QDateTime::currentMSecsSinceEpoch();

    ok &= check(model.scrollback_size() == 1,
        "stamp fixture accepts the shifted repaint");

    // The recovered scrollback row ("aa") was rekeyed onto recovered
    // provenance; the rekey renames the line, but the content is the same
    // output that was written at written_stamps[0], so the stamp must ride
    // along unchanged.
    ok &= check(
        primary_retained_line_provenance(model, 0).content_stamp_ms ==
            written_stamps[0],
        "recovered scrollback row preserves its original content stamp");

    // Exact matched survivors retain the predecessor's non-identity provenance
    // on their fresh final ids. Only the newly exposed tail is replacement
    // content and therefore keeps its repaint-window stamp.
    for (int row = 0; row < 3; ++row) {
        const qint64 stamp_ms =
            primary_retained_line_provenance(model, 1 + row).content_stamp_ms;
        ok &= check(
            stamp_ms == written_stamps[static_cast<std::size_t>(row + 1)],
            "exact survivor transfers predecessor content stamp to fresh id");
    }
    const qint64 tail_stamp_ms =
        primary_retained_line_provenance(model, 4).content_stamp_ms;
    ok &= check(tail_stamp_ms >= repaint_start_ms && tail_stamp_ms <= repaint_end_ms,
        "new recovery tail keeps its repaint-window content stamp");

    return ok;
}

bool test_primary_repaint_recovery_recovers_blank_separator_row()
{
    bool ok = true;

    // A blank separator row that scrolls off the top during a synthetic primary
    // repaint must survive in reconstructed history: the shift is proven by the
    // surviving "bb"/"cc"/"dd" rows, not by the blank payload itself, so losing
    // the blank row is what makes separator lines vanish from scrollback.
    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArray(),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    const term::Terminal_screen_model_result result =
        model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
        }, true));

    ok &= check(model.scrollback_size() == 1,
        "recovery recovers a blank separator row displaced by a proven shift");
    ok &= check(result.scrollback_rows == 1,
        "recovery result reports the recovered blank retained row");
    ok &= check(result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                0,
                1,
                1,
                0),
        "recovery emits a primary-history append delta for the blank row");
    ok &= check(result.recovery_proposals.size() == 1U &&
            result.recovery_proposals[0].reason ==
                term::Terminal_recovery_proposal_reason::PRIMARY_REPAINT_SHIFTED_VISIBLE_ROWS &&
            result.recovery_proposals[0].status ==
                term::Terminal_recovery_proposal_status::ACCEPTED &&
            result.recovery_proposals[0].provenance_source ==
                term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT &&
            result.recovery_proposals[0].candidate_visible_rows == 4 &&
            result.recovery_proposals[0].recovered_row_count == 1,
        "recovery records accepted proposal metadata for the blank row");
    ok &= check(model.row_text(0) == QStringLiteral("bb") &&
            model.row_text(1) == QStringLiteral("cc") &&
            model.row_text(2) == QStringLiteral("dd") &&
            model.row_text(3) == QStringLiteral("ee"),
        "recovery keeps the repainted active grid after a blank recovery");
    ok &= check(primary_retained_line_provenance(model, 0).source ==
            term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT,
        "recovery stamps recovered provenance on the blank retained row");

    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 80U, 1));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0).isEmpty() &&
            snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("bb") &&
            snapshot_row_text(scrollback_snapshot, 2) == QStringLiteral("cc") &&
            snapshot_row_text(scrollback_snapshot, 3) == QStringLiteral("dd"),
        "recovery exposes the recovered blank separator through primary backing");

    return ok;
}

bool test_primary_repaint_recovery_preserves_styled_blank_separator_row()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("\x1b[41m"),
        QByteArrayLiteral("\x1b[0mbb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    const term::Terminal_screen_model_result result =
        model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
        }, true));

    ok &= check(model.scrollback_size() == 1,
        "recovery recovers a styled blank separator row");
    ok &= check(result.recovery_proposals.size() == 1U &&
            result.recovery_proposals[0].recovered_row_count == 1,
        "recovery accepts the styled blank-row shift");

    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 82U, 1));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0).isEmpty() &&
            snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("bb") &&
            snapshot_row_text(scrollback_snapshot, 2) == QStringLiteral("cc") &&
            snapshot_row_text(scrollback_snapshot, 3) == QStringLiteral("dd"),
        "recovery exposes the styled blank separator through primary backing");
    ok &= check_row_background_palette(
        scrollback_snapshot,
        0,
        0,
        8,
        1U,
        "recovery preserves the styled blank separator background");

    return ok;
}

bool test_primary_repaint_recovery_recovers_blank_separator_row_with_rewritten_tail()
{
    bool ok = true;

    // TUI primary-screen repaints can shift the stable body upward while
    // rewriting the newly exposed/status tail rows in the same frame. The blank
    // top row is still proven by the three distinct surviving body rows and
    // must be appended to reconstructed scrollback.
    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(6, 12, 12);
    model.ingest(visible_row_write_stream({
        QByteArray(),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("old"),
        QByteArrayLiteral("tail"),
    }, false));

    const term::Terminal_screen_model_result result =
        model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("new"),
            QByteArrayLiteral("tail2"),
            QByteArrayLiteral("tail3"),
        }, true));

    ok &= check(model.scrollback_size() == 1,
        "recovery recovers a blank separator row when the shifted tail is rewritten");
    ok &= check(result.scrollback_rows == 1,
        "recovery result reports the partial-match recovered blank retained row");
    ok &= check(result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                0,
                1,
                1,
                0),
        "recovery emits a primary-history append delta for the partial-match blank row");
    ok &= check(result.recovery_proposals.size() == 1U &&
            result.recovery_proposals[0].reason ==
                term::Terminal_recovery_proposal_reason::PRIMARY_REPAINT_SHIFTED_VISIBLE_ROWS &&
            result.recovery_proposals[0].status ==
                term::Terminal_recovery_proposal_status::ACCEPTED &&
            result.recovery_proposals[0].recovered_row_count == 1 &&
            result.recovery_proposals[0].matched_prefix_rows == 3 &&
            result.recovery_proposals[0].unmatched_tail_rows == 2,
        "recovery accepts the strong partial blank-shift proposal");
    const std::vector<term::terminal_selection_line_successor_t> successors =
        continuity_successors(result);
    const auto unmatched_tail_proofs = std::count_if(
        result.selection_continuity->survivor_proofs.begin(),
        result.selection_continuity->survivor_proofs.end(),
        [](const term::terminal_selection_survivor_proof_t& proof) {
            return proof.result ==
                term::Terminal_selection_survivor_proof_result::UNMATCHED_TAIL;
        });
    ok &= check(result.selection_continuity.has_value() &&
            successors.size() == 4U &&
            unmatched_tail_proofs == 2,
        "partial recovery publishes only recovered and matched-prefix successors");
    ok &= check(model.row_text(0) == QStringLiteral("bb") &&
            model.row_text(1) == QStringLiteral("cc") &&
            model.row_text(2) == QStringLiteral("dd") &&
            model.row_text(3) == QStringLiteral("new") &&
            model.row_text(4) == QStringLiteral("tail2") &&
            model.row_text(5) == QStringLiteral("tail3"),
        "recovery keeps the rewritten active tail after accepting the blank shift");

    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 81U, 1));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0).isEmpty() &&
            snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("bb") &&
            snapshot_row_text(scrollback_snapshot, 2) == QStringLiteral("cc") &&
            snapshot_row_text(scrollback_snapshot, 3) == QStringLiteral("dd"),
        "recovery exposes the partial-match recovered blank through primary backing");

    return ok;
}

bool test_primary_repaint_recovery_selection_proof_matrix()
{
    bool ok = true;

    term::Terminal_screen_model no_advance =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    no_advance.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"), QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"), QByteArrayLiteral("dd"),
    }, false));
    const term::terminal_selection_source_identity_t no_advance_source =
        selection_source_for_model(no_advance);
    const term::Terminal_selection_range row_one{{1, 0}, {1, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t no_advance_lease =
        selection_lease_for_range(no_advance, row_one, no_advance_source);
    const std::uint64_t no_advance_generation =
        no_advance_lease.selected_lines.front().history_handle.content_generation;
    no_advance.ingest(QByteArrayLiteral("\x1b[2;1Hbb"));
    const std::vector<term::terminal_selection_line_lease_t> unchanged_line =
        no_advance.selection_line_leases(
            term::Terminal_buffer_id::PRIMARY,
            row_one);
    ok &= check(unchanged_line.size() == 1U &&
            unchanged_line.front().history_handle.content_generation ==
                no_advance_generation,
        "content-identical write does not advance the predecessor generation");
    const term::Terminal_screen_model_result no_advance_result = no_advance.ingest(
        visible_row_write_stream({
            QByteArrayLiteral("bb"), QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"), QByteArrayLiteral("ee"),
        }, true));
    const term::Terminal_selection_attachment_resolution no_advance_resolution =
        no_advance.resolve_selection_attachment(
            no_advance_lease,
            no_advance_source,
            no_advance_result);
    ok &= check(successor_for_old_handle(
            no_advance_result,
            no_advance_lease.selected_lines.front().history_handle) != nullptr &&
            no_advance_resolution.status ==
                term::Terminal_selection_attachment_resolution_status::TRANSLATED,
        "content-identical predecessor receives an exact successor");

    term::Terminal_screen_model changed =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    changed.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"), QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"), QByteArrayLiteral("dd"),
    }, false));
    const term::terminal_selection_source_identity_t changed_source =
        selection_source_for_model(changed);
    const term::terminal_selection_visual_lease_t changed_lease =
        selection_lease_for_range(changed, row_one, changed_source);
    changed.ingest(QByteArrayLiteral(
        "\x1b[2;1H\x1b[Kxx\x1b[2;1H\x1b[Kbb"));
    const std::vector<term::terminal_selection_line_lease_t> rewritten_line =
        changed.selection_line_leases(term::Terminal_buffer_id::PRIMARY, row_one);
    ok &= check(rewritten_line.size() == 1U &&
            rewritten_line.front().history_handle.row_sequence ==
                changed_lease.selected_lines.front().history_handle.row_sequence &&
            rewritten_line.front().history_handle.content_generation >
                changed_lease.selected_lines.front().history_handle.content_generation,
        "actual erase-and-rewrite advances predecessor generation while restoring text");
    const term::Terminal_screen_model_result changed_result = changed.ingest(
        visible_row_write_stream({
            QByteArrayLiteral("bb"), QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"), QByteArrayLiteral("ee"),
        }, true));
    const term::Terminal_selection_attachment_resolution changed_resolution =
        changed.resolve_selection_attachment(
            changed_lease,
            changed_source,
            changed_result);
    ok &= check(successor_for_old_handle(
            changed_result,
            changed_lease.selected_lines.front().history_handle) == nullptr &&
            changed_resolution.status ==
                term::Terminal_selection_attachment_resolution_status::
                    CONTENT_GENERATION_MISMATCH,
        "same text with changed predecessor generation fails closed without an edge");

    term::Terminal_screen_model representation =
        make_recovery_enabled_primary_repaint_model(6, 12, 12);
    representation.ingest(visible_row_write_stream({
        QByteArray(), QByteArrayLiteral("bb"), QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"), QByteArray(), QByteArrayLiteral("tail"),
    }, false));
    const term::Terminal_screen_model_result representation_result =
        representation.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"), QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"), QByteArrayLiteral(" "),
            QByteArrayLiteral("tail"), QByteArrayLiteral("new"),
        }, true));
    const bool has_representation_mismatch =
        representation_result.selection_continuity.has_value() &&
        std::any_of(
            representation_result.selection_continuity->survivor_proofs.begin(),
            representation_result.selection_continuity->survivor_proofs.end(),
            [](const term::terminal_selection_survivor_proof_t& proof) {
                return proof.result ==
                    term::Terminal_selection_survivor_proof_result::
                        REPRESENTATION_MISMATCH;
            });
    ok &= check(has_representation_mismatch,
        "equal trimmed QString with different occupied-cell representation has no successor");

    term::Terminal_screen_model unavailable =
        make_recovery_enabled_primary_repaint_model(4, 8, 0);
    unavailable.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"), QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"), QByteArrayLiteral("dd"),
    }, false));
    const term::terminal_selection_source_identity_t unavailable_source =
        selection_source_for_model(unavailable);
    const term::Terminal_selection_range row_zero{{0, 0}, {0, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t unavailable_lease =
        selection_lease_for_range(unavailable, row_zero, unavailable_source);
    const term::Terminal_screen_model_result unavailable_result = unavailable.ingest(
        visible_row_write_stream({
            QByteArrayLiteral("bb"), QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"), QByteArrayLiteral("ee"),
        }, true));
    const term::Terminal_selection_attachment_resolution unavailable_resolution =
        unavailable.resolve_selection_attachment(
            unavailable_lease,
            unavailable_source,
            unavailable_result);
    ok &= check(unavailable_result.selection_continuity.has_value() &&
            std::any_of(
                unavailable_result.selection_continuity->survivor_proofs.begin(),
                unavailable_result.selection_continuity->survivor_proofs.end(),
                [](const term::terminal_selection_survivor_proof_t& proof) {
                    return proof.result ==
                        term::Terminal_selection_survivor_proof_result::PROOF_UNAVAILABLE;
                }) &&
            unavailable_resolution.status ==
                term::Terminal_selection_attachment_resolution_status::MISSING_LINE,
        "unavailable recovered-copy proof emits no edge and resolves fail closed");

    return ok;
}

bool test_model_selection_attachment_resolver_matrix()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(5, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"), QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"), QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
    }, false));
    const term::terminal_selection_source_identity_t source =
        selection_source_for_model(model);
    const term::Terminal_selection_range range{{1, 1}, {2, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t lease =
        selection_lease_for_range(model, range, source);
    const term::Terminal_screen_model_result empty_publication;

    const auto resolve = [&](const term::terminal_selection_visual_lease_t& input,
                             const term::terminal_selection_source_identity_t& target,
                             const term::Terminal_screen_model_result& publication) {
        return model.resolve_selection_attachment(input, target, publication);
    };
    const term::Terminal_selection_attachment_resolution stable =
        resolve(lease, source, empty_publication);
    ok &= check(stable.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            stable.translated_lease.has_value() &&
            stable.row_deltas == std::vector<int>({0, 0}) &&
            stable.translated_lease->selected_lines == lease.selected_lines,
        "ordinary stable IDs resolve with zero uniform delta without a capability");

    term::terminal_selection_visual_lease_t positive = lease;
    --positive.selected_range.start.row;
    --positive.selected_range.end.row;
    --positive.anchor.row;
    --positive.extent.row;
    const term::Terminal_selection_attachment_resolution positive_result =
        resolve(positive, source, empty_publication);
    ok &= check(positive_result.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            positive_result.row_deltas == std::vector<int>({1, 1}),
        "resolver accepts a positive uniform delta");

    term::terminal_selection_visual_lease_t negative = lease;
    ++negative.selected_range.start.row;
    ++negative.selected_range.end.row;
    ++negative.anchor.row;
    ++negative.extent.row;
    const term::Terminal_selection_attachment_resolution negative_result =
        resolve(negative, source, empty_publication);
    ok &= check(negative_result.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            negative_result.row_deltas == std::vector<int>({-1, -1}),
        "resolver accepts a negative uniform delta");

    term::terminal_selection_source_identity_t wrong_source = source;
    wrong_source.anchor_domain = term::Terminal_selection_anchor_domain::PAYLOAD_ONLY;
    ok &= check(resolve(lease, wrong_source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::SOURCE_MISMATCH,
        "resolver names source mismatch");
    wrong_source = source;
    wrong_source.buffer_id = term::Terminal_buffer_id::ALTERNATE;
    ok &= check(resolve(lease, wrong_source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::BUFFER_MISMATCH,
        "resolver names buffer mismatch");
    wrong_source = source;
    ++wrong_source.session_epoch;
    ok &= check(resolve(lease, wrong_source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::EPOCH_MISMATCH,
        "resolver names epoch mismatch");
    wrong_source = source;
    ++wrong_source.grid_reflow_basis;
    ok &= check(resolve(lease, wrong_source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::GRID_REFLOW_MISMATCH,
        "resolver names grid-reflow mismatch");
    wrong_source = source;
    ++wrong_source.grid_size.columns;
    ok &= check(resolve(lease, wrong_source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::GRID_SIZE_MISMATCH,
        "resolver names grid-size mismatch");

    term::Terminal_screen_model height_resized_model = make_model(5, 8, 8);
    height_resized_model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"), QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"), QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
    }, false));
    const term::terminal_selection_source_identity_t height_source =
        selection_source_for_model(height_resized_model);
    const term::terminal_selection_visual_lease_t height_lease =
        selection_lease_for_range(height_resized_model, range, height_source);
    const term::Terminal_screen_model_result height_resize =
        height_resized_model.resize({6, 8});
    const term::terminal_selection_source_identity_t resized_height_source =
        selection_source_for_model(height_resized_model);
    const term::Terminal_selection_attachment_resolution resized_height =
        height_resized_model.resolve_selection_attachment(
            height_lease,
            resized_height_source,
            height_resize);
    ok &= check(resized_height.status ==
            term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            resized_height.translated_lease.has_value() &&
            resized_height.translated_lease->grid_size.rows == 6 &&
            resized_height.translated_lease->selected_lines ==
                height_lease.selected_lines,
        "resolver accepts a height-only resize with exact retained handles");

    const auto synthetic_lease = [&](std::vector<term::terminal_history_handle_t> handles) {
        term::terminal_selection_visual_lease_t synthetic = lease;
        synthetic.selected_lines.clear();
        synthetic.selected_range = {{0, 0},
            {static_cast<int>(handles.size()) - 1, 1},
            term::Terminal_selection_mode::NORMAL};
        synthetic.anchor = synthetic.selected_range.start;
        synthetic.extent = synthetic.selected_range.end;
        for (std::size_t index = 0U; index < handles.size(); ++index) {
            synthetic.selected_lines.push_back({static_cast<int>(index), handles[index]});
        }
        return synthetic;
    };
    const std::vector<term::terminal_selection_line_lease_t> final_lines =
        model.selection_line_leases(
            term::Terminal_buffer_id::PRIMARY,
            {{0, 0}, {3, 1}, term::Terminal_selection_mode::NORMAL});
    const auto old_for_final = [](term::terminal_history_handle_t final_handle,
                                  std::uint64_t old_id) {
        return term::terminal_history_handle_from_retained_identity(
            old_id,
            final_handle.content_generation);
    };
    const term::terminal_history_handle_t old0 = old_for_final(
        final_lines[0].history_handle, 10001U);
    const term::terminal_history_handle_t old1 = old_for_final(
        final_lines[1].history_handle, 10002U);
    const term::terminal_history_handle_t old2 = old_for_final(
        final_lines[2].history_handle, 10003U);

    term::Terminal_screen_model_result missing_publication;
    missing_publication.selection_continuity.emplace();
    missing_publication.selection_continuity->successors_by_old_retained_line_id[old0.row_sequence]
        .push_back({old0, final_lines[0].history_handle, 0, 0, 0});
    missing_publication.selection_continuity->successors_by_old_retained_line_id[old2.row_sequence]
        .push_back({old2, final_lines[2].history_handle, 2, 2, 0});
    ok &= check(resolve(
            synthetic_lease({old0, old1, old2}), source, missing_publication).status ==
            term::Terminal_selection_attachment_resolution_status::MISSING_LINE,
        "resolver fails closed on a missing middle successor");

    term::Terminal_screen_model_result duplicate_publication = missing_publication;
    duplicate_publication.selection_continuity->
        successors_by_old_retained_line_id[old0.row_sequence].push_back(
            {old0, final_lines[0].history_handle, 0, 0, 0});
    ok &= check(resolve(
            synthetic_lease({old0}), source, duplicate_publication).status ==
            term::Terminal_selection_attachment_resolution_status::DUPLICATE_RESOLUTION,
        "resolver rejects duplicate old-key evidence");

    term::Terminal_screen_model_result duplicate_final_publication;
    duplicate_final_publication.selection_continuity.emplace();
    duplicate_final_publication.selection_continuity->
        successors_by_old_retained_line_id[old0.row_sequence].push_back(
            {old0, final_lines[0].history_handle, 0, 0, 0});
    duplicate_final_publication.selection_continuity->
        successors_by_old_retained_line_id[old1.row_sequence].push_back(
            {old1, final_lines[0].history_handle, 1, 0, -1});
    ok &= check(resolve(
            synthetic_lease({old0, old1}), source, duplicate_final_publication).status ==
            term::Terminal_selection_attachment_resolution_status::DUPLICATE_RESOLUTION,
        "resolver rejects duplicate final-handle evidence");

    term::Terminal_screen_model_result reordered_publication;
    reordered_publication.selection_continuity.emplace();
    reordered_publication.selection_continuity->successors_by_old_retained_line_id[old0.row_sequence]
        .push_back({old0, final_lines[1].history_handle, 0, 1, 1});
    reordered_publication.selection_continuity->successors_by_old_retained_line_id[old1.row_sequence]
        .push_back({old1, final_lines[0].history_handle, 1, 0, -1});
    ok &= check(resolve(
            synthetic_lease({old0, old1}), source, reordered_publication).status ==
            term::Terminal_selection_attachment_resolution_status::REORDERED_RESOLUTION,
        "resolver rejects reordered final handles");

    term::Terminal_screen_model_result noncontiguous_publication;
    noncontiguous_publication.selection_continuity.emplace();
    noncontiguous_publication.selection_continuity->
        successors_by_old_retained_line_id[old0.row_sequence].push_back(
            {old0, final_lines[0].history_handle, 0, 0, 0});
    noncontiguous_publication.selection_continuity->
        successors_by_old_retained_line_id[old1.row_sequence].push_back(
            {old1, final_lines[2].history_handle, 1, 2, 1});
    ok &= check(resolve(
            synthetic_lease({old0, old1}), source, noncontiguous_publication).status ==
            term::Terminal_selection_attachment_resolution_status::NONCONTIGUOUS_RESOLUTION,
        "resolver rejects noncontiguous final handles");

    term::Terminal_screen_model_result inconsistent_publication;
    inconsistent_publication.selection_continuity.emplace();
    inconsistent_publication.selection_continuity->
        successors_by_old_retained_line_id[old0.row_sequence].push_back(
            {old0, final_lines[0].history_handle, 0, 0, 1});
    ok &= check(resolve(
            synthetic_lease({old0}), source, inconsistent_publication).status ==
            term::Terminal_selection_attachment_resolution_status::
                INCONSISTENT_ROW_DELTA,
        "resolver rejects an inconsistent successor row delta");

    term::terminal_selection_visual_lease_t endpoint_lease = lease;
    endpoint_lease.selected_range.start.column = -1;
    endpoint_lease.anchor = endpoint_lease.selected_range.start;
    endpoint_lease.extent = endpoint_lease.selected_range.end;
    ok &= check(resolve(endpoint_lease, source, empty_publication).status ==
            term::Terminal_selection_attachment_resolution_status::
                ENDPOINT_UNREPRESENTABLE,
        "resolver names an unrepresentable translated endpoint");

    return ok;
}

bool test_model_selection_attachment_resolver_row_eviction()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(3, 12, 3);
    model.ingest(QByteArrayLiteral("00\r\n01\r\n02\r\n03\r\n04"));
    const term::terminal_selection_source_identity_t source =
        selection_source_for_model(model);
    const term::Terminal_selection_range range{{1, 0}, {1, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t lease =
        selection_lease_for_range(model, range, source);
    ok &= check(lease.selected_lines.size() == 1U && model.scrollback_size() == 2,
        "row-cap resolver fixture captures a retained line below the prefix");

    const term::Terminal_screen_model_result prefix_eviction =
        model.ingest(QByteArrayLiteral("\r\n05\r\n06"));
    const term::Terminal_selection_attachment_resolution shifted =
        model.resolve_selection_attachment(lease, source, prefix_eviction);
    ok &= check(prefix_eviction.evicted_scrollback_rows == 1 &&
            shifted.status ==
                term::Terminal_selection_attachment_resolution_status::TRANSLATED &&
            shifted.row_deltas == std::vector<int>({-1}),
        "unselected row-cap prefix eviction resolves the stable handle directly");

    const term::Terminal_screen_model_result selected_eviction =
        model.ingest(QByteArrayLiteral("\r\n07"));
    const term::Terminal_selection_attachment_resolution missing =
        model.resolve_selection_attachment(lease, source, selected_eviction);
    ok &= check(selected_eviction.evicted_scrollback_rows == 1 &&
            missing.status ==
                term::Terminal_selection_attachment_resolution_status::MISSING_LINE,
        "row-cap eviction of the selected handle fails closed by name");
    return ok;
}

bool test_primary_repaint_recovery_suppresses_broad_blank_layout_repaint(int viewport_rows)
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(viewport_rows, 32, 16);
    model.ingest(visible_row_write_stream({
        QByteArray(),
        QByteArrayLiteral("frame-top"),
        QByteArrayLiteral("title"),
        QByteArrayLiteral("gap"),
        QByteArrayLiteral("model"),
        QByteArrayLiteral("dir"),
        QByteArrayLiteral("perms"),
        QByteArrayLiteral("frame-bottom"),
        QByteArray(),
        QByteArray(),
        QByteArray(),
        QByteArray(),
        QByteArray(),
        QByteArray(),
        QByteArray(),
        QByteArray(),
    }, false));

    const term::Terminal_screen_model_result result =
        model.ingest(visible_row_write_stream({
            QByteArrayLiteral("frame-top"),
            QByteArrayLiteral("title"),
            QByteArrayLiteral("gap"),
            QByteArrayLiteral("model"),
            QByteArrayLiteral("dir"),
            QByteArrayLiteral("perms"),
            QByteArrayLiteral("frame-bottom"),
            QByteArray(),
            QByteArrayLiteral("tip"),
            QByteArray(),
            QByteArrayLiteral("boot"),
            QByteArray(),
            QByteArray(),
            QByteArrayLiteral("prompt"),
            QByteArray(),
            QByteArrayLiteral("footer"),
        }, true));

    ok &= check(model.scrollback_size() == 0 &&
            result.backing_deltas.empty() &&
            result.recovery_proposals.empty(),
        "recovery suppresses broad blank-spacer layout repaints");
    if (model.scrollback_size() != 0) {
        std::cerr
            << "banner repaint viewport_rows=" << viewport_rows
            << " history_rows=" << model.scrollback_size() << '\n';
    }

    return ok;
}

bool test_primary_repaint_recovery_suppresses_broad_graphic_repaint(int viewport_rows)
{
    bool ok = true;

    // The matcher depends on blankness and row equality. These labels preserve
    // the complete 52-row relation captured across two heart-fadeout frames,
    // including repeated rows and the independently rewritten footer.
    struct row_pair_t
    {
        int candidate;
        int current;
    };
    constexpr std::array<row_pair_t, 52> row_ids = {{
        {27,  1},
        { 1,  2},
        { 2,  3},
        { 3,  4},
        { 4,  5},
        { 5,  7},
        { 6,  8},
        { 7,  8},
        { 7,  9},
        { 8,  9},
        { 8,  9},
        { 8,  9},
        { 8,  9},
        { 8,  9},
        { 7,  8},
        { 7,  8},
        { 5,  7},
        { 4,  7},
        {10,  5},
        {11, 10},
        {12, 14},
        {13, 12},
        {15, 17},
        {16, 15},
        {18, 20},
        {19, 18},
        {21, 19},
        {22, 21},
        {23, 22},
        {24, 23},
        {25, 26},
    }};
    const auto row_text = [](int identity) {
        return identity == 0 ? QString() : QStringLiteral("graphic-row-%1").arg(identity);
    };

    term::terminal_repaint_recovery_shift_input_t input;
    input.candidate_active          = true;
    input.primary_buffer_active     = true;
    input.scrollback_rows_unchanged = true;
    for (const row_pair_t& row : row_ids) {
        input.candidate_rows.push_back(row_text(row.candidate));
        input.current_rows.push_back(row_text(row.current));
    }
    input.candidate_rows.resize(static_cast<std::size_t>(viewport_rows));
    input.current_rows.resize(static_cast<std::size_t>(viewport_rows));
    const term::terminal_repaint_recovery_shift_result_t shift =
        term::primary_repaint_recovery_shift_result(input);
    ok &= check(shift.shifted_rows == 0,
        "recovery helper rejects the same graphic repaint at each blank-padded viewport height");
    if (shift.shifted_rows != 0) {
        std::cerr
            << "graphic repaint viewport_rows=" << viewport_rows
            << " shift=" << shift.shifted_rows
            << " matched_prefix=" << shift.matched_prefix_rows
            << " unmatched_tail=" << shift.unmatched_tail_rows << '\n';
    }

    const auto frame_stream = [](const std::vector<QString>& rows) {
        QByteArray stream = QByteArrayLiteral("\x1b[?25l\x1b[H");
        for (int row = 0; row < 31; ++row) {
            stream += rows[static_cast<std::size_t>(row)].toUtf8().leftJustified(80, ' ');
            if (row < 30) {
                stream += QByteArrayLiteral("\r\n");
            }
        }
        return stream;
    };
    term::Terminal_screen_model_config config;
    config.grid_size                                = {viewport_rows, 144};
    config.scrollback_limit                         = 64;
    config.recover_scrollback_from_primary_repaints = true;
    config.backend_owns_screen_buffers              = true;
    term::Terminal_screen_model model(config);
    model.ingest(frame_stream(input.candidate_rows));
    model.ingest(frame_stream(input.current_rows));
    ok &= check(model.scrollback_size() == 0 &&
            model.cursor_position().row == 30 &&
            model.cursor_position().column == 80,
        "captured graphic repaint fits the grid without moving the cursor to its bottom");

    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[H"));
    ok &= check(model.scrollback_size() == 0 &&
            result.backing_deltas.empty() &&
            result.recovery_proposals.empty(),
        "HOME after a broad graphic repaint does not archive part of the animation as history");
    ok &= check(model.row_text(0) == input.current_rows[0] &&
            model.row_text(30) == input.current_rows[30] &&
            model.row_text(31).isEmpty(),
        "suppressed recovery preserves the repainted graphic and footer");
    return ok;
}

bool test_flat_ring_retained_record_producer_contract()
{
    bool ok = true;

    const QByteArray uri =
        QByteArrayLiteral("https://retained.varinomics.example/retained");
    const QByteArray styled_row =
        styled_hyperlink_row_bytes(QByteArrayLiteral("aa"), uri);

    term::Terminal_screen_model normal_model =
        make_recovery_disabled_primary_backing_model(4, 8, 8);
    normal_model.ingest(visible_row_write_stream({
        styled_row,
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    const term::Terminal_screen_model_result normal_result =
        normal_model.ingest(QByteArrayLiteral("\r\nee"));

    term::Terminal_screen_model recovered_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    recovered_model.ingest(visible_row_write_stream({
        styled_row,
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    const term::Terminal_screen_model_result recovered_result =
        recovered_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
        }, true));

    ok &= check(normal_model.scrollback_size() == 1 &&
            normal_result.recovery_proposals.empty(),
        "flat-ring normal scrollout seals one retained row without recovery");
    ok &= check(recovered_model.scrollback_size() == 1 &&
            recovered_result.recovery_proposals.size() == 1U,
        "flat-ring accepted recovery seals one retained row");

    const term::Terminal_render_snapshot normal_snapshot =
        normal_model.render_snapshot(request_for_model(normal_model, 90U, 1));
    const term::Terminal_render_snapshot recovered_snapshot =
        recovered_model.render_snapshot(request_for_model(recovered_model, 91U, 1));
    ok &= check(snapshot_row_text(normal_snapshot, 0) == QStringLiteral("aa") &&
            snapshot_row_text(recovered_snapshot, 0) == QStringLiteral("aa"),
        "flat-ring normal and recovered retained records carry canonical content");
    ok &= check(snapshot_has_hyperlink_uri(normal_snapshot, uri) &&
            snapshot_has_hyperlink_uri(recovered_snapshot, uri),
        "flat-ring normal and recovered retained records materialize row-local hyperlinks");
    ok &= check_cell_background_palette(
        normal_snapshot,
        0,
        0,
        3U,
        "flat-ring normal retained record keeps row-local style value");
    ok &= check_cell_background_palette(
        recovered_snapshot,
        0,
        0,
        3U,
        "flat-ring recovered retained record keeps row-local style value");

    const term::Terminal_retained_line_provenance normal_provenance =
        normal_model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const term::Terminal_retained_line_provenance recovered_provenance =
        recovered_model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(normal_provenance.retained_line_id != 0U &&
            normal_provenance.source ==
                term::Terminal_retained_line_provenance_source::TERMINAL_STORAGE,
        "flat-ring normal retained record keeps terminal-storage provenance");
    ok &= check(recovered_provenance.retained_line_id != 0U &&
            recovered_provenance.source ==
                term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT,
        "flat-ring recovered retained record keeps recovered provenance");

    const std::optional<term::terminal_retained_row_record_metadata_t> normal_metadata =
        normal_model.retained_row_record_metadata_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0);
    const std::optional<term::terminal_retained_row_record_metadata_t> recovered_metadata =
        recovered_model.retained_row_record_metadata_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0);
    ok &= check(normal_metadata.has_value() &&
            recovered_metadata.has_value() &&
            normal_metadata->source_width == 8 &&
            recovered_metadata->source_width == 8,
        "flat-ring producer records retained source width");
    ok &= check(normal_metadata.has_value() &&
            recovered_metadata.has_value() &&
            normal_metadata->style_reference ==
                term::Terminal_retained_row_style_reference::ROW_LOCAL_RESOLVED_STYLE &&
            recovered_metadata->style_reference ==
                term::Terminal_retained_row_style_reference::ROW_LOCAL_RESOLVED_STYLE,
        "flat-ring producer records row-local resolved style policy");
    ok &= check(normal_metadata.has_value() &&
            recovered_metadata.has_value() &&
            normal_metadata->wrap_state ==
                term::Terminal_retained_row_wrap_state::HARD_BOUNDARY &&
            recovered_metadata->wrap_state ==
                term::Terminal_retained_row_wrap_state::HARD_BOUNDARY,
        "flat-ring producer records current hard-boundary wrap metadata");

    return ok;
}

bool test_flat_ring_recovery_shared_producer_boundary()
{
    bool ok = true;

    const QByteArray uri =
        QByteArrayLiteral("https://recovery.varinomics.example/recovered-ring");
    const QByteArray styled_row =
        styled_hyperlink_row_bytes(QByteArrayLiteral("aa"), uri);

    term::Terminal_screen_model recovered_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    recovered_model.ingest(visible_row_write_stream({
        styled_row,
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    const term::Terminal_screen_model_result recovered_result =
        recovered_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
        }, true));

    ok &= check(recovered_model.scrollback_size() == 1 &&
            recovered_result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                recovered_result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                0,
                1,
                1,
                0) &&
            recovered_result.recovery_proposals.size() == 1U &&
            recovered_result.recovery_proposals[0].provenance_source ==
                term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT,
        "flat-ring recovery appends one retained row through the primary-history delta path");

    const std::optional<term::terminal_history_handle_t> recovered_handle =
        recovered_model.retained_history_handle_at_logical_row(
            term::Terminal_buffer_id::PRIMARY,
            0);
    const term::Terminal_retained_line_lookup_result recovered_lookup =
        recovered_handle.has_value()
            ? recovered_model.retained_line_lookup(
                  term::Terminal_buffer_id::PRIMARY,
                  *recovered_handle)
            : term::Terminal_retained_line_lookup_result{};
    ok &= check(recovered_handle.has_value() &&
            recovered_handle->record_bytes != 0U &&
            recovered_lookup.resolution_status ==
                term::Terminal_history_resolution_status::OK &&
            recovered_lookup.exact_match &&
            recovered_lookup.exact_logical_row == 0,
        "flat-ring recovered row resolves through an authoritative ring handle");

    const term::Terminal_retained_line_provenance recovered_provenance =
        primary_retained_line_provenance(recovered_model, 0);
    ok &= check(recovered_provenance.retained_line_id != 0U &&
            recovered_provenance.source ==
                term::Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT,
        "flat-ring recovered ring materialization carries recovered provenance");

    const std::optional<term::terminal_retained_row_record_metadata_t> recovered_metadata =
        recovered_model.retained_row_record_metadata_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0);
    ok &= check(recovered_metadata.has_value() &&
            recovered_metadata->source_width == 8 &&
            recovered_metadata->style_reference ==
                term::Terminal_retained_row_style_reference::ROW_LOCAL_RESOLVED_STYLE &&
            recovered_metadata->wrap_state ==
                term::Terminal_retained_row_wrap_state::HARD_BOUNDARY,
        "flat-ring recovered row carries shared-producer metadata in ring storage");

    const term::Terminal_render_snapshot recovered_snapshot =
        recovered_model.render_snapshot(request_for_model(recovered_model, 92U, 1));
    ok &= check(snapshot_row_text(recovered_snapshot, 0) == QStringLiteral("aa") &&
            snapshot_has_hyperlink_uri(recovered_snapshot, uri),
        "flat-ring recovered row materializes shared-producer content and hyperlinks");
    ok &= check_cell_background_palette(
        recovered_snapshot,
        0,
        0,
        3U,
        "flat-ring recovered row materializes shared-producer style ids");

    term::Terminal_screen_model disabled_model =
        make_recovery_disabled_primary_backing_model(4, 8, 8);
    disabled_model.ingest(visible_row_write_stream({
        styled_row,
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    const term::Terminal_screen_model_result disabled_result =
        disabled_model.ingest(QByteArrayLiteral("\r\nee"));

    ok &= check(disabled_model.scrollback_size() == 1 &&
            disabled_result.recovery_proposals.empty() &&
            disabled_result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                disabled_result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                0,
                1,
                1,
                0),
        "flat-ring recovery-disabled normal scrollout appends through normal history");

    const std::optional<term::terminal_history_handle_t> disabled_handle =
        disabled_model.retained_history_handle_at_logical_row(
            term::Terminal_buffer_id::PRIMARY,
            0);
    const term::Terminal_retained_line_lookup_result disabled_lookup =
        disabled_handle.has_value()
            ? disabled_model.retained_line_lookup(
                  term::Terminal_buffer_id::PRIMARY,
                  *disabled_handle)
            : term::Terminal_retained_line_lookup_result{};
    const term::Terminal_retained_line_provenance disabled_provenance =
        primary_retained_line_provenance(disabled_model, 0);
    const std::optional<term::terminal_retained_row_record_metadata_t> disabled_metadata =
        disabled_model.retained_row_record_metadata_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0);
    ok &= check(disabled_handle.has_value() &&
            disabled_handle->record_bytes != 0U &&
            disabled_lookup.resolution_status ==
                term::Terminal_history_resolution_status::OK &&
            disabled_lookup.exact_match &&
            disabled_lookup.exact_logical_row == 0 &&
            disabled_provenance.retained_line_id != 0U &&
            disabled_provenance.source ==
                term::Terminal_retained_line_provenance_source::TERMINAL_STORAGE &&
            disabled_metadata.has_value() &&
            disabled_metadata->source_width == 8,
        "flat-ring recovery-disabled normal scrollout remains terminal-storage ring history");

    return ok;
}

bool test_flat_ring_resize_projects_retained_history_without_mutation()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_disabled_primary_backing_model(2, 8, 8);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H123456") +
        bytes_from_hex("e7958c") +
        QByteArrayLiteral("\x1b[2;1Htail"));
    const term::Terminal_screen_model_result scroll_result =
        model.ingest(QByteArrayLiteral("\r\nnext"));
    ok &= check(model.scrollback_size() == 1 &&
            scroll_result.viewport_changed,
        "flat-ring fixture creates one retained row");

    const term::Terminal_retained_line_provenance before_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const std::optional<term::terminal_retained_row_record_metadata_t> before_metadata =
        model.retained_row_record_metadata_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const term::Terminal_selection_range prefix_range = {
        {0, 0},
        {0, 6},
        term::Terminal_selection_mode::NORMAL,
    };
    const std::vector<term::terminal_selection_line_lease_t> prefix_leases =
        model.selection_line_leases(term::Terminal_buffer_id::PRIMARY, prefix_range);
    ok &= check(before_provenance.retained_line_id != 0U &&
            before_metadata.has_value() &&
            before_metadata->source_width == 8 &&
            prefix_leases.size() == 1U,
        "flat-ring fixture captures source-width retained row and lease");
    if (!before_metadata.has_value()) {
        return ok;
    }

    const term::Terminal_screen_model_result narrow_resize = model.resize({3, 7});
    const term::Terminal_retained_line_provenance narrow_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const std::optional<term::terminal_retained_row_record_metadata_t> narrow_metadata =
        model.retained_row_record_metadata_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const term::Terminal_render_snapshot narrow_snapshot =
        model.render_snapshot(request_for_model(model, 92U, model.scrollback_size()));
    const term::Terminal_selection_result prefix_after_resize =
        model.selected_text(
            term::Terminal_buffer_id::PRIMARY,
            prefix_range,
            std::span<const term::terminal_selection_line_lease_t>(
                prefix_leases.data(),
                prefix_leases.size()));
    ok &= check(narrow_resize.grid_reflow_changed &&
            !narrow_resize.terminal_content_changed,
        "flat-ring resize advances geometry without reporting content mutation");
    ok &= check(narrow_metadata.has_value() &&
            narrow_provenance.content_generation ==
                before_provenance.content_generation &&
            narrow_metadata->source_width == before_metadata->source_width,
        "flat-ring narrow resize leaves retained record content immutable");
    ok &= check(term::validate_render_snapshot(narrow_snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            narrow_snapshot.grid_size.rows == 3 &&
            narrow_snapshot.grid_size.columns == 7 &&
            snapshot_row_text(narrow_snapshot, 0) == QStringLiteral("123456"),
        "flat-ring narrow projection repairs wide cell geometry at the edge");
    ok &= check(prefix_after_resize.code == term::Terminal_selection_result_code::OK &&
            prefix_after_resize.text == QStringLiteral("123456"),
        "flat-ring retained selection lease resolves after geometry-only resize");

    const term::Terminal_screen_model_result wide_resize = model.resize({2, 10});
    const term::Terminal_retained_line_provenance wide_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const std::optional<term::terminal_retained_row_record_metadata_t> wide_metadata =
        model.retained_row_record_metadata_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    const term::Terminal_render_snapshot wide_snapshot =
        model.render_snapshot(request_for_model(model, 93U, model.scrollback_size()));
    const term::Terminal_selection_range trailing_blank_range = {
        {0, 8},
        {0, 9},
        term::Terminal_selection_mode::NORMAL,
    };
    const std::vector<term::terminal_selection_line_lease_t> trailing_blank_leases =
        model.selection_line_leases(
            term::Terminal_buffer_id::PRIMARY,
            trailing_blank_range);
    const term::Terminal_selection_result trailing_blank =
        model.selected_text(
            term::Terminal_buffer_id::PRIMARY,
            trailing_blank_range,
            std::span<const term::terminal_selection_line_lease_t>(
                trailing_blank_leases.data(),
                trailing_blank_leases.size()));
    ok &= check(wide_resize.grid_reflow_changed &&
            !wide_resize.terminal_content_changed,
        "flat-ring width growth remains geometry-only");
    ok &= check(wide_metadata.has_value() &&
            wide_provenance.content_generation ==
                before_provenance.content_generation &&
            wide_metadata->source_width == before_metadata->source_width,
        "flat-ring width growth leaves retained record content immutable");
    ok &= check(term::validate_render_snapshot(wide_snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            wide_snapshot.grid_size.rows == 2 &&
            wide_snapshot.grid_size.columns == 10 &&
            snapshot_row_text(wide_snapshot, 0) == QStringLiteral("123456") +
                QString::fromUtf8(bytes_from_hex("e7958c")),
        "flat-ring width growth projects retained content into wider geometry");
    ok &= check(trailing_blank.code == term::Terminal_selection_result_code::OK &&
            trailing_blank.text == QStringLiteral(" "),
        "flat-ring selection projection exposes widened trailing blanks");

    return ok;
}

bool test_flat_ring_retained_hyperlink_metadata_authority()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_disabled_primary_backing_model(3, 16, 8);
    std::vector<QByteArray> retained_uris;
    for (int index = 0; index < 7; ++index) {
        const QByteArray uri =
            QByteArrayLiteral("https://retained-hyperlink.varinomics.example/retained/") +
            QByteArray::number(index);
        const QByteArray label = QByteArrayLiteral("L") + QByteArray::number(index);
        retained_uris.push_back(uri);
        model.ingest(styled_hyperlink_row_bytes(label, uri) + QByteArrayLiteral("\r\n"));
    }

    const int scrollback_before_active_clear = model.scrollback_size();
    ok &= check(scrollback_before_active_clear >= 4,
        "flat-ring fixture creates hyperlink-heavy retained history");

    const term::Terminal_render_snapshot retained_snapshot =
        model.render_snapshot(
            request_for_model(model, 94U, scrollback_before_active_clear));
    const int visible_retained_rows =
        std::min(scrollback_before_active_clear, model.grid_size().rows);
    ok &= check(term::validate_render_snapshot(retained_snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            snapshot_hyperlink_uri_count(
                retained_snapshot,
                std::span<const QByteArray>(
                    retained_uris.data(),
                    static_cast<std::size_t>(visible_retained_rows))) ==
                static_cast<std::size_t>(visible_retained_rows),
        "flat-ring hyperlink-heavy retained snapshot materializes row-local metadata");

    model.ingest(QByteArrayLiteral("\x1b]8;;\x1b\\\x1b[2Jplain"));
    const term::Terminal_render_snapshot after_active_clear_snapshot =
        model.render_snapshot(
            request_for_model(model, 95U, model.scrollback_size()));
    ok &= check(term::validate_render_snapshot(after_active_clear_snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            snapshot_has_hyperlink_uri(after_active_clear_snapshot, retained_uris.front()),
        "flat-ring retained hyperlinks survive after active hyperlinks are gone");

    model.set_scrollback_limit(2);
    const int first_surviving_uri =
        scrollback_before_active_clear - model.scrollback_size();
    const term::Terminal_render_snapshot after_eviction_snapshot =
        model.render_snapshot(request_for_model(model, 96U, model.scrollback_size()));
    ok &= check(model.scrollback_size() == 2 &&
            term::validate_render_snapshot(after_eviction_snapshot).status ==
                term::Terminal_render_snapshot_status::OK &&
            snapshot_hyperlink_uri_count(
                after_eviction_snapshot,
                std::span<const QByteArray>(
                    retained_uris.data() + first_surviving_uri,
                    static_cast<std::size_t>(model.scrollback_size()))) ==
                static_cast<std::size_t>(model.scrollback_size()),
        "flat-ring eviction leaves surviving retained hyperlinks self-contained");

    model.ingest(QByteArrayLiteral("\x1b[3J"));
    const term::Terminal_render_snapshot after_clear_snapshot =
        model.render_snapshot(request_for_model(model, 97U));
    ok &= check(model.scrollback_size() == 0 &&
            term::validate_render_snapshot(after_clear_snapshot).status ==
                term::Terminal_render_snapshot_status::OK &&
            snapshot_has_hyperlink_uri(
                after_eviction_snapshot,
                retained_uris[static_cast<std::size_t>(first_surviving_uri)]),
        "flat-ring clear needs no retained hyperlink pre-reclaim cleanup for correctness");

    return ok;
}

bool test_repaint_recovery_shift_helper_ignores_only_unchanged_blank_tail()
{
    bool ok = true;

    for (const int rows : {7, 52}) {
        term::terminal_repaint_recovery_shift_input_t input;
        input.candidate_active          = true;
        input.primary_buffer_active     = true;
        input.scrollback_rows_unchanged = true;
        input.candidate_rows = {
            QStringLiteral("aa"),
            QStringLiteral("bb"),
            QStringLiteral("cc"),
            QStringLiteral("dd"),
        };
        input.current_rows = {
            QStringLiteral("bb"),
            QStringLiteral("cc"),
            QStringLiteral("dd"),
            QStringLiteral("ee"),
        };
        input.candidate_rows.resize(static_cast<std::size_t>(rows));
        input.current_rows.resize(static_cast<std::size_t>(rows));
        const term::terminal_repaint_recovery_shift_result_t shift =
            term::primary_repaint_recovery_shift_result(input);
        ok &= check(shift.shifted_rows == 1 &&
                shift.matched_prefix_rows == 3 &&
                shift.unmatched_tail_rows == rows - 4 &&
                shift.match_kind == term::Terminal_repaint_recovery_match_kind::PARTIAL,
            "recovery helper accepts a short rewrite above unchanged blank rows with raw match counts");

        input.candidate_rows.back() = QStringLiteral("footer");
        ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
            "recovery helper counts a cleared nonblank tail toward the rewrite bound");
        input.current_rows.back() = QStringLiteral("footer");
        ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
            "recovery helper counts an unchanged nonblank footer toward the rewrite bound");
        input.candidate_rows.back().clear();
        ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
            "recovery helper counts a newly written nonblank tail toward the rewrite bound");
    }

    return ok;
}

bool test_repaint_recovery_shift_helper_matches_policy()
{
    bool ok = true;

    term::terminal_repaint_recovery_shift_input_t input;
    input.candidate_active          = true;
    input.primary_buffer_active     = true;
    input.scrollback_rows_unchanged = true;
    input.candidate_rows = {
        QStringLiteral("aa"),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
        QStringLiteral("ee"),
    };
    const term::terminal_repaint_recovery_shift_result_t full_shift =
        term::primary_repaint_recovery_shift_result(input);
    ok &= check(full_shift.shifted_rows == 1 &&
            full_shift.matched_prefix_rows == 3 &&
            full_shift.unmatched_tail_rows == 0,
        "recovery helper accepts distinct shifted repaint");

    input.candidate_rows = {
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
    };
    input.current_rows = {
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("zz"),
    };
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
        "recovery helper suppresses repeated-row ambiguous repaint");

    input.candidate_rows = {
        QString(),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
        QStringLiteral("ee"),
    };
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 1,
        "recovery helper recovers a strongly-proven blank displaced row");

    input.candidate_rows = {
        QString(),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
    };
    input.current_rows = {
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("aa"),
        QStringLiteral("zz"),
    };
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
        "recovery helper rejects a blank displaced row above ambiguous survivors");

    input.candidate_rows = {
        QString(),
        QString(),
        QString(),
        QString(),
    };
    input.current_rows = {
        QString(),
        QString(),
        QString(),
        QStringLiteral("x"),
    };
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
        "recovery helper rejects an all-blank displaced repaint");

    input.candidate_rows = {
        QString(),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QString(),
        QString(),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QString(),
        QStringLiteral("xx"),
        QStringLiteral("yy"),
    };
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
        "recovery helper rejects a blank displaced row on a weak partial-suffix match");

    input.candidate_rows = {
        QString(),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
        QStringLiteral("old"),
        QStringLiteral("tail"),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
        QStringLiteral("new"),
        QStringLiteral("tail2"),
        QStringLiteral("tail3"),
    };
    const term::terminal_repaint_recovery_shift_result_t partial_shift =
        term::primary_repaint_recovery_shift_result(input);
    ok &= check(partial_shift.shifted_rows == 1 &&
            partial_shift.matched_prefix_rows == 3 &&
            partial_shift.unmatched_tail_rows == 2,
        "recovery helper accepts a blank displaced row on a strong partial-suffix match");

    input.candidate_rows = {
        QStringLiteral("header"),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("bb"),
        QStringLiteral("old"),
        QStringLiteral("tail"),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("bb"),
        QStringLiteral("new"),
        QStringLiteral("tail2"),
        QStringLiteral("tail3"),
    };
    const term::terminal_repaint_recovery_shift_result_t text_partial_shift =
        term::primary_repaint_recovery_shift_result(input);
    ok &= check(text_partial_shift.shifted_rows == 1 &&
            text_partial_shift.matched_prefix_rows == 3 &&
            text_partial_shift.unmatched_tail_rows == 2,
        "recovery helper preserves bounded text partials with two distinct surviving rows");

    input.candidate_rows = {
        QString(),
        QStringLiteral("frame-top"),
        QStringLiteral("title"),
        QStringLiteral("gap"),
        QStringLiteral("model"),
        QStringLiteral("dir"),
        QStringLiteral("perms"),
        QStringLiteral("frame-bottom"),
        QString(),
        QString(),
        QString(),
        QString(),
        QString(),
        QString(),
        QString(),
        QString(),
    };
    input.current_rows = {
        QStringLiteral("frame-top"),
        QStringLiteral("title"),
        QStringLiteral("gap"),
        QStringLiteral("model"),
        QStringLiteral("dir"),
        QStringLiteral("perms"),
        QStringLiteral("frame-bottom"),
        QString(),
        QStringLiteral("tip"),
        QString(),
        QStringLiteral("boot"),
        QString(),
        QString(),
        QStringLiteral("prompt"),
        QString(),
        QStringLiteral("footer"),
    };
    for (const int viewport_rows : {16, 32}) {
        input.candidate_rows.resize(static_cast<std::size_t>(viewport_rows));
        input.current_rows.resize(static_cast<std::size_t>(viewport_rows));
        ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
            "recovery helper suppresses the same banner at each blank-padded viewport height");
    }

    const auto anchored_footer_input = []() {
        term::terminal_repaint_recovery_shift_input_t anchored_input;
        anchored_input.candidate_active = true;
        anchored_input.primary_buffer_active = true;
        anchored_input.scrollback_rows_unchanged = true;
        anchored_input.candidate_rows.resize(28);
        anchored_input.current_rows.resize(28);
        for (int row = 1; row <= 18; ++row) {
            anchored_input.candidate_rows[static_cast<std::size_t>(row)] =
                QStringLiteral("body-%1").arg(row);
        }
        for (int row = 19; row < 28; ++row) {
            anchored_input.candidate_rows[static_cast<std::size_t>(row)] =
                QStringLiteral("footer-%1").arg(row);
        }
        for (int row = 0; row < 18; ++row) {
            anchored_input.current_rows[static_cast<std::size_t>(row)] =
                anchored_input.candidate_rows[static_cast<std::size_t>(row + 1)];
        }
        anchored_input.current_rows[18] = QStringLiteral("rewritten-seam");
        std::copy(
            anchored_input.candidate_rows.begin() + 19,
            anchored_input.candidate_rows.end(),
            anchored_input.current_rows.begin() + 19);
        return anchored_input;
    };

    term::terminal_repaint_recovery_shift_input_t anchored_input =
        anchored_footer_input();
    ok &= check(term::primary_repaint_recovery_shift_rows(anchored_input) == 0,
        "recovery helper requires an accepted repaint episode for anchored footer recovery");

    anchored_input.continuing_repaint_episode = true;
    const term::terminal_repaint_recovery_shift_result_t anchored_shift =
        term::primary_repaint_recovery_shift_result(anchored_input);
    ok &= check(anchored_shift.shifted_rows == 1 &&
            anchored_shift.matched_prefix_rows == 18 &&
            anchored_shift.unmatched_tail_rows == 9 &&
            anchored_shift.anchored_suffix_rows == 9 &&
            anchored_shift.match_kind ==
                term::Terminal_repaint_recovery_match_kind::PARTIAL_ANCHORED,
        "recovery helper accepts one dense shifted body, seam, and anchored footer");

    term::terminal_repaint_recovery_shift_input_t two_seams =
        anchored_footer_input();
    two_seams.continuing_repaint_episode = true;
    two_seams.current_rows[19] = QStringLiteral("second-rewritten-seam");
    ok &= check(term::primary_repaint_recovery_shift_rows(two_seams) == 0,
        "recovery helper rejects anchored footer recovery with two seams");

    term::terminal_repaint_recovery_shift_input_t sparse_body =
        anchored_footer_input();
    sparse_body.continuing_repaint_episode = true;
    sparse_body.current_rows[17] = QStringLiteral("early-rewritten-seam");
    sparse_body.current_rows[18] = sparse_body.candidate_rows[18];
    ok &= check(term::primary_repaint_recovery_shift_rows(sparse_body) == 0,
        "recovery helper rejects an anchored footer below two-thirds body coverage");

    term::terminal_repaint_recovery_shift_input_t ambiguous_body =
        anchored_footer_input();
    ambiguous_body.continuing_repaint_episode = true;
    for (int row = 1; row <= 18; ++row) {
        ambiguous_body.candidate_rows[static_cast<std::size_t>(row)] =
            row <= 2 || row % 2 == 0
                ? QStringLiteral("body-one")
                : QStringLiteral("body-two");
        ambiguous_body.current_rows[static_cast<std::size_t>(row - 1)] =
            ambiguous_body.candidate_rows[static_cast<std::size_t>(row)];
    }
    ok &= check(term::primary_repaint_recovery_shift_rows(ambiguous_body) == 0,
        "recovery helper rejects an anchored footer below three distinct body anchors");

    term::terminal_repaint_recovery_shift_input_t weak_footer =
        anchored_footer_input();
    weak_footer.continuing_repaint_episode = true;
    for (int row = 19; row < 28; ++row) {
        weak_footer.candidate_rows[static_cast<std::size_t>(row)].clear();
        weak_footer.current_rows[static_cast<std::size_t>(row)].clear();
    }
    weak_footer.candidate_rows[25] = weak_footer.current_rows[25] =
        QStringLiteral("footer-one");
    weak_footer.candidate_rows[26] = weak_footer.current_rows[26] =
        QStringLiteral("footer-two");
    ok &= check(term::primary_repaint_recovery_shift_rows(weak_footer) == 0,
        "recovery helper rejects an anchored footer without three distinct anchors");

    term::terminal_repaint_recovery_shift_input_t two_row_shift =
        anchored_footer_input();
    two_row_shift.continuing_repaint_episode = true;
    two_row_shift.candidate_rows[1].clear();
    for (int row = 2; row <= 19; ++row) {
        two_row_shift.candidate_rows[static_cast<std::size_t>(row)] =
            QStringLiteral("two-row-body-%1").arg(row);
    }
    for (int row = 0; row < 18; ++row) {
        two_row_shift.current_rows[static_cast<std::size_t>(row)] =
            two_row_shift.candidate_rows[static_cast<std::size_t>(row + 2)];
    }
    two_row_shift.current_rows[18] = QStringLiteral("rewritten-seam");
    std::copy(
        two_row_shift.candidate_rows.begin() + 19,
        two_row_shift.candidate_rows.end(),
        two_row_shift.current_rows.begin() + 19);
    ok &= check(term::primary_repaint_recovery_shift_rows(two_row_shift) == 0,
        "recovery helper does not extend anchored footer recovery beyond one-row shifts");

    input.candidate_rows = {
        QStringLiteral("aa"),
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
    };
    input.current_rows = {
        QStringLiteral("bb"),
        QStringLiteral("cc"),
        QStringLiteral("dd"),
        QStringLiteral("ee"),
    };
    input.line_start_clear_before_text      = true;
    input.explicit_non_home_repaint_address = true;
    ok &= check(term::primary_repaint_recovery_shift_rows(input) == 0,
        "recovery helper suppresses explicit non-home repaint");

    return ok;
}

bool test_primary_repaint_recovery_suppresses_false_positives()
{
    bool ok = true;

    term::Terminal_screen_model repeated_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    repeated_model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("aa"),
    }, false));
    const term::Terminal_screen_model_result repeated_result =
        repeated_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("zz"),
        }, true));
    ok &= check(repeated_model.scrollback_size() == 0 &&
            repeated_result.backing_deltas.empty() &&
            repeated_result.recovery_proposals.empty() &&
            repeated_result.selection_continuity.has_value() &&
            continuity_successors(repeated_result).empty() &&
            !repeated_result.selection_continuity->survivor_proofs.empty() &&
            std::all_of(
                repeated_result.selection_continuity->survivor_proofs.begin(),
                repeated_result.selection_continuity->survivor_proofs.end(),
                [](const term::terminal_selection_survivor_proof_t& proof) {
                    return proof.result ==
                        term::Terminal_selection_survivor_proof_result::PROOF_UNAVAILABLE;
                }),
        "recovery suppresses repeated-row ambiguous repaint shifts");

    term::Terminal_screen_model blank_ambiguous_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    blank_ambiguous_model.ingest(visible_row_write_stream({
        QByteArray(),
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("aa"),
    }, false));
    const term::Terminal_screen_model_result blank_ambiguous_result =
        blank_ambiguous_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("aa"),
            QByteArrayLiteral("zz"),
        }, true));
    ok &= check(blank_ambiguous_model.scrollback_size() == 0 &&
            blank_ambiguous_result.backing_deltas.empty() &&
            blank_ambiguous_result.recovery_proposals.empty(),
        "recovery suppresses a blank displaced row above ambiguous survivors");

    term::Terminal_screen_model nonmatching_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    nonmatching_model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    const term::terminal_selection_source_identity_t nonmatching_source =
        selection_source_for_model(nonmatching_model);
    const term::Terminal_selection_range nonmatching_range{{0, 0}, {0, 2},
        term::Terminal_selection_mode::NORMAL};
    const term::terminal_selection_visual_lease_t nonmatching_lease =
        selection_lease_for_range(
            nonmatching_model,
            nonmatching_range,
            nonmatching_source);
    const term::Terminal_screen_model_result nonmatching_result =
        nonmatching_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("ww"),
            QByteArrayLiteral("xx"),
            QByteArrayLiteral("yy"),
            QByteArrayLiteral("zz"),
        }, true));
    const term::Terminal_selection_attachment_resolution nonmatching_resolution =
        nonmatching_model.resolve_selection_attachment(
            nonmatching_lease,
            nonmatching_source,
            nonmatching_result);
    ok &= check(nonmatching_result.selection_continuity.has_value() &&
            continuity_successors(nonmatching_result).empty() &&
            !nonmatching_result.selection_continuity->survivor_proofs.empty() &&
            std::all_of(
                nonmatching_result.selection_continuity->survivor_proofs.begin(),
                nonmatching_result.selection_continuity->survivor_proofs.end(),
                [](const term::terminal_selection_survivor_proof_t& proof) {
                    return proof.result ==
                        term::Terminal_selection_survivor_proof_result::PROOF_UNAVAILABLE;
                }) &&
            nonmatching_resolution.status ==
                term::Terminal_selection_attachment_resolution_status::MISSING_LINE,
        "rejected nonmatching recovery publishes no successor and resolves missing-line");

    term::Terminal_screen_model resize_model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    resize_model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    resize_model.resize(term::terminal_grid_size_t{5, 8});
    const term::Terminal_screen_model_result resize_result =
        resize_model.ingest(visible_row_write_stream({
            QByteArrayLiteral("bb"),
            QByteArrayLiteral("cc"),
            QByteArrayLiteral("dd"),
            QByteArrayLiteral("ee"),
            QByteArrayLiteral("ff"),
        }, true));
    ok &= check(resize_model.scrollback_size() == 0 &&
            resize_result.backing_deltas.empty() &&
            resize_result.recovery_proposals.empty(),
        "recovery suppresses resize-adjacent repaint shifts");

    return ok;
}

bool test_primary_repaint_recovery_toggle_cancels_candidate()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));

    model.ingest(QByteArrayLiteral("\x1b[?25l\x1b[1;1H\x1b[Kbb"));
    model.set_primary_repaint_recovery_enabled(false);

    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral(
            "\x1b[2;1H\x1b[K" "cc"
            "\x1b[3;1H\x1b[K" "dd"
            "\x1b[4;1H\x1b[K" "ee"
            "\x1b[?25h"));

    ok &= check(model.scrollback_size() == 0,
        "recovery toggle off cancels in-flight candidate");
    ok &= check(result.recovery_proposals.empty(),
        "recovery toggle off leaves no accepted proposal");
    ok &= check(result.backing_deltas.empty(),
        "recovery toggle off emits no recovered history delta");
    ok &= check(result.selection_continuity.has_value() &&
            continuity_successors(result).empty() &&
            !result.selection_continuity->survivor_proofs.empty() &&
            std::all_of(
                result.selection_continuity->survivor_proofs.begin(),
                result.selection_continuity->survivor_proofs.end(),
                [](const term::terminal_selection_survivor_proof_t& proof) {
                    return proof.result ==
                        term::Terminal_selection_survivor_proof_result::PROOF_UNAVAILABLE;
                }),
        "cancelled ambiguous recovery publishes no successors");
    ok &= check(model.row_text(0) == QStringLiteral("bb") &&
            model.row_text(1) == QStringLiteral("cc") &&
            model.row_text(2) == QStringLiteral("dd") &&
            model.row_text(3) == QStringLiteral("ee"),
        "recovery toggle off keeps the repainted active grid");

    model.set_primary_repaint_recovery_enabled(true);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
        QByteArrayLiteral("ee"),
        QByteArrayLiteral("ff"),
    }, true));
    ok &= check(model.scrollback_size() == 1,
        "recovery toggle on re-enables later recovery");

    return ok;
}

bool test_ed3_cancels_active_primary_repaint_recovery_candidate()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(4, 8, 8);
    model.ingest(visible_row_write_stream({
        QByteArrayLiteral("aa"),
        QByteArrayLiteral("bb"),
        QByteArrayLiteral("cc"),
        QByteArrayLiteral("dd"),
    }, false));
    ok &= check(model.scrollback_size() == 0,
        "ED3 active-candidate fixture starts without retained scrollback");

    const term::Terminal_screen_model_result ed3_result =
        model.ingest(QByteArrayLiteral(
            "\x1b[?25l"
            "\x1b[1;1H" "bb" "\x1b[K"
            "\x1b[2;1H" "cc" "\x1b[K"
            "\x1b[3;1H" "dd" "\x1b[K"
            "\x1b[4;1H" "ee" "\x1b[K"
            "\x1b[3J"));

    ok &= check(model.scrollback_size() == 0,
        "ED3 active-candidate clear leaves retained scrollback empty");
    ok &= check(ed3_result.recovery_proposals.empty(),
        "ED3 active-candidate clear accepts no recovery proposal");
    ok &= check(ed3_result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                ed3_result.backing_deltas[0],
                term::Terminal_backing_delta_kind::BACKING_UNCHANGED,
                0,
                0,
                0,
                0),
        "ED3 active-candidate clear emits an empty-history no-op delta");

    const term::Terminal_screen_model_result finish_result =
        model.ingest(QByteArrayLiteral("\x1b[?25h"));
    ok &= check(model.scrollback_size() == 0,
        "ED3 active-candidate finish trigger does not resurrect scrollback");
    ok &= check(finish_result.recovery_proposals.empty(),
        "ED3 active-candidate finish trigger accepts no recovery proposal");
    ok &= check(finish_result.backing_deltas.empty(),
        "ED3 active-candidate finish trigger emits no recovered history delta");

    return ok;
}

bool test_ed3_clears_scrollback_after_resize_repaint_visible_clear()
{
    bool ok = true;

    term::Terminal_screen_model model =
        make_recovery_enabled_primary_repaint_model(2, 8, 8);
    model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc"));
    ok &= check(model.scrollback_size() > 0,
        "ED3 resize fixture creates retained scrollback");

    const term::Terminal_screen_model_result resize_result =
        model.resize(term::terminal_grid_size_t{3, 8});
    ok &= check(resize_result.grid_reflow_changed,
        "ED3 resize fixture applies a public row-count resize");

    // This preserves the former resize-repaint clear-guard precondition:
    // resize, home-visible ED2, then explicit ED3.
    model.ingest(QByteArrayLiteral("\x1b[H\x1b[2J"));
    const int scrollback_rows_before_ed3 = model.scrollback_size();
    ok &= check(scrollback_rows_before_ed3 > 0,
        "ED3 visible clear precondition leaves retained scrollback");

    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[3J"));

    ok &= check(model.scrollback_size() == 0,
        "ED3 clears retained scrollback after resize repaint visible clear");
    ok &= check(result.scrollback_rows == 0,
        "ED3 result reports cleared retained scrollback");
    ok &= check(result.evicted_scrollback_rows == scrollback_rows_before_ed3,
        "ED3 result reports evicted retained rows");
    ok &= check(result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_CLEARED,
                scrollback_rows_before_ed3,
                0,
                0,
                scrollback_rows_before_ed3),
        "ED3 emits a retained-history clear delta");

    return ok;
}

bool test_erase_operations_and_wide_damage()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(2, 6);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("abcdef\x1b[2;1Hghijkl\x1b[1;4H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[J"));
    ok     &= check(diagnostic_count(result) == 0, "ED has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("abc"), "ED clears after cursor row");
    ok     &= check(model.row_text(1).isEmpty(), "ED clears following rows");
    ok     &= dirty_rows_equal(result, {0, 1}, "ED suffix dirty rows");
    ok     &= check(snapshot_valid(model, 12U), "ED suffix snapshot validates");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[1;3H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[K"));
    ok     &= check(diagnostic_count(result) == 0, "EL has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("ab"), "EL clears row suffix");
    ok     &= dirty_rows_equal(result, {0}, "EL suffix dirty rows");
    ok     &= check(!result.viewport_changed, "EL suffix does not change viewport");
    ok     &= check(snapshot_valid(model, 14U), "EL suffix snapshot validates");

    model = make_model(2, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[2;1Hghijkl\x1b[2;3H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[1J"));
    ok     &= check(diagnostic_count(result) == 0, "ED prefix has no diagnostics");
    ok     &= check(model.row_text(0).isEmpty(), "ED prefix clears earlier rows");
    ok     &= check(model.row_text(1) == QStringLiteral("   jkl"), "ED prefix clears through cursor");
    ok     &= dirty_rows_equal(result, {0, 1}, "ED prefix dirty rows");
    ok     &= check(!result.viewport_changed, "ED prefix does not change viewport");
    ok     &= check(snapshot_valid(model, 15U), "ED prefix snapshot validates");

    model = make_model(2, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[2;1Hghijkl\x1b[1;4H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[2J"));
    ok     &= check(diagnostic_count(result) == 0, "ED full has no diagnostics");
    ok     &= check(model.row_text(0).isEmpty() && model.row_text(1).isEmpty(),
        "ED full clears visible screen");
    ok     &= dirty_rows_equal(result, {0, 1}, "ED full dirty rows");
    ok     &= check(!result.viewport_changed, "ED full does not change viewport");
    ok     &= check(snapshot_valid(model, 16U), "ED full snapshot validates");

    model = make_model(2, 4);
    model.ingest(QByteArrayLiteral("1\r\n2\r\n3"));
    ok     &= check(model.scrollback_size() > 0, "ED3 setup has scrollback");
    result  = model.ingest(QByteArrayLiteral("\x1b[3J"));
    ok     &= check(diagnostic_count(result) == 0, "ED3 has no diagnostics");
    ok     &= check(model.scrollback_size() == 0, "ED3 clears scrollback");
    ok     &= check(result.dirty_rows.empty(), "ED3 does not dirty visible rows");
    ok     &= check(result.viewport_changed, "ED3 reports viewport change");
    ok     &= check(snapshot_valid(model, 17U), "ED3 snapshot validates");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[1;4H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[1K"));
    ok     &= check(diagnostic_count(result) == 0, "EL prefix has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("    ef"), "EL prefix clears through cursor");
    ok     &= dirty_rows_equal(result, {0}, "EL prefix dirty rows");
    ok     &= check(snapshot_valid(model, 18U), "EL prefix snapshot validates");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[1;4H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[2K"));
    ok     &= check(diagnostic_count(result) == 0, "EL full has no diagnostics");
    ok     &= check(model.row_text(0).isEmpty(), "EL full clears row");
    ok     &= dirty_rows_equal(result, {0}, "EL full dirty rows");
    ok     &= check(snapshot_valid(model, 19U), "EL full snapshot validates");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("abcdef\x1b[1;3H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[2X"));
    ok     &= check(diagnostic_count(result) == 0, "ECH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("ab  ef"),
        "ECH clears characters without shifting");
    ok     &= check(model.cursor_position().row == 0 && model.cursor_position().column == 2,
        "ECH does not move the cursor");
    ok     &= dirty_rows_equal(result, {0}, "ECH dirty rows");
    ok     &= check(snapshot_valid(model, 24U), "ECH snapshot validates");

    model   = make_model(1, 5);
    result  = model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB"));
    ok     &= check(diagnostic_count(result) == 0, "wide setup has no diagnostics");
    result  = model.ingest(QByteArrayLiteral("\x1b[1;2H\x1b[K"));
    ok     &= check(diagnostic_count(result) == 0, "wide EL has no diagnostics");
    ok     &= check(model.row_text(0).isEmpty(), "EL touching continuation clears wide cell");
    ok     &= check(snapshot_valid(model, 13U), "wide erase snapshot validates");

    model = make_model(1, 5);
    model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[X"));
    ok     &= check(diagnostic_count(result) == 0, "wide ECH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("  AB"),
        "ECH touching continuation clears the full wide cell");
    ok     &= check(snapshot_valid(model, 25U), "wide ECH snapshot validates");

    return ok;
}

bool test_scroll_region_and_origin_mode()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 4);
    term::Terminal_screen_model_result result = model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"));
    ok &= check(diagnostic_count(result) == 0, "scroll setup has no diagnostics");

    model.ingest(QByteArrayLiteral("\x1b[2;3r\x1b[3;1H"));
    result  = model.ingest(QByteArrayLiteral("\n"));
    ok     &= check(diagnostic_count(result) == 0, "DECSTBM region scroll has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("111"), "region scroll preserves row above");
    ok     &= check(model.row_text(1) == QStringLiteral("333"), "region scroll moves region up");
    ok     &= check(model.row_text(2).isEmpty(), "region scroll clears bottom row");
    ok     &= check(model.row_text(3) == QStringLiteral("444"), "region scroll preserves row below");
    ok     &= check(model.scrollback_size() == 0, "partial region scroll does not append scrollback");
    ok     &= dirty_rows_equal(result, {1, 2}, "region scroll dirty rows");
    ok     &= check(snapshot_valid(model, 20U), "region scroll snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[?6h\x1b[1;1HX"));
    ok     &= check(diagnostic_count(result) == 0, "DECOM enable has no diagnostics");
    ok     &= check(model.row_text(1) == QStringLiteral("X33"), "origin mode addresses inside region");
    ok     &= check(snapshot_valid(model, 21U), "origin mode snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[?6;9999h\x1b[1;2HY"));
    ok     &= check(diagnostic_count(result) == 1, "mixed DECSET diagnoses unsupported mode");
    ok     &= check(model.row_text(1) == QStringLiteral("XY3"),
        "mixed DECSET still applies supported origin mode");
    ok     &= check(snapshot_valid(model, 23U), "mixed DECSET snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[?6l\x1b[H Y"));
    ok     &= check(diagnostic_count(result) == 0, "DECOM reset has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral(" Y1"),
        "origin reset addresses absolute home");
    ok     &= check(snapshot_valid(model, 22U), "origin reset snapshot validates");

    return ok;
}

bool test_retained_history_storage_is_lazy()
{
    bool ok = true;

    term::Terminal_screen_model idle_model = make_model(2, 4, 8);
    ok &= check(!idle_model.retained_history_storage_allocated_for_testing(),
        "idle model does not allocate retained-history storage");
    ok &= check(idle_model.retained_history_diagnostics().byte_budget > 0U,
        "idle model diagnostics report the retained-history byte budget");

    term::Terminal_screen_model zero_limit_model = make_model(2, 4, 0);
    zero_limit_model.ingest(QByteArrayLiteral("1\r\n2\r\n3\r\n4"));
    ok &= check(
        zero_limit_model.scrollback_size() == 0 &&
            !zero_limit_model.retained_history_storage_allocated_for_testing(),
        "zero-limit model stays unallocated after scrolling output");

    term::Terminal_screen_model retained_model = make_model(2, 4, 8);
    retained_model.ingest(QByteArrayLiteral("1\r\n2\r\n3\r\n4"));
    ok &= check(
        retained_model.scrollback_size() > 0 &&
            retained_model.retained_history_storage_allocated_for_testing(),
        "first retained append allocates retained-history storage");
    retained_model.ingest(QByteArrayLiteral("\x1b[3J"));
    ok &= check(
        retained_model.scrollback_size() == 0 &&
            retained_model.retained_history_storage_allocated_for_testing(),
        "retained-history clear reuses allocated storage");

    return ok;
}

bool test_retained_history_minimum_byte_capacity_exact_evictions()
{
    constexpr std::size_t k_byte_budget = 1U * 1024U * 1024U;
    constexpr int k_rows                = 24;
    constexpr int k_columns             = 80;
    constexpr int k_row_limit           = 100000;
    constexpr int k_payload_columns     = 8;
    constexpr int k_record_bytes        = 148;
    constexpr int k_full_retained_rows  = 7084;
    constexpr int k_grid_fill_lines     = k_rows - 1;
    constexpr int k_pre_full_line_count = k_grid_fill_lines + k_full_retained_rows - 1;
    constexpr int k_full_line_count     = k_grid_fill_lines + k_full_retained_rows;
    const QByteArray row = QByteArrayLiteral("CAPACITY\r\n");

    const auto make_capacity_model = []() {
        term::Terminal_screen_model_config config;
        config.grid_size                       = {k_rows, k_columns};
        config.scrollback_limit                = k_row_limit;
        config.tab_width                       = 4;
        config.retained_history_capacity_bytes = k_byte_budget;
        return term::Terminal_screen_model(config);
    };
    const auto diagnostics_match = [](const term::Terminal_screen_model& model,
                                      std::uint64_t expected_rows) {
        const term::terminal_retained_history_diagnostics_t diagnostics =
            model.retained_history_diagnostics();
        return diagnostics.byte_budget == k_byte_budget &&
            diagnostics.retained_rows == expected_rows &&
            diagnostics.retained_record_bytes ==
                expected_rows * static_cast<std::uint64_t>(k_record_bytes) &&
            diagnostics.payload_kind_prefix_plain_ascii_rows == expected_rows &&
            diagnostics.payload_kind_generic_compact_rows == 0U;
    };

    bool ok = true;
    ok &= check(row.size() == k_payload_columns + 2,
        "minimum byte-cap fixture pins its ASCII payload and CRLF encoding");
    ok &= check(k_full_retained_rows >= 4096 &&
            k_full_retained_rows < k_row_limit &&
            k_row_limit - k_full_retained_rows == 92916,
        "minimum byte-cap fixture has at least 4096 rows and a non-binding row limit");
    ok &= check(k_full_retained_rows * k_record_bytes <=
            static_cast<int>(k_byte_budget) &&
            (k_full_retained_rows + 1) * k_record_bytes >
                static_cast<int>(k_byte_budget),
        "minimum byte-cap fixture constants prove the exact 148-byte capacity boundary");

    term::Terminal_screen_model zero_eviction_model = make_capacity_model();
    const term::Terminal_screen_model_result pre_full = zero_eviction_model.ingest(
        row.repeated(k_pre_full_line_count));
    ok &= check(pre_full.evicted_scrollback_rows == 0 &&
            diagnostics_match(zero_eviction_model, k_full_retained_rows - 1U),
        "minimum byte-cap zero-eviction precondition pins retained rows and bytes");
    const term::Terminal_screen_model_result zero_evictions =
        zero_eviction_model.ingest(row);
    ok &= check(zero_evictions.evicted_scrollback_rows == 0 &&
            diagnostics_match(zero_eviction_model, k_full_retained_rows),
        "minimum byte-cap trigger consumes remaining bytes without eviction");

    term::Terminal_screen_model one_eviction_model = make_capacity_model();
    const term::Terminal_screen_model_result one_full = one_eviction_model.ingest(
        row.repeated(k_full_line_count));
    const std::optional<term::terminal_history_handle_t> selected_endpoint =
        one_eviction_model.retained_history_handle_at_logical_row(
            term::Terminal_buffer_id::PRIMARY,
            0);
    const term::Terminal_selection_range endpoint_range{
        {0, 0},
        {0, k_payload_columns},
        term::Terminal_selection_mode::NORMAL,
    };
    const std::vector<term::terminal_selection_line_lease_t> endpoint_lease =
        selected_endpoint.has_value()
            ? std::vector<term::terminal_selection_line_lease_t>{{0, *selected_endpoint}}
            : std::vector<term::terminal_selection_line_lease_t>{};
    const term::terminal_selection_source_identity_t endpoint_source =
        selection_source_for_model(one_eviction_model);
    const term::terminal_selection_visual_lease_t endpoint_visual_lease =
        selection_lease_for_range(
            one_eviction_model,
            endpoint_range,
            endpoint_source);
    ok &= check(one_full.evicted_scrollback_rows == 0 &&
            diagnostics_match(one_eviction_model, k_full_retained_rows) &&
            selected_endpoint.has_value() &&
            selected_endpoint->record_bytes == k_record_bytes &&
            one_eviction_model.retained_line_descriptors_match(
                term::Terminal_buffer_id::PRIMARY,
                endpoint_range,
                endpoint_lease),
        "minimum byte-cap endpoint begins as an exact selected retained handle");
    const term::Terminal_screen_model_result one_eviction = one_eviction_model.ingest(row);
    const term::Terminal_selection_attachment_resolution one_eviction_resolution =
        one_eviction_model.resolve_selection_attachment(
            endpoint_visual_lease,
            endpoint_source,
            one_eviction);
    ok &= check(one_eviction.evicted_scrollback_rows == 1 &&
            diagnostics_match(one_eviction_model, k_full_retained_rows) &&
            !one_eviction_model.retained_line_descriptors_match(
                term::Terminal_buffer_id::PRIMARY,
                endpoint_range,
                endpoint_lease) &&
            one_eviction_resolution.status ==
                term::Terminal_selection_attachment_resolution_status::MISSING_LINE,
        "minimum byte-cap one-row trigger evicts the selected endpoint exactly");

    term::Terminal_screen_model three_eviction_model = make_capacity_model();
    const term::Terminal_screen_model_result three_full = three_eviction_model.ingest(
        row.repeated(k_full_line_count));
    const term::terminal_retained_history_diagnostics_t before_three =
        three_eviction_model.retained_history_diagnostics();
    const term::Terminal_screen_model_result three_evictions =
        three_eviction_model.ingest(row.repeated(3));
    const term::terminal_retained_history_diagnostics_t after_three =
        three_eviction_model.retained_history_diagnostics();
    ok &= check(three_full.evicted_scrollback_rows == 0 &&
            before_three.retained_record_bytes ==
                static_cast<std::uint64_t>(k_full_retained_rows * k_record_bytes) &&
            three_evictions.evicted_scrollback_rows == 3 &&
            after_three.retained_rows == k_full_retained_rows &&
            after_three.retained_record_bytes == before_three.retained_record_bytes,
        "minimum byte-cap three-row trigger causes exactly three byte-budget evictions");

    return ok;
}

bool test_top_anchored_scroll_region_appends_scrollback()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 4);
    term::Terminal_screen_model_result result = model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"));
    ok &= check(diagnostic_count(result) == 0,
        "top-anchored scroll region setup has no diagnostics");

    model.ingest(QByteArrayLiteral("\x1b[1;2r\x1b[2;1H"));
    result  = model.ingest(QByteArrayLiteral("\n"));
    ok     &= check(diagnostic_count(result) == 0,
        "top-anchored scroll region has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("222"),
        "top-anchored scroll region moves row up");
    ok     &= check(model.row_text(1).isEmpty(),
        "top-anchored scroll region clears region bottom row");
    ok     &= check(model.row_text(2) == QStringLiteral("333"),
        "top-anchored scroll region preserves first row below region");
    ok     &= check(model.row_text(3) == QStringLiteral("444"),
        "top-anchored scroll region preserves second row below region");
    ok     &= check(model.scrollback_size() == 1,
        "top-anchored scroll region appends scrollback");
    ok     &= check(result.viewport_changed,
        "top-anchored scroll region reports viewport changed");
    ok     &= check(result.scrollback_rows == 1,
        "top-anchored scroll region result reports scrollback row count");
    ok     &= check(result.evicted_scrollback_rows == 0,
        "top-anchored scroll region does not evict scrollback");
    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 22U, 1));
    ok &= check(term::validate_render_snapshot(scrollback_snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "top-anchored scrollback snapshot validates");
    ok &= check(snapshot_row_text(scrollback_snapshot, 0) == QStringLiteral("111"),
        "top-anchored scroll region appends the scrolled-out row");
    ok &= check(snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("222"),
        "top-anchored scrollback snapshot includes shifted active row");
    ok &= check(snapshot_row_text(scrollback_snapshot, 2).isEmpty(),
        "top-anchored scrollback snapshot includes cleared region bottom");
    ok &= check(snapshot_row_text(scrollback_snapshot, 3) == QStringLiteral("333"),
        "top-anchored scrollback snapshot includes row below region");
    ok &= dirty_rows_equal(result, {0, 1},
        "top-anchored scroll region dirty rows");
    ok &= check(snapshot_valid(model, 21U),
        "top-anchored scroll region snapshot validates");

    return ok;
}

bool test_alternate_top_anchored_scroll_region_does_not_append_scrollback()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 4);
    model.ingest(QByteArrayLiteral("AAA\x1b[4;1H\n\x1b[1;1HPPP"));
    const int primary_scrollback_size = model.scrollback_size();
    const term::Terminal_render_snapshot primary_before =
        model.render_snapshot(request_for_model(model, 24U, 1));

    term::Terminal_screen_model_result result = model.ingest(
        QByteArrayLiteral("\x1b[?1049h"
            "\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"));
    ok &= check(diagnostic_count(result) == 0,
        "alternate top-anchored setup has no diagnostics");

    model.ingest(QByteArrayLiteral("\x1b[1;2r\x1b[2;1H"));
    result  = model.ingest(QByteArrayLiteral("\n"));
    ok     &= check(diagnostic_count(result) == 0,
        "alternate top-anchored scroll region has no diagnostics");
    ok     &= check(model.active_buffer_id() == term::Terminal_buffer_id::ALTERNATE,
        "alternate top-anchored scroll stays in alternate buffer");
    ok     &= check(model.row_text(0) == QStringLiteral("222"),
        "alternate top-anchored scroll moves row up");
    ok     &= check(model.row_text(1).isEmpty(),
        "alternate top-anchored scroll clears region bottom row");
    ok     &= check(model.scrollback_size() == primary_scrollback_size,
        "alternate top-anchored scroll does not append primary scrollback");
    ok     &= check(!result.viewport_changed,
        "alternate top-anchored scroll does not report viewport changed");
    ok     &= check(result.evicted_scrollback_rows == 0,
        "alternate top-anchored scroll does not evict primary scrollback");
    ok     &= check(snapshot_valid(model, 23U),
        "alternate top-anchored scroll snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[?1049l"));
    ok     &= check(diagnostic_count(result) == 0,
        "alternate top-anchored leave has no diagnostics");
    ok     &= check(model.active_buffer_id() == term::Terminal_buffer_id::PRIMARY,
        "alternate top-anchored leave returns to primary buffer");
    const term::Terminal_render_snapshot primary_after =
        model.render_snapshot(request_for_model(model, 25U, 1));
    ok &= check(snapshot_row_text(primary_after, 0) ==
        snapshot_row_text(primary_before, 0),
        "alternate top-anchored scroll preserves primary scrollback row");
    ok &= check(snapshot_row_text(primary_after, 1) ==
        snapshot_row_text(primary_before, 1),
        "alternate top-anchored scroll preserves primary visible row");

    return ok;
}

bool test_escape_index_controls()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(3, 5);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("A\x1b" "DB\x1b" "EC"));
    ok &= check(diagnostic_count(result) == 0,
        "ESC IND and NEL have no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("A"), "IND preserves current column");
    ok &= check(model.row_text(1) == QStringLiteral(" B"), "IND moves down without CR");
    ok &= check(model.row_text(2) == QStringLiteral("C"), "NEL moves to next line home");
    ok &= check(snapshot_valid(model, 26U), "IND/NEL snapshot validates");

    model = make_model(4, 5);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"
            "\x1b[2;4r\x1b[2;1H"));
    result  = model.ingest(QByteArrayLiteral("\x1b" "M"));
    ok     &= check(diagnostic_count(result) == 0, "RI has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("111"), "RI preserves row above region");
    ok     &= check(model.row_text(1).isEmpty(), "RI blanks scroll-region top row");
    ok     &= check(model.row_text(2) == QStringLiteral("222"), "RI shifts top row down");
    ok     &= check(model.row_text(3) == QStringLiteral("333"), "RI drops bottom row");
    ok     &= check(model.scrollback_size() == 0, "RI does not append scrollback");
    ok     &= check(!result.viewport_changed, "RI does not report viewport change");
    ok     &= dirty_rows_equal(result, {1, 2, 3}, "RI dirty rows");
    ok     &= check(snapshot_valid(model, 27U), "RI snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[4;1H\x1b" "MZ"));
    ok     &= check(diagnostic_count(result) == 0, "RI away from top margin has no diagnostics");
    ok     &= check(model.row_text(2) == QStringLiteral("Z22"),
        "RI away from top margin moves cursor up");
    ok     &= check(snapshot_valid(model, 28U), "RI cursor movement snapshot validates");

    return ok;
}

bool test_scroll_region_history_insert_after_reverse_index()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(5, 8);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1Htop-one"
            "\x1b[2;1Htop-two"
            "\x1b[3;1Hview"
            "\x1b[4;1Hbelow"
            "\x1b[5;1Hprompt"));

    term::Terminal_screen_model_result result = model.ingest(
        QByteArrayLiteral("\x1b[4;5r\x1b[4;1H\x1b" "M"
            "\x1b[r"
            "\x1b[1;4r\x1b[3;1H\r\nHIST"
            "\x1b[r\x1b[5;1H"));

    ok &= check(diagnostic_count(result) == 0,
        "scroll-region first history insert has no diagnostics");
    ok &= check(model.scrollback_size() == 0,
        "scroll-region first history insert does not append before overflow");
    ok &= check(!result.viewport_changed,
        "scroll-region first history insert does not report viewport changed");
    ok &= check(model.row_text(3) == QStringLiteral("HIST"),
        "scroll-region first history insert writes inserted row");

    result = model.ingest(
        QByteArrayLiteral("\x1b[1;4r\x1b[4;1H\r\nNEXT"
            "\x1b[r\x1b[5;1H"));

    ok &= check(diagnostic_count(result) == 0,
        "scroll-region overflowing history insert has no diagnostics");
    ok &= check(model.scrollback_size() == 1,
        "scroll-region overflowing history insert appends scrollback");
    ok &= check(result.viewport_changed,
        "scroll-region overflowing history insert reports viewport changed");
    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 29U, 1));
    ok &= check(term::validate_render_snapshot(scrollback_snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "scroll-region overflowing history insert snapshot validates");
    ok &= check(snapshot_row_text(scrollback_snapshot, 0) == QStringLiteral("top-one"),
        "scroll-region overflowing history insert keeps scrolled row in scrollback");
    ok &= check(snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("top-two"),
        "scroll-region overflowing history insert shifts following row into viewport");
    ok &= check(snapshot_row_text(scrollback_snapshot, 4) == QStringLiteral("NEXT"),
        "scroll-region overflowing history insert writes inserted row");

    return ok;
}











bool test_scroll_region_zero_bottom_defaults_to_screen_bottom()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 5);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"));

    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[1;0r\x1b[4;1H\r\n555"));
    ok &= check(diagnostic_count(result) == 0,
        "zero-bottom scroll region has no diagnostics");
    ok &= check(model.scrollback_size() == 1,
        "zero-bottom scroll region uses screen bottom");
    ok &= check(model.row_text(0) == QStringLiteral("222"),
        "zero-bottom scroll region scrolls full screen");
    ok &= check(model.row_text(3) == QStringLiteral("555"),
        "zero-bottom scroll region writes after scrolling");
    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 34U, 1));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0) == QStringLiteral("111"),
        "zero-bottom scroll region preserves scrolled row");

    return ok;
}

bool test_scroll_up_down_sequences()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(4, 5);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"
            "\x1b[1;3r"));
    term::Terminal_screen_model_result result = model.ingest(QByteArrayLiteral("\x1b[2S"));

    ok &= check(diagnostic_count(result) == 0, "SU has no diagnostics");
    ok &= check(model.scrollback_size() == 2,
        "top-anchored SU appends scrolled rows to primary scrollback");
    ok &= check(result.viewport_changed, "top-anchored SU reports viewport changed");
    ok &= check(model.row_text(0) == QStringLiteral("333"), "SU shifts rows up by count");
    ok &= check(model.row_text(1).isEmpty(), "SU blanks first vacated bottom row");
    ok &= check(model.row_text(2).isEmpty(), "SU blanks second vacated bottom row");
    ok &= check(model.row_text(3) == QStringLiteral("444"), "SU preserves row below region");
    ok &= dirty_rows_equal(result, {0, 1, 2}, "SU dirty rows");
    const term::Terminal_render_snapshot scrollback_snapshot =
        model.render_snapshot(request_for_model(model, 30U, 2));
    ok &= check(snapshot_row_text(scrollback_snapshot, 0) == QStringLiteral("111"),
        "SU first scrolled row is in scrollback");
    ok &= check(snapshot_row_text(scrollback_snapshot, 1) == QStringLiteral("222"),
        "SU second scrolled row is in scrollback");
    ok &= check(snapshot_valid(model, 31U), "SU snapshot validates");

    model = make_model(4, 5);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"
            "\x1b[1;3r"));
    result = model.ingest(QByteArrayLiteral("\x1b[2T"));

    ok &= check(diagnostic_count(result) == 0, "SD has no diagnostics");
    ok &= check(model.scrollback_size() == 0, "SD does not append scrollback");
    ok &= check(!result.viewport_changed, "SD does not report viewport changed");
    ok &= check(model.row_text(0).isEmpty(), "SD blanks first vacated top row");
    ok &= check(model.row_text(1).isEmpty(), "SD blanks second vacated top row");
    ok &= check(model.row_text(2) == QStringLiteral("111"), "SD shifts rows down by count");
    ok &= check(model.row_text(3) == QStringLiteral("444"), "SD preserves row below region");
    ok &= dirty_rows_equal(result, {0, 1, 2}, "SD dirty rows");
    ok &= check(snapshot_valid(model, 32U), "SD snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[1;2;3;4;5T"));
    ok     &= check(diagnostic_count(result) == 1,
        "XTHIMOUSE-shaped CSI T emits unsupported diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "XTHIMOUSE-shaped CSI T diagnostic is unsupported");
    ok     &= check(model.row_text(2) == QStringLiteral("111"),
        "unsupported multi-parameter CSI T does not mutate rows");

    return ok;
}

bool test_counted_scroll_preserves_row_identity_and_history()
{
    const QByteArray first_uri  = QByteArrayLiteral("https://one.example/");
    const QByteArray second_uri = QByteArrayLiteral("https://two.example/");
    const QByteArray setup = visible_row_write_stream({
        QByteArrayLiteral("first"),
        styled_hyperlink_row_bytes(QByteArrayLiteral("second"), first_uri),
        styled_hyperlink_row_bytes(QByteArrayLiteral("third"),  second_uri),
        QByteArrayLiteral("fourth"),
        QByteArrayLiteral("fifth"),
        QByteArrayLiteral("sixth"),
        QByteArrayLiteral("seventh"),
        QByteArrayLiteral("outside"),
    }, false) + QByteArrayLiteral("\x1b[1;7r");

    bool ok = true;
    for (const char operation : {'S', 'T'}) {
        for (const int count : {3, 9}) {
            auto counted = make_model(8, 10, 2);
            auto stepped = make_model(8, 10, 2);
            counted.ingest(setup);
            stepped.ingest(setup);

            const auto result = counted.ingest(
                QByteArrayLiteral("\x1b[") + QByteArray::number(count) + operation);
            const auto reference = stepped.ingest(
                (QByteArrayLiteral("\x1b[") + operation).repeated(std::min(count, 7)));
            ok &= check(primary_backing_model_summaries_equal(
                    primary_backing_model_summary(counted),
                    primary_backing_model_summary(stepped)),
                "counted scrolling preserves row order and fresh identities up to the region height");
            ok &= check(result.dirty_rows              == reference.dirty_rows              &&
                        result.evicted_scrollback_rows == reference.evicted_scrollback_rows &&
                        result.viewport_changed        == reference.viewport_changed,
                "counted scrolling preserves damage and row-limit eviction");

            if (operation == 'S' && count == 3) {
                const auto snapshot = counted.render_snapshot(request_for_model(counted, 33U, 2));
                ok &= check(snapshot_row_text(snapshot, 0) == QStringLiteral("second") &&
                            snapshot_row_text(snapshot, 1) == QStringLiteral("third")  &&
                            snapshot_has_hyperlink_uri(snapshot, first_uri)           &&
                            snapshot_has_hyperlink_uri(snapshot, second_uri),
                    "SU retires each row with its links in order even when the first row is evicted");
                ok &= check_cell_background_palette(snapshot, 0, 0, 3U, "SU retains the first style");
                ok &= check_cell_background_palette(snapshot, 1, 0, 3U, "SU retains the second style");
            }
        }
    }
    return ok;
}

bool test_scroll_sequences_preserve_pending_wrap()
{
    bool ok = true;
    // xterm-409 preserves delayed autowrap through SU and SD, including
    // rectangular scrolling. A printable after the scroll consumes it.
    for (const char operation : {'S', 'T'}) {
        for (const bool rectangular : {false, true}) {
            for (const int row : {1, 3}) {
                auto model = make_model(4, 20);
                const int left  = rectangular ? 2  : 0;
                const int right = rectangular ? 14 : 19;
                if (rectangular) {
                    model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[3;15s"));
                }
                model.ingest(QByteArrayLiteral("\x1b[") + QByteArray::number(row + 1) +
                    QByteArrayLiteral(";") + QByteArray::number(right + 1) +
                    QByteArrayLiteral("HZ"));

                const auto scrolled = model.ingest(QByteArrayLiteral("\x1b[") + operation);
                ok &= check(diagnostic_count(scrolled) == 0 &&
                        model.cursor_position().row    == row &&
                        model.cursor_position().column == right,
                    "SU and SD preserve the cursor at the pending-wrap margin");

                model.ingest(QByteArrayLiteral("X"));
                const int wrapped_row = std::min(row + 1, 3);
                ok &= check(model.cursor_position().row    == wrapped_row &&
                        model.cursor_position().column == left + 1,
                    "printable after SU or SD consumes pending wrap at the left margin");
                const auto snapshot = model.render_snapshot(153U);
                const auto* cell = cell_at_or_null(snapshot, wrapped_row, left);
                ok &= check(cell != nullptr && cell->text == QStringLiteral("X"),
                    "printable after SU or SD appears on the wrapped row");
                ok &= check(snapshot_valid(model, 154U),
                    "pending-wrap scroll leaves a valid render snapshot");
            }
        }
    }
    return ok;
}

bool test_blank_fill_operations_use_current_style()
{
    bool ok = true;

    term::Terminal_screen_model erase_model = make_model(2, 8);
    term::Terminal_screen_model_result erase_result =
        erase_model.ingest(QByteArrayLiteral(
            "\x1b[44mabcdefgh\x1b[2;1Hijklmnop"
            "\x1b[41m\x1b[1;3H\x1b[3X"
            "\x1b[2;5H\x1b[K"));
    ok &= check(diagnostic_count(erase_result) == 0,
        "styled erase operations have no diagnostics");
    ok &= check(erase_model.row_text(0) == QStringLiteral("ab   fgh") &&
            erase_model.row_text(1) == QStringLiteral("ijkl"),
        "styled erase operations preserve surrounding text");
    term::Terminal_render_snapshot erase_snapshot =
        erase_model.render_snapshot(42U);
    ok &= check(term::validate_render_snapshot(erase_snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "styled erase operations snapshot validates");
    ok &= check_row_background_palette(
        erase_snapshot,
        0,
        2,
        3,
        1U,
        "styled ECH blanks keep current background");
    ok &= check_row_background_palette(
        erase_snapshot,
        1,
        4,
        4,
        1U,
        "styled EL suffix blanks keep current background");

    erase_model = make_model(2, 8);
    erase_result = erase_model.ingest(QByteArrayLiteral(
        "\x1b[44mabcdefgh\x1b[2;1Hijklmnop"
        "\x1b[41m\x1b[1;5H\x1b[J"));
    ok &= check(diagnostic_count(erase_result) == 0,
        "styled ED suffix has no diagnostics");
    erase_snapshot = erase_model.render_snapshot(43U);
    ok &= check(term::validate_render_snapshot(erase_snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "styled ED suffix snapshot validates");
    ok &= check_row_background_palette(
        erase_snapshot,
        0,
        4,
        4,
        1U,
        "styled ED current-row suffix blanks keep current background");
    ok &= check_row_background_palette(
        erase_snapshot,
        1,
        0,
        8,
        1U,
        "styled ED following-row blanks keep current background");

    term::Terminal_screen_model model = make_model(1, 8);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[44mABCD\x1b[41m\x1b[1;2H\x1b[2@"));
    ok &= check(diagnostic_count(result) == 0, "styled ICH has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("A  BCD"),
        "styled ICH inserts blanks without losing text");
    term::Terminal_render_snapshot snapshot = model.render_snapshot(43U);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled ICH snapshot validates");
    ok &= check_row_background_palette(
        snapshot,
        0,
        1,
        2,
        1U,
        "styled ICH inserted blanks keep current background");

    model     = make_model(1, 8);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[44mABCDEFGH\x1b[41m\x1b[1;3H\x1b[2P"));
    ok       &= check(diagnostic_count(result) == 0, "styled DCH has no diagnostics");
    ok       &= check(model.row_text(0) == QStringLiteral("ABEFGH"),
        "styled DCH deletes cells and fills the right edge");
    snapshot  = model.render_snapshot(44U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled DCH snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        0,
        6,
        2,
        1U,
        "styled DCH right-edge blanks keep current background");

    model     = make_model(4, 5);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333"
            "\x1b[4;1H444\x1b[2;4r\x1b[2;1H\x1b[L"));
    ok       &= check(diagnostic_count(result) == 0, "styled IL has no diagnostics");
    ok       &= check(model.row_text(1).isEmpty(), "styled IL blanks the exposed row");
    snapshot  = model.render_snapshot(45U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled IL snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        1,
        0,
        5,
        1U,
        "styled IL exposed row keeps current background");

    model     = make_model(4, 5);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333"
            "\x1b[4;1H444\x1b[2;4r\x1b[2;1H\x1b[M"));
    ok       &= check(diagnostic_count(result) == 0, "styled DL has no diagnostics");
    ok       &= check(model.row_text(3).isEmpty(), "styled DL blanks the exposed bottom row");
    snapshot  = model.render_snapshot(46U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled DL snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        3,
        0,
        5,
        1U,
        "styled DL exposed row keeps current background");

    model     = make_model(3, 4);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H1111\x1b[2;1H2222"
            "\x1b[3;1H3333\x1b[S"));
    ok       &= check(diagnostic_count(result) == 0, "styled SU has no diagnostics");
    ok       &= check(model.row_text(2).isEmpty(), "styled SU blanks the exposed bottom row");
    snapshot  = model.render_snapshot(47U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled SU snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        2,
        0,
        4,
        1U,
        "styled SU exposed row keeps current background");

    model     = make_model(3, 4);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H1111\x1b[2;1H2222"
            "\x1b[3;1H3333\x1b[T"));
    ok       &= check(diagnostic_count(result) == 0, "styled SD has no diagnostics");
    ok       &= check(model.row_text(0).isEmpty(), "styled SD blanks the exposed top row");
    snapshot  = model.render_snapshot(48U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled SD snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        0,
        0,
        4,
        1U,
        "styled SD exposed row keeps current background");

    model     = make_model(2, 4);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H1111\x1b[2;1H2222"
            "\x1b[2;1H\x1b" "D"));
    ok       &= check(diagnostic_count(result) == 0, "styled IND scroll has no diagnostics");
    ok       &= check(model.row_text(1).isEmpty(), "styled IND scroll blanks the exposed row");
    snapshot  = model.render_snapshot(49U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled IND scroll snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        1,
        0,
        4,
        1U,
        "styled IND scroll exposed row keeps current background");

    model     = make_model(2, 4);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m\x1b[1;1H1111\x1b[2;1H2222"
            "\x1b[1;1H\x1b" "M"));
    ok       &= check(diagnostic_count(result) == 0, "styled RI scroll has no diagnostics");
    ok       &= check(model.row_text(0).isEmpty(), "styled RI scroll blanks the exposed row");
    snapshot  = model.render_snapshot(50U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled RI scroll snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        0,
        0,
        4,
        1U,
        "styled RI scroll exposed row keeps current background");

    model     = make_model(1, 6);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m") +
        bytes_from_hex("e4b880") +
        QByteArrayLiteral("AB\x1b[1;2H\x1b[@"));
    ok       &= check(diagnostic_count(result) == 0,
        "styled wide-boundary ICH has no diagnostics");
    ok       &= check(model.row_text(0) == QStringLiteral("   AB"),
        "styled wide-boundary ICH blanks the damaged wide cell");
    snapshot  = model.render_snapshot(51U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled wide-boundary ICH snapshot validates");
    ok       &= check_row_background_palette(
        snapshot,
        0,
        0,
        3,
        1U,
        "styled wide-boundary ICH blanks keep current background");

    model     = make_model(1, 6);
    result    = model.ingest(
        QByteArrayLiteral("\x1b[41m") +
        bytes_from_hex("e4b880") +
        QByteArrayLiteral("AB\x1b[1;2H\x1b[P"));
    ok       &= check(diagnostic_count(result) == 0,
        "styled wide-boundary DCH has no diagnostics");
    ok       &= check(model.row_text(0) == QStringLiteral(" AB"),
        "styled wide-boundary DCH blanks the damaged wide cell");
    snapshot  = model.render_snapshot(52U);
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled wide-boundary DCH snapshot validates");
    ok       &= check_cell_background_palette(
        snapshot,
        0,
        0,
        1U,
        "styled wide-boundary DCH blank keeps current background");

    return ok;
}

bool test_insert_delete_lines_cells_and_tabs()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(1, 8);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("abcdef\x1b[1;3H\x1b[2@"));
    ok &= check(diagnostic_count(result) == 0, "ICH has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("ab  cdef"), "ICH shifts cells right");
    ok &= dirty_rows_equal(result, {0}, "ICH dirty rows");
    ok &= check(snapshot_valid(model, 30U), "ICH snapshot validates");

    model   = make_model(1, 8);
    result  = model.ingest(QByteArrayLiteral("abcdef\x1b[1;3H\x1b[2P"));
    ok     &= check(diagnostic_count(result) == 0, "DCH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("abef"), "DCH shifts cells left");
    ok     &= dirty_rows_equal(result, {0}, "DCH dirty rows");
    ok     &= check(snapshot_valid(model, 31U), "DCH snapshot validates");

    model = make_model(1, 6);
    model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB\x1b[1;1H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[@"));
    ok     &= check(diagnostic_count(result) == 0, "wide-preserving ICH has no diagnostics");
    ok     &= check(model.row_text(0) == QString::fromUtf8(" \xe4\xb8\x80" "AB"),
        "ICH before wide glyph preserves shifted wide cell");
    ok     &= check(snapshot_valid(model, 32U), "wide-preserving ICH snapshot validates");

    model = make_model(1, 6);
    model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[@"));
    ok     &= check(diagnostic_count(result) == 0, "wide ICH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("   AB"), "ICH touching continuation clears wide cell");
    ok     &= check(snapshot_valid(model, 33U), "wide ICH snapshot validates");

    model = make_model(1, 6);
    model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[P"));
    ok     &= check(diagnostic_count(result) == 0, "wide DCH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral(" AB"),
        "DCH touching continuation clears wide cell");
    ok     &= check(snapshot_valid(model, 34U), "wide DCH snapshot validates");

    model = make_model(1, 4);
    model.ingest(QByteArrayLiteral("AB") + bytes_from_hex("e4b880") + QByteArrayLiteral("\x1b[1;3H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[@"));
    ok     &= check(diagnostic_count(result) == 0, "right-edge wide ICH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("AB"),
        "ICH clipping right-edge wide glyph clears full span");
    ok     &= check(snapshot_valid(model, 38U), "right-edge wide ICH snapshot validates");

    model = make_model(1, 6);
    model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[2@"));
    ok     &= check(diagnostic_count(result) == 0, "multi-count wide ICH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("    AB"),
        "multi-count ICH touching continuation clears wide cell");
    ok     &= check(snapshot_valid(model, 39U), "multi-count wide ICH snapshot validates");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("AB") + bytes_from_hex("e4b880") +
        QByteArrayLiteral("C\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[P"));
    ok     &= check(diagnostic_count(result) == 0, "wide-shift DCH has no diagnostics");
    ok     &= check(model.row_text(0) == QString::fromUtf8("A\xe4\xb8\x80" "C"),
        "DCH shifts wide glyph left intact");
    {
        const term::Terminal_render_snapshot shifted = model.render_snapshot(40U);
        ok &= check(cell_at(shifted, 0, 1).display_width == 2 &&
            cell_at(shifted, 0, 2).wide_continuation,
            "DCH shifted wide glyph has continuation");
        ok &= check(term::validate_render_snapshot(shifted).status ==
            term::Terminal_render_snapshot_status::OK,
            "wide-shift DCH snapshot validates");
    }

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("A") + bytes_from_hex("e4b880") +
        QByteArrayLiteral("BC\x1b[1;2H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[2P"));
    ok     &= check(diagnostic_count(result) == 0, "wide-span DCH has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("ABC"),
        "multi-count DCH deletes full wide span");
    ok     &= check(snapshot_valid(model, 41U), "wide-span DCH snapshot validates");

    model = make_model(4, 5);
    model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"
            "\x1b[2;4r\x1b[2;1H"));
    result  = model.ingest(QByteArrayLiteral("\x1b[L"));
    ok     &= check(diagnostic_count(result) == 0, "IL has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("111"), "IL preserves row above region");
    ok     &= check(model.row_text(1).isEmpty(), "IL blanks cursor row");
    ok     &= check(model.row_text(2) == QStringLiteral("222"), "IL shifts row down");
    ok     &= check(model.row_text(3) == QStringLiteral("333"), "IL drops bottom row");
    ok     &= dirty_rows_equal(result, {1, 2, 3}, "IL dirty rows");
    ok     &= check(snapshot_valid(model, 35U), "IL snapshot validates");

    result  = model.ingest(QByteArrayLiteral("\x1b[2;1H\x1b[M"));
    ok     &= check(diagnostic_count(result) == 0, "DL has no diagnostics");
    ok     &= check(model.row_text(1) == QStringLiteral("222"), "DL shifts row up");
    ok     &= check(model.row_text(3).isEmpty(), "DL blanks bottom row");
    ok     &= dirty_rows_equal(result, {1, 2, 3}, "DL dirty rows");
    ok     &= check(snapshot_valid(model, 36U), "DL snapshot validates");

    model   = make_model(1, 8);
    result  = model.ingest(QByteArrayLiteral("A\tB"));
    ok     &= check(diagnostic_count(result) == 0, "HT has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("A   B"), "HT advances to tab stop");
    ok     &= check(model.render_snapshot(37U).cells.size() == 2U,
        "HT does not materialize intermediate blank cells");

    model   = make_model(1, 8);
    result  = model.ingest(QByteArrayLiteral("A\x1b[3g\tB"));
    ok     &= check(diagnostic_count(result) == 0, "TBC all has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("A      B"),
        "TBC all makes HT use right edge");
    ok     &= check(snapshot_valid(model, 38U), "TBC snapshot validates");

    return ok;
}

bool test_tab_stops_survive_resize()
{
    bool ok = true;
    for (const bool alternate : {false, true}) {
        term::Terminal_screen_model model({{4, 20}});
        if (alternate) {
            model.ingest(QByteArrayLiteral("\x1b[?1049h"));
        }
        model.ingest(QByteArrayLiteral("\x1b[9G\x1b[g\r\t"));
        ok &= check(model.cursor_position().column == 16,
            "clearing column nine makes HT skip to column seventeen");
        model.resize({5, 20});
        model.ingest(QByteArrayLiteral("\r\t"));
        ok &= check(model.cursor_position().column == 16,
            "height resize preserves a cleared tab stop");
        model.resize({5, 28});
        model.ingest(QByteArrayLiteral("\r\t"));
        ok &= check(model.cursor_position().column == 16,
            "width growth preserves cleared and retained existing tab stops");
        model.ingest(QByteArrayLiteral("\x1b[21G\t"));
        ok &= check(model.cursor_position().column == 24,
            "newly added columns receive the configured default tab spacing");
        model.resize({5, 12});
        model.ingest(QByteArrayLiteral("\r\t"));
        ok &= check(model.cursor_position().column == 11,
            "width shrink preserves a cleared surviving tab stop");

        term::Terminal_screen_model cleared({{4, 20}});
        if (alternate) {
            cleared.ingest(QByteArrayLiteral("\x1b[?1049h"));
        }
        cleared.ingest(QByteArrayLiteral("\x1b[3g"));
        cleared.resize({5, 20});
        cleared.ingest(QByteArrayLiteral("\t"));
        ok &= check(cleared.cursor_position().column == 19,
            "height resize preserves TBC all so HT reaches the right edge");
    }
    return ok;
}

bool check_tab_column(
    const term::Terminal_screen_model& model,
    int                                expected_column,
    const char*                        label)
{
    const int actual_column = model.cursor_position().column + 1;
    const char* buffer = model.active_buffer_id() == term::Terminal_buffer_id::PRIMARY
        ? "primary"
        : "alternate";
    return check(actual_column == expected_column,
        std::string(buffer) + ": " + label + " (expected column " +
        std::to_string(expected_column) + ", actual column " +
        std::to_string(actual_column) + ")");
}

bool test_tab_stops_survive_hidden_columns()
{
    // oracle_id: independent-vnm-fixture
    // Behavior reviewed against xterm-409-reference; no external fixture material.
    // Tab programming applies to columns that later resizes expose.
    bool ok = true;
    for (const bool alternate : {false, true}) {
        const QByteArray enter_buffer = alternate
            ? QByteArrayLiteral("\x1b[?1049h")
            : QByteArray();
        const QByteArray switch_buffer = alternate
            ? QByteArrayLiteral("\x1b[?1049l")
            : QByteArrayLiteral("\x1b[?1049h");

        term::Terminal_screen_model cleared({{4, 20}});
        cleared.ingest(enter_buffer + QByteArrayLiteral("\x1b[3g"));
        cleared.resize({4, 40});
        cleared.ingest(QByteArrayLiteral("\r\t"));
        ok &= check_tab_column(cleared, 40, "TBC all survives first width growth");
        cleared.ingest(switch_buffer + QByteArrayLiteral("\r\t"));
        ok &= check_tab_column(cleared, 40, "TBC all remains shared after buffer switching");
        cleared.resize({4, term::k_terminal_screen_model_max_columns});
        cleared.ingest(QByteArrayLiteral("\r\t"));
        ok &= check_tab_column(cleared, term::k_terminal_screen_model_max_columns,
            "TBC all covers the full supported column range");

        term::Terminal_screen_model individual({{4, 40}});
        individual.ingest(enter_buffer + QByteArrayLiteral("\x1b[25G\x1b[g"));
        individual.resize({4, 20});
        individual.resize({4, 40});
        individual.ingest(QByteArrayLiteral("\x1b[21G\t"));
        ok &= check_tab_column(individual, 33, "a cleared hidden stop survives shrink and growth");
        individual.ingest(switch_buffer + QByteArrayLiteral("\x1b[21G\t"));
        ok &= check_tab_column(individual, 33, "a cleared hidden stop remains shared across buffers");
        individual.ingest(QByteArrayLiteral("\x1b[?69h\x1b[3;30s\x1b[1;21H\t"));
        ok &= check_tab_column(individual, 30, "HT clamps to the active right margin after growth");

        term::Terminal_screen_model narrowed({{4, 20}});
        narrowed.ingest(enter_buffer);
        narrowed.resize({4, 40});
        narrowed.ingest(QByteArrayLiteral("\x1b[21G\t"));
        ok &= check_tab_column(narrowed, 25, "ordinary growth exposes default tab stops");
        narrowed.resize({4, 20});
        narrowed.ingest(QByteArrayLiteral("\x1b[3g"));
        narrowed.resize({4, 40});
        narrowed.ingest(QByteArrayLiteral("\r\t"));
        ok &= check_tab_column(narrowed, 40, "TBC all while narrow clears previously exposed stops");
        narrowed.resize({6, 40});
        narrowed.ingest(QByteArrayLiteral("\r\t"));
        ok &= check_tab_column(narrowed, 40, "height growth preserves cleared hidden stops");

        // Reconstruction exercises the full model initialization path after tab clearing.
        narrowed = term::Terminal_screen_model({{4, 20}});
        narrowed.ingest(enter_buffer + QByteArrayLiteral("\t"));
        ok &= check_tab_column(narrowed, 9, "model reset restores visible default tab stops");
        narrowed.resize({4, 40});
        narrowed.ingest(QByteArrayLiteral("\x1b[21G\t"));
        ok &= check_tab_column(narrowed, 25, "model reset restores defaults beyond the initial width");

        term::Terminal_screen_model configured({{4, 20}, 8, 6});
        configured.ingest(enter_buffer);
        configured.resize({4, 40});
        configured.ingest(QByteArrayLiteral("\x1b[27G\t"));
        ok &= check_tab_column(configured, 31, "growth retains the configured tab spacing");
    }
    return ok;
}

bool test_line_edits_home_cursor_within_margins()
{
    bool ok = true;
    // xterm-409 InsertLine/DeleteLine home an effective edit to the active
    // left margin. A cursor outside either margin makes the operation a no-op.
    for (const char operation : {'L', 'M'}) {
        for (const bool rectangular : {false, true}) {
            auto model = make_model(4, 20);
            if (rectangular) {
                model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[3;15s"));
            }
            const int left = rectangular ? 2 : 0;
            model.ingest(QByteArrayLiteral("\x1b[2;5H"));
            const auto edited = model.ingest(QByteArrayLiteral("\x1b[") + operation);
            ok &= check(diagnostic_count(edited) == 0 &&
                    model.cursor_position().row    == 1 &&
                    model.cursor_position().column == left,
                "IL and DL home the cursor to the active left margin");
            ok &= dirty_rows_equal(edited, {1, 2, 3},
                "line edit publishes the changed cursor and rows");
            model.ingest(QByteArrayLiteral("X"));
            ok &= check(model.row_text(1) == QString(left, QChar(u' ')) + QChar(u'X'),
                "printable after IL or DL starts at the left margin");
        }

        auto outside = make_model(4, 20);
        outside.ingest(QByteArrayLiteral("\x1b[2;3r\x1b[?69h\x1b[3;15s\x1b[1;5H"));
        const auto above = outside.ingest(QByteArrayLiteral("\x1b[") + operation);
        ok &= check(outside.cursor_position().row    == 0 &&
                outside.cursor_position().column == 4 && above.dirty_rows.empty(),
            "IL and DL leave a cursor above the scroll region unchanged");
        outside.ingest(QByteArrayLiteral("\x1b[2;2H"));
        const auto beside = outside.ingest(QByteArrayLiteral("\x1b[") + operation);
        ok &= check(outside.cursor_position().row    == 1 &&
                outside.cursor_position().column == 1 && beside.dirty_rows.empty(),
            "IL and DL leave a cursor left of the scroll region unchanged");
    }
    return ok;
}

bool test_retained_line_provenance_lifecycle()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(3, 4, 4);
    ok &= check_primary_retained_line_ids_unique(
        model,
        "initial retained line ids are allocated and unique");
    for (int logical_row = 0; logical_row < model.grid_size().rows; ++logical_row) {
        ok &= check(primary_retained_line_generation(model, logical_row) == 0U,
            "initial retained line generations are zero");
    }

    model.ingest(QByteArrayLiteral("111\r\n222\r\n333"));
    const std::vector<std::uint64_t> scroll_source_ids = primary_retained_line_ids(model);
    model.ingest(QByteArrayLiteral("\r\n444"));
    ok &= check(model.scrollback_size() == 1, "primary scroll creates one scrollback row");
    ok &= check(primary_retained_line_id(model, 0) == scroll_source_ids[0],
        "scrollback row keeps the scrolled screen row id");
    ok &= check(primary_retained_line_id(model, 1) == scroll_source_ids[1],
        "primary scroll moves retained row ids upward");
    ok &= check(primary_retained_line_id(model, 2) == scroll_source_ids[2],
        "primary scroll preserves the second moved row id");
    ok &= check(!contains_id(scroll_source_ids, primary_retained_line_id(model, 3)),
        "primary scroll allocates a fresh id for the new bottom row");
    ok &= check_primary_retained_line_ids_unique(
        model,
        "primary scroll retained line ids stay unique");

    term::Terminal_screen_model resize_model = make_model(2, 4, 4);
    resize_model.ingest(QByteArrayLiteral("aa\r\nbb"));
    const std::vector<std::uint64_t> pre_resize_ids =
        primary_retained_line_ids(resize_model);
    resize_model.resize({4, 6});
    ok &= check(primary_retained_line_id(resize_model, 0) == pre_resize_ids[0],
        "resize preserves existing top retained row id");
    ok &= check(primary_retained_line_id(resize_model, 1) == pre_resize_ids[1],
        "resize preserves existing second retained row id");
    ok &= check(primary_retained_line_id(resize_model, 2) > max_retained_line_id(pre_resize_ids) &&
        primary_retained_line_id(resize_model, 3) > primary_retained_line_id(resize_model, 2),
        "resize allocates monotonically fresh retained row ids for new rows");
    ok &= check_primary_retained_line_ids_unique(
        resize_model,
        "resize retained line ids stay unique");

    term::Terminal_screen_model streaming_eviction_model = make_model(2, 4, 1);
    streaming_eviction_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc"));
    const std::uint64_t streaming_evicted_id =
        primary_retained_line_id(streaming_eviction_model, 0);
    streaming_eviction_model.ingest(QByteArrayLiteral("\r\ndd"));
    ok &= check(streaming_eviction_model.scrollback_size() == 1,
        "streaming eviction keeps the scrollback cap");
    ok &= check(
        !contains_id(primary_retained_line_ids(streaming_eviction_model), streaming_evicted_id),
        "streaming scrollback eviction retires the evicted id");
    ok &= check_primary_retained_line_ids_unique(
        streaming_eviction_model,
        "streaming eviction retained line ids stay unique");

    term::Terminal_screen_model manual_eviction_model = make_model(2, 4, 4);
    manual_eviction_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc\r\ndd\r\nee"));
    const std::uint64_t manually_evicted_id =
        primary_retained_line_id(manual_eviction_model, 0);
    manual_eviction_model.set_scrollback_limit(1);
    ok &= check(manual_eviction_model.scrollback_size() == 1,
        "manual scrollback limit applies eviction");
    ok &= check(
        !contains_id(primary_retained_line_ids(manual_eviction_model), manually_evicted_id),
        "manual scrollback eviction retires the evicted id");
    ok &= check_primary_retained_line_ids_unique(
        manual_eviction_model,
        "manual eviction retained line ids stay unique");

    term::Terminal_screen_model zero_scrollback_model = make_model(2, 4, 0);
    zero_scrollback_model.ingest(QByteArrayLiteral("aa\r\nbb"));
    const std::uint64_t zero_discarded_id = primary_retained_line_id(zero_scrollback_model, 0);
    const std::uint64_t zero_moved_id     = primary_retained_line_id(zero_scrollback_model, 1);
    zero_scrollback_model.ingest(QByteArrayLiteral("\r\ncc"));
    ok &= check(zero_scrollback_model.scrollback_size() == 0,
        "zero scrollback retains no discarded rows");
    ok &= check(primary_retained_line_id(zero_scrollback_model, 0) == zero_moved_id,
        "zero scrollback preserves the row moved up");
    ok &= check(primary_retained_line_id(zero_scrollback_model, 1) != zero_discarded_id &&
        primary_retained_line_id(zero_scrollback_model, 1) != zero_moved_id,
        "zero scrollback reused storage receives a fresh id");
    ok &= check_primary_retained_line_ids_unique(
        zero_scrollback_model,
        "zero scrollback retained line ids stay unique");

    term::Terminal_screen_model reverse_index_model = make_model(3, 4, 4);
    reverse_index_model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333"));
    const std::vector<std::uint64_t> reverse_index_ids =
        primary_retained_line_ids(reverse_index_model);
    reverse_index_model.ingest(QByteArrayLiteral("\x1b[1;1H\x1b" "M"));
    ok &= check(primary_retained_line_id(reverse_index_model, 0) >
            max_retained_line_id(reverse_index_ids),
        "reverse index allocates a fresh id for the exposed top row");
    ok &= check(primary_retained_line_id(reverse_index_model, 1) == reverse_index_ids[0],
        "reverse index moves the previous top row id down");
    ok &= check(primary_retained_line_id(reverse_index_model, 2) == reverse_index_ids[1],
        "reverse index moves retained row ids downward");
    ok &= check(!contains_id(primary_retained_line_ids(reverse_index_model), reverse_index_ids[2]),
        "reverse index retires the displaced bottom row id");
    ok &= check_primary_retained_line_ids_unique(
        reverse_index_model,
        "reverse index retained line ids stay unique");

    term::Terminal_screen_model scroll_down_model = make_model(3, 4, 4);
    scroll_down_model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333"));
    const std::vector<std::uint64_t> scroll_down_ids =
        primary_retained_line_ids(scroll_down_model);
    scroll_down_model.ingest(QByteArrayLiteral("\x1b[T"));
    ok &= check(primary_retained_line_id(scroll_down_model, 0) >
            max_retained_line_id(scroll_down_ids),
        "SD/T allocates a fresh id for the exposed top row");
    ok &= check(primary_retained_line_id(scroll_down_model, 1) == scroll_down_ids[0],
        "SD/T moves the previous top row id down");
    ok &= check(primary_retained_line_id(scroll_down_model, 2) == scroll_down_ids[1],
        "SD/T moves retained row ids downward");
    ok &= check(!contains_id(primary_retained_line_ids(scroll_down_model), scroll_down_ids[2]),
        "SD/T retires the displaced bottom row id");
    ok &= check_primary_retained_line_ids_unique(
        scroll_down_model,
        "SD/T retained line ids stay unique");

    term::Terminal_screen_model region_model = make_model(4, 4, 4);
    region_model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"));
    const std::vector<std::uint64_t> region_ids = primary_retained_line_ids(region_model);
    region_model.ingest(QByteArrayLiteral("\x1b[2;3r\x1b[3;1H\n"));
    ok &= check(region_model.scrollback_size() == 0,
        "partial scroll region does not append scrollback");
    ok &= check(primary_retained_line_id(region_model, 0) == region_ids[0],
        "partial scroll region preserves the row above the region");
    ok &= check(primary_retained_line_id(region_model, 1) == region_ids[2],
        "partial scroll region preserves moved retained content");
    ok &= check(primary_retained_line_id(region_model, 2) != region_ids[1] &&
        primary_retained_line_id(region_model, 2) != region_ids[2],
        "partial scroll region replaces the exposed blank row id");
    ok &= check(primary_retained_line_id(region_model, 3) == region_ids[3],
        "partial scroll region preserves the row below the region");
    ok &= check(!contains_id(primary_retained_line_ids(region_model), region_ids[1]),
        "partial scroll region retires the displaced row id");
    ok &= check_primary_retained_line_ids_unique(
        region_model,
        "partial scroll region retained line ids stay unique");

    term::Terminal_screen_model insert_delete_lines_model = make_model(4, 4, 4);
    insert_delete_lines_model.ingest(
        QByteArrayLiteral("\x1b[1;1H111\x1b[2;1H222\x1b[3;1H333\x1b[4;1H444"
            "\x1b[2;4r\x1b[2;1H"));
    const std::vector<std::uint64_t> pre_insert_line_ids =
        primary_retained_line_ids(insert_delete_lines_model);
    insert_delete_lines_model.ingest(QByteArrayLiteral("\x1b[L"));
    const std::vector<std::uint64_t> post_insert_line_ids =
        primary_retained_line_ids(insert_delete_lines_model);
    ok &= check(post_insert_line_ids[0] == pre_insert_line_ids[0],
        "IL preserves the row above the scroll region");
    ok &= check(post_insert_line_ids[1] > max_retained_line_id(pre_insert_line_ids),
        "IL allocates a fresh id for the inserted row");
    ok &= check(post_insert_line_ids[2] == pre_insert_line_ids[1],
        "IL moves retained row ids down within the region");
    ok &= check(post_insert_line_ids[3] == pre_insert_line_ids[2],
        "IL preserves the second shifted retained row id");
    ok &= check(!contains_id(post_insert_line_ids, pre_insert_line_ids[3]),
        "IL retires the displaced bottom row id");

    insert_delete_lines_model.ingest(QByteArrayLiteral("\x1b[2;1H\x1b[M"));
    const std::vector<std::uint64_t> post_delete_line_ids =
        primary_retained_line_ids(insert_delete_lines_model);
    ok &= check(post_delete_line_ids[0] == post_insert_line_ids[0],
        "DL preserves the row above the scroll region");
    ok &= check(post_delete_line_ids[1] == post_insert_line_ids[2],
        "DL moves retained row ids up within the region");
    ok &= check(post_delete_line_ids[2] == post_insert_line_ids[3],
        "DL preserves the second shifted retained row id");
    ok &= check(post_delete_line_ids[3] > max_retained_line_id(post_insert_line_ids),
        "DL allocates a fresh id for the exposed bottom row");
    ok &= check(!contains_id(post_delete_line_ids, post_insert_line_ids[1]),
        "DL retires the deleted row id");
    ok &= check_primary_retained_line_ids_unique(
        insert_delete_lines_model,
        "IL/DL retained line ids stay unique");

    term::Terminal_screen_model clear_scrollback_model = make_model(2, 4, 4);
    clear_scrollback_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc\r\ndd"));
    const int purged_scrollback_rows = clear_scrollback_model.scrollback_size();
    std::vector<std::uint64_t> purged_ids;
    purged_ids.reserve(static_cast<std::size_t>(purged_scrollback_rows));
    for (int logical_row = 0; logical_row < purged_scrollback_rows; ++logical_row) {
        purged_ids.push_back(primary_retained_line_id(clear_scrollback_model, logical_row));
    }
    const term::Terminal_screen_model_result clear_scrollback_result =
        clear_scrollback_model.ingest(QByteArrayLiteral("\x1b[3J"));
    ok &= check(clear_scrollback_model.scrollback_size() == 0,
        "ED3 clears primary scrollback");
    ok &= check(clear_scrollback_result.evicted_scrollback_rows == purged_scrollback_rows,
        "ED3 reports evicted primary scrollback rows");
    for (std::uint64_t purged_id : purged_ids) {
        ok &= check(!contains_id(primary_retained_line_ids(clear_scrollback_model), purged_id),
            "clear scrollback retires purged ids");
    }
    ok &= check_primary_retained_line_ids_unique(
        clear_scrollback_model,
        "clear scrollback retained line ids stay unique");

    term::Terminal_screen_model alternate_model = make_model(2, 4, 4);
    alternate_model.ingest(QByteArrayLiteral("P"));
    const std::uint64_t primary_top_id    = primary_retained_line_id(alternate_model, 0);
    const std::uint64_t primary_bottom_id = primary_retained_line_id(alternate_model, 1);
    alternate_model.ingest(QByteArrayLiteral("\x1b[?47h"));
    const std::uint64_t alternate_top_id    = alternate_retained_line_id(alternate_model, 0);
    const std::uint64_t alternate_bottom_id = alternate_retained_line_id(alternate_model, 1);
    ok &= check(alternate_top_id != primary_top_id && alternate_top_id != primary_bottom_id,
        "alternate retained line ids do not collide with primary ids");
    alternate_model.ingest(QByteArrayLiteral("ALT"));
    ok &= check(alternate_retained_line_id(alternate_model, 0) == alternate_top_id,
        "alternate writes preserve the active alternate row id");
    alternate_model.ingest(QByteArrayLiteral("\x1b[?47l"));
    ok &= check(primary_retained_line_id(alternate_model, 0) == primary_top_id &&
        primary_retained_line_id(alternate_model, 1) == primary_bottom_id,
        "leaving alternate restores saved primary provenance");
    alternate_model.ingest(QByteArrayLiteral("\x1b[?47h"));
    ok &= check(alternate_retained_line_id(alternate_model, 0) == alternate_top_id &&
        alternate_retained_line_id(alternate_model, 1) == alternate_bottom_id,
        "re-entering alternate restores saved alternate provenance");
    alternate_model.ingest(QByteArrayLiteral("\x1b[?47l\x1b[?1047h"));
    ok &= check(alternate_retained_line_id(alternate_model, 0) != alternate_top_id &&
        alternate_retained_line_id(alternate_model, 1) != alternate_bottom_id,
        "clearing alternate replaces alternate retained line ids");
    ok &= check_primary_retained_line_ids_unique(
        alternate_model,
        "alternate round trip primary retained line ids stay unique");
    ok &= check_alternate_screen_retained_line_ids_unique(
        alternate_model,
        "alternate round trip alternate retained line ids stay unique");

    return ok;
}

bool test_recovery_disabled_non_scroll_sources_do_not_grow_retained_history()
{
    bool ok = true;

    Scrollback_delta_observer observer(false);
    auto check_observed_boundary_no_retained_history_growth = [&](
        term::Terminal_screen_model&          model,
        Primary_backing_boundary              boundary_annotation,
        Scrollback_delta_operation_annotation operation_annotation,
        term::Terminal_buffer_id              expected_active_buffer_before,
        term::Terminal_buffer_id              expected_active_buffer_after,
        const char*                           label,
        bool                                  expect_no_backing_deltas,
        const auto&                           operation) {
        bool source_ok = true;

        const std::size_t pre_retained_line_count = primary_retained_line_ids(model).size();
        const auto observation = observer.observe(
            model,
            boundary_annotation,
            operation_annotation,
            operation);
        const std::size_t post_retained_line_count = primary_retained_line_ids(model).size();

        source_ok &= check(
            observation.boundary_annotation == boundary_annotation,
            label);
        source_ok &= check(
            observation.operation_annotation == operation_annotation,
            label);
        source_ok &= check(
            observation.active_buffer_before == expected_active_buffer_before &&
                observation.active_buffer_after == expected_active_buffer_after,
            label);
        source_ok &= check(!observation.recovery_enabled_annotation, label);
        source_ok &= check(scrollback_rows_delta(observation) == 0, label);
        source_ok &= check(observation.evicted_scrollback_rows == 0, label);
        if (expect_no_backing_deltas) {
            source_ok &= check(observation.backing_deltas.empty(), label);
        }
        source_ok &= check(post_retained_line_count == pre_retained_line_count, label);
        return source_ok;
    };

    auto check_observed_no_retained_history_growth = [&](
        term::Terminal_screen_model&          model,
        Scrollback_delta_operation_annotation operation_annotation,
        const char*                           label,
        const auto&                           operation) {
        return check_observed_boundary_no_retained_history_growth(
            model,
            Primary_backing_boundary::INGEST,
            operation_annotation,
            term::Terminal_buffer_id::PRIMARY,
            term::Terminal_buffer_id::PRIMARY,
            label,
            true,
            operation);
    };

    term::Terminal_screen_model resize_model =
        make_recovery_disabled_primary_backing_model(3, 5, 5);
    resize_model.ingest(QByteArrayLiteral("abc"));
    ok &= check_observed_boundary_no_retained_history_growth(
        resize_model,
        Primary_backing_boundary::RESIZE,
        Scrollback_delta_operation_annotation::RESIZE,
        term::Terminal_buffer_id::PRIMARY,
        term::Terminal_buffer_id::PRIMARY,
        "same-row resize does not grow retained history",
        false,
        [&] {
            return resize_model.resize(term::terminal_grid_size_t{3, 7});
        });
    ok &= check(resize_model.grid_size().rows == 3 &&
        resize_model.grid_size().columns == 7,
        "same-row resize applies requested grid");

    term::Terminal_screen_model alternate_boundary_model =
        make_recovery_disabled_primary_backing_model(2, 4, 4);
    alternate_boundary_model.ingest(QByteArrayLiteral("P"));
    ok &= check_observed_boundary_no_retained_history_growth(
        alternate_boundary_model,
        Primary_backing_boundary::ALTERNATE_ENTER,
        Scrollback_delta_operation_annotation::ALTERNATE_ENTER_LEAVE,
        term::Terminal_buffer_id::PRIMARY,
        term::Terminal_buffer_id::ALTERNATE,
        "alternate enter does not grow retained history",
        false,
        [&] {
            return alternate_boundary_model.ingest(QByteArrayLiteral("\x1b[?47h"));
        });
    ok &= check(alternate_boundary_model.active_buffer_id() ==
        term::Terminal_buffer_id::ALTERNATE,
        "alternate enter switches to alternate buffer");
    ok &= check_observed_boundary_no_retained_history_growth(
        alternate_boundary_model,
        Primary_backing_boundary::ALTERNATE_LEAVE,
        Scrollback_delta_operation_annotation::ALTERNATE_ENTER_LEAVE,
        term::Terminal_buffer_id::ALTERNATE,
        term::Terminal_buffer_id::PRIMARY,
        "alternate leave does not grow retained history",
        false,
        [&] {
            return alternate_boundary_model.ingest(QByteArrayLiteral("\x1b[?47l"));
        });
    ok &= check(alternate_boundary_model.active_buffer_id() ==
        term::Terminal_buffer_id::PRIMARY,
        "alternate leave returns to primary buffer");

    term::Terminal_screen_model cursor_model =
        make_recovery_disabled_primary_backing_model(3, 5, 5);
    cursor_model.ingest(QByteArrayLiteral("abc"));
    ok &= check_observed_no_retained_history_growth(
        cursor_model,
        Scrollback_delta_operation_annotation::REPAINT,
        "cursor movement repaint does not grow retained history",
        [&] {
            return cursor_model.ingest(QByteArrayLiteral("\x1b[3;4H"));
        });
    ok &= check(cursor_model.cursor_position().row == 2 &&
        cursor_model.cursor_position().column == 3,
        "cursor movement repaint moves the cursor");

    term::Terminal_screen_model erase_line_model =
        make_recovery_disabled_primary_backing_model(3, 6, 5);
    erase_line_model.ingest(QByteArrayLiteral("abcdef"));
    ok &= check_observed_no_retained_history_growth(
        erase_line_model,
        Scrollback_delta_operation_annotation::REPAINT,
        "EL visible clear does not grow retained history",
        [&] {
            return erase_line_model.ingest(QByteArrayLiteral("\x1b[1;3H\x1b[K"));
        });
    ok &= check(erase_line_model.row_text(0) == QStringLiteral("ab"),
        "EL visible clear erases from the cursor to end of row");

    term::Terminal_screen_model erase_display_model =
        make_recovery_disabled_primary_backing_model(3, 6, 5);
    erase_display_model.ingest(
        QByteArrayLiteral("abcd\x1b[2;1Hefgh\x1b[3;1Hijkl"));
    ok &= check_observed_no_retained_history_growth(
        erase_display_model,
        Scrollback_delta_operation_annotation::REPAINT,
        "ED visible clear does not grow retained history",
        [&] {
            return erase_display_model.ingest(QByteArrayLiteral("\x1b[2;3H\x1b[J"));
        });
    ok &= check(erase_display_model.row_text(0) == QStringLiteral("abcd"),
        "ED visible clear preserves rows before the cursor");
    ok &= check(erase_display_model.row_text(1) == QStringLiteral("ef"),
        "ED visible clear erases the current row from the cursor");
    ok &= check(erase_display_model.row_text(2).isEmpty(),
        "ED visible clear erases following rows");

    term::Terminal_screen_model overwrite_model =
        make_recovery_disabled_primary_backing_model(2, 5, 5);
    overwrite_model.ingest(QByteArrayLiteral("abcde"));
    ok &= check_observed_no_retained_history_growth(
        overwrite_model,
        Scrollback_delta_operation_annotation::REPAINT,
        "text overwrite does not grow retained history",
        [&] {
            return overwrite_model.ingest(QByteArrayLiteral("\x1b[1;3HX"));
        });
    ok &= check(overwrite_model.row_text(0) == QStringLiteral("abXde"),
        "text overwrite changes an existing visible cell");

    term::Terminal_screen_model non_top_region_model =
        make_recovery_disabled_primary_backing_model(4, 5, 5);
    non_top_region_model.ingest(
        QByteArrayLiteral("\x1b[2;3r\x1b[1;1Htop\x1b[2;1Hone\x1b[3;1Htwo\x1b[4;1Hbot"));
    ok &= check_observed_no_retained_history_growth(
        non_top_region_model,
        Scrollback_delta_operation_annotation::SCROLL_REGION_WITHOUT_HISTORY_APPEND,
        "non-top scroll region does not grow retained history",
        [&] {
            return non_top_region_model.ingest(QByteArrayLiteral("\x1b[3;1H\n"));
        });
    ok &= check(non_top_region_model.row_text(0) == QStringLiteral("top"),
        "non-top scroll region preserves rows above the region");
    ok &= check(non_top_region_model.row_text(1) == QStringLiteral("two"),
        "non-top scroll region scrolls region content upward");
    ok &= check(non_top_region_model.row_text(2).isEmpty(),
        "non-top scroll region blanks the exposed bottom margin");
    ok &= check(non_top_region_model.row_text(3) == QStringLiteral("bot"),
        "non-top scroll region preserves rows below the region");

    return ok;
}

bool test_recovery_disabled_chunk_split_invariance_for_non_scroll_sources()
{
    bool ok = true;

    auto run_non_scroll_fixture = [&](const std::vector<QByteArray>& chunks,
        bool resize_before_chunks,
        const char* label) {
        term::Terminal_screen_model model =
            make_recovery_disabled_primary_backing_model(3, 8, 8);
        term::Terminal_screen_model_result result =
            model.ingest(QByteArrayLiteral("aaa\r\nbbb\r\nccc"));
        ok &= check(diagnostic_count(result) == 0, label);
        ok &= check(model.scrollback_size() == 0, label);
        if (resize_before_chunks) {
            result = model.resize(term::terminal_grid_size_t{3, 10});
            ok &= check(result.scrollback_rows == 0, label);
            ok &= check(model.scrollback_size() == 0, label);
        }

        for (const QByteArray& chunk : chunks) {
            result = model.ingest(chunk);
            ok &= check(diagnostic_count(result) == 0, label);
        }
        ok &= check(model.scrollback_size() == 0, label);
        return primary_backing_model_summary(model);
    };

    auto check_chunk_split = [&](
        const std::vector<QByteArray>& combined_chunks,
        const std::vector<QByteArray>& split_chunks,
        bool                           resize_before_chunks,
        const char*                    label)
    {
        const primary_backing_model_summary_t combined =
            run_non_scroll_fixture(combined_chunks, resize_before_chunks, label);
        const primary_backing_model_summary_t split =
            run_non_scroll_fixture(split_chunks, resize_before_chunks, label);
        ok &= check(primary_backing_model_summaries_equal(combined, split), label);
    };

    check_chunk_split(
        {
            QByteArrayLiteral("\x1b[Hxxx\x1b[K\r\nyyy\x1b[K\r\nzzz\x1b[K"),
        },
        {
            QByteArrayLiteral("\x1b[Hxxx"),
            QByteArrayLiteral("\x1b[K\r\n"),
            QByteArrayLiteral("yyy\x1b[K\r\nzzz"),
            QByteArrayLiteral("\x1b[K"),
        },
        false,
        "cursor-home repaint chunk split is invariant with recovery disabled");

    check_chunk_split(
        {
            QByteArrayLiteral("\x1b[Hwide\x1b[K\r\nresize\x1b[K"),
        },
        {
            QByteArrayLiteral("\x1b[H"),
            QByteArrayLiteral("wide\x1b[K\r\n"),
            QByteArrayLiteral("resize"),
            QByteArrayLiteral("\x1b[K"),
        },
        true,
        "resize-adjacent repaint chunk split is invariant with recovery disabled");

    check_chunk_split(
        {
            QByteArrayLiteral("\x1b[?2026h\x1b[Hheld\x1b[K\r\npublic\x1b[K\x1b[?2026l"),
        },
        {
            QByteArrayLiteral("\x1b[?2026h\x1b[H"),
            QByteArrayLiteral("held\x1b[K"),
            QByteArrayLiteral("\r\npublic\x1b[K"),
            QByteArrayLiteral("\x1b[?2026l"),
        },
        false,
        "synchronized-output repaint chunk split is invariant with recovery disabled");

    return ok;
}

bool test_recovery_disabled_scrollback_limit_changes_do_not_grow_retained_history()
{
    bool ok = true;

    Scrollback_delta_observer observer(false);

    term::Terminal_screen_model discard_model =
        make_recovery_disabled_primary_backing_model(2, 4, 0);
    const term::Terminal_screen_model_result discard_result =
        discard_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc"));
    ok &= check(discard_result.evicted_scrollback_rows == 1 &&
        discard_model.scrollback_size() == 0,
        "zero scrollback limit preserves scalar discarded-row compatibility");
    ok &= check(discard_result.backing_deltas.size() == 1U &&
            primary_backing_delta_matches(
                discard_result.backing_deltas.front(),
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_DISCARDED,
                0,
                0,
                0,
                0,
                1),
        "zero scrollback limit records discarded rows separately from eviction");
    ok &= check(evicted_scrollback_rows_in_backing_deltas(
            discard_result.backing_deltas) == 0 &&
        discarded_scrollback_rows_in_backing_deltas(
            discard_result.backing_deltas) == 1,
        "zero scrollback limit does not mislabel discarded rows as stored-history eviction");

    term::Terminal_screen_model increased_limit_model =
        make_recovery_disabled_primary_backing_model(2, 4, 2);
    increased_limit_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc\r\ndd"));
    const int increased_limit_rows_before = increased_limit_model.scrollback_size();
    const std::vector<std::uint64_t> increased_limit_ids_before =
        primary_retained_line_ids(increased_limit_model);

    ok &= check(increased_limit_rows_before == 2,
        "scrollback limit increase fixture starts at the original limit");

    const auto increased_limit = observer.observe(
        increased_limit_model,
        Primary_backing_boundary::SCROLLBACK_LIMIT_CHANGE,
        Scrollback_delta_operation_annotation::RESIZE,
        [&] {
            return increased_limit_model.set_scrollback_limit(4);
        });
    ok &= check(increased_limit.boundary_annotation ==
            Primary_backing_boundary::SCROLLBACK_LIMIT_CHANGE &&
        increased_limit.classification_annotation ==
            Primary_backing_observation_classification::TEST_ONLY &&
        !increased_limit.recovery_enabled_annotation,
        "scrollback limit increase is observed as a recovery-disabled test-only boundary");
    ok &= check(increased_limit.active_buffer_before == term::Terminal_buffer_id::PRIMARY &&
        increased_limit.active_buffer_after == term::Terminal_buffer_id::PRIMARY,
        "scrollback limit increase stays on the primary buffer");
    ok &= check(scrollback_rows_delta(increased_limit) == 0,
        "scrollback limit increase does not grow retained history");
    ok &= check(increased_limit.evicted_scrollback_rows == 0,
        "scrollback limit increase does not evict retained history");
    ok &= single_primary_backing_delta_equal(
        increased_limit.backing_deltas,
        term::Terminal_backing_delta_kind::BACKING_UNCHANGED,
        increased_limit_rows_before,
        increased_limit_rows_before,
        0,
        0,
        "scrollback limit increase records an explicit storage no-op delta");
    ok &= check(increased_limit.result_scrollback_rows == increased_limit_rows_before &&
        increased_limit_model.scrollback_size() == increased_limit_rows_before,
        "scrollback limit increase reports unchanged retained history rows");
    ok &= check(primary_retained_line_ids(increased_limit_model) ==
        increased_limit_ids_before,
        "scrollback limit increase preserves retained line identities");

    const term::Terminal_screen_model_result equal_limit =
        increased_limit_model.set_scrollback_limit(4);
    ok &= single_primary_backing_delta_equal(
        equal_limit.backing_deltas,
        term::Terminal_backing_delta_kind::BACKING_UNCHANGED,
        increased_limit_rows_before,
        increased_limit_rows_before,
        0,
        0,
        "unchanged scrollback limit records an explicit storage no-op delta");

    constexpr int expected_increased_scrollback_rows = 4;

    const term::Terminal_screen_model_result append_after_increase =
        increased_limit_model.ingest(QByteArrayLiteral("\r\nee"));
    ok &= check(append_after_increase.evicted_scrollback_rows == 0 &&
        increased_limit_model.scrollback_size() == increased_limit_rows_before + 1,
        "increased scrollback limit accepts a later terminal-scroll append");
    ok &= single_primary_backing_delta_equal(
        append_after_increase.backing_deltas,
        term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
        increased_limit_rows_before,
        increased_limit_rows_before + 1,
        1,
        0,
        "append after limit increase records the backing append delta");

    const term::Terminal_screen_model_result append_to_increased_limit =
        increased_limit_model.ingest(QByteArrayLiteral("\r\nff"));
    ok &= check(append_to_increased_limit.evicted_scrollback_rows == 0 &&
        increased_limit_model.scrollback_size() == expected_increased_scrollback_rows,
        "later terminal-scroll append reaches the increased scrollback limit");
    ok &= single_primary_backing_delta_equal(
        append_to_increased_limit.backing_deltas,
        term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
        increased_limit_rows_before + 1,
        expected_increased_scrollback_rows,
        1,
        0,
        "append to increased limit records the backing append delta");

    const term::Terminal_screen_model_result append_past_increased_limit =
        increased_limit_model.ingest(QByteArrayLiteral("\r\ngg"));
    ok &= check(append_past_increased_limit.evicted_scrollback_rows == 1 &&
        increased_limit_model.scrollback_size() == expected_increased_scrollback_rows,
        "later terminal-scroll append keeps the increased scrollback limit capped");
    ok &= check(append_past_increased_limit.backing_deltas.size() == 2U &&
            primary_backing_delta_matches(
                append_past_increased_limit.backing_deltas[0],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_APPENDED,
                expected_increased_scrollback_rows,
                expected_increased_scrollback_rows + 1,
                1,
                0) &&
            primary_backing_delta_matches(
                append_past_increased_limit.backing_deltas[1],
                term::Terminal_backing_delta_kind::PRIMARY_HISTORY_EVICTED,
                expected_increased_scrollback_rows + 1,
                expected_increased_scrollback_rows,
                0,
                1),
        "append past increased limit records append and eviction backing deltas");

    term::Terminal_screen_model shrunk_limit_model =
        make_recovery_disabled_primary_backing_model(2, 4, 4);
    shrunk_limit_model.ingest(QByteArrayLiteral("aa\r\nbb\r\ncc\r\ndd\r\nee"));
    const int shrunk_limit_rows_before = shrunk_limit_model.scrollback_size();
    const std::vector<std::uint64_t> shrunk_limit_ids_before =
        primary_retained_line_ids(shrunk_limit_model);

    constexpr int expected_shrunk_scrollback_rows = 1;
    ok &= check(shrunk_limit_rows_before == 3,
        "scrollback limit shrink fixture starts above the smaller limit");

    const auto shrunk_limit = observer.observe(
        shrunk_limit_model,
        Primary_backing_boundary::SCROLLBACK_LIMIT_CHANGE,
        Scrollback_delta_operation_annotation::RESIZE,
        [&] {
            return shrunk_limit_model.set_scrollback_limit(
                expected_shrunk_scrollback_rows);
        });
    const int expected_evicted_scrollback_rows =
        shrunk_limit_rows_before - expected_shrunk_scrollback_rows;
    ok &= check(shrunk_limit.boundary_annotation ==
            Primary_backing_boundary::SCROLLBACK_LIMIT_CHANGE &&
        shrunk_limit.classification_annotation ==
            Primary_backing_observation_classification::TEST_ONLY &&
        !shrunk_limit.recovery_enabled_annotation,
        "scrollback limit shrink is observed as a recovery-disabled test-only boundary");
    ok &= check(shrunk_limit.active_buffer_before == term::Terminal_buffer_id::PRIMARY &&
        shrunk_limit.active_buffer_after == term::Terminal_buffer_id::PRIMARY,
        "scrollback limit shrink stays on the primary buffer");
    ok &= check(scrollback_rows_delta(shrunk_limit) ==
            -expected_evicted_scrollback_rows &&
        shrunk_limit.result_scrollback_rows == expected_shrunk_scrollback_rows &&
        shrunk_limit_model.scrollback_size() == expected_shrunk_scrollback_rows,
        "scrollback limit shrink applies the smaller retention limit");
    ok &= check(shrunk_limit.evicted_scrollback_rows ==
        expected_evicted_scrollback_rows,
        "scrollback limit shrink reports evicted history separately");
    ok &= check(appended_scrollback_rows_in_backing_deltas(
            shrunk_limit.backing_deltas) == 0 &&
        evicted_scrollback_rows_in_backing_deltas(shrunk_limit.backing_deltas) ==
            expected_evicted_scrollback_rows,
        "scrollback limit shrink records eviction-only backing deltas");

    const std::vector<std::uint64_t> shrunk_limit_ids_after =
        primary_retained_line_ids(shrunk_limit_model);
    const std::vector<std::uint64_t> expected_shrunk_limit_ids_after(
        shrunk_limit_ids_before.begin() + expected_evicted_scrollback_rows,
        shrunk_limit_ids_before.end());
    ok &= check(shrunk_limit_ids_after == expected_shrunk_limit_ids_after,
        "scrollback limit shrink evicts the oldest retained history rows");
    ok &= check(scrollback_rows_delta(shrunk_limit) <= 0,
        "scrollback limit shrink is not retained-history growth");

    const term::Terminal_screen_model_result first_append_after_shrink =
        shrunk_limit_model.ingest(QByteArrayLiteral("\r\nff"));
    ok &= check(first_append_after_shrink.evicted_scrollback_rows == 1 &&
        shrunk_limit_model.scrollback_size() == expected_shrunk_scrollback_rows,
        "shrunk scrollback limit evicts on a later terminal-scroll append");
    ok &= check(appended_scrollback_rows_in_backing_deltas(
            first_append_after_shrink.backing_deltas) == 1 &&
        evicted_scrollback_rows_in_backing_deltas(
            first_append_after_shrink.backing_deltas) == 1,
        "first append after shrink records append and eviction backing deltas");

    const term::Terminal_screen_model_result second_append_after_shrink =
        shrunk_limit_model.ingest(QByteArrayLiteral("\r\ngg"));
    ok &= check(second_append_after_shrink.evicted_scrollback_rows == 1 &&
        shrunk_limit_model.scrollback_size() == expected_shrunk_scrollback_rows,
        "shrunk scrollback limit remains enforced after later terminal-scroll appends");
    ok &= check(appended_scrollback_rows_in_backing_deltas(
            second_append_after_shrink.backing_deltas) == 1 &&
        evicted_scrollback_rows_in_backing_deltas(
            second_append_after_shrink.backing_deltas) == 1,
        "second append after shrink records append and eviction backing deltas");

    return ok;
}

bool test_retained_line_content_generation_mutations()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(1, 8);
    const std::uint64_t retained_line_id = primary_retained_line_id(model, 0);
    const std::uint64_t initial_generation =
        primary_retained_line_generation(model, 0);
    model.ingest(QByteArrayLiteral("ABC"));
    ok &= check(primary_retained_line_id(model, 0) == retained_line_id,
        "content writes preserve retained line id");
    ok &= check(primary_retained_line_generation(model, 0) == initial_generation + 1U,
        "printable span increments generation once when row content changes");

    const std::uint64_t after_write_generation =
        primary_retained_line_generation(model, 0);
    model.ingest(QByteArrayLiteral("\rABC"));
    ok &= check(primary_retained_line_generation(model, 0) == after_write_generation,
        "idempotent printable write does not increment generation");

    model.ingest(QByteArrayLiteral("\x1b[1;5H"));
    ok &= check(primary_retained_line_generation(model, 0) == after_write_generation,
        "cursor-only update does not increment generation");

    term::Terminal_screen_model shift_model = make_model(1, 8);
    shift_model.ingest(QByteArrayLiteral("ABCD"));
    std::uint64_t generation = primary_retained_line_generation(shift_model, 0);
    shift_model.ingest(QByteArrayLiteral("\x1b[1;2H\x1b[@"));
    ok &= check(primary_retained_line_generation(shift_model, 0) == generation + 1U,
        "insert-cell content shift increments generation");
    generation = primary_retained_line_generation(shift_model, 0);
    shift_model.ingest(QByteArrayLiteral("\x1b[P"));
    ok &= check(primary_retained_line_generation(shift_model, 0) == generation + 1U,
        "delete-cell content shift increments generation");

    term::Terminal_screen_model erase_model = make_model(1, 4);
    generation = primary_retained_line_generation(erase_model, 0);
    erase_model.ingest(QByteArrayLiteral("\x1b[X"));
    ok &= check(primary_retained_line_generation(erase_model, 0) == generation,
        "erase-character on already blank content does not increment generation");
    erase_model.ingest(QByteArrayLiteral("AB"));
    generation = primary_retained_line_generation(erase_model, 0);
    erase_model.ingest(QByteArrayLiteral("\x1b[1;1H\x1b[X"));
    ok &= check(primary_retained_line_generation(erase_model, 0) == generation + 1U,
        "erase-character changing content increments generation");
    generation = primary_retained_line_generation(erase_model, 0);
    erase_model.ingest(QByteArrayLiteral("\x1b[1;1H\x1b[X"));
    ok &= check(primary_retained_line_generation(erase_model, 0) == generation,
        "idempotent erase-character does not increment generation");

    term::Terminal_screen_model wide_model = make_model(1, 4);
    wide_model.ingest(bytes_from_hex("e4b880"));
    generation = primary_retained_line_generation(wide_model, 0);
    wide_model.ingest(QByteArrayLiteral("\rA"));
    ok &= check(primary_retained_line_generation(wide_model, 0) == generation + 1U,
        "wide-cell occupancy change increments generation");
    ok &= check(wide_model.row_text(0) == QStringLiteral("A"),
        "ASCII overwrite of wide base clears continuation");
    ok &= check(snapshot_valid(wide_model, 144U),
        "ASCII overwrite of wide base snapshot validates");

    const QByteArray wide_scalar      = bytes_from_hex("e4b880");
    const QByteArray other_wide_scalar = bytes_from_hex("e7958c");
    term::Terminal_screen_model non_ascii_model = make_model(1, 4);
    non_ascii_model.ingest(wide_scalar);
    generation = primary_retained_line_generation(non_ascii_model, 0);
    non_ascii_model.ingest(QByteArrayLiteral("\r") + wide_scalar);
    ok &= check(primary_retained_line_generation(non_ascii_model, 0) == generation,
        "idempotent non-ASCII scalar rewrite does not increment generation");
    non_ascii_model.ingest(QByteArrayLiteral("\r") + other_wide_scalar);
    ok &= check(primary_retained_line_generation(non_ascii_model, 0) == generation + 1U,
        "changed non-ASCII scalar rewrite increments generation");

    term::Terminal_screen_model non_ascii_style_model = make_model(1, 4);
    non_ascii_style_model.ingest(wide_scalar);
    generation = primary_retained_line_generation(non_ascii_style_model, 0);
    non_ascii_style_model.ingest(QByteArrayLiteral("\r\x1b[31m") + wide_scalar);
    ok &= check(primary_retained_line_generation(non_ascii_style_model, 0) == generation,
        "style-only non-ASCII scalar rewrite does not increment generation");

    term::Terminal_screen_model non_ascii_hyperlink_model = make_model(1, 4);
    non_ascii_hyperlink_model.ingest(
        QByteArrayLiteral("\x1b]8;;https://one.example\x1b\\") +
        wide_scalar +
        QByteArrayLiteral("\x1b]8;;\x1b\\"));
    generation = primary_retained_line_generation(non_ascii_hyperlink_model, 0);
    non_ascii_hyperlink_model.ingest(
        QByteArrayLiteral("\r\x1b]8;;https://two.example\x1b\\") +
        wide_scalar +
        QByteArrayLiteral("\x1b]8;;\x1b\\"));
    ok &= check(primary_retained_line_generation(non_ascii_hyperlink_model, 0) == generation,
        "hyperlink-only non-ASCII scalar rewrite does not increment generation");

    term::Terminal_screen_model wide_base_model = make_model(1, 4);
    wide_base_model.ingest(wide_scalar);
    generation = primary_retained_line_generation(wide_base_model, 0);
    wide_base_model.ingest(QByteArrayLiteral("\r") + other_wide_scalar);
    ok &= check(primary_retained_line_generation(wide_base_model, 0) == generation + 1U &&
            wide_base_model.row_text(0) == QString::fromUtf8(other_wide_scalar),
        "non-ASCII overwrite of wide base updates text and generation");

    term::Terminal_screen_model wide_continuation_model = make_model(1, 4);
    wide_continuation_model.ingest(bytes_from_hex("e4b880"));
    generation = primary_retained_line_generation(wide_continuation_model, 0);
    wide_continuation_model.ingest(QByteArrayLiteral("\x1b[1;2HA"));
    ok &= check(
        primary_retained_line_generation(wide_continuation_model, 0) == generation + 1U,
        "ASCII overwrite of wide-continuation column increments generation");
    ok &= check(wide_continuation_model.row_text(0) == QStringLiteral(" A"),
        "ASCII overwrite of wide-continuation column clears wide base");
    ok &= check(snapshot_valid(wide_continuation_model, 145U),
        "ASCII overwrite of wide-continuation column snapshot validates");

    term::Terminal_screen_model non_ascii_wide_continuation_model = make_model(1, 4);
    non_ascii_wide_continuation_model.ingest(wide_scalar);
    generation = primary_retained_line_generation(non_ascii_wide_continuation_model, 0);
    non_ascii_wide_continuation_model.ingest(
        QByteArrayLiteral("\x1b[1;2H") + other_wide_scalar);
    ok &= check(
        primary_retained_line_generation(non_ascii_wide_continuation_model, 0) ==
            generation + 1U,
        "non-ASCII overwrite of wide-continuation column increments generation");
    ok &= check(
        non_ascii_wide_continuation_model.row_text(0) ==
            QStringLiteral(" ") + QString::fromUtf8(other_wide_scalar),
        "non-ASCII overwrite of wide-continuation column updates text and generation");

    term::Terminal_screen_model no_autowrap_model = make_model(1, 4);
    no_autowrap_model.ingest(QByteArrayLiteral("\x1b[?7lABCDE"));
    generation = primary_retained_line_generation(no_autowrap_model, 0);
    no_autowrap_model.ingest(QByteArrayLiteral("\rABCDE"));
    ok &= check(primary_retained_line_generation(no_autowrap_model, 0) == generation,
        "no-autowrap clipped identical row rewrite does not increment generation");
    no_autowrap_model.ingest(QByteArrayLiteral("\rABCDX"));
    ok &= check(primary_retained_line_generation(no_autowrap_model, 0) == generation + 1U,
        "no-autowrap clipped last-cell change increments generation");

    term::Terminal_screen_model no_autowrap_prefix_model = make_model(1, 4);
    no_autowrap_prefix_model.ingest(QByteArrayLiteral("\x1b[?7lABCDE"));
    generation = primary_retained_line_generation(no_autowrap_prefix_model, 0);
    no_autowrap_prefix_model.ingest(QByteArrayLiteral("\rAXCDE"));
    ok &= check(
        primary_retained_line_generation(no_autowrap_prefix_model, 0) == generation + 1U,
        "no-autowrap clipped prefix change increments generation");

    term::Terminal_screen_model combining_model = make_model(1, 4);
    combining_model.ingest(QByteArrayLiteral("e"));
    generation = primary_retained_line_generation(combining_model, 0);
    combining_model.ingest(bytes_from_hex("cc81"));
    ok &= check(primary_retained_line_generation(combining_model, 0) == generation + 1U,
        "combining sequence change increments generation");

    term::Terminal_screen_model variation_model = make_model(1, 4);
    variation_model.ingest(bytes_from_hex("e29da4"));
    generation = primary_retained_line_generation(variation_model, 0);
    variation_model.ingest(bytes_from_hex("efb88f"));
    ok &= check(primary_retained_line_generation(variation_model, 0) == generation + 1U,
        "variation sequence change increments generation");

    term::Terminal_screen_model overflow_combining_model = make_model(2, 4);
    overflow_combining_model.ingest(QByteArrayLiteral("abc") + bytes_from_hex("e29da4"));
    const std::uint64_t overflow_source_generation =
        primary_retained_line_generation(overflow_combining_model, 0);
    const std::uint64_t overflow_destination_generation =
        primary_retained_line_generation(overflow_combining_model, 1);
    overflow_combining_model.ingest(bytes_from_hex("efb88f"));
    ok &= check(
        primary_retained_line_generation(overflow_combining_model, 0) ==
            overflow_source_generation + 1U &&
            primary_retained_line_generation(overflow_combining_model, 1) ==
                overflow_destination_generation + 1U &&
            overflow_combining_model.row_text(0) == QStringLiteral("abc") &&
            overflow_combining_model.row_text(1) ==
                QString::fromUtf8(bytes_from_hex("e29da4efb88f")),
        "combining autowrap overflow clears source row and installs destination row");

    term::Terminal_screen_model style_model = make_model(1, 4);
    style_model.ingest(QByteArrayLiteral("A"));
    generation = primary_retained_line_generation(style_model, 0);
    style_model.ingest(QByteArrayLiteral("\r\x1b[31mA"));
    ok &= check(primary_retained_line_generation(style_model, 0) == generation,
        "style-only rewrite of identical text does not increment generation");

    term::Terminal_screen_model hyperlink_model = make_model(1, 4);
    hyperlink_model.ingest(
        QByteArrayLiteral("\x1b]8;;https://one.example\x1b\\A\x1b]8;;\x1b\\"));
    generation = primary_retained_line_generation(hyperlink_model, 0);
    hyperlink_model.ingest(
        QByteArrayLiteral("\r\x1b]8;;https://two.example\x1b\\A\x1b]8;;\x1b\\"));
    ok &= check(primary_retained_line_generation(hyperlink_model, 0) == generation,
        "hyperlink-only rewrite of identical text does not increment generation");

    return ok;
}

bool test_replies_and_cursor_save_restore()
{
    bool ok = true;

    auto check_rejected_csi_t_query = [&](const term::Terminal_screen_model_result& query_result,
        term::Parser_diagnostic_code expected_code,
        const char* label) {
        const std::vector<term::Terminal_reply> query_replies = replies_in(query_result);
        ok &= check(query_replies.empty(), label);
        ok &= check(diagnostic_count(query_result) == 1, label);
        ok &= check(first_diagnostic(query_result).code == expected_code, label);
    };

    term::Terminal_screen_model model = make_model(4, 5);
    term::Terminal_screen_model_result result = model.ingest(
        QByteArrayLiteral("\x1b[2;3H\x1b[6nB\x1b[c\x1b[>c\x1b[?6$p"));
    ok &= check(diagnostic_count(result) == 0, "terminal queries have no diagnostics");

    const std::vector<term::Terminal_reply> replies = replies_in(result);
    ok &= check(replies.size() == 4U, "terminal queries emit four replies");
    const term::Terminal_reply& dsr_reply    = reply_at(replies, 0U);
    const term::Terminal_reply& da1_reply    = reply_at(replies, 1U);
    const term::Terminal_reply& da2_reply    = reply_at(replies, 2U);
    const term::Terminal_reply& decrqm_reply = reply_at(replies, 3U);
    ok &= check(dsr_reply.kind == term::Terminal_reply_kind::DSR_CURSOR_POSITION &&
        dsr_reply.wire_bytes == QByteArrayLiteral("\x1b[2;3R"),
        "DSR cursor reply");
    ok &= check(da1_reply.kind == term::Terminal_reply_kind::DA1 &&
        da1_reply.wire_bytes == QByteArrayLiteral("\x1b[?61;21;22;28;32c"),
        "DA1 advertises horizontal scrolling, ANSI color, rectangles and macros without sixel when cell size is unknown");
    ok &= check(da2_reply.kind == term::Terminal_reply_kind::DA2 &&
        da2_reply.wire_bytes == QByteArrayLiteral("\x1b[>0;0;0c"),
        "DA2 reply");
    ok &= check(decrqm_reply.kind == term::Terminal_reply_kind::DECRQM &&
        decrqm_reply.wire_bytes == QByteArrayLiteral("\x1b[?6;2$y"),
        "DECRQM origin reset reply");
    ok &= check(snapshot_valid(model, 40U), "reply mixed snapshot validates");

    model = make_model(4, 5);
    result = model.ingest(QByteArrayLiteral("\x1b[2;4r\x1b[?6h\x1b[1;2H\x1b[6n"));
    const std::vector<term::Terminal_reply> origin_replies = replies_in(result);
    ok &= check(origin_replies.size() == 1U, "origin DSR emits one reply");
    ok &= check(reply_at(origin_replies, 0U).wire_bytes == QByteArrayLiteral("\x1b[1;2R"),
        "origin DSR reports region-relative row");
    ok &= check(snapshot_valid(model, 43U), "origin DSR snapshot validates");

    model = make_model(7, 13);
    model.ingest(QByteArrayLiteral("abc"));
    result = model.ingest(QByteArrayLiteral("\x1b[18t"));
    ok &= check(diagnostic_count(result) == 0, "text-area size query has no diagnostics");
    const std::vector<term::Terminal_reply> text_area_size_replies = replies_in(result);
    ok &= check(text_area_size_replies.size() == 1U,
        "text-area size query emits one reply");
    const term::Terminal_reply& text_area_size_reply =
        reply_at(text_area_size_replies, 0U);
    ok &= check(text_area_size_reply.kind == term::Terminal_reply_kind::TEXT_AREA_SIZE &&
        text_area_size_reply.wire_bytes == QByteArrayLiteral("\x1b[8;7;13t"),
        "text-area size query reports configured grid");
    ok &= check(text_area_size_reply.source_sequence == QStringLiteral("CSI 18 t"),
        "text-area size query reply source");
    ok &= check(model.row_text(0) == QStringLiteral("abc"),
        "text-area size query does not mutate screen text");
    ok &= dirty_rows_equal(result, {}, "text-area size query has no dirty rows");
    ok &= check(!result.viewport_changed,
        "text-area size query does not move viewport");

    result  = model.ingest(QByteArrayLiteral("\x1b[8;5;9t"));
    ok     &= check(diagnostic_count(result) == 0,
        "text-area resize request has no diagnostics");
    ok     &= check(replies_in(result).empty(),
        "text-area resize request emits no terminal reply");
    const std::vector<term::Parser_notification> text_area_resize_notifications =
        notifications_in(result);
    ok &= check(text_area_resize_notifications.size() == 1U,
        "text-area resize request emits one notification");
    if (!text_area_resize_notifications.empty()) {
        const term::Parser_notification& notification =
            text_area_resize_notifications.front();
        ok &= check(notification.kind ==
            term::Parser_notification_kind::TEXT_AREA_RESIZE_REQUESTED &&
            notification.rows == 5 &&
            notification.columns == 9,
            "text-area resize request carries requested grid");
    }
    ok &= check(model.grid_size().rows == 5 && model.grid_size().columns == 9,
        "text-area resize request applies requested grid");
    ok &= dirty_rows_equal(result, row_range(5),
        "text-area resize request dirties resized visible rows");
    ok &= check(result.backing_deltas.size() == 2U &&
            active_grid_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::ACTIVE_GRID_RESIZED,
                term::Terminal_buffer_id::PRIMARY,
                term::terminal_grid_size_t{7, 13},
                term::terminal_grid_size_t{5, 9}) &&
            active_grid_backing_delta_matches(
                result.backing_deltas[1],
                term::Terminal_backing_delta_kind::COLUMN_REFLOWED,
                term::Terminal_buffer_id::PRIMARY,
                term::terminal_grid_size_t{7, 13},
                term::terminal_grid_size_t{5, 9}),
        "text-area resize request records active-grid resize and column-reflow deltas");

    term::Terminal_screen_model checkpoint_model = make_model(4, 20);
    struct resize_stream_capture_t
    {
        std::vector<term::terminal_screen_model_resize_transition_t> transitions;
        std::vector<term::terminal_screen_model_text_area_resize_request_t> requests;
        std::vector<char> events;
    } resize_stream;
    term::terminal_screen_model_trailing_changes_t trailing;
    const term::terminal_screen_model_resize_transition_sink_t resize_transition_sink{
        &resize_stream,
        [](void* context, const term::terminal_screen_model_resize_transition_t& transition) {
            auto& capture = *static_cast<resize_stream_capture_t*>(context);
            capture.transitions.push_back(transition);
            capture.events.push_back('C');
        },
        73U,
        &trailing,
        [](void* context,
            const term::terminal_screen_model_text_area_resize_request_t& request)
        {
            auto& capture = *static_cast<resize_stream_capture_t*>(context);
            capture.requests.push_back(request);
            capture.events.push_back('R');
        },
    };
    checkpoint_model.ingest(
        QByteArrayLiteral("\x1b[8;2;20t\x1b[8;4;20t"),
        &resize_transition_sink);
    const std::vector<term::terminal_screen_model_resize_transition_t>& resize_transitions =
        resize_stream.transitions;
    ok &= check(resize_transitions.size() == 2U &&
            resize_transitions[0].sequence == 73U &&
            resize_transitions[0].ordinal == 1U &&
            term::grid_sizes_match(
                resize_transitions[0].grid_size_before,
                term::terminal_grid_size_t{4, 20}) &&
            term::grid_sizes_match(
                resize_transitions[0].grid_size_after,
                term::terminal_grid_size_t{2, 20}) &&
            resize_transitions[1].sequence == 73U &&
            resize_transitions[1].ordinal == 2U &&
            term::grid_sizes_match(
                resize_transitions[1].grid_size_before,
                term::terminal_grid_size_t{2, 20}) &&
            term::grid_sizes_match(
                resize_transitions[1].grid_size_after,
                term::terminal_grid_size_t{4, 20}),
        "one ingest checkpoints both accepted resize transitions in order");
    ok &= check(resize_transitions.size() == 2U &&
            resize_transitions[0].result.grid_reflow_changed &&
            resize_transitions[0].result.backing_deltas.size() == 1U &&
            resize_transitions[1].result.grid_reflow_changed &&
            resize_transitions[1].result.backing_deltas.size() == 1U,
        "each checkpoint carries its transition-local model result");
    ok &= check(resize_stream.requests.size() == 2U &&
            resize_stream.requests[0].ordinal == 1U &&
            resize_stream.requests[0].model_grid_changed &&
            term::grid_sizes_match(
                resize_stream.requests[0].grid_size,
                term::terminal_grid_size_t{2, 20}) &&
            resize_stream.requests[1].ordinal == 2U &&
            resize_stream.requests[1].model_grid_changed &&
            term::grid_sizes_match(
                resize_stream.requests[1].grid_size,
                term::terminal_grid_size_t{4, 20}) &&
            resize_stream.events == std::vector<char>{'C', 'R', 'C', 'R'},
        "changed text-area requests follow their ordered model checkpoints");

    const std::size_t accepted_transition_count = resize_transitions.size();
    checkpoint_model.ingest(
        QByteArrayLiteral("\x1b[8;4;20t\x1b[8;4097;20t\x1b[14t"),
        &resize_transition_sink);
    ok &= check(resize_transitions.size() == accepted_transition_count,
        "same-grid, invalid, and unsupported requests emit no changed-grid checkpoint");
    ok &= check(resize_stream.requests.size() == 3U &&
            resize_stream.requests.back().ordinal == 1U &&
            !resize_stream.requests.back().model_grid_changed &&
            term::grid_sizes_match(
                resize_stream.requests.back().grid_size,
                term::terminal_grid_size_t{4, 20}),
        "same-grid request emits one request-boundary event while invalid forms emit none");

    resize_stream.transitions.clear();
    resize_stream.requests.clear();
    resize_stream.events.clear();
    checkpoint_model.ingest(
        QByteArrayLiteral("\x1b[8;4;20t\x1b[8;3;20t"),
        &resize_transition_sink);
    ok &= check(resize_stream.transitions.size() == 1U &&
            resize_stream.requests.size() == 2U &&
            resize_stream.requests[0].ordinal == 1U &&
            !resize_stream.requests[0].model_grid_changed &&
            resize_stream.requests[1].ordinal == 2U &&
            resize_stream.requests[1].model_grid_changed &&
            resize_stream.events == std::vector<char>{'R', 'C', 'R'},
        "same-grid request is consumed before a later changed-grid checkpoint in one ingest");

    resize_stream.transitions.clear();
    result = checkpoint_model.ingest(
        QByteArrayLiteral("\x1b[?2026hbefore\x1b[8;5;20tafter"), &resize_transition_sink);
    ok &= check(resize_stream.transitions.size() == 1U &&
            resize_stream.transitions.front().result.terminal_content_changed &&
            resize_stream.transitions.front().result.grid_reflow_changed &&
            !resize_stream.transitions.front().result.dirty_rows_have_stable_mutation_identity,
        "the resize checkpoint includes synchronized mutations before the transition");
    ok &= check(result.dirty_rows.empty() && trailing.terminal_content_changed &&
            !trailing.grid_reflow_changed && !trailing.mode_state_changed,
        "mutations after resize remain hidden and are reported separately from the checkpoint");
    result = checkpoint_model.ingest(QByteArrayLiteral("\x1b[?2026l"), &resize_transition_sink);
    ok &= dirty_rows_equal(result, row_range(5), "release publishes the resized region");

    result  = model.ingest(QByteArrayLiteral("\x1b[8;4097;9t"));
    ok     &= check(diagnostic_count(result) == 1,
        "oversized text-area resize request emits a diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "oversized text-area resize request is unsupported");
    ok     &= check(notifications_in(result).empty(),
        "oversized text-area resize request emits no notification");
    ok     &= check(model.grid_size().rows == 5 && model.grid_size().columns == 9,
        "oversized text-area resize request leaves grid unchanged");

    model   = make_model(2, 4);
    result  = model.ingest(QByteArrayLiteral("aa\x1b[8;3;5t\x1b[3;5HZ"));
    ok     &= check(diagnostic_count(result) == 0,
        "inline text-area resize sequence has no diagnostics");
    ok     &= check(model.grid_size().rows == 3 && model.grid_size().columns == 5,
        "inline text-area resize updates grid before following output");
    ok     &= check(model.row_text(2) == QStringLiteral("    Z"),
        "inline text-area resize interprets following cursor address in resized grid");
    ok     &= check(result.backing_deltas.size() == 2U &&
            active_grid_backing_delta_matches(
                result.backing_deltas[0],
                term::Terminal_backing_delta_kind::ACTIVE_GRID_RESIZED,
                term::Terminal_buffer_id::PRIMARY,
                term::terminal_grid_size_t{2, 4},
                term::terminal_grid_size_t{3, 5}) &&
            active_grid_backing_delta_matches(
                result.backing_deltas[1],
                term::Terminal_backing_delta_kind::COLUMN_REFLOWED,
                term::Terminal_buffer_id::PRIMARY,
                term::terminal_grid_size_t{2, 4},
                term::terminal_grid_size_t{3, 5}),
        "inline text-area resize records active-grid resize and column-reflow deltas");
    ok     &= check(snapshot_valid(model, 44U),
        "inline text-area resize snapshot validates");

    result = model.ingest(QByteArrayLiteral("\x1b[14t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI 14 t without a cell pixel size is an unsupported lowercase t query");

    result = model.ingest(QByteArrayLiteral("\x1b[19t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI 19 t is an unsupported lowercase t query");

    result = model.ingest(QByteArrayLiteral("\x1b[22;0t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI 22;0 t is an unsupported lowercase t subcommand");

    result = model.ingest(QByteArrayLiteral("\x1b[18:1t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::MALFORMED_INPUT,
        "CSI 18:1 t is malformed for lowercase t");

    result = model.ingest(QByteArrayLiteral("\x1b[?18t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI ?18 t is an unsupported private lowercase t query");

    result = model.ingest(QByteArrayLiteral("\x1b[>18t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI >18 t is an unsupported private lowercase t query");

    result = model.ingest(QByteArrayLiteral("\x1b[18#t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "CSI 18 # t is an unsupported intermediate lowercase t query");

    result = model.ingest(QByteArrayLiteral("\x1b[t"));
    check_rejected_csi_t_query(
        result,
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "bare CSI t is an unsupported lowercase t query");

    model = make_model(3, 4);
    model.resize(term::terminal_grid_size_t{9, 11});
    result = model.ingest(QByteArrayLiteral("\x1b[18t"));
    ok &= check(diagnostic_count(result) == 0,
        "resized text-area size query has no diagnostics");
    const std::vector<term::Terminal_reply> resized_text_area_size_replies =
        replies_in(result);
    ok &= check(resized_text_area_size_replies.size() == 1U,
        "resized text-area size query emits one reply");
    const term::Terminal_reply& resized_text_area_size_reply =
        reply_at(resized_text_area_size_replies, 0U);
    ok &= check(resized_text_area_size_reply.kind == term::Terminal_reply_kind::TEXT_AREA_SIZE &&
        resized_text_area_size_reply.wire_bytes == QByteArrayLiteral("\x1b[8;9;11t"),
        "resized text-area size query reports post-resize grid");

    model   = make_model(2, 5);
    result  = model.ingest(QByteArrayLiteral("\x1b[2;4H\x1b" "7\x1b[1;1HA\x1b" "8B"));
    ok     &= check(diagnostic_count(result) == 0, "ESC save/restore has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("A"), "restore leaves home write");
    ok     &= check(model.row_text(1) == QStringLiteral("   B"), "restore writes saved cursor");
    ok     &= check(snapshot_valid(model, 41U), "ESC restore snapshot validates");

    model   = make_model(2, 5);
    result  = model.ingest(QByteArrayLiteral("\x1b[2;4H\x1b[s\x1b[1;1HA\x1b[uB"));
    ok     &= check(diagnostic_count(result) == 0, "CSI save/restore has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("A"), "CSI restore leaves home write");
    ok     &= check(model.row_text(1) == QStringLiteral("   B"), "CSI restore writes saved cursor");
    ok     &= check(snapshot_valid(model, 42U), "CSI restore snapshot validates");

    return ok;
}

// The veto lives in the parser branch, so it is pinned at the model layer where
// the decision is made, not only through the host suites above it.
bool test_text_area_resize_policy_gates_the_request()
{
    bool ok = true;

    term::Terminal_screen_model_config config;
    config.grid_size               = term::terminal_grid_size_t{7, 13};
    config.scrollback_limit        = 16;
    config.tab_width               = 4;
    config.text_area_resize_policy = term::Terminal_text_area_resize_policy::DISABLED;
    term::Terminal_screen_model model(config);

    term::Terminal_screen_model_result result = model.ingest(QByteArrayLiteral("\x1b[8;5;9t"));
    ok &= check(model.grid_size().rows == 7 && model.grid_size().columns == 13,
        "disabled text-area resize policy keeps the configured grid");
    ok &= check(notifications_in(result).empty(),
        "disabled text-area resize policy emits no resize notification");
    ok &= check(replies_in(result).empty(),
        "disabled text-area resize policy emits no terminal reply");
    ok &= check(diagnostic_count(result) == 1,
        "disabled text-area resize policy records one diagnostic");

    // The sequence is ignored, not fatal: parsing continues from the next byte.
    result = model.ingest(QByteArrayLiteral("ok"));
    ok &= check(model.row_text(0) == QStringLiteral("ok"),
        "disabled text-area resize policy keeps interpreting following output");

    // Handing geometry back re-enables the request on the same model.
    model.set_text_area_resize_policy(
        term::Terminal_text_area_resize_policy::APPLICATION_CONTROLLED);
    result = model.ingest(QByteArrayLiteral("\x1b[8;5;9t"));
    ok &= check(model.grid_size().rows == 5 && model.grid_size().columns == 9,
        "application-controlled text-area resize policy applies the requested grid");
    ok &= check(notifications_in(result).size() == 1U,
        "application-controlled text-area resize policy emits one resize notification");

    return ok;
}

// xterm ctlseqs: CSI 14 t reports the text area as CSI 4 ; height ; width t and
// CSI 16 t reports one character cell as CSI 6 ; height ; width t, in pixels.
bool test_pixel_size_reports_follow_cell_pixel_size()
{
    bool ok = true;

    const auto check_reply = [&](
        const term::Terminal_reply& reply,
        term::Terminal_reply_kind   kind,
        const QByteArray&           wire_bytes,
        const QString&              source_sequence,
        const char*                 label) {
        ok &= check(reply.kind == kind &&
            reply.wire_bytes == wire_bytes &&
            reply.source_sequence == source_sequence,
            label);
    };
    const auto check_unsupported = [&](
        const term::Terminal_screen_model_result& result,
        const char*                               label) {
        ok &= check(replies_in(result).empty() &&
            diagnostic_count(result) == 1 &&
            first_diagnostic(result).code ==
                term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
            label);
    };

    term::Terminal_screen_model_config config;
    config.grid_size        = term::terminal_grid_size_t{7, 13};
    config.scrollback_limit = 16;
    config.tab_width        = 4;
    config.cell_pixel_size  = term::terminal_cell_pixel_size_t{9, 18};
    term::Terminal_screen_model model(config);

    model.ingest(QByteArrayLiteral("abc"));
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[14t\x1b[16t"));
    ok &= check(diagnostic_count(result) == 0, "pixel size reports have no diagnostics");
    std::vector<term::Terminal_reply> replies = replies_in(result);
    ok &= check(replies.size() == 2U, "each pixel size query emits one reply");
    check_reply(
        reply_at(replies, 0U),
        term::Terminal_reply_kind::TEXT_AREA_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[4;126;117t"),
        QStringLiteral("CSI 14 t"),
        "CSI 14 t reports rows and columns times the cell pixel size");
    check_reply(
        reply_at(replies, 1U),
        term::Terminal_reply_kind::CELL_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[6;18;9t"),
        QStringLiteral("CSI 16 t"),
        "CSI 16 t reports the cell pixel height and width");
    ok &= check(model.row_text(0) == QStringLiteral("abc"),
        "pixel size queries do not mutate screen text");
    ok &= dirty_rows_equal(result, {}, "pixel size queries have no dirty rows");

    model.resize(term::terminal_grid_size_t{9, 11});
    result  = model.ingest(QByteArrayLiteral("\x1b[14t\x1b[16t"));
    replies = replies_in(result);
    ok &= check(replies.size() == 2U, "pixel size queries reply after a grid resize");
    check_reply(
        reply_at(replies, 0U),
        term::Terminal_reply_kind::TEXT_AREA_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[4;162;99t"),
        QStringLiteral("CSI 14 t"),
        "CSI 14 t follows the resized grid");
    check_reply(
        reply_at(replies, 1U),
        term::Terminal_reply_kind::CELL_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[6;18;9t"),
        QStringLiteral("CSI 16 t"),
        "CSI 16 t keeps the cell across a grid resize");

    model.set_cell_pixel_size({10, 20});
    result  = model.ingest(QByteArrayLiteral("\x1b[14t\x1b[16t"));
    replies = replies_in(result);
    ok &= check(replies.size() == 2U, "pixel size queries reply after a cell change");
    check_reply(
        reply_at(replies, 0U),
        term::Terminal_reply_kind::TEXT_AREA_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[4;180;110t"),
        QStringLiteral("CSI 14 t"),
        "CSI 14 t follows the changed cell");
    check_reply(
        reply_at(replies, 1U),
        term::Terminal_reply_kind::CELL_PIXEL_SIZE,
        QByteArrayLiteral("\x1b[6;20;10t"),
        QStringLiteral("CSI 16 t"),
        "CSI 16 t follows the changed cell");
    ok &= check(model.grid_size().rows == 9 && model.grid_size().columns == 11,
        "a cell change leaves the grid alone");

    check_unsupported(
        model.ingest(QByteArrayLiteral("\x1b[14;2t")),
        "CSI 14 ; 2 t window pixel size stays unsupported");
    check_unsupported(
        model.ingest(QByteArrayLiteral("\x1b[15t")),
        "CSI 15 t screen pixel size stays unsupported");
    replies = replies_in(model.ingest(QByteArrayLiteral("\x1b[18t")));
    ok &= check(replies.size() == 1U &&
        reply_at(replies, 0U).wire_bytes == QByteArrayLiteral("\x1b[8;9;11t"),
        "CSI 18 t still reports the grid in cells");

    term::Terminal_screen_model unknown_cell_model = make_model(7, 13);
    check_unsupported(
        unknown_cell_model.ingest(QByteArrayLiteral("\x1b[14t")),
        "CSI 14 t without a cell pixel size is unsupported");
    check_unsupported(
        unknown_cell_model.ingest(QByteArrayLiteral("\x1b[16t")),
        "CSI 16 t without a cell pixel size is unsupported");

    return ok;
}

// DA1 advertises sixel graphics as attribute 4 of class 61 (owner decision D3;
// attribute 4 per xterm ctlseqs). XTSMGRAPHICS follows xterm ctlseqs: CSI ? Pi ;
// Pa ; Pv S is answered with CSI ? Pi ; Ps ; Pv S, Ps 0 success, 1 error in Pi,
// 2 error in Pa, 3 failure, the geometry as width ; height, and a failure when
// graphics are not configured, which here means no cell pixel size. The
// geometry fits both the text area and the decoded-size cap (anchor A2, owner
// decision D4). Reset, set and maximum over values nothing can change are the
// product decisions of the csi-xtsmgraphics matrix row.
bool test_sixel_capability_replies()
{
    bool ok = true;

    const auto check_replies = [&](
        const term::Terminal_screen_model_result& result,
        const std::vector<QByteArray>&            expected,
        const char*                               label) {
        const std::vector<term::Terminal_reply> replies = replies_in(result);
        bool matches = diagnostic_count(result) == 0 && replies.size() == expected.size();
        for (std::size_t i = 0; matches && i < replies.size(); ++i) {
            matches = replies[i].wire_bytes == expected[i];
        }
        ok &= check(matches, label);
    };

    term::Terminal_screen_model_config config;
    config.grid_size        = term::terminal_grid_size_t{24, 80};
    config.scrollback_limit = 16;
    config.tab_width        = 4;
    config.cell_pixel_size  = term::terminal_cell_pixel_size_t{10, 20};
    term::Terminal_screen_model model(config);
    model.ingest(QByteArrayLiteral("top"));

    check_replies(
        model.ingest(QByteArrayLiteral("\x1b[c")),
        {QByteArrayLiteral("\x1b[?61;4;21;22;28;32c")},
        "DA1 advertises sixel, horizontal scrolling, ANSI color, rectangles and macros with a cell pixel size");

    term::Terminal_screen_model_result result = model.ingest(QByteArrayLiteral(
        "\x1b[?1;1;0S\x1b[?1;2;0S\x1b[?1;3;256S\x1b[?1;3;16S\x1b[?1;4;0S"));
    check_replies(
        result,
        {
            QByteArrayLiteral("\x1b[?1;0;256S"),
            QByteArrayLiteral("\x1b[?1;0;256S"),
            QByteArrayLiteral("\x1b[?1;0;256S"),
            QByteArrayLiteral("\x1b[?1;3S"),
            QByteArrayLiteral("\x1b[?1;0;256S"),
        },
        "color registers: read, reset, set to the count in effect, another set fails, maximum");
    const std::vector<term::Terminal_reply> register_replies = replies_in(result);
    ok &= check(!register_replies.empty() &&
            register_replies.front().kind == term::Terminal_reply_kind::GRAPHICS_ATTRIBUTE &&
            register_replies.front().source_sequence == QStringLiteral("XTSMGRAPHICS"),
        "XTSMGRAPHICS replies are graphics attribute replies");

    check_replies(
        model.ingest(QByteArrayLiteral(
            "\x1b[?2;1;0S\x1b[?2;2;0S\x1b[?2;3;800;480S\x1b[?2;3;640;480S\x1b[?2;4;0S\x1b[?2;1S")),
        {
            QByteArrayLiteral("\x1b[?2;0;800;480S"),
            QByteArrayLiteral("\x1b[?2;0;800;480S"),
            QByteArrayLiteral("\x1b[?2;0;800;480S"),
            QByteArrayLiteral("\x1b[?2;3S"),
            QByteArrayLiteral("\x1b[?2;0;800;480S"),
            QByteArrayLiteral("\x1b[?2;0;800;480S"),
        },
        "the text area in pixels: read, reset, equal set, another set fails, maximum, omitted Pv");

    check_replies(
        model.ingest(QByteArrayLiteral("\x1b[?3;1;0S\x1b[?4;1;0S\x1b[?S\x1b[?1;5;0S\x1b[?2S")),
        {
            QByteArrayLiteral("\x1b[?3;1S"),
            QByteArrayLiteral("\x1b[?4;1S"),
            QByteArrayLiteral("\x1b[?0;1S"),
            QByteArrayLiteral("\x1b[?1;2S"),
            QByteArrayLiteral("\x1b[?2;2S"),
        },
        "ReGIS and unknown items are errors in Pi, unknown actions errors in Pa");

    ok &= check(model.row_text(0) == QStringLiteral("top") && model.scrollback_size() == 0,
        "XTSMGRAPHICS never scrolls like SU");

    model.resize(term::terminal_grid_size_t{10, 40});
    check_replies(
        model.ingest(QByteArrayLiteral("\x1b[?2;1;0S")),
        {QByteArrayLiteral("\x1b[?2;0;400;200S")},
        "the sixel geometry follows a grid resize");
    model.set_cell_pixel_size({9, 18});
    check_replies(
        model.ingest(QByteArrayLiteral("\x1b[?2;1;0S")),
        {QByteArrayLiteral("\x1b[?2;0;360;180S")},
        "the sixel geometry follows a cell change");

    // At the smallest ring the cap is 131072 bytes, 32768 pixels, and the 800 x
    // 480 text area holds 384000: the geometry shrinks to fit the cap.
    model.resize(term::terminal_grid_size_t{24, 80});
    model.set_cell_pixel_size({10, 20});
    model.set_retained_history_capacity_bytes(term::k_terminal_min_retained_history_capacity_bytes);
    result = model.ingest(QByteArrayLiteral("\x1b[?2;1;0S\x1b[?2;4;0S"));
    const std::vector<term::Terminal_reply> capped_replies = replies_in(result);
    ok &= check(capped_replies.size() == 2U &&
            capped_replies[0].wire_bytes == capped_replies[1].wire_bytes,
        "the maximum geometry is the geometry read");
    if (!capped_replies.empty()) {
        const QByteArray& wire_bytes = capped_replies[0].wire_bytes;
        const QList<QByteArray> fields =
            wire_bytes.mid(3, wire_bytes.size() - 4).split(';');
        const qint64 width  = fields.size() == 4 ? fields[2].toLongLong() : 0;
        const qint64 height = fields.size() == 4 ? fields[3].toLongLong() : 0;
        ok &= check(wire_bytes.startsWith(QByteArrayLiteral("\x1b[?2;0;")) &&
                width  > 0 && width  <= 800 &&
                height > 0 && height <= 480 &&
                width * height * 4 <= 131072,
            "the capped geometry fits both the text area and the decoded-size cap");
        // The fit keeps the text area's shape, as csi-xtsmgraphics states.
        ok &= check(wire_bytes == QByteArrayLiteral("\x1b[?2;0;233;140S"),
            "the capped geometry keeps the text area's shape");
    }

    term::Terminal_screen_model unknown_cell_model = make_model(4, 5);
    check_replies(
        unknown_cell_model.ingest(QByteArrayLiteral(
            "\x1b[c\x1b[?1;1;0S\x1b[?2;1;0S\x1b[?2;7;0S\x1b[?3;1;0S")),
        {
            QByteArrayLiteral("\x1b[?61;21;22;28;32c"),
            QByteArrayLiteral("\x1b[?1;3S"),
            QByteArrayLiteral("\x1b[?2;3S"),
            QByteArrayLiteral("\x1b[?2;2S"),
            QByteArrayLiteral("\x1b[?3;1S"),
        },
        "without a cell pixel size DA1 advertises ANSI color, omits sixel and the graphics items fail");

    for (const QByteArray& malformed : {
        QByteArrayLiteral("\x1b[?2;1;0;0;0S"),
        QByteArrayLiteral("\x1b[?2:1;1S"),
    })
    {
        result = model.ingest(malformed);
        ok &= check(replies_in(result).empty() &&
                diagnostic_count(result) == 1 &&
                first_diagnostic(result).code == term::Parser_diagnostic_code::MALFORMED_INPUT,
            "XTSMGRAPHICS with more than four parameters or sub-parameters is malformed");
    }

    return ok;
}

// The session's backend-output prescan and this model's control-sequence
// dispatch both classify CSI 8 t through this one function. Pinning it directly
// is what keeps the two from drifting apart about which byte run is a request.
bool test_text_area_resize_request_status_classifier()
{
    bool ok = true;

    const auto classify = [](
        QByteArrayView                parameter_bytes,
        term::terminal_grid_size_t&   grid_size) {
        std::vector<term::Sgr_parameter_group> groups;
        if (!term::parse_sgr_parameter_groups(parameter_bytes, groups)) {
            return term::Terminal_text_area_resize_request_status::MALFORMED;
        }
        return term::terminal_text_area_resize_request_status(groups, grid_size);
    };

    using Status = term::Terminal_text_area_resize_request_status;
    term::terminal_grid_size_t grid_size;

    ok &= check(classify(QByteArrayLiteral(""), grid_size)      == Status::NOT_REQUESTED,
        "empty parameters are not a text-area resize request");
    ok &= check(classify(QByteArrayLiteral("8"), grid_size)     == Status::NOT_REQUESTED,
        "bare mode 8 is not a text-area resize request");
    ok &= check(classify(QByteArrayLiteral("8;3"), grid_size)   == Status::NOT_REQUESTED,
        "mode 8 without a column parameter is not a text-area resize request");
    ok &= check(classify(QByteArrayLiteral("18"), grid_size)    == Status::NOT_REQUESTED,
        "the text-area size query is not a text-area resize request");
    ok &= check(classify(QByteArrayLiteral("2;3;5"), grid_size) == Status::NOT_REQUESTED,
        "a three-parameter window operation other than 8 is not a resize request");

    // An unreadable mode parameter cannot name the resize form, so the caller
    // keeps ownership of the diagnostic: the model re-reads parameter 0 and
    // reports it malformed, the session prescan simply declines to arm.
    ok &= check(classify(QByteArrayLiteral("8:1;3;5"), grid_size) == Status::NOT_REQUESTED,
        "a colon-subdivided mode parameter is not a text-area resize request");

    ok &= check(classify(QByteArrayLiteral("8;0;5"), grid_size)    == Status::UNSUPPORTED,
        "a zero row count is unsupported");
    ok &= check(classify(QByteArrayLiteral("8;3;0"), grid_size)    == Status::UNSUPPORTED,
        "a zero column count is unsupported");
    ok &= check(classify(QByteArrayLiteral("8;4097;9"), grid_size) == Status::UNSUPPORTED,
        "a row count past the model bound is unsupported");

    grid_size = term::terminal_grid_size_t{};
    ok &= check(classify(QByteArrayLiteral("8;3;5"), grid_size) == Status::SUPPORTED,
        "a well-formed in-bounds request is supported");
    ok &= check(grid_size.rows == 3 && grid_size.columns == 5,
        "a supported request carries the requested grid out");

    // A multi-atom rows group cannot reach the model dispatch, which pre-filters
    // through parse_simple_csi_parameter_groups, but it can reach this shared
    // classifier from any caller that parses groups directly.
    std::vector<term::Sgr_parameter_group> groups;
    ok &= check(term::parse_sgr_parameter_groups(QByteArrayLiteral("8;3:1;5"), groups),
        "a colon-subdivided row parameter parses into groups");
    ok &= check(
        term::terminal_text_area_resize_request_status(groups, grid_size) == Status::MALFORMED,
        "a colon-subdivided row parameter is malformed");

    return ok;
}


bool test_row_movement_severs_soft_wrap_neighbors()
{
    bool ok = true;
    const std::array<QByteArray, 4> mutations = {
        QByteArrayLiteral("\x1b[2;1H\x1b[M"),
        QByteArrayLiteral("\x1b[2;1H\x1b[L"),
        QByteArrayLiteral("\x1b[2;3r\x1b[S"),
        QByteArrayLiteral("\x1b[2;3r\x1b[T"),
    };
    for (const auto& mutation : mutations) {
        auto model = make_model(3, 4, 8);
        model.ingest(QByteArrayLiteral("abcdef\r\ngh"));
        model.ingest(mutation);
        model.resize({3, 8});
        ok &= check(model.row_text(0).trimmed() == QStringLiteral("abcd"),
            "replacing a soft continuation never joins its predecessor to an unrelated row");
    }
    auto outgoing = make_model(4, 4, 8);
    outgoing.ingest(QByteArrayLiteral("abcdefghij"));
    outgoing.ingest(QByteArrayLiteral("\x1b[1;2r\x1b[T"));
    outgoing.resize({4, 8});
    ok &= check(outgoing.row_text(1).trimmed() == QStringLiteral("abcd") &&
            outgoing.row_text(2).trimmed() == QStringLiteral("ij"),
        "region scroll severs the moved row from its discarded continuation");
    return ok;
}

bool test_resize_wrap_boundaries_cursor_and_history()
{
    bool ok = true;
    auto soft = make_model(5, 8, 16);
    soft.ingest(QByteArrayLiteral("abcdefghij\r\nP>"));
    soft.resize({3, 4});
    ok &= check(soft.scrollback_size() == 1 &&
            soft.row_text(0).trimmed() == QStringLiteral("efgh") &&
            soft.row_text(1).trimmed() == QStringLiteral("ij") &&
            soft.row_text(2).trimmed() == QStringLiteral("P>"),
        "narrow resize archives only the prefix needed to keep the prompt visible");
    const auto metadata = soft.retained_row_record_metadata_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(metadata.has_value() && metadata->source_width == 4 &&
            metadata->wrap_state == term::Terminal_retained_row_wrap_state::SOFT_WRAP,
        "resize-created history seals its new width and continuing boundary");
    soft.resize({5, 8});
    ok &= check(soft.scrollback_size() == 1 &&
            soft.row_text(0).trimmed() == QStringLiteral("efghij") &&
            soft.row_text(1).trimmed() == QStringLiteral("P>"),
        "reflow stops at the active/history boundary and growth never pulls history");

    auto hard = make_model(5, 4, 8);
    hard.ingest(QByteArrayLiteral("abcd\r\nefgh\r\nP>"));
    hard.resize({5, 8});
    ok &= check(hard.row_text(0).trimmed() == QStringLiteral("abcd") &&
            hard.row_text(1).trimmed() == QStringLiteral("efgh") &&
            hard.cursor_position().row == 2,
        "full-width hard lines do not become soft wraps during resize");

    auto pending = make_model(3, 4, 8);
    pending.ingest(QByteArrayLiteral("abcd"));
    pending.resize({3, 8});
    pending.ingest(QByteArrayLiteral("e"));
    ok &= check(pending.row_text(0).trimmed() == QStringLiteral("abcde"),
        "widening maps the pending-wrap endpoint after the former margin cell");
    pending.resize({3, 4});
    pending.ingest(QByteArrayLiteral("f"));
    ok &= check(pending.row_text(1).trimmed() == QStringLiteral("ef"),
        "narrowing preserves the insertion point after reflowed text");

    auto saved = make_model(5, 8, 8);
    saved.ingest(QByteArrayLiteral("abcdefghij\x1b" "7klmno"));
    saved.resize({5, 5});
    saved.ingest(QByteArrayLiteral("\x1b" "8X"));
    ok &= check(saved.row_text(2).trimmed() == QStringLiteral("Xlmno"),
        "saved cursor follows its logical offset through a primary reflow");

    auto wide = make_model(5, 5, 8);
    wide.ingest(QByteArrayLiteral("abcd") + bytes_from_hex("e7958c") + QByteArrayLiteral("e"));
    wide.resize({5, 8});
    ok &= check(wide.row_text(0).trimmed() == QString::fromUtf8("abcd\xe7\x95\x8c" "e"),
        "wide wrap padding is not inserted into the reflowed logical line");
    const auto snapshot = wide.render_snapshot(request_for_model(wide, 110U));
    ok &= check(term::validate_render_snapshot(snapshot).status == term::Terminal_render_snapshot_status::OK,
        "reflow preserves valid wide-cell geometry");
    return ok;
}

// VT420 DECVSSM and DECSLRM define a rectangular scrolling region. Whole-row
// history cannot receive a partially scrolled row, and outside columns stay.
bool test_horizontal_margins_and_rectangular_scroll()
{
    bool ok = true;
    auto model = make_model(4, 8);
    model.ingest(QByteArrayLiteral(
        "abcdefgh\x1b[2;1Hijklmnop\x1b[3;1Hqrstuvwx\x1b[4;1HyzABCDEF"));

    auto result = model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[2;6s\x1b[S"));
    ok &= check(diagnostic_count(result) == 0,
        "DECVSSM, DECSLRM and SU are recognized");
    ok &= check(model.row_text(0) == QStringLiteral("ajklmngh") &&
            model.row_text(1) == QStringLiteral("irstuvop") &&
            model.row_text(2) == QStringLiteral("qzABCDwx") &&
            model.row_text(3) == QStringLiteral("y     EF"),
        "SU shifts only the selected columns and blanks their exposed row");
    ok &= check(model.scrollback_size() == 0,
        "rectangular top-row scroll does not append a partial row to history");
    ok &= check(snapshot_valid(model, 150U),
        "rectangular SU retains a valid render snapshot");

    result = model.ingest(QByteArrayLiteral("\x1b[T"));
    ok &= check(diagnostic_count(result) == 0,
        "rectangular SD is recognized");
    ok &= check(model.row_text(0) == QStringLiteral("a     gh") &&
            model.row_text(1) == QStringLiteral("ijklmnop") &&
            model.row_text(2) == QStringLiteral("qrstuvwx") &&
            model.row_text(3) == QStringLiteral("yzABCDEF"),
        "SD preserves outside columns and moves only the selected rectangle");

    result = model.ingest(QByteArrayLiteral("\x1b[?69l\x1b[S"));
    ok &= check(diagnostic_count(result) == 0 && model.scrollback_size() == 1,
        "disabling DECVSSM restores full-width scrolling and history");

    auto wrapped = make_model(2, 8);
    wrapped.ingest(QByteArrayLiteral(
        "abcdefgh\x1b[2;1Hijklmnop\x1b[?69h\x1b[2;6s"
        "\x1b[2;6HXZ"));
    const std::string wrapped_rows = wrapped.row_text(0).toStdString() + " / " +
        wrapped.row_text(1).toStdString();
    ok &= check(wrapped.row_text(0) == QStringLiteral("ajklmXgh") &&
            wrapped.row_text(1) == QStringLiteral("iZ    op") &&
            wrapped.scrollback_size() == 0,
        "wrapping at the bottom scrolls only the margin rectangle without history: " +
            wrapped_rows);
    return ok;
}

bool test_horizontal_margin_editing_and_cursor()
{
    bool ok = true;
    auto model = make_model(3, 8);
    model.ingest(QByteArrayLiteral(
        "abcdefgh\x1b[2;1Hijklmnop\x1b[3;1Hqrstuvwx"
        "\x1b[?69h\x1b[2;6s\x1b[2;3H"));
    auto result = model.ingest(QByteArrayLiteral("\x1b[1'}"));
    ok &= check(diagnostic_count(result) == 0,
        "DECIC column insertion is recognized");
    ok &= check(model.row_text(0) == QStringLiteral("ab cdegh") &&
            model.row_text(1) == QStringLiteral("ij klmop") &&
            model.row_text(2) == QStringLiteral("qr stuwx"),
        "DECIC inserts in each row of the scrolling region without moving outer columns");

    result = model.ingest(QByteArrayLiteral("\x1b[1'~"));
    ok &= check(diagnostic_count(result) == 0,
        "DECDC column deletion is recognized");
    ok &= check(model.row_text(0) == QStringLiteral("abcde gh") &&
            model.row_text(1) == QStringLiteral("ijklm op") &&
            model.row_text(2) == QStringLiteral("qrstu wx"),
        "DECDC shifts each selected row left and blanks at the right margin");

    model.ingest(QByteArrayLiteral("\x1b[1@"));
    ok &= check(model.row_text(0) == QStringLiteral("abcde gh") &&
            model.row_text(1) == QStringLiteral("ij klmop") &&
            model.row_text(2) == QStringLiteral("qrstu wx"),
        "ICH confines its shift to the right margin on the cursor row");
    model.ingest(QByteArrayLiteral("\x1b[1P"));
    ok &= check(model.row_text(1) == QStringLiteral("ijklm op"),
        "DCH restores the cursor row without changing outside columns");

    model.ingest(QByteArrayLiteral("\x1b[1;2H\x1b[D"));
    ok &= check(model.cursor_position().column == 0,
        "CUB may cross the left margin when DECOM is reset");
    model.ingest(QByteArrayLiteral("\x1b[1;6H\x1b[3C"));
    ok &= check(model.cursor_position().column == 7,
        "CUF may cross the right margin when DECOM is reset");

    model.ingest(QByteArrayLiteral("\x1b[?6h\x1b[1;1H"));
    ok &= check(model.cursor_position().row == 0 &&
            model.cursor_position().column == 1,
        "DECOM makes CUP column one relative to the left margin");
    model.ingest(QByteArrayLiteral("\x1b[1;99H"));
    ok &= check(model.cursor_position().column == 5,
        "DECOM clamps CUP to the right margin");

    model.ingest(QByteArrayLiteral("\x1b[1;1H\x1b" "6"));
    ok &= check(model.cursor_position().column == 1 &&
            model.row_text(0) == QStringLiteral("a bcdegh"),
        "DECBI at the left margin shifts the selected columns right");
    model.ingest(QByteArrayLiteral("\x1b[1;5H\x1b" "9"));
    ok &= check(model.cursor_position().column == 5 &&
            model.row_text(0) == QStringLiteral("abcde gh"),
        "DECFI at the right margin shifts the selected columns left");
    ok &= check(snapshot_valid(model, 151U),
        "column editing retains a valid render snapshot");
    return ok;
}

// Independently authored for xterm-409-reference, util.c InsertChar/DeleteChar:
// horizontal admission ignores DECSTBM; suppressed ICH clears pending wrap,
// while suppressed DCH preserves it. Patch #316 corrects the manual exclusion.
// https://invisible-island.net/xterm/xterm.log.html#xterm_316
bool test_character_edits_outside_vertical_margins()
{
    struct character_edit_case_t
    {
        char        final_byte;
        const char* full_width_result;
        const char* margin_result;
    };
    constexpr character_edit_case_t cases[] = {
        {'@', "a bcdefg", "a bcdegh"},
        {'P', "acdefgh",  "acdef gh"},
    };

    bool ok = true;
    for (const auto& test : cases) {
        for (const bool horizontal_margins : {false, true}) {
            for (const int row : {0, 3}) {
                auto model = make_model(4, 8);
                model.ingest(QByteArrayLiteral(
                    "abcdefgh\x1b[2;1H22222222\x1b[3;1H33333333\x1b[4;1Habcdefgh"
                    "\x1b[2;3r"));
                if (horizontal_margins) {
                    model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[2;6s"));
                }
                const QByteArray position = QByteArrayLiteral("\x1b[") +
                    QByteArray::number(row + 1) + QByteArrayLiteral(";2H");
                const auto result = model.ingest(position + QByteArrayLiteral("\x1b[1") + test.final_byte);
                const QString expected = QString::fromLatin1(
                    horizontal_margins ? test.margin_result : test.full_width_result);
                ok &= check(diagnostic_count(result) == 0 && model.row_text(row) == expected,
                    "ICH and DCH edit header/footer rows within their horizontal bounds");
                ok &= check(model.row_text(1) == QStringLiteral("22222222") &&
                        model.row_text(2) == QStringLiteral("33333333") &&
                        model.row_text(3 - row) == QStringLiteral("abcdefgh"),
                    "character edits outside vertical margins leave every other row unchanged");
                ok &= check(model.cursor_position().row == row && model.cursor_position().column == 1,
                    "character edits do not move the cursor");
                ok &= check(snapshot_valid(model, 158U),
                    "character edits outside vertical margins preserve valid cell geometry");
            }
        }

        for (const int column : {0, 7}) {
            auto outside = make_model(4, 8);
            outside.ingest(QByteArrayLiteral(
                "abcdefgh\x1b[2;3r\x1b[?69h\x1b[2;6s"));
            outside.ingest(QByteArrayLiteral("\x1b[1;") + QByteArray::number(column + 1) +
                QByteArrayLiteral("H\x1b[1") + test.final_byte);
            ok &= check(outside.row_text(0) == QStringLiteral("abcdefgh"),
                "horizontal margins still suppress character edits outside their columns");
        }

        auto pending_inside = make_model(4, 8);
        pending_inside.ingest(QByteArrayLiteral("\x1b[2;3r\x1b[1;8HZ"));
        pending_inside.ingest(QByteArrayLiteral("\x1b[1") + test.final_byte + 'X');
        ok &= check(pending_inside.row_text(0) == QStringLiteral("       X") &&
                pending_inside.row_text(1).isEmpty() && pending_inside.cursor_position().row == 0,
            "character edits above the scrolling region clear a pending wrap");
    }

    auto insert_outside = make_model(4, 8);
    insert_outside.ingest(QByteArrayLiteral(
        "\x1b[2;3r\x1b[?69h\x1b[2;6s\x1b[1;8HZ\x1b[1@X"));
    ok &= check(insert_outside.row_text(0) == QStringLiteral("       X") &&
            insert_outside.row_text(1).isEmpty() && insert_outside.cursor_position().row == 0,
        "ICH outside horizontal margins clears pending wrap without shifting cells");

    auto delete_outside = make_model(4, 8);
    delete_outside.ingest(QByteArrayLiteral(
        "\x1b[2;3r\x1b[?69h\x1b[2;6s\x1b[1;8HZ\x1b[1PX"));
    ok &= check(delete_outside.row_text(0) == QStringLiteral("       Z") &&
            delete_outside.row_text(1) == QStringLiteral(" X") && delete_outside.cursor_position().row == 1,
        "DCH outside horizontal margins preserves pending wrap");
    return ok;
}

bool test_horizontal_margin_wrap_and_reset()
{
    bool ok = true;
    for (const int left : {0, 3}) {
        const QByteArray margins = QByteArrayLiteral("\x1b[?69h\x1b[") +
            QByteArray::number(left + 1) + QByteArrayLiteral(";6s");
        const QByteArray rows = QByteArrayLiteral(
            "aaaaaaaaaa\r\nbbbbbbbbbb\r\ncccccccccc");
        auto next_line_at_bottom = make_model(3, 10);
        next_line_at_bottom.ingest(rows + margins +
            QByteArrayLiteral("\x1b[3;8H\x1b" "E" "X"));
        const QString expected_nel = left == 0
            ? QStringLiteral("Xccccccccc") : QStringLiteral("cccXcccccc");
        ok &= check(next_line_at_bottom.row_text(0) == QStringLiteral("aaaaaaaaaa") &&
                next_line_at_bottom.row_text(1) == QStringLiteral("bbbbbbbbbb") &&
                next_line_at_bottom.row_text(2) == expected_nel &&
                next_line_at_bottom.scrollback_size() == 0,
            "NEL from right of the margin on its bottom row leaves the rectangle alone");

        auto wrap_at_bottom = make_model(3, 10);
        wrap_at_bottom.ingest(rows + margins + QByteArrayLiteral("\x1b[3;8HXYZW"));
        const QString expected_wrap = left == 0
            ? QStringLiteral("WccccccXYZ") : QStringLiteral("cccWcccXYZ");
        ok &= check(wrap_at_bottom.row_text(0) == QStringLiteral("aaaaaaaaaa") &&
                wrap_at_bottom.row_text(1) == QStringLiteral("bbbbbbbbbb") &&
                wrap_at_bottom.row_text(2) == expected_wrap &&
                wrap_at_bottom.scrollback_size() == 0,
            "autowrap from right of the margin on its bottom row leaves the rectangle alone");
    }

    auto outside_wrap_reflow = make_model(3, 10);
    outside_wrap_reflow.ingest(QByteArrayLiteral(
        "\x1b[?69h\x1b[4;6s\x1b[2;1Habc\x1b[1;8HXYZW"));
    outside_wrap_reflow.ingest(QByteArrayLiteral("\x1b[?69l"));
    outside_wrap_reflow.resize({3, 20});
    ok &= check(!outside_wrap_reflow.row_text(0).contains(QStringLiteral("abc")) &&
            outside_wrap_reflow.row_text(1).contains(QStringLiteral("abcW")),
        "a wrap into an interior left margin does not splice unrelated cells into reflow");

    auto outside_left = make_model(3, 10);
    outside_left.ingest(QByteArrayLiteral(
        "\x1b[?69h\x1b[4;6s\x1b[1;1HABCDEFGHIJ"));
    ok &= check(outside_left.row_text(0) == QStringLiteral("ABCDEF") &&
            outside_left.row_text(1) == QStringLiteral("   GHI") &&
            outside_left.row_text(2) == QStringLiteral("   J"),
        "writing left of the margin wraps at the independent right edge");

    auto outside_right = make_model(3, 10);
    outside_right.ingest(QByteArrayLiteral(
        "\x1b[?69h\x1b[4;6s\x1b[3;8H\rX"));
    ok &= check(outside_right.row_text(2) == QStringLiteral("   X") &&
            outside_right.cursor_position().column == 4,
        "CR from right of the margin returns to its independent left edge on the last row");

    auto next_line = make_model(3, 10);
    next_line.ingest(QByteArrayLiteral(
        "\x1b[?69h\x1b[4;6s\x1b[1;8H\x1b" "E" "X"));
    ok &= check(next_line.row_text(1) == QStringLiteral("   X"),
        "NEL from right of the margin starts the next row at its left edge");

    auto model = make_model(3, 8);
    auto result = model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[2;5s\x1b[?6hABCDZ"));
    ok &= check(diagnostic_count(result) == 0,
        "horizontal-margin text and origin mode are recognized");
    ok &= check(model.row_text(0) == QStringLiteral(" ABCD") &&
            model.row_text(1) == QStringLiteral(" Z") &&
            model.cursor_position().column == 2,
        "text wraps from the right margin to the left margin on the next row");
    model.ingest(QByteArrayLiteral("\x1b[s\x1b[1;1H!"));
    ok &= check(model.cursor_position().column == 1,
        "CSI s resets margins while mode 69 is enabled and homes at the DECOM origin");
    model.ingest(QByteArrayLiteral("\x1b[?69l\x1b[?6l\x1b[2;4H\x1b[s\x1b[3;7H\x1b[u"));
    ok &= check(model.cursor_position().row == 1 &&
            model.cursor_position().column == 3,
        "CSI s and CSI u retain cursor save and restore when mode 69 is disabled");
    result = model.ingest(QByteArrayLiteral("\x1b[?69$p"));
    const auto mode_replies = replies_in(result);
    ok &= check(mode_replies.size() == 1U &&
            reply_at(mode_replies, 0U).wire_bytes == QByteArrayLiteral("\x1b[?69;2$y"),
        "DECRQM reports horizontal margin mode reset");

    model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[3;6s\x1b[?6h"));
    result = model.ingest(QByteArrayLiteral("\x1b[?69$p"));
    const auto set_replies = replies_in(result);
    ok &= check(set_replies.size() == 1U &&
            reply_at(set_replies, 0U).wire_bytes == QByteArrayLiteral("\x1b[?69;1$y"),
        "DECRQM reports horizontal margin mode set");
    model.resize({3, 10});
    result = model.ingest(QByteArrayLiteral("\x1b[?69$p"));
    const auto resized_replies = replies_in(result);
    ok &= check(resized_replies.size() == 1U &&
            reply_at(resized_replies, 0U).wire_bytes == QByteArrayLiteral("\x1b[?69;1$y"),
        "resize keeps horizontal margin mode set");
    model.ingest(QByteArrayLiteral("\x1b[?6h\x1b[1;1H"));
    ok &= check(model.cursor_position().column == 0 &&
            snapshot_valid(model, 152U),
        "resize restores full-width margins for DECOM addressing");

    model.ingest(QByteArrayLiteral("\x1b[2;6s\x1b[?1049h\x1b[3;7s\x1b[?69l\x1b[?1049l"));
    model.ingest(QByteArrayLiteral("\x1b[?69h\x1b[?6h\x1b[1;1H"));
    ok &= check(model.cursor_position().column == 0,
        "resetting mode 69 on the alternate screen restores the primary margins too");
    return ok;
}

bool test_horizontal_margin_wide_cell_boundary()
{
    bool ok = true;
    auto model = make_model(2, 8);
    model.ingest(QByteArray("\xe7\x95\x8c\x1b[2;2HA\x1b[?69h\x1b[2;5s\x1b[S"));
    ok &= check(snapshot_valid(model, 153U),
        "rectangular scrolling repairs a wide glyph crossed by the left margin");
    const QString wide_row = snapshot_row_text(
        model.render_snapshot(request_for_model(model, 154U)), 0);
    ok &= check(wide_row.startsWith(QStringLiteral(" A")),
        "moving an inner cell preserves it and clears the damaged outer wide glyph: " +
            wide_row.toStdString() + " / model=" + model.row_text(0).toStdString() +
            " / source=" + model.row_text(1).toStdString());

    auto combining = make_model(2, 8);
    combining.ingest(QByteArrayLiteral(
        "abcdefgh\x1b[?69h\x1b[2;5s\x1b[1;2H\xcc\x81"));
    ok &= check(combining.row_text(0) == QStringLiteral("abcdefgh"),
        "combining text at the left margin does not modify the outside cell");

    for (const QByteArray& edit : {
        QByteArrayLiteral("\x1b[1'}"),
        QByteArrayLiteral("\x1b[1'~")})
    {
        auto columns = make_model(2, 8);
        columns.ingest(QByteArray("ab\xe7\x95\x8c" "efgh\x1b[2;1H"
            "ab\xe7\x95\x8c" "efgh\x1b[?69h\x1b[2;7s\x1b[1;4H") + edit);
        const auto snapshot = columns.render_snapshot(request_for_model(columns, 155U));
        ok &= check(term::validate_render_snapshot(snapshot).status ==
                term::Terminal_render_snapshot_status::OK &&
                !snapshot_row_text(snapshot, 0).contains(QString::fromUtf8("\xe7\x95\x8c")) &&
                snapshot_row_text(snapshot, 0).endsWith(QChar(u'h')),
            "DEC column editing clears a wide glyph split at its edit boundary");
    }

    const std::array<QByteArray, 3> right_boundary_deletes{
        QByteArrayLiteral("\x1b[P"),
        QByteArrayLiteral("\x1b['~"),
        QByteArrayLiteral("\x1b" "9")};
    for (std::size_t edit_index = 0; edit_index < right_boundary_deletes.size(); ++edit_index) {
        auto columns = make_model(2, 8);
        columns.ingest(QByteArray("abcde\xe7\x95\x8c" "h\x1b[?69h\x1b[2;6s"
            "\x1b[1;") + QByteArray::number(edit_index == 2U ? 6 : 2) +
            QByteArrayLiteral("H") + right_boundary_deletes[edit_index]);
        ok &= check(snapshot_valid(columns, 156U) &&
                !columns.row_text(0).contains(QString::fromUtf8("\xe7\x95\x8c")) &&
                columns.row_text(0).endsWith(QChar(u'h')),
            "deleting at a right-margin wide glyph preserves complete cells and outside text");
    }

    for (const QByteArray& edit : {
        QByteArrayLiteral("\x1b[@"),
        QByteArrayLiteral("\x1b['}"),
        QByteArrayLiteral("\x1b" "6")})
    {
        auto columns = make_model(2, 8);
        columns.ingest(QByteArray("abcde\xe7\x95\x8c" "h\x1b[?69h\x1b[2;6s"
            "\x1b[1;2H") + edit);
        ok &= check(snapshot_valid(columns, 158U) &&
                !columns.row_text(0).contains(QString::fromUtf8("\xe7\x95\x8c")) &&
                columns.row_text(0).endsWith(QChar(u'h')),
            "inserting at a right-margin wide glyph preserves complete cells and outside text");
    }

    auto historical = make_model(2, 8, 8);
    historical.ingest(QByteArray("abcde\xe7\x95\x8c" "h\x1b[?69h\x1b[2;6s"
        "\x1b[1;2H\x1b[@\x1b[?69l\x1b[S"));
    const auto retained = historical.retained_history_row_cells_for_testing(
        term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(historical.scrollback_size() == 1 && retained.has_value() &&
            retained->size() == 8U && (*retained)[7].text == QStringLiteral("h") &&
            snapshot_valid(historical, 159U),
        "a column-edited wide-glyph row stays valid after moving into history");

    for (const QByteArray& edit : {
        QByteArrayLiteral("\x1b[@"),
        QByteArrayLiteral("\x1b[P"),
        QByteArrayLiteral("\x1b['}"),
        QByteArrayLiteral("\x1b['~")})
    {
        auto columns = make_model(2, 8);
        columns.ingest(QByteArray("a\xe7\x95\x8c" "cdefg\x1b[?69h\x1b[3;7s"
            "\x1b[1;5H") + edit);
        ok &= check(snapshot_valid(columns, 157U) &&
                columns.row_text(0).startsWith(QString::fromUtf8("a\xe7\x95\x8c")),
            "an interior column edit preserves a wide glyph across the untouched left margin");
    }
    return ok;
}

bool test_cmd_wrapped_output_resize_trace()
{
    auto model = make_model(12, 40, 32);
    const QByteArray digits("012345678901234567890123456789012345678901234567890123456789");
    // Captured from native cmd.exe through the shipped ConPTY runtime. OSC
    // title updates are omitted; all cursor and text operations are retained.
    model.ingest(QByteArrayLiteral("\r\nPROMPT>\x1b[2;8Hecho ") + digits +
        QByteArrayLiteral("\x1b[3;33H\x1b[3;33H\r\n") + digits +
        QByteArrayLiteral("\r\n\r\nPROMPT>"));
    bool ok = check(model.cursor_position().row == 6 &&
            model.row_text(6).trimmed() == QStringLiteral("PROMPT>"),
        "native cmd trace establishes its prompt below wrapped output");
    model.resize({12, 60});
    ok &= check(model.cursor_position().row == 5 &&
            model.row_text(5).trimmed() == QStringLiteral("PROMPT>"),
        "widening reflows output and moves the prompt with the native cursor");
    ok &= check(model.row_text(3) == QString::fromLatin1(digits),
        "widening preserves all cells of the wrapped output line");
    model.ingest(QByteArrayLiteral("\x1b[6;8Hhello\x1b[6;13H"));
    ok &= check(model.row_text(5).trimmed() == QStringLiteral("PROMPT>hello") &&
            model.cursor_position().row == 5 && model.cursor_position().column == 12,
        "native input after resize writes beside its prompt");
    model.resize({4, 60});
    model.ingest(QByteArrayLiteral("\x1b[4;8H\x1b[J\x1b[4;8Hhello\x1b[4;13H"));
    ok &= check(model.row_text(3).trimmed() == QStringLiteral("PROMPT>hello"),
        "height shrink retains the prompt instead of truncating the bottom rows");
    model.resize({12, 60});
    ok &= check(model.row_text(3).trimmed() == QStringLiteral("PROMPT>hello"),
        "height growth keeps the native cursor row rather than pulling history");
    return ok;
}

bool test_dec_rectangular_editing()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(4, 6);
    model.ingest(QByteArrayLiteral(
        "ABCDEF\x1b[2;1HGHIJKL\x1b[3;1HMNOPQR\x1b[4;2H"));
    const term::terminal_grid_position_t cursor = model.cursor_position();

    auto result = model.ingest(QByteArrayLiteral("\x1b[1;2;2;3;1;2;4;1$v"));
    ok &= check(diagnostic_count(result) == 0, "DECCRA accepts eight parameters");
    ok &= check(model.row_text(1) == QStringLiteral("GHIBCL") &&
            model.row_text(2) == QStringLiteral("MNOHIR"),
        "DECCRA copies a two-row rectangle without disturbing adjacent cells");
    ok &= check(model.cursor_position() == cursor,
        "DECCRA leaves the active cursor unchanged");

    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;4;1;1;3;1$v"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("ABABCD"),
        "overlapping DECCRA reads the entire source before writing");

    model.ingest(QByteArrayLiteral("\x1b[1;1H\x1b[32m"
        "\x1b]8;;https://rect.example\x1b\\R\x1b]8;;\x1b\\\x1b[0m"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1;1;4;6;1$v"));
    const auto copy_snapshot = model.render_snapshot(request_for_model(model, 115U));
    const auto& source_cell = cell_at(copy_snapshot, 0, 0);
    const auto& copied_cell = cell_at(copy_snapshot, 3, 5);
    ok &= check(diagnostic_count(result) == 0 &&
            copied_cell.text == source_cell.text &&
            copied_cell.hyperlink_id == source_cell.hyperlink_id &&
            copied_cell.hyperlink_id != term::k_no_terminal_hyperlink_id &&
            copied_cell.style_id == source_cell.style_id,
        "DECCRA carries source character, visual style and hyperlink identity");
    const term::terminal_grid_position_t fill_cursor = model.cursor_position();

    result = model.ingest(QByteArrayLiteral("\x1b[35;2;2;3;4$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(1) == QStringLiteral("G###CL") &&
            model.row_text(2) == QStringLiteral("M###IR"),
        "DECFRA fills an inclusive rectangle with its decimal character");
    result = model.ingest(QByteArrayLiteral("\x1b[2;2;3;4$z"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(1) == QStringLiteral("G   CL") &&
            model.row_text(2) == QStringLiteral("M   IR"),
        "DECERA erases the selected cells while preserving the remainder");
    ok &= check(model.cursor_position() == fill_cursor,
        "fill and erase rectangles do not move the cursor");

    result = model.ingest(QByteArrayLiteral("\x1b[3;3;2;4$z"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(1) == QStringLiteral("G   CL"),
        "a reversed rectangle is ignored");
    result = model.ingest(QByteArrayLiteral("\x1b[65;1;1;1;1$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0).startsWith(QStringLiteral("A")),
        "DECFRA writes the requested printable character");

    model = make_model(4, 6);
    model.ingest(QByteArrayLiteral("\x1b[2;3r\x1b[?6h"));
    result = model.ingest(QByteArrayLiteral("\x1b[70;1;1;2;2$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0).isEmpty() &&
            model.row_text(1) == QStringLiteral("FF") &&
            model.row_text(2) == QStringLiteral("FF") &&
            model.row_text(3).isEmpty(),
        "DECOM makes rectangle row coordinates relative to the scroll region");

    model = make_model(1, 6);
    model.ingest(QByteArrayLiteral("\x1b[31m\x1b[1\"qP\x1b[0\"qU"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;2${"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("P"),
        "DECSERA keeps DECSCA-protected cells and erases unprotected cells");
    const auto selective_snapshot = model.render_snapshot(request_for_model(model, 116U));
    const auto& erased_style = selective_snapshot.styles[
        static_cast<std::size_t>(cell_at(selective_snapshot, 0, 1).style_id)];
    ok &= check(erased_style.foreground.kind ==
            term::Terminal_color_ref_kind::PALETTE_INDEX &&
            erased_style.foreground.palette_index == 1U,
        "DECSERA retains the visual attributes of an erased cell");
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1$z"));
    ok &= check(diagnostic_count(result) == 0 && model.row_text(0).isEmpty(),
        "DECERA also erases protected cells");

    model = make_model(2, 5);
    model.ingest(QByteArrayLiteral("\x1b[31mABCD\x1b[2;1HEFGH"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;2;2;3;1$r"));
    const auto stream_snapshot = model.render_snapshot(request_for_model(model, 111U));
    const auto& first_style = stream_snapshot.styles[
        static_cast<std::size_t>(cell_at(stream_snapshot, 0, 0).style_id)];
    const auto& second_style = stream_snapshot.styles[
        static_cast<std::size_t>(cell_at(stream_snapshot, 0, 1).style_id)];
    const auto& last_style = stream_snapshot.styles[
        static_cast<std::size_t>(cell_at(stream_snapshot, 1, 3).style_id)];
    const auto bold = term::terminal_style_attribute_mask(
        term::Terminal_style_attribute::BOLD);
    ok &= check(diagnostic_count(result) == 0 &&
            (first_style.attributes & bold) == 0U &&
            (second_style.attributes & bold) != 0U &&
            (last_style.attributes & bold) == 0U &&
            second_style.foreground.kind == term::Terminal_color_ref_kind::PALETTE_INDEX,
        "DECCARA default stream extent changes visual attributes and keeps color");

    result = model.ingest(QByteArrayLiteral("\x1b[2*x\x1b[1;2;2;3;1$t"));
    const auto rectangle_snapshot = model.render_snapshot(request_for_model(model, 112U));
    const auto& rectangle_style = rectangle_snapshot.styles[
        static_cast<std::size_t>(cell_at(rectangle_snapshot, 0, 1).style_id)];
    const auto& outside_style = rectangle_snapshot.styles[
        static_cast<std::size_t>(cell_at(rectangle_snapshot, 0, 3).style_id)];
    ok &= check(diagnostic_count(result) == 0 &&
            (rectangle_style.attributes & bold) == 0U &&
            (outside_style.attributes & bold) != 0U,
        "DECSACE rectangle extent restricts DECRARA to selected columns");
    ok &= check(snapshot_valid(model, 113U),
        "rectangle attribute edits keep the render snapshot valid");

    model = make_model(2, 8);
    model.ingest(QByteArrayLiteral(
        "ABCDEFGH\x1b[2;1Habcdefgh\x1b[?69h\x1b[3;6s\x1b[?6h"));
    // VT420 DECSACE 1 selects the stream between its endpoints. DECCARA
    // does not confine that stream to the page's horizontal margins.
    result = model.ingest(QByteArrayLiteral("\x1b[1*x\x1b[1;2;2;2;1$r"));
    const auto margin_stream_snapshot = model.render_snapshot(request_for_model(model, 113U));
    bool margin_stream_extent = true;
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 8; ++column) {
            const auto& style = margin_stream_snapshot.styles[
                static_cast<std::size_t>(cell_at(margin_stream_snapshot, row, column).style_id)];
            const bool expected_bold = row == 0 ? column >= 3 : column <= 3;
            margin_stream_extent &= ((style.attributes & bold) != 0U) == expected_bold;
        }
    }
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("ABCDEFGH") &&
            model.row_text(1) == QStringLiteral("abcdefgh") &&
            margin_stream_extent,
        "DECSACE stream crosses both DECLRMM margins after DECOM-relative endpoints");

    model = make_model(2, 5);
    model.ingest(QByteArrayLiteral("A") + bytes_from_hex("e7958c") +
        QByteArrayLiteral("B"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;2;1;3;1;2;1;1$v"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(1).startsWith(QString::fromUtf8(bytes_from_hex("e7958c"))) &&
            snapshot_valid(model, 114U),
        "DECCRA preserves a complete wide glyph and valid continuation geometry");

    model = make_model(2, 6, 8);
    model.ingest(QByteArrayLiteral("\x1b[1\"qP") + bytes_from_hex("e7958c") +
        QByteArrayLiteral("\x1b[32;1;5;1;5$x\x1b[0\"q\x1b[2;1HNEXT\x1b[2;1H\n"));
    const auto retained = model.retained_history_row_cells_for_testing(
        term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(model.scrollback_size() == 1 && retained.has_value() &&
            retained->size() == 6U &&
            (*retained)[0].protected_cell &&
            (*retained)[1].protected_cell &&
            (*retained)[2].protected_cell &&
            (*retained)[4].protected_cell &&
            (*retained)[4].text == QStringLiteral(" "),
        "DECSCA protection survives live history encoding, including wide and blank cells");
    model.resize({2, 8});
    const auto retained_after_resize = model.retained_history_row_cells_for_testing(
        term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(retained_after_resize.has_value() &&
            (*retained_after_resize)[1].protected_cell &&
            (*retained_after_resize)[2].protected_cell &&
            (*retained_after_resize)[4].protected_cell,
        "retained history protection is unchanged by active-grid resize");

    model = make_model(3, 3);
    model.ingest(QByteArrayLiteral("\x1b[1\"qA") + bytes_from_hex("e7958c") +
        QByteArrayLiteral("BC\x1b[0\"q"));
    model.resize({3, 7});
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;5${"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("A") +
                QString::fromUtf8(bytes_from_hex("e7958c")) + QStringLiteral("BC") &&
            snapshot_valid(model, 117U),
        "protected soft-wrapped text survives flatten-and-rewrap selective erase");

    model = make_model(2, 1);
    model.ingest(QByteArrayLiteral("\x1b[1\"q") + bytes_from_hex("e7958c") +
        QByteArrayLiteral("\x1b[0\"q"));
    model.resize({2, 3});
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;2${"));
    const auto clipped_snapshot = model.render_snapshot(request_for_model(model, 118U));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QString::fromUtf8(bytes_from_hex("e7958c")) &&
            cell_at(clipped_snapshot, 0, 1).wide_continuation &&
            snapshot_valid(model, 119U),
        "clipped protected wide glyph synthesizes a protected continuation during reflow");

    return ok;
}

bool test_dec_rectangular_editing_boundaries()
{
    bool ok = true;
    const QByteArray wide = bytes_from_hex("e7958c");

    for (int source_column : {2, 3}) {
        term::Terminal_screen_model model = make_model(2, 6);
        model.ingest(QByteArrayLiteral("A") + wide + QByteArrayLiteral("BCD\x1b[2;1Huvwxyz"));
        const QByteArray copy = QByteArrayLiteral("\x1b[1;") +
            QByteArray::number(source_column) + QByteArrayLiteral(";1;") +
            QByteArray::number(source_column) + QByteArrayLiteral(";1;2;2;1$v");
        const auto result = model.ingest(copy);
        ok &= check(diagnostic_count(result) == 0 &&
                model.row_text(1) == QStringLiteral("u wxyz") &&
                snapshot_valid(model, 118U + static_cast<std::uint64_t>(source_column)),
            "DECCRA clips a split source wide glyph without changing cells outside the destination");

        bool scrolled = true;
        try {
            model.ingest(QByteArrayLiteral("\x1b[2;1H\n\n"));
        }
        catch (const std::exception&) {
            scrolled = false;
        }
        ok &= check(scrolled && model.scrollback_size() == 2,
            "DECCRA split-wide destination encodes into retained history");
    }

    for (int character : {160, 173, 255}) {
        term::Terminal_screen_model model = make_model(2, 4);
        const QByteArray fill = QByteArrayLiteral("\x1b[") + QByteArray::number(character) +
            QByteArrayLiteral(";1;1;1;1$x");
        const auto result = model.ingest(fill);
        ok &= check(diagnostic_count(result) == 0 &&
                model.row_text(0) == (character == 173
                    ? QString{} : QString(QChar(static_cast<ushort>(character)))) &&
                snapshot_valid(model, 123U),
            "DECFRA accepts only single-column fill characters");

        bool scrolled = true;
        try {
            model.ingest(QByteArrayLiteral("\x1b[2;1H\n"));
        }
        catch (const std::exception&) {
            scrolled = false;
        }
        ok &= check(scrolled && model.scrollback_size() == 1,
            "DECFRA output encodes into retained history");
    }

    term::Terminal_screen_model model = make_model(2, 8);
    model.ingest(QByteArrayLiteral("abcdefgh\x1b[?69h\x1b[3;6s\x1b[?6h"));
    auto result = model.ingest(QByteArrayLiteral("\x1b[88;1;1;1;1$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("abXdefgh"),
        "DECOM and DECLRMM make rectangle columns relative to the left margin");
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1;1;1;2;1$v"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("abXXefgh"),
        "DECCRA destination column is relative to the left margin");
    result = model.ingest(QByteArrayLiteral("\x1b[89;1;99;1;99$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("abXXeYgh"),
        "origin-relative rectangle columns clamp at the right margin");
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1;1;1;99;1$v"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("abXXeXgh"),
        "origin-relative DECCRA destination clamps at the right margin");
    result = model.ingest(QByteArrayLiteral("\x1b[?6l\x1b[90;1;1;1;1$x"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("ZbXXeXgh"),
        "DECLRMM alone leaves rectangle columns page-relative");

    model = make_model(1, 4);
    model.ingest(QByteArrayLiteral("\x1b[1\"q\x1b" "7\x1b[0\"q\x1b" "8P"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1${"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("P"),
        "DECRC restores the DECSCA selective-erase attribute saved by DECSC");

    model = make_model(1, 4);
    model.ingest(QByteArrayLiteral("\x1b" "7\x1b[1\"q\x1b" "8P"));
    result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;1${"));
    ok &= check(diagnostic_count(result) == 0 && model.row_text(0).isEmpty(),
        "DECRC restores erasable character state saved before DECSCA protection");

    return ok;
}

bool test_dec_selective_rectangle_preserves_protected_soft_wrap()
{
    bool ok = true;
    auto model = make_model(2, 4);
    model.ingest(QByteArrayLiteral("\x1b[1\"qABCDEF\x1b[0\"q"));
    const auto result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;4${"));
    const bool cells_survive = diagnostic_count(result) == 0 &&
        model.row_text(0) == QStringLiteral("ABCD") &&
        model.row_text(1) == QStringLiteral("EF");
    model.resize({2, 8});
    ok &= check(cells_survive && model.row_text(0) == QStringLiteral("ABCDEF"),
        "DECSERA preserves a protected row's soft wrap when no cell is erased");

    const QByteArray wide = bytes_from_hex("e7958c");
    model = make_model(2, 4);
    model.ingest(QByteArrayLiteral("\x1b[1\"qABC") + wide +
        QByteArrayLiteral("\x1b[0\"q"));
    const std::uint64_t protected_generation = primary_retained_line_generation(model, 0);
    const auto protected_result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;4${"));
    const bool protected_content_unchanged = diagnostic_count(protected_result) == 0 &&
        model.row_text(0) == QStringLiteral("ABC") &&
        model.row_text(1) == QString::fromUtf8(wide) &&
        primary_retained_line_generation(model, 0) == protected_generation;
    ok &= check(protected_content_unchanged,
        "DECSERA leaves early-wrapped protected cell content and generation unchanged");
    model.resize({2, 8});
    ok &= check(model.row_text(0) == QStringLiteral("ABC") + QString::fromUtf8(wide),
        "DECSERA preserves an early wide-glyph soft wrap when its last cell is unchanged");

    model = make_model(2, 4);
    model.ingest(QByteArrayLiteral("\x1b[1\"qABC\x1b[0\"qX") + wide);
    const std::uint64_t erasable_generation = primary_retained_line_generation(model, 0);
    const auto erasable_result = model.ingest(QByteArrayLiteral("\x1b[1;1;1;4${"));
    const bool last_cell_erased = diagnostic_count(erasable_result) == 0 &&
        model.row_text(0) == QStringLiteral("ABC") &&
        model.row_text(1) == QString::fromUtf8(wide) &&
        primary_retained_line_generation(model, 0) > erasable_generation;
    ok &= check(last_cell_erased,
        "DECSERA removes a real last-column cell and advances its content generation");
    model.resize({2, 8});
    ok &= check(model.row_text(0) == QStringLiteral("ABC") &&
            model.row_text(1) == QString::fromUtf8(wide),
        "DECSERA breaks the soft wrap when the last column's content is erased");
    return ok;
}

bool test_rectangular_attribute_styled_blank_selection()
{
    bool ok = true;
    const auto check_attribute_edit = [&](const QByteArray& sequence) {
        term::Terminal_screen_model model = make_model(1, 5);
        model.ingest(QByteArrayLiteral("A\x1b[1;3HB"));
        const term::Terminal_selection_range range = {
            {0, 0}, {0, 3}, term::Terminal_selection_mode::NORMAL,
        };
        const auto before = model.selection_line_leases(
            term::Terminal_buffer_id::PRIMARY, range);
        const auto result = model.ingest(sequence);
        const auto after = model.selection_line_leases(
            term::Terminal_buffer_id::PRIMARY, range);
        const auto snapshot = model.render_snapshot(request_for_model(model, 124U));
        const term::Terminal_render_cell* styled_blank = cell_at_or_null(snapshot, 0, 1);
        ok &= check(diagnostic_count(result) == 0 &&
                styled_blank != nullptr &&
                styled_blank->text == QStringLiteral(" "),
            "rectangular attributes materialize an occupied styled blank");
        ok &= check(before.size() == 1U && after.size() == 1U &&
                after.front().history_handle.content_generation ==
                    before.front().history_handle.content_generation + 1U &&
                model.retained_line_lookup(
                    term::Terminal_buffer_id::PRIMARY,
                    before.front().history_handle).resolution_status ==
                    term::Terminal_history_resolution_status::CONTENT_GENERATION_MISMATCH,
            "rectangular attributes invalidate the prior selection lease when styling a blank");
    };
    check_attribute_edit(QByteArrayLiteral("\x1b[1;2;1;2;1$r"));
    check_attribute_edit(QByteArrayLiteral("\x1b[1;2;1;2;1$t"));
    return ok;
}

}

int main()
{
    bool ok = true;
    ok &= test_horizontal_margins_and_rectangular_scroll();
    ok &= test_horizontal_margin_editing_and_cursor();
    ok &= test_character_edits_outside_vertical_margins();
    ok &= test_horizontal_margin_wrap_and_reset();
    ok &= test_horizontal_margin_wide_cell_boundary();
    ok &= test_row_movement_severs_soft_wrap_neighbors();
    ok &= test_resize_wrap_boundaries_cursor_and_history();
    ok &= test_cmd_wrapped_output_resize_trace();
    ok &= test_dec_rectangular_editing();
    ok &= test_dec_rectangular_editing_boundaries();
    ok &= test_dec_selective_rectangle_preserves_protected_soft_wrap();
    ok &= test_rectangular_attribute_styled_blank_selection();
    ok &= test_cursor_addressing_and_split_csi();
    ok &= test_scrollback_growth_observer_seam();
    ok &= test_repaint_recovery_shift_helper_matches_policy();
    ok &= test_repaint_recovery_shift_helper_ignores_only_unchanged_blank_tail();
    ok &= test_primary_repaint_recovery_accepts_distinct_shift();
    ok &= test_primary_repaint_recovery_accepts_anchored_footer_continuation();
    ok &= test_selection_attachment_follows_multiple_successors_in_one_ingest();
    ok &= test_primary_repaint_recovery_preserves_successors_above_unchanged_blank_tail();
    ok &= test_primary_repaint_recovery_preserves_row_content_stamps();
    ok &= test_primary_repaint_recovery_recovers_blank_separator_row();
    ok &= test_primary_repaint_recovery_preserves_styled_blank_separator_row();
    ok &= test_primary_repaint_recovery_recovers_blank_separator_row_with_rewritten_tail();
    ok &= test_primary_repaint_recovery_selection_proof_matrix();
    ok &= test_model_selection_attachment_resolver_matrix();
    ok &= test_model_selection_attachment_resolver_row_eviction();
    for (const int viewport_rows : {16, 32}) {
        ok &= test_primary_repaint_recovery_suppresses_broad_blank_layout_repaint(viewport_rows);
    }
    for (const int viewport_rows : {52, 104}) {
        ok &= test_primary_repaint_recovery_suppresses_broad_graphic_repaint(viewport_rows);
    }
    ok &= test_flat_ring_retained_record_producer_contract();
    ok &= test_flat_ring_recovery_shared_producer_boundary();
    ok &= test_flat_ring_resize_projects_retained_history_without_mutation();
    ok &= test_flat_ring_retained_hyperlink_metadata_authority();
    ok &= test_primary_repaint_recovery_suppresses_false_positives();
    ok &= test_primary_repaint_recovery_toggle_cancels_candidate();
    ok &= test_ed3_cancels_active_primary_repaint_recovery_candidate();
    ok &= test_ed3_clears_scrollback_after_resize_repaint_visible_clear();
    ok &= test_erase_operations_and_wide_damage();
    ok &= test_scroll_region_and_origin_mode();
    ok &= test_retained_history_storage_is_lazy();
    ok &= test_retained_history_minimum_byte_capacity_exact_evictions();
    ok &= test_top_anchored_scroll_region_appends_scrollback();
    ok &= test_alternate_top_anchored_scroll_region_does_not_append_scrollback();
    ok &= test_escape_index_controls();
    ok &= test_scroll_region_history_insert_after_reverse_index();
    ok &= test_scroll_region_zero_bottom_defaults_to_screen_bottom();
    ok &= test_scroll_up_down_sequences();
    ok &= test_counted_scroll_preserves_row_identity_and_history();
    ok &= test_scroll_sequences_preserve_pending_wrap();
    ok &= test_blank_fill_operations_use_current_style();
    ok &= test_insert_delete_lines_cells_and_tabs();
    ok &= test_tab_stops_survive_resize();
    ok &= test_tab_stops_survive_hidden_columns();
    ok &= test_line_edits_home_cursor_within_margins();
    ok &= test_retained_line_provenance_lifecycle();
    ok &= test_recovery_disabled_non_scroll_sources_do_not_grow_retained_history();
    ok &= test_recovery_disabled_chunk_split_invariance_for_non_scroll_sources();
    ok &= test_recovery_disabled_scrollback_limit_changes_do_not_grow_retained_history();
    ok &= test_retained_line_content_generation_mutations();
    ok &= test_replies_and_cursor_save_restore();
    ok &= test_text_area_resize_policy_gates_the_request();
    ok &= test_pixel_size_reports_follow_cell_pixel_size();
    ok &= test_sixel_capability_replies();
    ok &= test_text_area_resize_request_status_classifier();
    return ok ? 0 : 1;
}
