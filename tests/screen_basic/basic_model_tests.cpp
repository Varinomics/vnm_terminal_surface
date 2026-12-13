#include "vnm_terminal/internal/terminal_screen_model.h"
#include "vnm_terminal/internal/qsg_terminal_render_frame.h"
#include "helpers/test_check.h"

#include <QByteArray>
#include <QColor>
#include <QSizeF>
#include <QString>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <variant>
#include <vector>

namespace term = vnm_terminal::internal;

namespace {

using vnm_terminal::test_helpers::check;

[[noreturn]] void fail_required_value(const char* message)
{
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

QByteArray bytes_from_hex(const char* hex)
{
    return QByteArray::fromHex(hex);
}

QByteArray repeated_bytes(const QByteArray& unit, int count)
{
    QByteArray bytes;
    bytes.reserve(unit.size() * count);
    for (int index = 0; index < count; ++index) {
        bytes += unit;
    }
    return bytes;
}

const term::Terminal_render_cell& snapshot_cell_at_index(
    const term::Terminal_render_snapshot&  snapshot,
    std::size_t                            index)
{
    if (index >= snapshot.cells.size()) {
        fail_required_value("expected render snapshot cell");
    }

    return snapshot.cells[index];
}

const term::Terminal_render_cell* snapshot_cell_at_position(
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
    const term::Terminal_render_cell* cell =
        snapshot_cell_at_position(snapshot, row, column);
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

bool check_cell_attribute(
    const term::Terminal_render_snapshot&  snapshot,
    int                                    row,
    int                                    column,
    term::Terminal_style_attribute         attribute,
    const char*                            label)
{
    bool ok = true;
    const term::Terminal_render_cell* cell =
        snapshot_cell_at_position(snapshot, row, column);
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
    ok &= check(term::terminal_style_has_attribute(style, attribute), label);
    return ok;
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

int title_notification_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::NOTIFICATION) {
            continue;
        }

        const term::Parser_notification& notification =
            std::get<term::Parser_notification>(action.payload);
        if (notification.kind == term::Parser_notification_kind::TITLE_CHANGED) {
            ++count;
        }
    }
    return count;
}

int icon_name_notification_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::NOTIFICATION) {
            continue;
        }

        const term::Parser_notification& notification =
            std::get<term::Parser_notification>(action.payload);
        if (notification.kind == term::Parser_notification_kind::ICON_NAME_CHANGED) {
            ++count;
        }
    }
    return count;
}

int screen_mutation_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::SCREEN_MUTATION) {
            ++count;
        }
    }
    return count;
}

int screen_mutation_kind_count(
    const term::Terminal_screen_model_result&  result,
    term::Screen_mutation_kind                 kind)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::SCREEN_MUTATION) {
            continue;
        }

        const term::Screen_mutation& mutation =
            std::get<term::Screen_mutation>(action.payload);
        if (term::screen_mutation_kind(mutation) == kind) {
            ++count;
        }
    }
    return count;
}

int terminal_reply_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::TERMINAL_REPLY) {
            ++count;
        }
    }
    return count;
}

int host_request_count(const term::Terminal_screen_model_result& result)
{
    int count = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::HOST_REQUEST) {
            ++count;
        }
    }
    return count;
}

const term::Terminal_osc52_write_request& first_host_request(
    const term::Terminal_screen_model_result& result)
{
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) == term::Parser_action_kind::HOST_REQUEST) {
            return std::get<term::Terminal_osc52_write_request>(action.payload);
        }
    }

    fail_required_value("expected OSC 52 host request");
}

const term::Parser_payload_diagnostic& diagnostic_at(
    const term::Terminal_screen_model_result&  result,
    int                                        index)
{
    int current = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::DIAGNOSTIC) {
            continue;
        }

        if (current == index) {
            return std::get<term::Parser_payload_diagnostic>(action.payload);
        }

        ++current;
    }

    fail_required_value("expected diagnostic action at index");
}

bool check_diagnostic_metadata(
    const term::Parser_payload_diagnostic&     diagnostic,
    std::size_t                                raw_payload_size,
    std::size_t                                limit_bytes,
    term::Parser_recovery_strategy             recovery,
    const char*                                label)
{
    bool ok = true;
    ok &= check(diagnostic.raw_payload_size == raw_payload_size, label);
    ok &= check(diagnostic.limit_bytes == limit_bytes, label);
    ok &= check(diagnostic.recovery == recovery, label);
    return ok;
}

term::Terminal_screen_model make_model(int rows = 3, int columns = 6)
{
    term::Terminal_screen_model_config config;
    config.grid_size        = term::terminal_grid_size_t{rows, columns};
    config.scrollback_limit = 4;
    config.tab_width        = 4;
    return term::Terminal_screen_model(config);
}

term::Terminal_screen_model make_model_without_structural_actions(
    int    rows = 3,
    int    columns = 6)
{
    term::Terminal_screen_model_config config;
    config.grid_size                 = term::terminal_grid_size_t{rows, columns};
    config.scrollback_limit          = 4;
    config.tab_width                 = 4;
    config.retain_structural_actions = false;
    return term::Terminal_screen_model(config);
}

term::Terminal_viewport_state make_viewport(int visible_rows)
{
    term::Terminal_viewport_state viewport;
    viewport.visible_rows = visible_rows;
    return viewport;
}

bool check_no_screen_mutation(
    const term::Terminal_screen_model_result&  result,
    const term::Terminal_screen_model&         model,
    const char*                                label)
{
    bool ok = true;
    ok &= check(screen_mutation_count(result) == 0, label);
    ok &= check(result.dirty_rows.empty(), label);
    ok &= check(model.cursor_position().row == 0 && model.cursor_position().column == 0,
        label);
    ok &= check(model.render_snapshot(17U).cells.empty(), label);
    return ok;
}

bool test_config_validation()
{
    bool ok = true;

    ok &= check(term::validate_terminal_screen_model_config({
        term::terminal_grid_size_t{3, 6},
        4,
        4,
        }) == term::Terminal_screen_model_config_status::OK,
        "valid screen model config");
    ok &= check(term::validate_terminal_screen_model_config({
        term::terminal_grid_size_t{0, 6},
        4,
        4,
        }) == term::Terminal_screen_model_config_status::INVALID_GRID_SIZE,
        "invalid model rows rejected");
    ok &= check(term::validate_terminal_screen_model_config({
        term::terminal_grid_size_t{3, 6},
        -1,
        4,
        }) == term::Terminal_screen_model_config_status::INVALID_SCROLLBACK_LIMIT,
        "invalid scrollback rejected");
    ok &= check(term::validate_terminal_screen_model_config({
        term::terminal_grid_size_t{3, 6},
        4,
        0,
        }) == term::Terminal_screen_model_config_status::INVALID_TAB_WIDTH,
        "invalid tab width rejected");

    term::Terminal_screen_model_config insufficient_capacity_config;
    insufficient_capacity_config.grid_size = {3, 6};
    insufficient_capacity_config.retained_history_capacity_bytes =
        term::k_terminal_min_retained_history_capacity_bytes - 1U;
    ok &= check(
        term::validate_terminal_screen_model_config(insufficient_capacity_config) ==
            term::Terminal_screen_model_config_status::INVALID_RETAINED_HISTORY_CAPACITY,
        "retained-history capacity below the supported minimum is rejected");

    term::Terminal_screen_model_config excessive_capacity_config;
    excessive_capacity_config.grid_size = {3, 6};
    excessive_capacity_config.retained_history_capacity_bytes =
        term::k_terminal_max_retained_history_capacity_bytes + 1U;
    ok &= check(
        term::validate_terminal_screen_model_config(excessive_capacity_config) ==
            term::Terminal_screen_model_config_status::INVALID_RETAINED_HISTORY_CAPACITY,
        "retained-history capacity above the supported maximum is rejected");

    term::Terminal_screen_model_config zero_cell_width_config;
    zero_cell_width_config.grid_size       = {3, 6};
    zero_cell_width_config.cell_pixel_size = term::terminal_cell_pixel_size_t{0, 18};
    ok &= check(
        term::validate_terminal_screen_model_config(zero_cell_width_config) ==
            term::Terminal_screen_model_config_status::INVALID_CELL_PIXEL_SIZE,
        "a cell pixel size without positive width is rejected");

    bool threw = false;
    try {
        term::Terminal_screen_model invalid(
            {
                term::terminal_grid_size_t{3, 0},
                4,
                4,
                });
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    ok &= check(threw, "invalid model config fails construction");

    return ok;
}

bool test_retained_history_capacity_override()
{
    constexpr std::size_t capacity_bytes = 2U * 1024U * 1024U;
    constexpr int emitted_rows = 700;

    term::Terminal_screen_model_config config;
    config.grid_size                       = {1, 4096};
    config.scrollback_limit                = 1000;
    config.retained_history_capacity_bytes = capacity_bytes;
    term::Terminal_screen_model model(config);

    QByteArray output;
    output.reserve(emitted_rows * 4098);
    const QByteArray row(4096, 'x');
    for (int i = 0; i < emitted_rows; ++i) {
        output.append(row);
        output.append("\r\n");
    }
    (void)model.ingest(output);

    const term::terminal_retained_history_diagnostics_t diagnostics =
        model.retained_history_diagnostics();
    bool ok = true;
    ok &= check(diagnostics.byte_budget == capacity_bytes,
        "2 MiB override reaches the screen model byte budget");
    ok &= check(diagnostics.retained_record_bytes <= capacity_bytes,
        "retained records stay within the overridden byte budget");
    ok &= check(diagnostics.retained_rows > 0U && diagnostics.retained_rows < emitted_rows,
        "2 MiB override evicts history before the row limit");

    const int rows_before_resize = model.scrollback_size();
    (void)model.set_retained_history_capacity_bytes(
        term::k_terminal_min_retained_history_capacity_bytes);
    const term::terminal_retained_history_diagnostics_t reduced_diagnostics =
        model.retained_history_diagnostics();
    ok &= check(
        reduced_diagnostics.byte_budget ==
            term::k_terminal_min_retained_history_capacity_bytes &&
        reduced_diagnostics.retained_rows < static_cast<std::uint64_t>(rows_before_resize),
        "reducing the retained-history capacity evicts only the oldest rows");
    (void)model.set_retained_history_capacity_bytes(capacity_bytes);
    ok &= check(
        model.retained_history_diagnostics().byte_budget == capacity_bytes,
        "increasing the retained-history capacity is applied to the live model");
    return ok;
}

bool test_oversize_retained_history_row_is_discarded()
{
    // The ring refuses a record larger than an eighth of its capacity, so with
    // the minimum capacity the row has to clear 128 KiB. Hyperlink identities
    // are the densest way to fill one, because each distinct identity is stored
    // with the row - but a single one is bounded at
    // k_hyperlink_identity_limit_bytes, so the row carries a column of them.
    constexpr int oversized_row_columns = 32;
    term::Terminal_screen_model_config config;
    config.grid_size                       = {1, oversized_row_columns};
    config.scrollback_limit                = 10;
    config.retained_history_capacity_bytes =
        term::k_terminal_min_retained_history_capacity_bytes;
    term::Terminal_screen_model model(config);

    (void)model.ingest(QByteArrayLiteral("older\r\n"));
    const std::optional<term::terminal_history_handle_t> older_handle =
        model.retained_history_handle_at_logical_row(
            term::Terminal_buffer_id::PRIMARY,
            0);

    QByteArray oversized_row;
    for (int column = 0; column < oversized_row_columns; ++column) {
        QByteArray uri = QByteArrayLiteral("https://example.test/");
        uri += QByteArray::number(column);
        uri += '/';
        uri += QByteArray(
            static_cast<int>(term::k_hyperlink_identity_limit_bytes) - 128,
            'u');
        oversized_row += QByteArrayLiteral("\x1b]8;;") + uri +
            QByteArrayLiteral("\x07u");
    }
    oversized_row += QByteArrayLiteral("\x1b]8;;\x07\r\n");

    term::Terminal_screen_model_result result;
    bool threw = false;
    try {
        result = model.ingest(oversized_row);
    }
    catch (const std::exception&) {
        threw = true;
    }

    bool recorded_discard = false;
    for (const term::terminal_backing_delta_t& delta : result.backing_deltas) {
        recorded_discard |=
            delta.kind == term::Terminal_backing_delta_kind::PRIMARY_HISTORY_DISCARDED &&
            delta.discarded_scrollback_rows == 1;
    }

    bool ok = true;
    ok &= check(!threw,
        "oversize retained-history row does not escape model ingest");
    ok &= check(model.scrollback_size() == 1,
        "oversize retained-history row is omitted without clearing older history");
    ok &= check(recorded_discard,
        "oversize retained-history row records an explicit discard delta");
    const term::Terminal_retained_line_lookup_result older_lookup =
        older_handle.has_value()
            ? model.retained_line_lookup(term::Terminal_buffer_id::PRIMARY, *older_handle)
            : term::Terminal_retained_line_lookup_result{};
    ok &= check(
        older_handle.has_value() &&
            older_lookup.exact_match &&
            older_lookup.exact_logical_row == 0,
        "oversize retained-history discard preserves older row addressability");

    (void)model.ingest(QByteArrayLiteral("after\r\n"));
    ok &= check(model.scrollback_size() == 2,
        "retained history continues accepting rows after an oversize discard");
    return ok;
}

bool test_retained_history_row_cell_fields_round_trip()
{
    bool ok = true;
    const QByteArray wide_glyph = bytes_from_hex("e4b880");
    term::Terminal_screen_model model = make_model(1, 5);
    const QByteArray payload =
        QByteArrayLiteral("\x1b]8;id=first;https://first.example\x1b\\")
        + QByteArrayLiteral("\x1b[31mA\x1b[32mB")
        + QByteArrayLiteral("\x1b]8;id=second;https://second.example\x1b\\")
        + wide_glyph
        + QByteArrayLiteral("\x1b[0m\x1b]8;;\x1b\\\r\n");
    (void)model.ingest(payload);

    ok &= check(model.scrollback_size() == 1,
        "history-cell fixture scrolls the source row into retained storage");
    const std::optional<std::vector<term::terminal_retained_history_cell_state_for_testing_t>>
        restored = model.retained_history_row_cells_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0);
    ok &= check(restored.has_value() && restored->size() == 5U,
        "history-cell fixture decodes every source column from the retained row");
    if (!restored.has_value() || restored->size() != 5U) {
        return false;
    }

    const auto& first = (*restored)[0];
    const auto& second = (*restored)[1];
    const auto& wide = (*restored)[2];
    const auto& continuation = (*restored)[3];
    const auto& blank = (*restored)[4];
    ok &= check(first.text == QStringLiteral("A") &&
            first.text_category == term::Terminal_render_cell_text_category::PRINTABLE_ASCII &&
            first.display_width == 1 && first.natural_display_width == 1 &&
            !first.wide_continuation && first.occupied &&
            first.style_id != term::k_default_terminal_style_id &&
            first.hyperlink_id != term::k_no_terminal_hyperlink_id,
        "history round trip preserves first-cell text, widths, occupancy, style, and link");
    ok &= check(second.text == QStringLiteral("B") && second.display_width == 1 &&
            second.natural_display_width == 1 && !second.wide_continuation &&
            second.occupied && second.style_id != first.style_id &&
            second.hyperlink_id == first.hyperlink_id,
        "history round trip keeps distinct style and hyperlink references in their fields");
    ok &= check(wide.text == QString::fromUtf8(wide_glyph) &&
            wide.text_category == term::Terminal_render_cell_text_category::NON_ASCII &&
            wide.display_width == 2 && wide.natural_display_width == 2 &&
            !wide.wide_continuation && wide.occupied &&
            wide.style_id == second.style_id &&
            wide.hyperlink_id != second.hyperlink_id,
        "history round trip reconstructs wide natural width and preserves independent metadata");
    ok &= check(continuation.text.isEmpty() &&
            continuation.text_category == term::Terminal_render_cell_text_category::EMPTY &&
            continuation.display_width == 0 && continuation.natural_display_width == 0 &&
            continuation.wide_continuation && continuation.occupied &&
            continuation.style_id == wide.style_id &&
            continuation.hyperlink_id == wide.hyperlink_id,
        "history round trip preserves continuation, occupancy, style, and hyperlink fields");
    ok &= check(blank.text == QStringLiteral(" ") && blank.display_width == 1 &&
            blank.natural_display_width == 1 && !blank.wide_continuation &&
            !blank.occupied && blank.style_id == term::k_default_terminal_style_id &&
            blank.hyperlink_id == term::k_no_terminal_hyperlink_id,
        "history round trip leaves the unused default cell unoccupied and unlinked");

    term::Terminal_render_snapshot_request request;
    request.sequence = 104U;
    request.viewport.active_buffer = term::Terminal_buffer_id::PRIMARY;
    request.viewport.visible_rows = 1;
    request.viewport.offset_from_tail = 1;
    const term::Terminal_render_snapshot snapshot = model.render_snapshot(request);
    const term::Terminal_render_cell* rendered_second =
        snapshot_cell_at_position(snapshot, 0, 1);
    const term::Terminal_render_cell* rendered_wide =
        snapshot_cell_at_position(snapshot, 0, 2);
    const term::Terminal_render_cell* rendered_continuation =
        snapshot_cell_at_position(snapshot, 0, 3);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            rendered_second != nullptr && rendered_wide != nullptr &&
            rendered_continuation != nullptr && rendered_wide->display_width == 2 &&
            rendered_continuation->wide_continuation &&
            rendered_second->hyperlink_id != rendered_wide->hyperlink_id,
        "render projection publishes the round-tripped wide cell and distinct row metadata");
    return ok;
}

bool test_retained_search_source_preserves_stored_columns()
{
    using Buffer = term::Terminal_buffer_id;

    term::Terminal_screen_model model = make_model(1, 9);
    const QByteArray wide_glyph = bytes_from_hex("e4b8ad");
    (void)model.ingest(QByteArrayLiteral("A \x1b[2C") + wide_glyph +
        QByteArrayLiteral(" \r\nabc \r\n"));
    (void)model.resize({1, 5});

    term::Terminal_search_row_text source;
    bool ok = check(model.search_source_row_text(Buffer::PRIMARY, 0, source),
        "the retained search source remains available after narrowing");
    ok &= check(source.source_width == 9 &&
        source.view() == QStringLiteral("A   \u4e2d ") &&
        source.padding_runs.size() == 1U &&
        source.padding_runs.front().first_unit == 2 && source.padding_runs.front().end_unit == 4,
        "only the cursor gap is padding between written spaces and the wide glyph");
    ok &= check(!source.identity_spans &&
        source.spans == std::vector<term::terminal_search_column_span_t>{
            {0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 6}, {6, 7}},
        "retained search keeps the wide span and the following written space");
    ok &= check(model.search_source_row_text(Buffer::PRIMARY, 1, source) &&
        source.source_width == 9 && source.view() == QStringLiteral("abc ") &&
        source.identity_spans && source.spans.empty() && source.padding_runs.empty(),
        "plain retained text keeps its trailing space and has no implicit gaps");
    return ok;
}

bool test_structural_action_retention_can_be_disabled()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model_without_structural_actions();
    const term::Terminal_screen_model_result text_result =
        model.ingest(QByteArrayLiteral("abc"));
    ok &= check(text_result.actions.empty(),
        "filtered action mode drops structural printable actions");
    ok &= check(model.row_text(0) == QStringLiteral("abc"),
        "filtered action mode still applies printable text");

    const term::Terminal_screen_model_result bell_result =
        model.ingest(QByteArrayLiteral("\a"));
    ok &= check(screen_mutation_count(bell_result) == 0,
        "filtered action mode drops bell screen mutation");
    ok &= check(bell_result.actions.size() == 1U,
        "filtered action mode retains bell notification");
    ok &= check(!bell_result.actions.empty() &&
        term::parser_action_kind(bell_result.actions.front()) ==
        term::Parser_action_kind::NOTIFICATION,
        "filtered action mode exposes notification action");

    const term::Terminal_screen_model_result title_result =
        model.ingest(QByteArrayLiteral("\x1b]0;filtered\a"));
    ok &= check(screen_mutation_kind_count(
        title_result,
        term::Screen_mutation_kind::SET_TITLE) == 0,
        "filtered action mode drops title screen mutation");
    ok &= check(title_notification_count(title_result) == 1,
        "filtered action mode retains title notification");
    ok &= check(model.title() == QStringLiteral("filtered"),
        "filtered action mode still applies title mutation");

    return ok;
}

bool test_printable_controls_wrap_and_scrollback()
{
    bool                               ok     = true;
    term::Terminal_screen_model        model  = make_model();
    term::Terminal_screen_model_result result = model.ingest(QByteArrayLiteral("abc"));
    ok &= check(diagnostic_count(result) == 0, "ASCII ingest has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("abc"), "ASCII inserted on first row");
    ok &= check(model.cursor_position().row == 0 && model.cursor_position().column == 3,
        "ASCII cursor position");
    ok &= check(result.dirty_rows.size() == 1U && result.dirty_rows[0] == 0,
        "ASCII marks first row dirty");

    result = model.ingest(QByteArrayLiteral("\bZ"));
    ok &= check(model.row_text(0) == QStringLiteral("abZ"), "backspace overwrites previous cell");

    result = model.ingest(QByteArrayLiteral("\rX"));
    ok &= check(model.row_text(0) == QStringLiteral("XbZ"), "carriage return moves to column zero");

    result = model.ingest(QByteArrayLiteral("\r\nY"));
    ok &= check(model.row_text(1) == QStringLiteral("Y"), "CR LF moves to next row");

    result  = model.ingest(QByteArrayLiteral("\tT"));
    ok     &= check(model.cursor_position().row == 1 && model.cursor_position().column == 5,
        "tab advances to configured tab stop");
    ok     &= check(model.row_text(1) == QStringLiteral("Y   T"), "tab advances over blank cells");

    term::Terminal_screen_model wrap_model = make_model(2, 4);
    result  = wrap_model.ingest(QByteArrayLiteral("abcdE"));
    ok     &= check(wrap_model.row_text(0) == QStringLiteral("abcd"), "wrap keeps full first row");
    ok     &= check(wrap_model.row_text(1) == QStringLiteral("E"), "wrap writes next printable on next row");
    ok     &= check(wrap_model.cursor_position().row == 1 && wrap_model.cursor_position().column == 1,
        "wrap cursor after next printable");

    term::Terminal_screen_model erase_wrap_model = make_model(2, 5);
    result  = erase_wrap_model.ingest(QByteArrayLiteral("\x1b[2;1Habcde"));
    ok     &= check(diagnostic_count(result) == 0, "pending-wrap erase setup has no diagnostics");
    result  = erase_wrap_model.ingest(QByteArrayLiteral("\x1b[1;1H12345\x1b[K  \x1b[1C   "));
    ok     &= check(diagnostic_count(result) == 0, "pending-wrap erase line has no diagnostics");
    ok     &= check(erase_wrap_model.row_text(1).isEmpty(),
        "printable after pending-wrap erase line wraps and clears the sparse row");

    term::Terminal_screen_model erase_cr_model = make_model(3, 5);
    result  = erase_cr_model.ingest(QByteArrayLiteral("\x1b[1;1H12345\x1b[K\r\nZ"));
    ok     &= check(diagnostic_count(result) == 0, "pending-wrap erase line CR LF has no diagnostics");
    ok     &= check(erase_cr_model.row_text(1) == QStringLiteral("Z"),
        "CR after pending-wrap erase line cancels wrap before LF");
    ok     &= check(erase_cr_model.row_text(2).isEmpty(),
        "pending-wrap erase line followed by CR LF does not scroll early");

    result  = wrap_model.ingest(QByteArrayLiteral("\r\n1\r\n2\r\n3\r\n4"));
    ok     &= check(wrap_model.scrollback_size() == 4, "scrollback is bounded by configured limit");
    ok     &= check(wrap_model.row_text(1) == QStringLiteral("4"), "scrolling leaves latest row visible");
    ok     &= check(result.dirty_rows.size() == 2U &&
        result.dirty_rows[0] == 0 &&
        result.dirty_rows[1] == 1,
        "scroll marks exact visible rows dirty");
    ok     &= check(result.viewport_changed, "scrollback growth reports viewport change");

    return ok;
}

bool test_printable_ascii_span_semantics()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(3, 4);
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("ABCDEFGHI"));
    ok &= check(diagnostic_count(result) == 0, "ASCII span wrap has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("ABCD"),
        "ASCII span fills first row");
    ok &= check(model.row_text(1) == QStringLiteral("EFGH"),
        "ASCII span fills second row");
    ok &= check(model.row_text(2) == QStringLiteral("I"),
        "ASCII span writes remainder after wrap");
    ok &= check(model.cursor_position().row == 2 && model.cursor_position().column == 1,
        "ASCII span cursor after wrap");

    model   = make_model(1, 5);
    result  = model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("\x1b[1;2HAB"));
    ok     &= check(diagnostic_count(result) == 0,
        "ASCII span over wide continuation has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral(" AB"),
        "ASCII span over wide continuation clears the full wide cell");
    ok     &= check(term::validate_render_snapshot(model.render_snapshot(40U)).status ==
        term::Terminal_render_snapshot_status::OK,
        "ASCII span over wide continuation snapshot validates");

    model   = make_model(1, 4);
    result  = model.ingest(QByteArrayLiteral("AB") + bytes_from_hex("cc81"));
    ok     &= check(diagnostic_count(result) == 0,
        "combining mark after ASCII span has no diagnostics");
    ok     &= check(model.row_text(0) == QString::fromUtf8("AB\xcc\x81"),
        "combining mark after ASCII span attaches to previous cell");

    model   = make_model(1, 4);
    result  = model.ingest(QByteArrayLiteral("\x1b[41m "));
    ok     &= check(diagnostic_count(result) == 0,
        "styled ASCII space span has no diagnostics");
    const term::Terminal_render_snapshot styled_space_snapshot = model.render_snapshot(41U);
    ok &= check(styled_space_snapshot.cells.size() == 1U,
        "styled ASCII space span materializes the printed space");
    ok &= check_cell_background_palette(
        styled_space_snapshot,
        0,
        0,
        1U,
        "styled ASCII space span keeps current background");

    return ok;
}

bool test_single_width_bmp_span_semantics()
{
    bool ok = true;

    const QByteArray block_bytes       = bytes_from_hex("e29688");
    const QByteArray shade_bytes       = bytes_from_hex("e29691");
    const QByteArray e_acute_bytes     = bytes_from_hex("c3a9");
    const QByteArray n_tilde_bytes     = bytes_from_hex("c3b1");
    const QByteArray o_slash_bytes     = bytes_from_hex("c3b8");
    const QByteArray ae_bytes          = bytes_from_hex("c3a6");
    const QByteArray deseret_bytes     = bytes_from_hex("f0909080");
    const QByteArray four_blocks       = repeated_bytes(block_bytes, 4);
    const QByteArray four_shades       = repeated_bytes(shade_bytes, 4);
    const QString    block             = QString::fromUtf8(block_bytes);
    const QString    shade             = QString::fromUtf8(shade_bytes);
    const QString    e_acute           = QString::fromUtf8(e_acute_bytes);
    const QString    n_tilde           = QString::fromUtf8(n_tilde_bytes);
    const QString    o_slash           = QString::fromUtf8(o_slash_bytes);
    const QString    ae                = QString::fromUtf8(ae_bytes);
    const QString    expected_blocks   = QString::fromUtf8(four_blocks);
    const QString    expected_shades   = QString::fromUtf8(four_shades);

    term::Terminal_screen_model model = make_model(2, 4);
    term::Terminal_screen_model_result result = model.ingest(four_blocks);
    ok &= check(diagnostic_count(result) == 0, "BMP block span has no diagnostics");
    ok &= check(result.dirty_rows.size() == 1U && result.dirty_rows[0] == 0,
        "BMP block span dirties only the written row");
    ok &= check(model.row_text(0) == expected_blocks,
        "BMP block span fills the row");

    term::Terminal_render_snapshot snapshot = model.render_snapshot(42U);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "BMP block span snapshot validates");
    ok &= check(snapshot.cells.size() == 4U, "BMP block span emits four occupied cells");
    for (int column = 0; column < 4; ++column) {
        const term::Terminal_render_cell& cell =
            snapshot_cell_at_index(snapshot, static_cast<std::size_t>(column));
        ok &= check(cell.position.row == 0 &&
                cell.position.column == column &&
                cell.text == block &&
                cell.text_category == term::Terminal_render_cell_text_category::NON_ASCII &&
                cell.display_width == 1 &&
                !cell.wide_continuation,
            "BMP block span cell stores one single-width non-ASCII BMP character");
    }

    result = model.ingest(QByteArrayLiteral("\r") + four_shades);
    ok &= check(diagnostic_count(result) == 0, "BMP shade overwrite has no diagnostics");
    ok &= check(result.dirty_rows.size() == 1U && result.dirty_rows[0] == 0,
        "BMP shade overwrite dirties only the rewritten row");
    ok &= check(model.row_text(0) == expected_shades,
        "BMP shade overwrite replaces the full row");

    const QByteArray mixed_bmp_bytes =
        block_bytes + e_acute_bytes + shade_bytes + n_tilde_bytes;
    const QString mixed_bmp_text = QString::fromUtf8(mixed_bmp_bytes);
    term::Terminal_screen_model mixed_bmp_model = make_model(1, 4);
    result = mixed_bmp_model.ingest(mixed_bmp_bytes);
    ok &= check(diagnostic_count(result) == 0, "mixed BMP span has no diagnostics");
    ok &= check(mixed_bmp_model.row_text(0) == mixed_bmp_text,
        "mixed BMP span preserves exact row text");
    snapshot = mixed_bmp_model.render_snapshot(46U);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "mixed BMP span snapshot validates");
    ok &= check(snapshot.cells.size() == 4U, "mixed BMP span emits four occupied cells");
    ok &= check(
        snapshot_cell_at_index(snapshot, 0U).text == block &&
            snapshot_cell_at_index(snapshot, 1U).text == e_acute &&
            snapshot_cell_at_index(snapshot, 2U).text == shade &&
            snapshot_cell_at_index(snapshot, 3U).text == n_tilde,
        "mixed BMP span stores distinct per-cell text");

    term::Terminal_screen_model bmp_wrap_model = make_model(2, 4);
    term::Terminal_screen_model scalar_wrap_model = make_model(2, 4);
    const QByteArray five_blocks            = repeated_bytes(block_bytes, 5);
    const QByteArray five_scalar_references = repeated_bytes(deseret_bytes, 5);
    const term::Terminal_screen_model_result bmp_wrap_result =
        bmp_wrap_model.ingest(five_blocks);
    const term::Terminal_screen_model_result scalar_wrap_result =
        scalar_wrap_model.ingest(five_scalar_references);
    ok &= check(diagnostic_count(bmp_wrap_result) == 0 &&
            diagnostic_count(scalar_wrap_result) == 0,
        "BMP and scalar single-width wrap references have no diagnostics");
    ok &= check(bmp_wrap_model.row_text(0) == expected_blocks &&
            bmp_wrap_model.row_text(1) == block,
        "BMP block span wraps after the row boundary");
    ok &= check(scalar_wrap_model.row_text(0) == QString::fromUtf8(
                repeated_bytes(deseret_bytes, 4)) &&
            scalar_wrap_model.row_text(1) == QString::fromUtf8(deseret_bytes),
        "surrogate scalar reference wraps after the row boundary");
    ok &= check(bmp_wrap_model.cursor_position().row ==
                scalar_wrap_model.cursor_position().row &&
            bmp_wrap_model.cursor_position().column ==
                scalar_wrap_model.cursor_position().column &&
            bmp_wrap_result.dirty_rows == scalar_wrap_result.dirty_rows,
        "BMP block span row-boundary state matches scalar single-width text");

    const QByteArray no_wrap_clipped_bytes =
        block_bytes + e_acute_bytes + shade_bytes + n_tilde_bytes + o_slash_bytes + ae_bytes;
    const QString no_wrap_clipped_text = block + e_acute + shade + ae;
    term::Terminal_screen_model no_wrap_model = make_model(2, 4);
    const std::uint64_t no_wrap_initial_generation =
        no_wrap_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0).content_generation;
    result = no_wrap_model.ingest(QByteArrayLiteral("\x1b[?7l") + no_wrap_clipped_bytes);
    ok &= check(diagnostic_count(result) == 0,
        "BMP no-autowrap clipped span has no diagnostics");
    ok &= check(no_wrap_model.row_text(0) == no_wrap_clipped_text,
        "BMP no-autowrap clipped span writes prefix and right margin");
    ok &= check(no_wrap_model.row_text(1).isEmpty(),
        "BMP no-autowrap clipped span does not wrap");
    ok &= check(no_wrap_model.cursor_position().row == 0 &&
            no_wrap_model.cursor_position().column == 3,
        "BMP no-autowrap clipped span keeps cursor at right margin");
    const std::uint64_t no_wrap_clipped_generation =
        no_wrap_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0).content_generation;
    ok &= check(no_wrap_clipped_generation == no_wrap_initial_generation + 1U,
        "BMP no-autowrap clipped span advances generation once");

    result = no_wrap_model.ingest(QByteArrayLiteral("\r") + no_wrap_clipped_bytes);
    ok &= check(diagnostic_count(result) == 0,
        "idempotent BMP no-autowrap clipped rewrite has no diagnostics");
    ok &= check(no_wrap_model.row_text(0) == no_wrap_clipped_text,
        "idempotent BMP no-autowrap clipped rewrite preserves row text");
    ok &= check(no_wrap_model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                0).content_generation == no_wrap_clipped_generation,
        "idempotent BMP no-autowrap clipped rewrite preserves row generation");

    const QByteArray changed_prefix_clipped_bytes =
        block_bytes + o_slash_bytes + shade_bytes + n_tilde_bytes + o_slash_bytes + ae_bytes;
    const QString changed_prefix_clipped_text = block + o_slash + shade + ae;
    result = no_wrap_model.ingest(QByteArrayLiteral("\r") + changed_prefix_clipped_bytes);
    ok &= check(diagnostic_count(result) == 0,
        "changed-prefix BMP no-autowrap clipped rewrite has no diagnostics");
    ok &= check(no_wrap_model.row_text(0) == changed_prefix_clipped_text,
        "changed-prefix BMP no-autowrap clipped rewrite updates row text");
    const std::uint64_t changed_prefix_generation =
        no_wrap_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0).content_generation;
    ok &= check(changed_prefix_generation == no_wrap_clipped_generation + 1U,
        "changed-prefix BMP no-autowrap clipped rewrite advances generation");

    const QByteArray changed_margin_clipped_bytes =
        block_bytes + o_slash_bytes + shade_bytes + n_tilde_bytes + o_slash_bytes + e_acute_bytes;
    const QString changed_margin_clipped_text = block + o_slash + shade + e_acute;
    result = no_wrap_model.ingest(QByteArrayLiteral("\r") + changed_margin_clipped_bytes);
    ok &= check(diagnostic_count(result) == 0,
        "changed-margin BMP no-autowrap clipped rewrite has no diagnostics");
    ok &= check(no_wrap_model.row_text(0) == changed_margin_clipped_text,
        "changed-margin BMP no-autowrap clipped rewrite updates row text");
    ok &= check(no_wrap_model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                0).content_generation == changed_prefix_generation + 1U,
        "changed-margin BMP no-autowrap clipped rewrite advances generation");

    term::Terminal_screen_model wide_base_model = make_model(1, 5);
    result = wide_base_model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB"));
    ok &= check(diagnostic_count(result) == 0, "wide base setup has no diagnostics");
    result = wide_base_model.ingest(QByteArrayLiteral("\r") + block_bytes);
    ok &= check(diagnostic_count(result) == 0, "BMP overwrite of wide base has no diagnostics");
    ok &= check(wide_base_model.row_text(0) == block + QStringLiteral(" AB"),
        "BMP overwrite of wide base clears the old continuation cell");
    ok &= check(term::validate_render_snapshot(wide_base_model.render_snapshot(43U)).status ==
        term::Terminal_render_snapshot_status::OK,
        "BMP overwrite of wide base snapshot validates");

    term::Terminal_screen_model wide_continuation_model = make_model(1, 5);
    result = wide_continuation_model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("AB"));
    ok &= check(diagnostic_count(result) == 0, "wide continuation setup has no diagnostics");
    result = wide_continuation_model.ingest(QByteArrayLiteral("\x1b[1;2H") + block_bytes);
    ok &= check(diagnostic_count(result) == 0,
        "BMP overwrite of wide continuation has no diagnostics");
    ok &= check(wide_continuation_model.row_text(0) == QStringLiteral(" ") + block +
            QStringLiteral("AB"),
        "BMP overwrite of wide continuation clears the old wide base cell");
    ok &= check(term::validate_render_snapshot(
            wide_continuation_model.render_snapshot(44U)).status ==
            term::Terminal_render_snapshot_status::OK,
        "BMP overwrite of wide continuation snapshot validates");

    term::Terminal_screen_model style_generation_model = make_model(1, 4);
    const std::uint64_t initial_generation =
        style_generation_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0).content_generation;
    result = style_generation_model.ingest(QByteArrayLiteral("\x1b[41m") + four_blocks);
    ok &= check(diagnostic_count(result) == 0, "styled BMP span has no diagnostics");
    const std::uint64_t written_generation =
        style_generation_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0).content_generation;
    ok &= check(written_generation == initial_generation + 1U,
        "styled BMP span advances generation once for changed content");
    snapshot = style_generation_model.render_snapshot(45U);
    ok &= check_cell_background_palette(
        snapshot,
        0,
        0,
        1U,
        "styled BMP span keeps current background");
    result = style_generation_model.ingest(QByteArrayLiteral("\r") + four_blocks);
    ok &= check(diagnostic_count(result) == 0, "idempotent BMP rewrite has no diagnostics");
    ok &= check(style_generation_model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                0).content_generation == written_generation,
        "idempotent BMP rewrite preserves row content generation");

    return ok;
}

bool test_erase_uses_current_style_for_blank_cells()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(1, 8);
    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[41m\x1b[KHi"));
    ok &= check(diagnostic_count(result) == 0, "styled erase has no diagnostics");
    ok &= check(model.row_text(0) == QStringLiteral("Hi"), "styled erase row text trims blanks");

    const term::Terminal_render_snapshot snapshot = model.render_snapshot(21U);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "styled erase snapshot validates");
    ok &= check(snapshot.cells.size() == 8U,
        "styled erase preserves trailing blank cells in the render snapshot");

    for (int column = 0; column < 8; ++column) {
        const term::Terminal_render_cell* cell =
            snapshot_cell_at_position(snapshot, 0, column);
        ok &= check(cell != nullptr, "styled erase snapshot contains every column");
        if (cell == nullptr) {
            continue;
        }

        QString expected_text = QStringLiteral(" ");
        if (column == 0) {
            expected_text = QStringLiteral("H");
        }
        else
        if (column == 1) {
            expected_text = QStringLiteral("i");
        }
        ok &= check(cell->text == expected_text, "styled erase cell text");
        ok &= check_cell_background_palette(
            snapshot,
            0,
            column,
            1U,
            "styled erase cell keeps current background");
    }

    term::Terminal_screen_model whole_line_model = make_model(1, 8);
    const term::Terminal_screen_model_result whole_line_result =
        whole_line_model.ingest(QByteArrayLiteral("\x1b[41mAB\x1b[2KHi"));
    ok &= check(diagnostic_count(whole_line_result) == 0,
        "styled whole-line erase has no diagnostics");
    ok &= check(whole_line_model.row_text(0) == QStringLiteral("  Hi"),
        "styled whole-line erase preserves cursor and trims trailing blanks");

    const term::Terminal_render_snapshot whole_line_snapshot =
        whole_line_model.render_snapshot(22U);
    ok &= check(whole_line_snapshot.cells.size() == 8U,
        "styled whole-line erase materializes the full row");
    for (int column = 0; column < 8; ++column) {
        ok &= check_cell_background_palette(
            whole_line_snapshot,
            0,
            column,
            1U,
            "styled whole-line erase cell keeps current background");
    }

    term::Terminal_screen_model full_screen_model = make_model(2, 4);
    const term::Terminal_screen_model_result full_screen_result =
        full_screen_model.ingest(QByteArrayLiteral("\x1b[41mAB\r\nCD\x1b[2JZ"));
    ok &= check(diagnostic_count(full_screen_result) == 0,
        "styled full-screen erase has no diagnostics");
    ok &= check(full_screen_model.row_text(0).isEmpty(),
        "styled full-screen erase blanks the first row");
    ok &= check(full_screen_model.row_text(1) == QStringLiteral("  Z"),
        "styled full-screen erase preserves cursor and trims trailing blanks");

    const term::Terminal_render_snapshot full_screen_snapshot =
        full_screen_model.render_snapshot(23U);
    ok &= check(full_screen_snapshot.cells.size() == 8U,
        "styled full-screen erase materializes the visible grid");
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 4; ++column) {
            ok &= check_cell_background_palette(
                full_screen_snapshot,
                row,
                column,
                1U,
                "styled full-screen erase cell keeps current background");
        }
    }

    term::Terminal_screen_model erase_character_model = make_model(1, 8);
    const term::Terminal_screen_model_result erase_character_result =
        erase_character_model.ingest(QByteArrayLiteral("\x1b[41mABCD\x1b[1;2H\x1b[2X"));
    ok &= check(diagnostic_count(erase_character_result) == 0,
        "styled character erase has no diagnostics");
    ok &= check(erase_character_model.row_text(0) == QStringLiteral("A  D"),
        "styled character erase blanks the requested span");

    const term::Terminal_render_snapshot erase_character_snapshot =
        erase_character_model.render_snapshot(24U);
    const term::Terminal_render_cell* erased_first =
        snapshot_cell_at_position(erase_character_snapshot, 0, 1);
    const term::Terminal_render_cell* erased_second =
        snapshot_cell_at_position(erase_character_snapshot, 0, 2);
    ok &= check(erased_first != nullptr && erased_first->text == QStringLiteral(" "),
        "styled character erase materializes first blank");
    ok &= check(erased_second != nullptr && erased_second->text == QStringLiteral(" "),
        "styled character erase materializes second blank");
    ok &= check_cell_background_palette(
        erase_character_snapshot,
        0,
        1,
        1U,
        "styled character erase first blank keeps current background");
    ok &= check_cell_background_palette(
        erase_character_snapshot,
        0,
        2,
        1U,
        "styled character erase second blank keeps current background");

    term::Terminal_screen_model wide_erase_character_model = make_model(1, 5);
    const term::Terminal_screen_model_result wide_erase_character_result =
        wide_erase_character_model.ingest(
            QByteArrayLiteral("\x1b[41m") +
            bytes_from_hex("e4b880") +
            QByteArrayLiteral("AB\x1b[1;2H\x1b[X"));
    ok &= check(diagnostic_count(wide_erase_character_result) == 0,
        "styled wide character erase has no diagnostics");
    ok &= check(wide_erase_character_model.row_text(0) == QStringLiteral("  AB"),
        "styled wide character erase blanks the full wide cell");

    const term::Terminal_render_snapshot wide_erase_character_snapshot =
        wide_erase_character_model.render_snapshot(25U);
    ok &= check_cell_background_palette(
        wide_erase_character_snapshot,
        0,
        0,
        1U,
        "styled wide character erase first blank keeps current background");
    ok &= check_cell_background_palette(
        wide_erase_character_snapshot,
        0,
        1,
        1U,
        "styled wide character erase continuation blank keeps current background");

    term::Terminal_screen_model wide_erase_line_model = make_model(1, 5);
    const term::Terminal_screen_model_result wide_erase_line_result =
        wide_erase_line_model.ingest(
            QByteArrayLiteral("\x1b[41m") +
            bytes_from_hex("e4b880") +
            QByteArrayLiteral("AB\x1b[1;2H\x1b[K"));
    ok &= check(diagnostic_count(wide_erase_line_result) == 0,
        "styled wide line erase has no diagnostics");
    ok &= check(wide_erase_line_model.row_text(0).isEmpty(),
        "styled wide line erase blanks through the row end");

    const term::Terminal_render_snapshot wide_erase_line_snapshot =
        wide_erase_line_model.render_snapshot(26U);
    ok &= check(wide_erase_line_snapshot.cells.size() == 5U,
        "styled wide line erase materializes the full row");
    for (int column = 0; column < 5; ++column) {
        ok &= check_cell_background_palette(
            wide_erase_line_snapshot,
            0,
            column,
            1U,
            "styled wide line erase cell keeps current background");
    }

    term::Terminal_screen_model inverse_model = make_model(1, 6);
    const term::Terminal_screen_model_result inverse_result =
        inverse_model.ingest(QByteArrayLiteral("\x1b[7m\x1b[KX"));
    ok &= check(diagnostic_count(inverse_result) == 0,
        "inverse erase has no diagnostics");
    const term::Terminal_render_snapshot inverse_snapshot = inverse_model.render_snapshot(27U);
    ok &= check(inverse_snapshot.cells.size() == 6U,
        "inverse erase preserves trailing blank cells in the render snapshot");
    ok &= check_cell_attribute(
        inverse_snapshot,
        0,
        5,
        term::Terminal_style_attribute::INVERSE,
        "inverse erase blank keeps current inverse attribute");

    return ok;
}

bool test_utf8_replacement_and_snapshot()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    const term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("A") + bytes_from_hex("ff") + QByteArrayLiteral("B"));
    ok &= check(diagnostic_count(result) == 1, "invalid UTF-8 emits diagnostic");
    ok &= check(first_diagnostic(result).code == term::Parser_diagnostic_code::MALFORMED_INPUT,
        "invalid UTF-8 diagnostic code");
    ok &= check(first_diagnostic(result).recovery == term::Parser_recovery_strategy::IGNORE_BYTE,
        "invalid UTF-8 recovery");
    ok &= check(model.row_text(0) == QString::fromUtf8("A\xef\xbf\xbd" "B"),
        "invalid UTF-8 inserts replacement scalar");

    const term::Terminal_render_snapshot snapshot = model.render_snapshot(7U);
    ok &= check(snapshot.metadata.sequence == 7U, "snapshot sequence");
    ok &= check(snapshot.cells.size() == 3U, "snapshot contains non-blank cells");
    const term::Terminal_render_cell& cell_0 = snapshot_cell_at_index(snapshot, 0U);
    const term::Terminal_render_cell& cell_1 = snapshot_cell_at_index(snapshot, 1U);
    const term::Terminal_render_cell& cell_2 = snapshot_cell_at_index(snapshot, 2U);
    ok &= check(cell_0.position.row == 0 && cell_0.position.column == 0,
        "snapshot first cell position");
    ok &= check(cell_0.text == QStringLiteral("A"), "snapshot first cell text");
    ok &= check(cell_1.position.row == 0 && cell_1.position.column == 1,
        "snapshot replacement cell position");
    ok &= check(cell_1.text == QString::fromUtf8("\xef\xbf\xbd"),
        "snapshot replacement cell text");
    ok &= check(cell_2.position.row == 0 && cell_2.position.column == 2,
        "snapshot third cell position");
    ok &= check(cell_2.text == QStringLiteral("B"), "snapshot third cell text");
    ok &= check(cell_0.style_id == term::k_default_terminal_style_id,
        "snapshot default style id");
    ok &= check(cell_0.display_width == 1 && !cell_0.wide_continuation,
        "snapshot default width fields");
    ok &= check(snapshot.cursor.position.row == 0 && snapshot.cursor.position.column == 3,
        "snapshot cursor");
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "snapshot validates");

    term::Terminal_render_snapshot invalid_width = snapshot;
    snapshot_cell_at_index(invalid_width, 0U);
    invalid_width.cells[0].display_width = 0;
    ok &= check(term::validate_render_snapshot(invalid_width).status ==
        term::Terminal_render_snapshot_status::INVALID_CELL_WIDTH,
        "snapshot rejects invalid display width");

    term::Terminal_render_snapshot edge_wide = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 2},
        make_viewport(1),
        8U);
    edge_wide.cells.push_back({
        { 0, 1 },
        QStringLiteral("W"),
        0U,
        2,
        false,
    });
    ok &= check(term::validate_render_snapshot(edge_wide).status ==
        term::Terminal_render_snapshot_status::INVALID_CELL_WIDTH,
        "snapshot rejects wide cell past edge");

    term::Terminal_render_snapshot valid_wide = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 3},
        make_viewport(1),
        9U);
    valid_wide.cells.push_back({
        { 0, 0 },
        QStringLiteral("W"),
        0U,
        2,
        false,
    });
    valid_wide.cells.push_back({
        { 0, 1 },
        {},
        0U,
        0,
        true,
    });
    ok &= check(term::validate_render_snapshot(valid_wide).status ==
        term::Terminal_render_snapshot_status::OK,
        "snapshot accepts explicit wide continuation");

    term::Terminal_render_snapshot mismatched_wide_style = valid_wide;
    term::Terminal_text_style      bold_style            = term::make_default_terminal_text_style();
    term::set_terminal_style_attribute(bold_style, term::Terminal_style_attribute::BOLD);
    mismatched_wide_style.styles.push_back(bold_style);
    snapshot_cell_at_index(mismatched_wide_style, 1U);
    mismatched_wide_style.cells[1].style_id = 1U;
    ok &= check(term::validate_render_snapshot(mismatched_wide_style).status ==
        term::Terminal_render_snapshot_status::INVALID_WIDE_CELL_STYLE,
        "snapshot rejects mismatched wide continuation style");

    term::Terminal_render_snapshot mismatched_wide_hyperlink = valid_wide;
    snapshot_cell_at_index(mismatched_wide_hyperlink, 1U);
    mismatched_wide_hyperlink.cells[1].hyperlink_id = 7U;
    ok &= check(term::validate_render_snapshot(mismatched_wide_hyperlink).status ==
        term::Terminal_render_snapshot_status::INVALID_WIDE_CELL_STYLE,
        "snapshot rejects mismatched wide continuation hyperlink");

    term::Terminal_render_snapshot invalid_style_id = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 2},
        make_viewport(1),
        16U);
    invalid_style_id.cells.push_back({
        { 0, 0 },
        QStringLiteral("X"),
        0U,
        1,
        false,
        1U,
    });
    ok &= check(term::validate_render_snapshot(invalid_style_id).status ==
        term::Terminal_render_snapshot_status::INVALID_STYLE_ID,
        "snapshot rejects out-of-range style id");

    term::Terminal_render_snapshot invalid_default_style = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 2},
        make_viewport(1),
        17U);
    if (invalid_default_style.styles.empty()) {
        fail_required_value("expected default style slot");
    }
    term::set_terminal_style_attribute(
        invalid_default_style.styles[0], term::Terminal_style_attribute::BOLD);
    ok &= check(term::validate_render_snapshot(invalid_default_style).status ==
        term::Terminal_render_snapshot_status::INVALID_STYLE_ID,
        "snapshot rejects non-default style slot zero");

    term::Terminal_render_snapshot missing_continuation = valid_wide;
    missing_continuation.cells.pop_back();
    ok &= check(term::validate_render_snapshot(missing_continuation).status ==
        term::Terminal_render_snapshot_status::INVALID_WIDE_CELL_CONTINUATION,
        "snapshot rejects missing wide continuation");

    term::Terminal_render_snapshot orphan_continuation = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 3},
        make_viewport(1),
        10U);
    orphan_continuation.cells.push_back({
        { 0, 1 },
        {},
        0U,
        0,
        true,
    });
    ok &= check(term::validate_render_snapshot(orphan_continuation).status ==
        term::Terminal_render_snapshot_status::INVALID_WIDE_CELL_CONTINUATION,
        "snapshot rejects orphan wide continuation");

    term::Terminal_render_snapshot duplicate_position = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 2},
        make_viewport(1),
        11U);
    duplicate_position.cells.push_back({
        { 0, 0 },
        QStringLiteral("A"),
    });
    duplicate_position.cells.push_back({
        { 0, 0 },
        QStringLiteral("B"),
    });
    // Two cells at the same position violate the row-major / column-ascending
    // cell-order contract first: the second cell is not strictly after the
    // first, so validation reports INVALID_CELL_ORDER. The distinct base-cell
    // overlap case below (ascending columns, overlapping widths) still exercises
    // INVALID_CELL_OVERLAP.
    ok &= check(term::validate_render_snapshot(duplicate_position).status ==
        term::Terminal_render_snapshot_status::INVALID_CELL_ORDER,
        "snapshot rejects duplicate explicit positions as out-of-order");

    term::Terminal_render_snapshot overlapping_base = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 3},
        make_viewport(1),
        12U);
    overlapping_base.cells.push_back({
        { 0, 0 },
        QStringLiteral("W"),
        0U,
        2,
        false,
    });
    overlapping_base.cells.push_back({
        { 0, 1 },
        QStringLiteral("X"),
        0U,
        1,
        false,
    });
    ok &= check(term::validate_render_snapshot(overlapping_base).status ==
        term::Terminal_render_snapshot_status::INVALID_CELL_OVERLAP,
        "snapshot rejects base cell overlap");

    term::Terminal_render_snapshot huge_width = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, 2},
        make_viewport(1),
        13U);
    huge_width.cells.push_back({
        { 0, 0 },
        QStringLiteral("X"),
        0U,
        std::numeric_limits<int>::max(),
        false,
    });
    ok &= check(term::validate_render_snapshot(huge_width).status ==
        term::Terminal_render_snapshot_status::INVALID_CELL_WIDTH,
        "snapshot rejects huge display width without overflow");

    term::Terminal_render_snapshot huge_sparse = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{
            std::numeric_limits<int>::max(),
            std::numeric_limits<int>::max(),
        },
        make_viewport(1),
        14U);
    ok &= check(term::validate_render_snapshot(huge_sparse).status ==
        term::Terminal_render_snapshot_status::OK,
        "snapshot validates huge sparse grid without allocation");

    term::Terminal_render_snapshot huge_missing_continuations = term::make_empty_render_snapshot(
        term::terminal_grid_size_t{1, std::numeric_limits<int>::max()},
        make_viewport(1),
        15U);
    huge_missing_continuations.cells.push_back({
        { 0, 0 },
        QStringLiteral("X"),
        0U,
        std::numeric_limits<int>::max(),
        false,
    });
    ok &= check(term::validate_render_snapshot(huge_missing_continuations).status ==
        term::Terminal_render_snapshot_status::INVALID_WIDE_CELL_CONTINUATION,
        "snapshot rejects huge missing continuations without width loop");

    return ok;
}

bool test_unicode_width_model()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model(2, 4);
    term::Terminal_screen_model_result result =
        model.ingest(bytes_from_hex("e4b880") + QByteArrayLiteral("X"));
    ok &= check(diagnostic_count(result) == 0, "CJK wide ingest has no diagnostics");
    ok &= check(model.row_text(0) == QString::fromUtf8("\xe4\xb8\x80" "X"),
        "CJK wide row text");
    ok &= check(model.cursor_position().row == 0 && model.cursor_position().column == 3,
        "CJK wide cursor position");

    term::Terminal_render_snapshot snapshot = model.render_snapshot(20U);
    ok &= check(snapshot.cells.size() == 3U, "CJK wide snapshot cell count");
    const term::Terminal_render_cell& wide_cell_0 = snapshot_cell_at_index(snapshot, 0U);
    const term::Terminal_render_cell& wide_cell_1 = snapshot_cell_at_index(snapshot, 1U);
    const term::Terminal_render_cell& wide_cell_2 = snapshot_cell_at_index(snapshot, 2U);
    ok &= check(wide_cell_0.position.column == 0 &&
        wide_cell_0.display_width == 2 &&
        !wide_cell_0.wide_continuation,
        "CJK wide base cell");
    ok &= check(wide_cell_1.position.column == 1 &&
        wide_cell_1.display_width == 0 &&
        wide_cell_1.wide_continuation,
        "CJK wide continuation cell");
    ok &= check(wide_cell_2.position.column == 2 &&
        wide_cell_2.text == QStringLiteral("X"),
        "CJK wide following cell");
    ok &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "CJK wide snapshot validates");

    model   = make_model(2, 4);
    result  = model.ingest(QByteArrayLiteral("abc") + bytes_from_hex("e4b880"));
    ok     &= check(diagnostic_count(result) == 0, "edge CJK wide ingest has no diagnostics");
    ok     &= check(model.row_text(0) == QStringLiteral("abc"), "edge CJK keeps first row text");
    ok     &= check(model.row_text(1) == QString::fromUtf8("\xe4\xb8\x80"),
        "edge CJK wraps to next row");
    ok     &= check(model.cursor_position().row == 1 && model.cursor_position().column == 2,
        "edge CJK cursor position");

    model     = make_model(2, 4);
    result    = model.ingest(QByteArrayLiteral("A") + bytes_from_hex("cc81"));
    ok       &= check(diagnostic_count(result) == 0, "combining mark ingest has no diagnostics");
    ok       &= check(model.row_text(0) == QString::fromUtf8("A\xcc\x81"),
        "combining mark attaches to previous cell");
    ok       &= check(model.cursor_position().row == 0 && model.cursor_position().column == 1,
        "combining mark does not advance cursor");
    snapshot  = model.render_snapshot(21U);
    ok       &= check(snapshot.cells.size() == 1U, "combining mark snapshot cell count");
    const term::Terminal_render_cell& combining_cell = snapshot_cell_at_index(snapshot, 0U);
    ok &= check(combining_cell.display_width == 1 && !combining_cell.wide_continuation,
        "combining mark remains single cell");

    model     = make_model(2, 4);
    result    = model.ingest(QByteArrayLiteral(" ") + bytes_from_hex("cc81"));
    ok       &= check(diagnostic_count(result) == 0,
        "combining mark after printed space has no diagnostics");
    ok       &= check(model.row_text(0) == QString::fromUtf8(" \xcc\x81"),
        "combining mark attaches to printed space");
    snapshot  = model.render_snapshot(24U);
    ok       &= check(snapshot.cells.size() == 1U,
        "printed space with combining mark snapshot cell count");
    const term::Terminal_render_cell& space_combining_cell =
        snapshot_cell_at_index(snapshot, 0U);
    ok &= check(space_combining_cell.text == QString::fromUtf8(" \xcc\x81") &&
        space_combining_cell.display_width == 1,
        "printed space with combining mark remains occupied cell");

    model     = make_model(2, 4);
    result    = model.ingest(bytes_from_hex("f09f9880"));
    ok       &= check(diagnostic_count(result) == 0, "emoji ingest has no diagnostics");
    ok       &= check(model.cursor_position().row == 0 && model.cursor_position().column == 2,
        "emoji advances by two cells");
    snapshot  = model.render_snapshot(22U);
    ok       &= check(snapshot.cells.size() == 2U, "emoji snapshot cell count");
    const term::Terminal_render_cell& emoji_cell = snapshot_cell_at_index(snapshot, 0U);
    const term::Terminal_render_cell& emoji_continuation =
        snapshot_cell_at_index(snapshot, 1U);
    ok &= check(emoji_cell.display_width == 2 && emoji_continuation.wide_continuation,
        "emoji snapshot uses wide continuation");

    model     = make_model(2, 4);
    result    = model.ingest(bytes_from_hex("e29da4efb88f"));
    ok       &= check(diagnostic_count(result) == 0, "VS16 heart ingest has no diagnostics");
    ok       &= check(model.cursor_position().row == 0 && model.cursor_position().column == 2,
        "VS16 heart widens cursor position");
    snapshot  = model.render_snapshot(23U);
    ok       &= check(snapshot.cells.size() == 2U, "VS16 heart snapshot cell count");
    const term::Terminal_render_cell& heart_cell = snapshot_cell_at_index(snapshot, 0U);
    const term::Terminal_render_cell& heart_continuation =
        snapshot_cell_at_index(snapshot, 1U);
    ok &= check(heart_cell.text == QString::fromUtf8("\xe2\x9d\xa4\xef\xb8\x8f") &&
        heart_cell.display_width == 2 &&
        heart_continuation.wide_continuation,
        "VS16 heart widens previous cell");

    model     = make_model(2, 4);
    result    = model.ingest(
        QByteArrayLiteral("AB\r") + bytes_from_hex("e29da4efb88f"));
    ok       &= check(diagnostic_count(result) == 0,
        "VS16 heart over occupied neighbor has no diagnostics");
    ok       &= check(model.row_text(0) == QString::fromUtf8("\xe2\x9d\xa4\xef\xb8\x8f"),
        "VS16 heart clears occupied neighbor");
    snapshot  = model.render_snapshot(25U);
    ok       &= check(snapshot.cells.size() == 2U,
        "VS16 heart over occupied neighbor snapshot cell count");
    const term::Terminal_render_cell& overwritten_heart = snapshot_cell_at_index(snapshot, 0U);
    const term::Terminal_render_cell& overwritten_heart_continuation =
        snapshot_cell_at_index(snapshot, 1U);
    ok &= check(overwritten_heart.display_width == 2 &&
        overwritten_heart_continuation.wide_continuation &&
        term::validate_render_snapshot(snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "VS16 heart over occupied neighbor snapshot validates");

    model     = make_model(1, 4);
    result    = model.ingest(bytes_from_hex("e28c9aefb88e") + QByteArrayLiteral("A"));
    ok       &= check(diagnostic_count(result) == 0, "VS15 emoji shrink ingest has no diagnostics");
    ok       &= check(model.row_text(0) == QString::fromUtf8("\xe2\x8c\x9a\xef\xb8\x8e" "A"),
        "VS15 emoji shrink clears old continuation");
    ok       &= check(model.cursor_position().row == 0 && model.cursor_position().column == 2,
        "VS15 emoji shrink cursor position");
    snapshot  = model.render_snapshot(26U);
    ok       &= check(snapshot.cells.size() == 2U, "VS15 emoji shrink snapshot cell count");
    ok       &= check(snapshot_cell_at_index(snapshot, 0U).display_width == 1 &&
        snapshot_cell_at_index(snapshot, 1U).position.column == 1,
        "VS15 emoji shrink leaves next column reusable");
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "VS15 emoji shrink snapshot validates");

    model     = make_model(1, 1);
    result    = model.ingest(bytes_from_hex("e29da4efb88f"));
    ok       &= check(diagnostic_count(result) == 0, "one-column VS16 heart has no diagnostics");
    ok       &= check(model.row_text(0) == QString::fromUtf8("\xe2\x9d\xa4\xef\xb8\x8f"),
        "one-column VS16 heart remains representable");
    snapshot  = model.render_snapshot(27U);
    ok       &= check(snapshot.cells.size() == 1U, "one-column VS16 heart snapshot cell count");
    ok       &= check(snapshot_cell_at_index(snapshot, 0U).display_width == 1,
        "one-column VS16 heart is clamped to one cell");
    ok       &= check(term::validate_render_snapshot(snapshot).status ==
        term::Terminal_render_snapshot_status::OK,
        "one-column VS16 heart snapshot validates");

    model     = make_model(2, 4);
    result    = model.ingest(
        QByteArrayLiteral("abc") + bytes_from_hex("e29da4efb88f"));
    ok       &= check(diagnostic_count(result) == 0, "edge VS16 heart ingest has no diagnostics");
    ok       &= check(model.row_text(0) == QStringLiteral("abc"),
        "edge VS16 heart clears narrow base before wrap");
    ok       &= check(model.row_text(1) == QString::fromUtf8("\xe2\x9d\xa4\xef\xb8\x8f"),
        "edge VS16 heart wraps widened cluster");
    ok       &= check(model.cursor_position().row == 1 && model.cursor_position().column == 2,
        "edge VS16 heart cursor position");
    snapshot  = model.render_snapshot(28U);
    ok       &= check(snapshot.cells.size() == 5U, "edge VS16 heart snapshot cell count");
    const term::Terminal_render_cell& edge_heart = snapshot_cell_at_index(snapshot, 3U);
    const term::Terminal_render_cell& edge_heart_continuation =
        snapshot_cell_at_index(snapshot, 4U);
    ok &= check(edge_heart.position.row == 1 &&
        edge_heart.position.column == 0 &&
        edge_heart.display_width == 2 &&
        edge_heart_continuation.wide_continuation,
        "edge VS16 heart snapshot wraps as wide cell");

    model   = make_model(2, 4);
    result  = model.ingest(QByteArrayLiteral("abcd") + bytes_from_hex("cc81"));
    ok     &= check(diagnostic_count(result) == 0,
        "pending-wrap combining mark has no diagnostics");
    ok     &= check(model.row_text(0) == QString::fromUtf8("abcd\xcc\x81"),
        "pending-wrap combining mark attaches at right edge");
    ok     &= check(model.cursor_position().row == 0 && model.cursor_position().column == 3,
        "pending-wrap combining mark keeps cursor at right edge");
    ok     &= check(term::validate_render_snapshot(model.render_snapshot(29U)).status ==
        term::Terminal_render_snapshot_status::OK,
        "pending-wrap combining snapshot validates");

    model   = make_model(1, 4);
    result  = model.ingest(QByteArrayLiteral("\x1b[?7labcd") + bytes_from_hex("cc81"));
    ok     &= check(diagnostic_count(result) == 0,
        "autowrap-off margin combining mark has no diagnostics");
    ok     &= check(model.row_text(0) == QString::fromUtf8("abcd\xcc\x81"),
        "autowrap-off margin combining mark attaches to right edge");
    ok     &= check(model.cursor_position().row == 0 && model.cursor_position().column == 3,
        "autowrap-off margin combining mark keeps cursor at right edge");
    ok     &= check(term::validate_render_snapshot(model.render_snapshot(30U)).status ==
        term::Terminal_render_snapshot_status::OK,
        "autowrap-off margin combining snapshot validates");

    model   = make_model(2, 4);
    result  = model.ingest(
        bytes_from_hex("e4b880") + QByteArrayLiteral("A\x1b[2;1HB") +
        bytes_from_hex("cc81"));
    ok     &= check(diagnostic_count(result) == 0, "wide visible-text setup has no diagnostics");
    ok     &= check(model.visible_text() == QString::fromUtf8("\xe4\xb8\x80" "A\nB\xcc\x81"),
        "visible text preserves wide and combining clusters");

    return ok;
}

bool test_incremental_byte_stream_boundaries()
{
    bool                               ok     = true;
    term::Terminal_screen_model        model  = make_model();
    term::Terminal_screen_model_result result = model.ingest(bytes_from_hex("e282"));
    ok &= check(diagnostic_count(result) == 0, "split UTF-8 prefix waits for continuation");
    ok &= check_no_screen_mutation(result, model, "split UTF-8 prefix does not mutate screen");

    result  = model.ingest(bytes_from_hex("ac"));
    ok     &= check(diagnostic_count(result) == 0, "split UTF-8 completes without diagnostic");
    ok     &= check(model.row_text(0) == QString::fromUtf8("\xe2\x82\xac"),
        "split UTF-8 inserts completed scalar");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]0;split"));
    ok     &= check(diagnostic_count(result) == 0, "split OSC title waits for terminator");
    ok     &= check_no_screen_mutation(result, model, "split OSC title does not mutate screen");
    ok     &= check(model.title().isEmpty(), "split OSC title does not publish early");

    result  = model.ingest(QByteArrayLiteral("-title\aX"));
    ok     &= check(diagnostic_count(result) == 0, "split OSC title completes without diagnostic");
    ok     &= check(title_notification_count(result) == 1,
        "split OSC title emits title notification");
    ok     &= check(model.title() == QStringLiteral("split-title"), "split OSC title is published");
    ok     &= check(model.row_text(0) == QStringLiteral("X"), "parser resumes after split OSC");

    model   = make_model();
    result  = model.ingest(
        QByteArrayLiteral("\x1b]0;") +
        bytes_from_hex("e29cbb") +
        QByteArrayLiteral(" Terminal App\a"));
    ok     &= check(diagnostic_count(result) == 0,
        "OSC UTF-8 title continuation byte is not treated as ST");
    ok     &= check(title_notification_count(result) == 1,
        "OSC UTF-8 title emits title notification");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::PRINT_TEXT) == 0,
        "OSC UTF-8 title with 0x9c continuation emits no leaked text");
    ok     &= check(model.title() ==
        QString::fromUtf8(bytes_from_hex("e29cbb") + QByteArrayLiteral(" Terminal App")),
        "OSC UTF-8 title with 0x9c continuation is published");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]0;") + bytes_from_hex("e2"));
    ok     &= check(diagnostic_count(result) == 0,
        "split OSC UTF-8 title waits after lead byte");
    ok     &= check(model.title().isEmpty(), "split OSC UTF-8 title does not publish early");

    result  = model.ingest(bytes_from_hex("9cbb") + QByteArrayLiteral(" Terminal App\a"));
    ok     &= check(diagnostic_count(result) == 0,
        "split OSC UTF-8 title continuation byte is not treated as ST");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::PRINT_TEXT) == 0,
        "split OSC UTF-8 title with 0x9c continuation emits no leaked text");
    ok     &= check(model.title() ==
        QString::fromUtf8(bytes_from_hex("e29cbb") + QByteArrayLiteral(" Terminal App")),
        "split OSC UTF-8 title with 0x9c continuation is published");

    model   = make_model();
    result  = model.ingest(
        QByteArrayLiteral("\x1b]2;") +
        bytes_from_hex("e29cb6") +
        QByteArrayLiteral(" Terminal App\x1b\\"));
    ok     &= check(diagnostic_count(result) == 0,
        "OSC 2 UTF-8 title with ST terminator has no diagnostics");
    ok     &= check(title_notification_count(result) == 1,
        "OSC 2 UTF-8 title with ST terminator emits title notification");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::PRINT_TEXT) == 0,
        "OSC 2 UTF-8 title with ST terminator emits no leaked text");
    ok     &= check(model.title() ==
        QString::fromUtf8(bytes_from_hex("e29cb6") + QByteArrayLiteral(" Terminal App")),
        "OSC 2 UTF-8 title with ST terminator is published");

    model = make_model();
    QByteArray raw_st_title = QByteArrayLiteral("\x1b]0;raw-st");
    raw_st_title.append(static_cast<char>(0x9c));
    result  = model.ingest(raw_st_title);
    ok     &= check(diagnostic_count(result) == 0, "OSC raw 8-bit ST title has no diagnostic");
    ok     &= check(model.title() == QStringLiteral("raw-st"),
        "OSC raw 8-bit ST still terminates title");

    model = make_model();
    QByteArray malformed_utf8_st_title = QByteArrayLiteral("\x1b]0;");
    malformed_utf8_st_title.append(bytes_from_hex("e0"));
    malformed_utf8_st_title.append(static_cast<char>(0x9c));
    malformed_utf8_st_title.append('X');
    result = model.ingest(malformed_utf8_st_title);
    ok &= check(model.row_text(0) == QStringLiteral("X"),
        "malformed OSC UTF-8 does not hide raw 8-bit ST terminator");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b[?9999"));
    ok     &= check(diagnostic_count(result) == 0, "split CSI waits for final byte");
    ok     &= check_no_screen_mutation(result, model, "split CSI does not leak parameters");

    result  = model.ingest(QByteArrayLiteral("hX"));
    ok     &= check(diagnostic_count(result) == 1, "unsupported split CSI emits diagnostic");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::CSI,
        "unsupported split CSI diagnostic family");
    ok     &= check(model.row_text(0) == QStringLiteral("X"), "parser resumes after split CSI");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1bPsplit\x1b"));
    ok     &= check(diagnostic_count(result) == 0, "split ST prefix waits inside string");
    ok     &= check_no_screen_mutation(result, model, "split ST prefix does not mutate screen");

    result  = model.ingest(QByteArrayLiteral("\\Z"));
    ok     &= check(diagnostic_count(result) == 1, "split ST terminates string");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::DCS,
        "split ST diagnostic family");
    ok     &= check(model.row_text(0) == QStringLiteral("Z"), "parser resumes after split ST");

    return ok;
}

bool test_osc_title_limit_and_clipboard_deny()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    term::Terminal_screen_model_result result =
        model.ingest(QByteArray("\x1b]0;first\a", 10));
    ok &= check(diagnostic_count(result) == 0, "OSC title has no diagnostics");
    ok &= check(title_notification_count(result) == 1, "OSC title emits title notification");
    ok &= check(icon_name_notification_count(result) == 1,
        "OSC 0 emits icon name notification");
    ok &= check(model.title() == QStringLiteral("first"), "OSC 0 sets title");
    ok &= check(model.icon_name() == QStringLiteral("first"), "OSC 0 sets icon name");

    result  = model.ingest(QByteArrayLiteral("\x1b]1;spinner-frame\a"));
    ok     &= check(diagnostic_count(result) == 0, "OSC 1 icon name has no diagnostics");
    ok     &= check(title_notification_count(result) == 0,
        "OSC 1 does not emit title notification");
    ok     &= check(icon_name_notification_count(result) == 1,
        "OSC 1 emits icon name notification");
    ok     &= check(model.title() == QStringLiteral("first"), "OSC 1 preserves title");
    ok     &= check(model.icon_name() == QStringLiteral("spinner-frame"),
        "OSC 1 sets icon name");

    result  = model.ingest(QByteArrayLiteral("\x1b]2;window-title\a"));
    ok     &= check(diagnostic_count(result) == 0, "OSC 2 title has no diagnostics");
    ok     &= check(title_notification_count(result) == 1, "OSC 2 emits title notification");
    ok     &= check(icon_name_notification_count(result) == 0,
        "OSC 2 does not emit icon name notification");
    ok     &= check(model.title() == QStringLiteral("window-title"), "OSC 2 sets title");
    ok     &= check(model.icon_name() == QStringLiteral("spinner-frame"),
        "OSC 2 preserves icon name");

    QByteArray title_overflow("\x1b]2;", 4);
    title_overflow.append(QByteArray(static_cast<int>(term::k_title_scalar_limit + 1U), 'a'));
    title_overflow.append('\a');
    result  = model.ingest(title_overflow);
    ok     &= check(model.title() == QStringLiteral("window-title"),
        "title overflow preserves previous title");
    ok     &= check(diagnostic_count(result) == 1, "title overflow emits diagnostic");
    ok     &= check(title_notification_count(result) == 0, "title overflow emits no notification");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::SET_TITLE) == 0,
        "title overflow emits no title mutation");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::TITLE_LIMIT_EXCEEDED,
        "title overflow diagnostic code");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::OSC,
        "title overflow diagnostic family");
    ok     &= check(first_diagnostic(result).recovery ==
        term::Parser_recovery_strategy::DISCARD_STRING,
        "title overflow recovery");
    ok     &= check(first_diagnostic(result).limit_bytes == term::k_title_scalar_limit,
        "title overflow limit");
    ok     &= check(first_diagnostic(result).raw_payload_size == term::k_title_scalar_limit + 1U,
        "title overflow raw size");

    QByteArray icon_name_overflow("\x1b]1;", 4);
    icon_name_overflow.append(
        QByteArray(static_cast<int>(term::k_title_scalar_limit + 1U), 'b'));
    icon_name_overflow.append('\a');
    result  = model.ingest(icon_name_overflow);
    ok     &= check(model.title() == QStringLiteral("window-title"),
        "OSC 1 overflow preserves previous title");
    ok     &= check(model.icon_name() == QStringLiteral("spinner-frame"),
        "OSC 1 overflow preserves previous icon name");
    ok     &= check(diagnostic_count(result) == 1, "OSC 1 overflow emits diagnostic");
    ok     &= check(title_notification_count(result) == 0,
        "OSC 1 overflow emits no title notification");
    ok     &= check(icon_name_notification_count(result) == 0,
        "OSC 1 overflow emits no icon name notification");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::SET_TITLE) == 0,
        "OSC 1 overflow emits no title mutation");
    ok     &= check(
        screen_mutation_kind_count(result, term::Screen_mutation_kind::SET_ICON_NAME) == 0,
        "OSC 1 overflow emits no icon name mutation");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::TITLE_LIMIT_EXCEEDED,
        "OSC 1 overflow diagnostic code");
    ok     &= check(first_diagnostic(result).limit_bytes == term::k_title_scalar_limit,
        "OSC 1 overflow limit");
    ok     &= check(first_diagnostic(result).raw_payload_size == term::k_title_scalar_limit + 1U,
        "OSC 1 overflow raw size");

    QByteArray combined_title_overflow("\x1b]0;", 4);
    combined_title_overflow.append(
        QByteArray(static_cast<int>(term::k_title_scalar_limit + 1U), 'c'));
    combined_title_overflow.append('\a');
    result  = model.ingest(combined_title_overflow);
    ok     &= check(model.title() == QStringLiteral("window-title"),
        "OSC 0 overflow preserves previous title");
    ok     &= check(model.icon_name() == QStringLiteral("spinner-frame"),
        "OSC 0 overflow preserves previous icon name");
    ok     &= check(diagnostic_count(result) == 1, "OSC 0 overflow emits diagnostic");
    ok     &= check(title_notification_count(result) == 0,
        "OSC 0 overflow emits no title notification");
    ok     &= check(icon_name_notification_count(result) == 0,
        "OSC 0 overflow emits no icon name notification");
    ok     &= check(screen_mutation_kind_count(result, term::Screen_mutation_kind::SET_TITLE) == 0,
        "OSC 0 overflow emits no title mutation");
    ok     &= check(
        screen_mutation_kind_count(result, term::Screen_mutation_kind::SET_ICON_NAME) == 0,
        "OSC 0 overflow emits no icon name mutation");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::TITLE_LIMIT_EXCEEDED,
        "OSC 0 overflow diagnostic code");
    ok     &= check(first_diagnostic(result).limit_bytes == term::k_title_scalar_limit,
        "OSC 0 overflow limit");
    ok     &= check(first_diagnostic(result).raw_payload_size == term::k_title_scalar_limit + 1U,
        "OSC 0 overflow raw size");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]52;c;Y29weQ==\x1b\\"));
    ok     &= check(host_request_count(result) == 1, "OSC 52 write emits host request");
    ok     &= check(first_host_request(result).request_id == 1U, "OSC 52 write request id");
    ok     &= check(first_host_request(result).target_selection == QStringLiteral("c"),
        "OSC 52 write target selection");
    ok     &= check(first_host_request(result).decoded_payload == QByteArrayLiteral("copy"),
        "OSC 52 write decoded payload");
    ok     &= check(first_host_request(result).raw_payload_size ==
        static_cast<std::size_t>(QByteArrayLiteral("52;c;Y29weQ==").size()),
        "OSC 52 write raw payload size");
    ok     &= check(first_host_request(result).source_sequence == QStringLiteral("OSC 52 write"),
        "OSC 52 write source sequence");
    ok     &= check(diagnostic_count(result) == 1, "OSC 52 write emits deny diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::CLIPBOARD_WRITE_DENIED,
        "OSC 52 write deny diagnostic code");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        static_cast<std::size_t>(QByteArrayLiteral("52;c;Y29weQ==").size()),
        term::k_osc_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "OSC 52 write deny metadata");
    ok     &= check(terminal_reply_count(result) == 0, "OSC 52 write emits no terminal reply");
    ok     &= check_no_screen_mutation(result, model, "OSC 52 write does not mutate screen");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]52;c;not*base64\x1b\\"));
    ok     &= check(host_request_count(result) == 0, "malformed OSC 52 write emits no host request");
    ok     &= check(diagnostic_count(result) == 1, "malformed OSC 52 write emits diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::CLIPBOARD_WRITE_DENIED,
        "malformed OSC 52 write deny diagnostic code");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        static_cast<std::size_t>(QByteArrayLiteral("52;c;not*base64").size()),
        term::k_osc_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "malformed OSC 52 write deny metadata");
    ok     &= check_no_screen_mutation(result, model, "malformed OSC 52 write does not mutate screen");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]52;c\x1b\\"));
    ok     &= check(host_request_count(result) == 0,
        "malformed OSC 52 write shape emits no host request");
    ok     &= check(diagnostic_count(result) == 1, "malformed OSC 52 write shape emits diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::CLIPBOARD_WRITE_DENIED,
        "malformed OSC 52 write shape deny diagnostic code");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        static_cast<std::size_t>(QByteArrayLiteral("52;c").size()),
        term::k_osc_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "malformed OSC 52 write shape deny metadata");
    ok     &= check_no_screen_mutation(result, model,
        "malformed OSC 52 write shape does not mutate screen");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]52;c;?\x1b\\"));
    ok     &= check(host_request_count(result) == 0, "OSC 52 read emits no host request");
    ok     &= check(diagnostic_count(result) == 1, "OSC 52 read emits deny diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::CLIPBOARD_READ_DENIED,
        "OSC 52 read deny diagnostic code");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        static_cast<std::size_t>(QByteArrayLiteral("52;c;?").size()),
        term::k_osc_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "OSC 52 read deny metadata");
    ok     &= check(terminal_reply_count(result) == 0, "OSC 52 read emits no terminal reply");
    ok     &= check_no_screen_mutation(result, model, "OSC 52 read does not mutate screen");

    return ok;
}

QByteArray over_limit_string(char introducer, std::size_t limit)
{
    QByteArray bytes;
    bytes.append('\x1b');
    bytes.append(introducer);
    bytes.append(QByteArray(static_cast<int>(limit + 1U), 'x'));
    bytes.append("\x1b\\", 2);
    bytes.append('R');
    return bytes;
}

bool check_over_limit_family(
    char                           introducer,
    std::size_t                    limit,
    term::Parser_sequence_family   family,
    const char*                    label)
{
    term::Terminal_screen_model model = make_model();
    const term::Terminal_screen_model_result result =
        model.ingest(over_limit_string(introducer, limit));

    bool ok = true;
    ok &= check(diagnostic_count(result) == 1, label);
    ok &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::PAYLOAD_LIMIT_EXCEEDED,
        label);
    ok &= check(first_diagnostic(result).family == family, label);
    ok &= check_diagnostic_metadata(
        first_diagnostic(result),
        limit + 1U,
        limit,
        term::Parser_recovery_strategy::DISCARD_STRING,
        label);
    ok &= check(model.row_text(0) == QStringLiteral("R"), label);
    return ok;
}

bool test_string_payload_limits_and_recovery()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    QByteArray over_limit_osc("\x1b]", 2);
    over_limit_osc.append(QByteArray(static_cast<int>(term::k_osc_payload_limit_bytes + 1U), 'x'));
    over_limit_osc.append('\a');
    over_limit_osc.append("OK");

    term::Terminal_screen_model_result result = model.ingest(over_limit_osc);
    ok &= check(diagnostic_count(result) == 1, "over-limit OSC emits diagnostic");
    ok &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::PAYLOAD_LIMIT_EXCEEDED,
        "over-limit OSC diagnostic code");
    ok &= check(first_diagnostic(result).family == term::Parser_sequence_family::OSC,
        "over-limit OSC diagnostic family");
    ok &= check_diagnostic_metadata(
        first_diagnostic(result),
        term::k_osc_payload_limit_bytes + 1U,
        term::k_osc_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "over-limit OSC diagnostic metadata");
    ok &= check(model.row_text(0) == QStringLiteral("OK"), "parser recovers after OSC terminator");

    ok &= check_over_limit_family(
        'P',
        term::k_dcs_payload_limit_bytes,
        term::Parser_sequence_family::DCS,
        "DCS over-limit discard");
    ok &= check_over_limit_family(
        '_',
        term::k_apc_payload_limit_bytes,
        term::Parser_sequence_family::APC,
        "APC over-limit discard");
    ok &= check_over_limit_family(
        '^',
        term::k_pm_payload_limit_bytes,
        term::Parser_sequence_family::PM,
        "PM over-limit discard");
    ok &= check_over_limit_family(
        'X',
        term::k_sos_payload_limit_bytes,
        term::Parser_sequence_family::SOS,
        "SOS over-limit discard");

    model = make_model();
    QByteArray exact_limit_dcs("\x1bP", 2);
    exact_limit_dcs.append(QByteArray(static_cast<int>(term::k_dcs_payload_limit_bytes), 'x'));
    exact_limit_dcs.append("\x1b\\R", 3);
    result  = model.ingest(exact_limit_dcs);
    ok     &= check(diagnostic_count(result) == 1, "DCS exact payload limit accepted");
    ok     &= check(first_diagnostic(result).code == term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "DCS exact payload limit remains unsupported sequence");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        term::k_dcs_payload_limit_bytes,
        term::k_dcs_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "DCS exact payload limit diagnostic metadata");
    ok     &= check(model.row_text(0) == QStringLiteral("R"), "DCS exact limit resumes after ST");

    model = make_model();
    QByteArray incremental_dcs("\x1bP", 2);
    incremental_dcs.append(
        QByteArray(static_cast<int>(term::k_dcs_payload_limit_bytes - 1U), 'x'));
    result  = model.ingest(incremental_dcs);
    ok     &= check(diagnostic_count(result) == 0, "incremental DCS waits below limit");
    ok     &= check_no_screen_mutation(result, model, "incremental DCS below limit does not mutate");

    result  = model.ingest(QByteArrayLiteral("xx"));
    ok     &= check(diagnostic_count(result) == 1, "incremental DCS diagnoses when crossing limit");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::PAYLOAD_LIMIT_EXCEEDED,
        "incremental DCS over-limit code");
    ok     &= check_diagnostic_metadata(
        first_diagnostic(result),
        term::k_dcs_payload_limit_bytes + 1U,
        term::k_dcs_payload_limit_bytes,
        term::Parser_recovery_strategy::DISCARD_STRING,
        "incremental DCS over-limit metadata");
    ok     &= check_no_screen_mutation(result, model, "incremental DCS over-limit does not mutate");

    result  = model.ingest(QByteArrayLiteral("\x1b\\R"));
    ok     &= check(diagnostic_count(result) == 0, "incremental DCS over-limit emits no second diagnostic");
    ok     &= check(model.row_text(0) == QStringLiteral("R"),
        "incremental DCS resumes after over-limit ST");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1bPignored\x1b\\Z"));
    ok     &= check(diagnostic_count(result) == 1, "unsupported DCS emits diagnostic");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::UNSUPPORTED_SEQUENCE,
        "unsupported DCS diagnostic code");
    ok     &= check(first_diagnostic(result).recovery ==
        term::Parser_recovery_strategy::DISCARD_STRING,
        "unsupported DCS recovery strategy");
    ok     &= check(model.row_text(0) == QStringLiteral("Z"), "parser resumes after unsupported DCS");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1bPignored\aVISIBLE\x1b\\Z"));
    ok     &= check(diagnostic_count(result) == 1, "DCS ignores BEL terminator");
    ok     &= check(model.row_text(0) == QStringLiteral("Z"), "DCS BEL does not leak payload text");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1bPignored\x1b[?9999hX"));
    ok     &= check(diagnostic_count(result) == 2, "DCS recovers at CSI boundary");
    ok     &= check(diagnostic_at(result, 0).family == term::Parser_sequence_family::DCS,
        "DCS recovery diagnostic family");
    ok     &= check(diagnostic_at(result, 0).recovery ==
        term::Parser_recovery_strategy::RESET_TO_GROUND,
        "DCS recovery diagnostic strategy");
    ok     &= check(diagnostic_at(result, 1).family == term::Parser_sequence_family::CSI,
        "CSI after DCS recovery diagnostic family");
    ok     &= check(model.row_text(0) == QStringLiteral("X"), "parser resumes after DCS recovery");

    model = make_model();
    QByteArray recovery_over_limit("\x1bP", 2);
    recovery_over_limit.append(
        QByteArray(static_cast<int>(term::k_dcs_payload_limit_bytes + 1U), 'x'));
    result  = model.ingest(recovery_over_limit);
    ok     &= check(diagnostic_count(result) == 1, "over-limit DCS before recovery boundary");
    ok     &= check(first_diagnostic(result).code ==
        term::Parser_diagnostic_code::PAYLOAD_LIMIT_EXCEEDED,
        "over-limit DCS recovery setup code");

    result  = model.ingest(QByteArrayLiteral("\x1b[?9999hY"));
    ok     &= check(diagnostic_count(result) == 1, "over-limit DCS recovers at CSI boundary");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::CSI,
        "over-limit DCS recovery reprocesses CSI");
    ok     &= check(model.row_text(0) == QStringLiteral("Y"),
        "parser resumes after over-limit DCS recovery");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b_ignored\x1b\\A\x1b^ignored\x1b\\B\x1bXignored\x1b\\C"));
    ok     &= check(diagnostic_count(result) == 3, "APC PM SOS unsupported diagnostics");
    ok     &= check(diagnostic_at(result, 0).family == term::Parser_sequence_family::APC,
        "APC diagnostic family");
    ok     &= check(diagnostic_at(result, 1).family == term::Parser_sequence_family::PM,
        "PM diagnostic family");
    ok     &= check(diagnostic_at(result, 2).family == term::Parser_sequence_family::SOS,
        "SOS diagnostic family");
    ok     &= check(diagnostic_at(result, 0).recovery ==
        term::Parser_recovery_strategy::DISCARD_STRING &&
        diagnostic_at(result, 1).recovery ==
            term::Parser_recovery_strategy::DISCARD_STRING &&
        diagnostic_at(result, 2).recovery ==
            term::Parser_recovery_strategy::DISCARD_STRING,
        "APC PM SOS recovery strategy");
    ok     &= check(model.row_text(0) == QStringLiteral("ABC"), "parser recovers after APC PM SOS");

    model   = make_model();
    result  = model.ingest(QByteArrayLiteral("\x1b]0;unterminated"));
    ok     &= check(diagnostic_count(result) == 0, "split unterminated string waits for more bytes");
    ok     &= check_no_screen_mutation(result, model, "unterminated title does not mutate screen");
    ok     &= check(model.title().isEmpty(), "unterminated title does not mutate title");

    return ok;
}

bool test_dec_stored_macros()
{
    bool ok = true;
    const auto define = [](int id, int deletion, int encoding, QByteArray body) {
        return QByteArray("\x1bP") + QByteArray::number(id) + ';' +
            QByteArray::number(deletion) + ';' + QByteArray::number(encoding) +
            "!z" + body + "\x1b\\";
    };
    const auto invoke = [](int id) {
        return QByteArray("\x1b[") + QByteArray::number(id) + "*z";
    };

    term::Terminal_screen_model model = make_model(3, 20);
    term::Terminal_screen_model_result result = model.ingest(
        define(1, 0, 0, QByteArrayLiteral("HELLO")) + invoke(1) + 'X');
    ok &= check(diagnostic_count(result) == 0,
        "DECDMAC and DECINVM accept literal text");
    ok &= check(model.row_text(0) == QStringLiteral("HELLOX"),
        "macro expands before later bytes in the same write");

    model = make_model(3, 20);
    result = model.ingest(define(1, 0, 0, QByteArray::fromHex("c2a0c3bf")) +
        invoke(1) + 'X');
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QString::fromUtf8("\xc2\xa0\xc3\xbfX"),
        "literal macro accepts GR bytes including A0 and BF");

    model = make_model(3, 20);
    model.ingest(define(1, 0, 0, QByteArrayLiteral("O")));
    QByteArray rejected_c1(1, static_cast<char>(0x9f));
    result = model.ingest(define(1, 0, 0, rejected_c1) + invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("O"),
        "literal macro rejects C1 bytes and preserves its previous definition");
    result = model.ingest(define(1, 0, 0, QByteArray::fromHex("e282ac")) + invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("OO"),
        "a UTF-8 character containing C1 continuation bytes rejects the definition");

    model = make_model(3, 20);
    QByteArray formatting = QByteArrayLiteral("A");
    for (unsigned int byte = 0x08U; byte <= 0x0dU; ++byte) {
        formatting.append(static_cast<char>(byte));
    }
    result = model.ingest(define(1, 0, 0, formatting + 'B') + invoke(1));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("AB"),
        "literal macro strips formatting bytes 08 through 0D before storage");

    model = make_model(3, 20);
    result = model.ingest(define(1, 0, 0, QByteArray(1, static_cast<char>(0xff))) +
        invoke(1) + 'X');
    ok &= check(diagnostic_count(result) == 1 &&
            model.row_text(0) == QStringLiteral("\ufffdX"),
        "literal macro accepts FF, then ordinary UTF-8 parsing replaces it");

    model = make_model(3, 20);
    const QByteArray styled_text = QByteArrayLiteral("\x1b[31mA");
    result = model.ingest(define(2, 0, 1, styled_text.toHex()) + invoke(2) + 'B');
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("AB"),
        "hex macro re-enters ordinary text and SGR parsing");
    const term::Terminal_render_snapshot styled_snapshot = model.render_snapshot(1U);
    const term::Terminal_render_cell* styled_cell =
        snapshot_cell_at_position(styled_snapshot, 0, 0);
    ok &= check(styled_cell != nullptr, "macro SGR prints a styled cell");
    if (styled_cell != nullptr) {
        const term::Terminal_text_style& style =
            styled_snapshot.styles[static_cast<std::size_t>(styled_cell->style_id)];
        ok &= check(style.foreground.kind == term::Terminal_color_ref_kind::PALETTE_INDEX &&
                style.foreground.palette_index == 1U,
            "macro SGR changes the printed cell's foreground");
    }

    model = make_model(3, 20);
    result = model.ingest(define(3, 0, 1, QByteArrayLiteral("!3;41;42")) + invoke(3));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("AAAB"),
        "hex macro repeat expands the specified byte sequence");

    model = make_model(3, 20);
    result = model.ingest(define(3, 0, 1, QByteArrayLiteral("!6144;;41")) + invoke(3));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("A"),
        "empty hex repetition consumes no stored bytes and later hex data remains");

    model = make_model(3, 20);
    const QByteArray null_macro_input =
        define(12, 0, 1, QByteArrayLiteral("00")) + invoke(12);
    result = model.ingest(null_macro_input);
    ok &= check(diagnostic_count(result) == 0 &&
            result.consumed_bytes == null_macro_input.size() &&
            model.row_text(0).isEmpty(),
        "a NUL-only macro completes at the end of host input without a visible action");
    result = model.ingest(QByteArrayLiteral("N"));
    ok &= check(model.row_text(0) == QStringLiteral("N"),
        "ordinary input resumes after an action-free macro");

    term::Terminal_byte_stream_parser parser;
    const QByteArray null_definition = define(12, 0, 1, QByteArrayLiteral("00"));
    qsizetype parsed = 0;
    parser.ingest(null_definition, parsed);
    const QByteArray null_invocation = invoke(12);
    parsed = 0;
    parser.ingest(null_invocation, parsed);
    ok &= check(parsed == null_invocation.size() && parser.macro_work_pending(),
        "a NUL-only macro is pending at the end of its invocation");
    const std::vector<term::Parser_action> null_actions =
        parser.ingest(null_invocation, parsed);
    ok &= check(null_actions.empty() && parser.macro_work_advanced() &&
            !parser.macro_work_pending(),
        "an action-free macro reports internal parser progress");

    model = make_model(3, 20);
    result = model.ingest(QByteArrayLiteral("\x1bP4;0;1!z41"));
    ok &= check(diagnostic_count(result) == 0, "split macro definition waits for ST");
    result = model.ingest(QByteArrayLiteral("42\x1b"));
    ok &= check(diagnostic_count(result) == 0, "split macro holds its final ESC");
    result = model.ingest(QByteArrayLiteral("\\\x1b[4*zC"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("ABC"),
        "split definition commits only at ST and resumes subsequent input");

    model = make_model(3, 20);
    model.ingest(define(1, 0, 0, QByteArrayLiteral("A")));
    model.ingest(define(1, 0, 1, QByteArrayLiteral("4")));
    model.ingest(define(64, 0, 0, QByteArrayLiteral("C")));
    model.ingest(define(1, 0, 1, QByteArrayLiteral("!2;4G;")));
    model.ingest(define(1, 2, 0, QByteArrayLiteral("C")));
    model.ingest(define(1, 0, 2, QByteArrayLiteral("C")));
    result = model.ingest(invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("A"),
        "invalid definitions leave an existing definition intact");
    model.ingest(define(1, 0, 0, QByteArrayLiteral("B")));
    result = model.ingest(invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("AB"),
        "a valid definition replaces the macro with the same ID");
    model.ingest(define(2, 1, 0, QByteArrayLiteral("D")));
    result = model.ingest(invoke(1) + invoke(2));
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("ABD"),
        "invalid definitions preserve stored macros; delete-all replaces the store");

    model = make_model(3, 20);
    model.ingest(define(1, 0, 0, QByteArrayLiteral("A")));
    result = model.ingest(QByteArrayLiteral("\x1bP1;0;0!zB\x18") + invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("A"),
        "CAN cancels an incomplete definition and resumes ordinary input");
    result = model.ingest(QByteArrayLiteral("\x1bP1;0;0!zC\x1a") + invoke(1));
    ok &= check(model.row_text(0) == QStringLiteral("AA"),
        "SUB cancels an incomplete definition and preserves the old macro");

    model = make_model(3, 20);
    QByteArray c1_definition(1, static_cast<char>(0x90));
    c1_definition += "0;0;0!zM";
    c1_definition.append(static_cast<char>(0x9c));
    result = model.ingest(c1_definition + invoke(0) + 'N');
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("MN"),
        "C1 DCS and ST delimit a macro definition");

    model = make_model(3, 20);
    model.ingest(define(8, 0, 0, QByteArrayLiteral("X")));
    model.ingest(define(9, 0, 1, (invoke(8) + 'Y').toHex()));
    result = model.ingest(invoke(9) + 'Z');
    ok &= check(diagnostic_count(result) == 0 &&
            model.row_text(0) == QStringLiteral("XYZ"),
        "nested macro expansion preserves source order");

    model = make_model(3, 20);
    model.set_cell_pixel_size({10, 20});
    const QByteArray sixel = QByteArrayLiteral("\x1bPq~\x1b\\");
    result = model.ingest(define(10, 0, 1, sixel.toHex()) + invoke(10) +
        QByteArrayLiteral("\x1b[2;1HR"));
    ok &= check(diagnostic_count(result) == 0 &&
            model.image_slice_for_testing(term::Terminal_buffer_id::PRIMARY, 0) != nullptr &&
            model.row_text(1) == QStringLiteral("R"),
        "macro Sixel takes the ordinary image dispatch and resumes later input");

    model = make_model(3, 20);
    const QByteArray clipboard_osc = QByteArrayLiteral("\x1b]52;c;Y29weQ==\x1b\\");
    result = model.ingest(define(5, 0, 1, clipboard_osc.toHex()) + invoke(5));
    ok &= check(host_request_count(result) == 1 &&
            first_host_request(result).decoded_payload == QByteArrayLiteral("copy"),
        "macro OSC 52 remains a host-mediated clipboard request");

    model = make_model(3, 20);
    const QByteArray self = invoke(6) + 'A';
    result = model.ingest(define(6, 0, 1, self.toHex()) + invoke(6) + 'B');
    ok &= check(diagnostic_count(result) == 1 &&
            model.row_text(0) == QStringLiteral("AB"),
        "recursive macro invocation is bounded and later input resumes");

    model = make_model(3, 20);
    model.ingest(define(7, 0, 0, QByteArrayLiteral("A")));
    result = model.ingest(QByteArrayLiteral("\x1b[?62n"));
    bool found_space_reply = false;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::TERMINAL_REPLY) {
            continue;
        }
        const term::Terminal_reply& reply = std::get<term::Terminal_reply>(action.payload);
        found_space_reply = reply.kind == term::Terminal_reply_kind::MACRO_SPACE &&
            reply.wire_bytes == QByteArrayLiteral("\x1b[383*{");
    }
    ok &= check(found_space_reply, "macro-space report reflects stored byte capacity");

    model = make_model(3, 20);
    model.ingest(define(0, 0, 0,
        QByteArray(static_cast<int>(term::Terminal_byte_stream_parser::k_macro_storage_limit_bytes),
            'A')));
    model.ingest(define(1, 0, 0, QByteArrayLiteral("B")));
    result = model.ingest(QByteArrayLiteral("\x1b[?62n") + invoke(1));
    found_space_reply = false;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::TERMINAL_REPLY) {
            continue;
        }
        const term::Terminal_reply& reply = std::get<term::Terminal_reply>(action.payload);
        found_space_reply = reply.kind == term::Terminal_reply_kind::MACRO_SPACE &&
            reply.wire_bytes == QByteArrayLiteral("\x1b[0*{");
    }
    ok &= check(found_space_reply && model.row_text(0).isEmpty(),
        "macro store rejects definitions past its six-kibibyte capacity");

    model = make_model(3, 20);
    QByteArray inert_dcs("\x1bP", 2);
    inert_dcs += QByteArray(6140, 'X');
    inert_dcs += "\x1b\\";
    QByteArray bounded_batch = define(11, 0, 1, inert_dcs.toHex());
    for (int index = 0; index < 172; ++index) {
        bounded_batch += invoke(11);
    }
    bounded_batch += 'Z';
    result = model.ingest(bounded_batch);
    int expansion_limit_diagnostics = 0;
    for (const term::Parser_action& action : result.actions) {
        if (term::parser_action_kind(action) != term::Parser_action_kind::DIAGNOSTIC) {
            continue;
        }
        const term::Parser_payload_diagnostic& diagnostic =
            std::get<term::Parser_payload_diagnostic>(action.payload);
        expansion_limit_diagnostics +=
            diagnostic.source_sequence == QStringLiteral("DECINVM expansion") ? 1 : 0;
    }
    ok &= check(expansion_limit_diagnostics == 2 &&
            model.row_text(0) == QStringLiteral("Z"),
        "macro expansion work is bounded and the host stream resumes");

    model = make_model(3, 20);
    model.ingest(define(7, 0, 0, QByteArrayLiteral("A")));
    result = model.ingest(QByteArrayLiteral("\x1b" "c") + invoke(7) + 'Z');
    ok &= check(model.row_text(0) == QStringLiteral("Z"),
        "RIS clears macro definitions before later input");
    return ok;
}

bool test_bounded_csi_recovery()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    QByteArray overlong_csi("\x1b[", 2);
    overlong_csi.append(
        QByteArray(static_cast<int>(term::k_control_sequence_pending_limit_bytes), ';'));

    term::Terminal_screen_model_result result = model.ingest(overlong_csi);
    ok &= check(diagnostic_count(result) == 1, "overlong CSI emits diagnostic");
    ok &= check(first_diagnostic(result).family == term::Parser_sequence_family::CSI,
        "overlong CSI diagnostic family");
    ok &= check(first_diagnostic(result).recovery ==
        term::Parser_recovery_strategy::DISCARD_SEQUENCE,
        "overlong CSI recovery strategy");
    ok &= check_no_screen_mutation(result, model, "overlong CSI does not mutate screen");

    result  = model.ingest(QByteArray(128, ';'));
    ok     &= check(diagnostic_count(result) == 0, "discarding CSI ignores continuation bytes");
    ok     &= check_no_screen_mutation(result, model, "discarding CSI continuation does not mutate");

    result  = model.ingest(QByteArrayLiteral("mZ"));
    ok     &= check(diagnostic_count(result) == 0, "discarding CSI stops at final byte");
    ok     &= check(model.row_text(0) == QStringLiteral("Z"), "parser resumes after overlong CSI");

    return ok;
}

bool test_unsupported_escape_does_not_leak()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    term::Terminal_screen_model_result result =
        model.ingest(QByteArrayLiteral("\x1b[?9999hX"));
    ok &= check(diagnostic_count(result) == 1, "unsupported CSI emits diagnostic");
    ok &= check(first_diagnostic(result).family == term::Parser_sequence_family::CSI,
        "unsupported CSI diagnostic family");
    ok &= check(model.row_text(0) == QStringLiteral("X"), "unsupported CSI does not leak text");

    result  = model.ingest(QByteArray("\x1b", 1) + QByteArrayLiteral("cY"));
    ok     &= check(diagnostic_count(result) == 1, "unsupported ESC emits diagnostic");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::ESC,
        "unsupported ESC diagnostic family");
    ok     &= check(model.row_text(0) == QStringLiteral("XY"), "unsupported ESC does not leak text");

    return ok;
}

// ESC ( B designates US-ASCII into G0. It is what xterm-256color's sgr0 and
// rmacs carry, so a host emits it on nearly every attribute reset, and reading
// it as a two-byte sequence left its "B" to be printed into the grid.
bool test_escape_intermediates_do_not_leak()
{
    bool ok = true;

    struct
    {
        const char* name;
        QByteArray  bytes;
    }
    cases[] = {
        {"ESC ( B",   QByteArray("ab\x1b(B",     5) + QByteArrayLiteral("cd")},
        {"ESC ( 0",   QByteArray("ab\x1b(0",     5) + QByteArrayLiteral("cd")},
        {"ESC ) 0",   QByteArray("ab\x1b)0",     5) + QByteArrayLiteral("cd")},
        {"ESC # 8",   QByteArray("ab\x1b#8",     5) + QByteArrayLiteral("cd")},
        {"ESC SP F",  QByteArray("ab\x1b F",     5) + QByteArrayLiteral("cd")},
        {"ESC % G",   QByteArray("ab\x1b%G",     5) + QByteArrayLiteral("cd")},
        {"sgr0",      QByteArray("ab\x1b(B\x1b[m", 8) + QByteArrayLiteral("cd")},
    };

    for (const auto& sequence_case : cases) {
        term::Terminal_screen_model              model  = make_model();
        const term::Terminal_screen_model_result result = model.ingest(sequence_case.bytes);
        ok &= check(model.row_text(0) == QStringLiteral("abcd"), sequence_case.name);
        ok &= check(diagnostic_count(result) == 1, "escape with intermediates emits diagnostic");
        ok &= check(first_diagnostic(result).family == term::Parser_sequence_family::ESC,
            "escape with intermediates diagnostic family");
    }

    // The sequence has to survive arriving across two reads, which is how a
    // repaint burst large enough to be split delivers it.
    const QByteArray split_case("ab\x1b(B""cd", 7);
    for (qsizetype cut = 1; cut < split_case.size(); ++cut) {
        term::Terminal_screen_model model = make_model();
        (void)model.ingest(QByteArrayView(split_case).sliced(0, cut));
        (void)model.ingest(QByteArrayView(split_case).sliced(cut));
        ok &= check(model.row_text(0) == QStringLiteral("abcd"),
            "ESC ( B split across reads does not leak text");
    }

    // A byte that cannot end a sequence abandons it instead of being swallowed
    // as its final byte.
    term::Terminal_screen_model model = make_model();
    (void)model.ingest(QByteArray("ab\x1b(\ncd", 7));
    ok &= check(model.row_text(0) == QStringLiteral("ab"),
        "control byte inside an escape sequence still executes");
    ok &= check(model.row_text(1) == QStringLiteral("  cd"),
        "parser resumes at the column the line feed kept");

    return ok;
}

bool test_bounded_escape_intermediate_recovery()
{
    bool ok = true;

    term::Terminal_screen_model model = make_model();
    QByteArray overlong_escape("\x1b", 1);
    overlong_escape.append(
        QByteArray(static_cast<int>(term::k_control_sequence_pending_limit_bytes), '('));

    term::Terminal_screen_model_result result =
        model.ingest(overlong_escape + QByteArrayLiteral("0A"));
    ok &= check(diagnostic_count(result) == 1, "overlong escape run emits diagnostic");
    ok &= check(first_diagnostic(result).family == term::Parser_sequence_family::ESC,
        "overlong escape run diagnostic family");
    ok &= check(first_diagnostic(result).recovery ==
        term::Parser_recovery_strategy::DISCARD_SEQUENCE,
        "overlong escape run recovery strategy");
    ok &= check(model.row_text(0) == QStringLiteral("A"),
        "overlong escape run discards its same-chunk final byte");

    model   = make_model();
    result  = model.ingest(overlong_escape);
    ok     &= check(diagnostic_count(result) == 1, "split overlong escape run emits diagnostic");
    ok     &= check_no_screen_mutation(result, model, "split overlong escape run does not mutate screen");

    result  = model.ingest(QByteArray(31, '('));
    ok     &= check(diagnostic_count(result) == 0,
        "first discarded escape intermediate-only chunk emits no new diagnostic");
    ok     &= check_no_screen_mutation(result, model,
        "first discarded escape intermediate-only chunk does not mutate screen");

    result  = model.ingest(QByteArray(47, '/'));
    ok     &= check(diagnostic_count(result) == 0,
        "second discarded escape intermediate-only chunk emits no new diagnostic");
    ok     &= check_no_screen_mutation(result, model,
        "second discarded escape intermediate-only chunk does not mutate screen");

    result  = model.ingest(QByteArrayLiteral("0B"));
    ok     &= check(diagnostic_count(result) == 0, "split overlong escape final emits no new diagnostic");
    ok     &= check(model.row_text(0) == QStringLiteral("B"),
        "overlong escape run discards its split final byte");

    model   = make_model();
    (void)model.ingest(QByteArrayLiteral("ab"));
    result  = model.ingest(overlong_escape);
    ok     &= check(diagnostic_count(result) == 1,
        "overlong escape before invalid terminator emits diagnostic");

    result  = model.ingest(QByteArrayLiteral("\nC"));
    ok     &= check(diagnostic_count(result) == 0,
        "invalid escape terminator after over-limit discard emits no new diagnostic");
    ok     &= check(model.row_text(0) == QStringLiteral("ab"),
        "invalid escape terminator preserves the preceding row");
    ok     &= check(model.row_text(1) == QStringLiteral("  C"),
        "invalid escape terminator is reprocessed as its existing control");

    return ok;
}

bool test_exact_limit_escape_prefix_stays_pending()
{
    bool ok = true;

    // The pending limit counts the bytes that have arrived. An escape run that
    // ends the chunk on its last permitted intermediate has no final byte to
    // count yet, so it is still a sequence the parser is allowed to hold.
    term::Terminal_screen_model model = make_model();
    QByteArray exact_limit_escape("\x1b", 1);
    exact_limit_escape.append(
        QByteArray(static_cast<int>(term::k_control_sequence_pending_limit_bytes) - 1, '('));

    term::Terminal_screen_model_result result = model.ingest(exact_limit_escape);
    ok &= check(diagnostic_count(result) == 0,
        "an escape prefix of exactly the pending limit stays pending");
    ok &= check_no_screen_mutation(result, model,
        "an escape prefix of exactly the pending limit does not mutate screen");

    // One more byte is what crosses the bound, and it crosses it once.
    result  = model.ingest(QByteArrayLiteral("0A"));
    ok     &= check(diagnostic_count(result) == 1,
        "the byte past the pending limit emits one diagnostic");
    ok     &= check(first_diagnostic(result).family == term::Parser_sequence_family::ESC,
        "the byte past the pending limit keeps the escape family");
    ok     &= check(first_diagnostic(result).recovery ==
        term::Parser_recovery_strategy::DISCARD_SEQUENCE,
        "the byte past the pending limit discards the escape sequence");
    ok     &= check(model.row_text(0) == QStringLiteral("A"),
        "the parser resumes after discarding the over-limit escape final");

    return ok;
}

bool test_primary_soft_wrap_reflow_preserves_source_row_stamps()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(4, 4);
    (void)model.ingest(QByteArrayLiteral("abcdefgh"));

    term::Terminal_retained_line_provenance first_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    term::Terminal_retained_line_provenance second_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    first_source.content_stamp_ms  = 1000;
    second_source.content_stamp_ms = 2000;
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        0,
        first_source);
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        1,
        second_source);

    (void)model.resize({4, 2});
    const qint64 expected_stamps[] = {1000, 1000, 2000, 2000};
    const QString expected_rows[] = {
        QStringLiteral("ab"),
        QStringLiteral("cd"),
        QStringLiteral("ef"),
        QStringLiteral("gh"),
    };
    for (int row = 0; row < 4; ++row) {
        const term::Terminal_retained_line_provenance provenance =
            model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                row);
        ok &= check(provenance.content_stamp_ms == expected_stamps[row],
            "reflowed rows retain the stamp of their source row");
        ok &= check(model.row_text(row).trimmed() == expected_rows[row],
            "reflowed row text stays in source order");
    }
    ok &= check(model.cursor_position().row == 3 && model.cursor_position().column == 1,
        "narrow reflow keeps the cursor after the final source cell");

    const term::Terminal_render_snapshot snapshot = model.render_snapshot(100U);
    ok &= check(term::validate_render_snapshot(snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "source-stamped narrow reflow produces a valid render snapshot");
    ok &= check(snapshot.visible_line_provenance.size() == 4U &&
            snapshot.visible_line_provenance[0].content_stamp_ms == 1000 &&
            snapshot.visible_line_provenance[1].content_stamp_ms == 1000 &&
            snapshot.visible_line_provenance[2].content_stamp_ms == 2000 &&
            snapshot.visible_line_provenance[3].content_stamp_ms == 2000,
        "render projection keeps each reflowed row's source stamp");
    return ok;
}

bool test_mixed_source_row_provenance_survives_reflow_round_trip()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(3, 4);
    (void)model.ingest(QByteArrayLiteral("abcdefgh"));

    term::Terminal_retained_line_provenance first_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    term::Terminal_retained_line_provenance second_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    first_source.content_stamp_ms  = 1000;
    second_source.content_stamp_ms = 2000;
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        0,
        first_source);
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        1,
        second_source);

    (void)model.resize({3, 3});
    ok &= check(model.row_text(0).trimmed() == QStringLiteral("abc") &&
            model.row_text(1).trimmed() == QStringLiteral("def") &&
            model.row_text(2).trimmed() == QStringLiteral("gh"),
        "three-column reflow places the source-row boundary inside the middle row");
    ok &= check(model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1).content_stamp_ms == 0,
        "a row with multiple source stamps does not claim one source timestamp");
    const term::Terminal_retained_line_provenance mixed_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    ok &= check(!mixed_provenance.content_stamp_is_unambiguous,
        "mixed-origin row marks its row-level timestamp as ambiguous");
    const std::vector<term::terminal_retained_line_content_origin_span_t> mixed_origins =
        model.retained_line_content_origin_spans_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1);
    ok &= check(mixed_origins.size() == 2U &&
            mixed_origins[0].first_column == 0 && mixed_origins[0].cell_count == 1 &&
            mixed_origins[0].origin.retained_line_id == first_source.retained_line_id &&
            mixed_origins[0].origin.content_stamp_ms == 1000 &&
            mixed_origins[1].first_column == 1 && mixed_origins[1].cell_count == 2 &&
            mixed_origins[1].origin.retained_line_id == second_source.retained_line_id &&
            mixed_origins[1].origin.content_stamp_ms == 2000,
        "mixed-origin row retains exact source provenance for each column range");
    const term::Terminal_render_snapshot mixed_snapshot = model.render_snapshot(101U);
    ok &= check(term::validate_render_snapshot(mixed_snapshot).status ==
            term::Terminal_render_snapshot_status::OK &&
            mixed_snapshot.visible_line_provenance.size() == 3U &&
            mixed_snapshot.visible_line_provenance[1].content_stamp_ms == 0,
        "render projection suppresses a timestamp when a row has mixed origins");

    (void)model.resize({3, 4});
    ok &= check(model.row_text(0).trimmed() == QStringLiteral("abcd") &&
            model.row_text(1).trimmed() == QStringLiteral("efgh"),
        "widening reflow restores the original source-row text boundaries");
    ok &= check(model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                0).content_stamp_ms == 1000 &&
            model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1).content_stamp_ms == 2000,
        "widening reflow recovers each source stamp after a mixed-origin row");
    return ok;
}

bool test_mixed_reflow_origin_spans_survive_scrollback_materialization()
{
    bool ok = true;
    term::Terminal_screen_model model = make_model(3, 4);
    (void)model.ingest(QByteArrayLiteral("abcdefgh"));

    term::Terminal_retained_line_provenance first_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 0);
    term::Terminal_retained_line_provenance second_source =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    first_source.content_stamp_ms = 1000;
    second_source.content_stamp_ms = 2000;
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        0,
        first_source);
    model.set_active_grid_retained_line_provenance_for_testing(
        term::Terminal_buffer_id::PRIMARY,
        1,
        second_source);

    (void)model.resize({3, 3});
    const term::Terminal_retained_line_provenance live_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    const std::vector<term::terminal_retained_line_content_origin_span_t> live_origins =
        model.retained_line_content_origin_spans_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1);
    ok &= check(live_provenance.content_stamp_ms == 0 &&
            !live_provenance.content_stamp_is_unambiguous &&
            live_origins.size() == 2U &&
            live_origins[0].first_column == 0 &&
            live_origins[0].cell_count == 1 &&
            live_origins[0].origin.retained_line_id == first_source.retained_line_id &&
            live_origins[0].origin.content_generation == first_source.content_generation &&
            live_origins[0].origin.source == first_source.source &&
            live_origins[0].origin.content_stamp_ms == 1000 &&
            live_origins[1].first_column == 1 &&
            live_origins[1].cell_count == 2 &&
            live_origins[1].origin.retained_line_id == second_source.retained_line_id &&
            live_origins[1].origin.content_generation == second_source.content_generation &&
            live_origins[1].origin.source == second_source.source &&
            live_origins[1].origin.content_stamp_ms == 2000,
        "narrow reflow creates a mixed row with two exact source spans");

    (void)model.ingest(QByteArrayLiteral("\x1b[3;1H\n\n"));
    ok &= check(model.scrollback_size() == 2,
        "scrolling the mixed row off the grid appends it to retained history");
    const term::Terminal_retained_line_provenance restored_provenance =
        model.retained_line_provenance_for_testing(term::Terminal_buffer_id::PRIMARY, 1);
    ok &= check(restored_provenance.content_stamp_ms == 0 &&
            !restored_provenance.content_stamp_is_unambiguous,
        "decoded scrollback row keeps its ambiguous row-level timestamp");

    const std::vector<term::terminal_retained_line_content_origin_span_t> restored_origins =
        model.retained_line_content_origin_spans_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1);
    bool origins_match = restored_origins.size() == live_origins.size();
    for (std::size_t index = 0U;
         origins_match && index < live_origins.size();
         ++index)
    {
        const auto& expected = live_origins[index];
        const auto& actual = restored_origins[index];
        origins_match =
            actual.first_column == expected.first_column &&
            actual.cell_count == expected.cell_count &&
            actual.origin.retained_line_id == expected.origin.retained_line_id &&
            actual.origin.content_generation == expected.origin.content_generation &&
            actual.origin.source == expected.origin.source &&
            actual.origin.content_stamp_ms == expected.origin.content_stamp_ms &&
            actual.origin.content_stamp_is_unambiguous ==
                expected.origin.content_stamp_is_unambiguous;
    }
    ok &= check(origins_match,
        "history decode/materialization preserves every source span and timestamp exactly");

    return ok;
}

bool test_primary_one_column_reflow_restores_wide_glyph_and_cursors()
{
    bool ok = true;
    const QByteArray wide_glyph = bytes_from_hex("e4b880");
    term::Terminal_screen_model model = make_model(3, 2);
    (void)model.ingest(
        wide_glyph + QByteArrayLiteral("\x1b" "7B\x1b[3;1H"));
    ok &= check(model.row_text(0).trimmed() == QString::fromUtf8(wide_glyph) &&
            model.row_text(1).trimmed() == QStringLiteral("B"),
        "wide glyph followed by text begins on the next source row");

    (void)model.resize({3, 1});
    const term::Terminal_render_snapshot narrow_snapshot = model.render_snapshot(101U);
    const term::Terminal_render_cell* narrow_cell =
        snapshot_cell_at_position(narrow_snapshot, 0, 0);
    ok &= check(model.row_text(0).trimmed() == QString::fromUtf8(wide_glyph),
        "one-column reflow keeps the wide glyph text");
    ok &= check(narrow_cell != nullptr && narrow_cell->display_width == 1 &&
            !narrow_cell->wide_continuation,
        "one-column render projection represents the clipped glyph as one cell");
    ok &= check(model.cursor_position().row == 2 && model.cursor_position().column == 0,
        "one-column reflow keeps the live cursor on its independently addressed row");
    ok &= check(term::validate_render_snapshot(narrow_snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "one-column wide-glyph projection remains a valid snapshot");

    (void)model.resize({3, 2});
    ok &= check(model.row_text(0).trimmed() == QString::fromUtf8(wide_glyph),
        "widening does not duplicate or discard the wide glyph text");
    ok &= check(model.row_text(1).trimmed() == QStringLiteral("B"),
        "widening does not skip text after a virtual continuation cell");
    ok &= check(model.cursor_position().row == 2 && model.cursor_position().column == 0,
        "widening preserves the live cursor row and column");
    const term::Terminal_render_snapshot wide_snapshot = model.render_snapshot(102U);
    const term::Terminal_render_cell* wide_base =
        snapshot_cell_at_position(wide_snapshot, 0, 0);
    const term::Terminal_render_cell* wide_continuation =
        snapshot_cell_at_position(wide_snapshot, 0, 1);
    ok &= check(wide_base != nullptr && wide_base->display_width == 2 &&
            !wide_base->wide_continuation,
        "widened render projection restores the wide glyph base width");
    ok &= check(wide_continuation != nullptr && wide_continuation->wide_continuation,
        "widened render projection restores the continuation cell");
    ok &= check(term::validate_render_snapshot(wide_snapshot).status ==
            term::Terminal_render_snapshot_status::OK,
        "widened wide-glyph projection remains a valid snapshot");

    term::Terminal_render_options render_options;
    render_options.default_background = QColor(9, 12, 16);
    render_options.default_foreground = QColor(196, 230, 201);
    render_options.cursor_color       = QColor(255, 255, 255);
    const term::Terminal_render_frame frame = term::build_terminal_render_frame(
        &wide_snapshot,
        QSizeF(160.0, 100.0),
        {10.0, 20.0, 14.0, 6.0},
        render_options,
        true);
    const term::Terminal_render_text_run* wide_run = nullptr;
    const term::Terminal_render_text_run* following_run = nullptr;
    bool continuation_run_found = false;
    for (const term::Terminal_render_text_run& run : frame.text_runs) {
        if (run.row == 0 && run.column == 0) {
            wide_run = &run;
        }
        if (run.row == 0 && run.column == 1) {
            continuation_run_found = true;
        }
        if (run.row == 1 && run.column == 0) {
            following_run = &run;
        }
    }
    ok &= check(wide_run != nullptr && wide_run->text == QString::fromUtf8(wide_glyph) &&
            wide_run->rect.width() == 20.0 && !continuation_run_found,
        "render frame projects one restored wide-glyph run across two cells");
    ok &= check(following_run != nullptr && following_run->text == QStringLiteral("B"),
        "render frame retains the text following the restored wide glyph");

    (void)model.ingest(QByteArrayLiteral("\x1b" "8"));
    ok &= check(model.cursor_position().row == 0 && model.cursor_position().column == 1,
        "saved cursor returns to the logical position after the wide glyph");
    (void)model.ingest(QByteArrayLiteral("X"));
    ok &= check(model.row_text(0).trimmed() == QString::fromUtf8(wide_glyph) &&
            model.row_text(1).trimmed() == QStringLiteral("X"),
        "restored pending-wrap state places following text on the next row");
    return ok;
}

bool test_wide_glyph_written_at_one_column_keeps_natural_width()
{
    bool ok = true;
    const QByteArray wide_glyph = bytes_from_hex("e4b880");
    term::Terminal_screen_model model = make_model(2, 1);
    (void)model.ingest(wide_glyph);

    const term::Terminal_render_snapshot narrow_snapshot = model.render_snapshot(103U);
    const term::Terminal_render_cell* narrow_cell =
        snapshot_cell_at_position(narrow_snapshot, 0, 0);
    ok &= check(narrow_cell != nullptr && narrow_cell->display_width == 1 &&
            !narrow_cell->wide_continuation,
        "a wide glyph written on a one-column grid projects as one visible cell");

    (void)model.resize({2, 2});
    const term::Terminal_render_snapshot wide_snapshot = model.render_snapshot(104U);
    const term::Terminal_render_cell* wide_base =
        snapshot_cell_at_position(wide_snapshot, 0, 0);
    const term::Terminal_render_cell* wide_continuation =
        snapshot_cell_at_position(wide_snapshot, 0, 1);
    ok &= check(wide_base != nullptr && wide_base->display_width == 2 &&
            wide_continuation != nullptr && wide_continuation->wide_continuation,
        "a wide glyph written at one column regains its base and continuation on expansion");
    ok &= check(model.row_text(0).trimmed() == QString::fromUtf8(wide_glyph) &&
            term::validate_render_snapshot(wide_snapshot).status ==
                term::Terminal_render_snapshot_status::OK,
        "one-column-origin wide glyph remains single text in a valid expanded snapshot");
    return ok;
}


bool test_one_column_wide_glyph_reaches_retained_history()
{
    bool ok = true;
    const std::vector<QByteArray> glyphs = {
        bytes_from_hex("e4b880"),
        bytes_from_hex("e29da4efb88f"),
    };
    for (const QByteArray& glyph : glyphs) {
        for (int scenario = 0; scenario < 3; ++scenario) {
            term::Terminal_screen_model model = make_model(1, scenario == 2 ? 1 : 2);
            try {
                if (scenario == 1) {
                    model = make_model(2, 2);
                    (void)model.ingest(glyph + QByteArrayLiteral("\x1b[2;1H"));
                    (void)model.resize({1, 1});
                }
                else {
                    (void)model.ingest(glyph);
                    if (scenario == 0) {
                        (void)model.resize({1, 1});
                    }
                    (void)model.ingest(QByteArrayLiteral("X"));
                }
            }
            catch (const std::exception& error) {
                std::cerr << "FAIL: clipped-wide history scenario " << scenario
                    << ": " << error.what() << '\n';
                ok = false;
                continue;
            }
            ok &= check(model.scrollback_size() == 1,
                "clipped wide row is archived during resize or subsequent scrolling");
            model.discard_retained_lookup_cache_for_testing();
            const auto cells = model.retained_history_row_cells_for_testing(
                term::Terminal_buffer_id::PRIMARY, 0);
            ok &= check(cells.has_value() && cells->size() == 1,
                "one-column retained row materializes after lookup-cache discard");
            if (!cells.has_value() || cells->size() != 1) {
                continue;
            }
            const auto& cell = cells->front();
            ok &= check(cell.text == QString::fromUtf8(glyph) && cell.occupied &&
                    !cell.wide_continuation && cell.display_width == 1 &&
                    cell.natural_display_width == 2,
                "retained materialization preserves clipped text and natural width");
            const auto metadata = model.retained_row_record_metadata_for_testing(
                term::Terminal_buffer_id::PRIMARY, 0);
            ok &= check(metadata.has_value() && metadata->source_width == 1,
                "archived clipped row retains its physical source width");
        }
    }
    return ok;
}

bool test_no_autowrap_wide_variation_glyph_reaches_retained_history()
{
    bool ok = true;
    const QString heart_with_emoji_presentation = QString::fromUtf8(
        "\xe2\x9d\xa4\xef\xb8\x8f");
    term::Terminal_screen_model model = make_model(1, 4);
    try {
        (void)model.ingest(
            QByteArrayLiteral("\x1b[?7l") + QByteArrayLiteral("abc") +
            heart_with_emoji_presentation.toUtf8() + QByteArrayLiteral("\n"));
    }
    catch (const std::exception& error) {
        std::cerr << "FAIL: wider no-autowrap clipped glyph archiving threw: "
            << error.what() << '\n';
        ok = false;
    }

    ok &= check(model.scrollback_size() == 1,
        "wider no-autowrap clipped wide row reaches retained history");
    model.discard_retained_lookup_cache_for_testing();
    const auto cells = model.retained_history_row_cells_for_testing(
        term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(cells.has_value() && cells->size() == 4,
        "right-margin clipped glyph materializes from retained history");
    if (!cells.has_value() || cells->size() != 4) {
        return false;
    }
    const auto& clipped = cells->back();
    ok &= check(clipped.text == heart_with_emoji_presentation && clipped.occupied &&
            !clipped.wide_continuation && clipped.display_width == 1 &&
            clipped.natural_display_width == 2,
        "right-margin retained cell preserves its natural wide-glyph width");
    const auto metadata = model.retained_row_record_metadata_for_testing(
        term::Terminal_buffer_id::PRIMARY, 0);
    ok &= check(metadata.has_value() && metadata->source_width == 4,
        "right-margin clipped row retains its multi-column source width");
    return ok;
}

bool test_no_autowrap_clipped_wide_glyph_survives_dch_history()
{
    bool ok = true;
    const QString heart_with_emoji_presentation = QString::fromUtf8(
        "\xe2\x9d\xa4\xef\xb8\x8f");
    for (int delete_count = 1; delete_count <= 3; ++delete_count) {
        const QByteArray delete_sequence = delete_count == 1
            ? QByteArrayLiteral("\x1b[H\x1b[P")
            : QByteArrayLiteral("\x1b[H\x1b[") +
                QByteArray::number(delete_count) + QByteArrayLiteral("P");
        term::Terminal_screen_model model = make_model(1, 4);
        try {
            (void)model.ingest(
                QByteArrayLiteral("\x1b[?7l") + QByteArrayLiteral("abc") +
                heart_with_emoji_presentation.toUtf8());
            (void)model.ingest(delete_sequence);
        }
        catch (const std::exception& error) {
            std::cerr << "FAIL: clipped-wide DCH setup threw: "
                << error.what() << '\n';
            ok = false;
            continue;
        }

        const int heart_column = 3 - delete_count;
        const term::Terminal_render_snapshot before_retention =
            model.render_snapshot(110U + static_cast<std::uint64_t>(delete_count));
        const term::Terminal_render_cell* clipped = snapshot_cell_at_position(
            before_retention, 0, heart_column);
        ok &= check(clipped != nullptr &&
                clipped->text == heart_with_emoji_presentation &&
                clipped->display_width == 1 && !clipped->wide_continuation,
            "DCH moves the clipped glyph while it remains one physical cell");
        term::Terminal_screen_model reflow_model = make_model(1, 4);
        (void)reflow_model.ingest(
            QByteArrayLiteral("\x1b[?7l") + QByteArrayLiteral("abc") +
            heart_with_emoji_presentation.toUtf8());
        (void)reflow_model.ingest(delete_sequence);
        (void)reflow_model.resize({1, 5});
        const term::Terminal_render_snapshot reflow_snapshot =
            reflow_model.render_snapshot(120U + static_cast<std::uint64_t>(delete_count));
        const term::Terminal_render_cell* reflowed_heart = snapshot_cell_at_position(
            reflow_snapshot, 0, heart_column);
        const term::Terminal_render_cell* reflowed_continuation =
            snapshot_cell_at_position(reflow_snapshot, 0, heart_column + 1);
        ok &= check(reflowed_heart != nullptr &&
                reflowed_heart->text == heart_with_emoji_presentation &&
                reflowed_heart->display_width == 2 &&
                !reflowed_heart->wide_continuation &&
                reflowed_continuation != nullptr &&
                reflowed_continuation->wide_continuation,
            "resizing after DCH restores the clipped glyph's natural two-cell span");

        std::vector<QString> expected_cells(4U, QStringLiteral(" "));
        if (delete_count == 1) {
            expected_cells[0] = QStringLiteral("b");
            expected_cells[1] = QStringLiteral("c");
        }
        else
        if (delete_count == 2) {
            expected_cells[0] = QStringLiteral("c");
        }
        expected_cells[static_cast<std::size_t>(heart_column)] =
            heart_with_emoji_presentation;

        QString expected_row_text;
        for (const QString& cell_text : expected_cells) {
            if (cell_text != QStringLiteral(" ")) {
                expected_row_text += cell_text;
            }
        }
        ok &= check(model.row_text(0).trimmed() == expected_row_text,
            "DCH leaves the expected surviving row text before retention");

        bool retained_without_throw = true;
        try {
            (void)model.ingest(QByteArrayLiteral("\n"));
        }
        catch (const std::exception& error) {
            std::cerr << "FAIL: clipped-wide DCH row retention threw: "
                << error.what() << '\n';
            retained_without_throw = false;
        }
        ok &= check(retained_without_throw,
            "DCH-shifted clipped-wide row can be archived without throwing");
        if (!retained_without_throw) {
            continue;
        }

        ok &= check(model.scrollback_size() == 1,
            "DCH-shifted row enters retained history");
        model.discard_retained_lookup_cache_for_testing();
        term::Terminal_search_row_text source;
        const term::terminal_search_column_span_t physical_span{heart_column, heart_column + 1};
        ok &= check(model.search_source_row_text(term::Terminal_buffer_id::PRIMARY, 0, source) &&
                source.view() == expected_row_text && source.source_width == 4 &&
                source.spans.size() == static_cast<std::size_t>(heart_column + 2) &&
                source.spans[static_cast<std::size_t>(heart_column)] == physical_span &&
                source.spans.back() == physical_span,
            "both code units of the clipped glyph map to its one stored column");
        const auto cells = model.retained_history_row_cells_for_testing(
            term::Terminal_buffer_id::PRIMARY, 0);
        ok &= check(cells.has_value() && cells->size() == 4U,
            "DCH-shifted row materializes after retained lookup-cache discard");
        if (!cells.has_value() || cells->size() != 4U) {
            continue;
        }

        for (std::size_t column = 0U; column < expected_cells.size(); ++column) {
            const auto& cell = cells->at(column);
            const bool expected_occupied =
                expected_cells[column] != QStringLiteral(" ");
            ok &= check(cell.text == expected_cells[column] &&
                    cell.display_width == 1 &&
                    cell.natural_display_width ==
                        (static_cast<int>(column) == heart_column ? 2 : 1) &&
                    cell.occupied == expected_occupied &&
                    !cell.wide_continuation,
                "retained DCH row preserves each physical cell and clipped natural width");
        }
    }
    return ok;
}


bool test_reflow_cursors_do_not_insert_a_wide_wrap_margin()
{
    bool ok = true;
    const QByteArray wide_glyph = bytes_from_hex("e4b8ad");
    const QString joined_text =
        QStringLiteral("abc") + QString::fromUtf8(wide_glyph) + QStringLiteral("x");
    for (const bool saved_cursor : {false, true}) {
        for (const bool live_cursor_in_gap : {false, true}) {
            term::Terminal_screen_model model = make_model(4, 4);
            (void)model.ingest(QByteArrayLiteral("abc"));
            if (saved_cursor) {
                (void)model.ingest(QByteArrayLiteral("\x1b" "7"));
            }
            (void)model.ingest(wide_glyph + QByteArrayLiteral("x"));
            (void)model.ingest(live_cursor_in_gap
                ? QByteArrayLiteral("\x1b[1;4H")
                : QByteArrayLiteral("\x1b[3;1H"));
            (void)model.resize({4, 6});
            ok &= check(model.row_text(0).trimmed() == joined_text &&
                    model.row_text(1).trimmed().isEmpty(),
                "cursor in unused wide-wrap margin does not insert a content cell");
            if (live_cursor_in_gap) {
                ok &= check(model.cursor_position().row == 0 &&
                        model.cursor_position().column == 3,
                    "live gap cursor maps to the boundary before the wide glyph");
            }
            if (saved_cursor) {
                (void)model.ingest(QByteArrayLiteral("\x1b" "8"));
                ok &= check(model.cursor_position().row == 0 &&
                        model.cursor_position().column == 3,
                    "saved gap cursor restores before the wide glyph");
            }
            // Cursor boundaries must survive creating and removing the gap again.
            (void)model.resize({4, 4});
            (void)model.resize({4, 6});
            ok &= check(model.row_text(0).trimmed() == joined_text &&
                    model.row_text(1).trimmed().isEmpty(),
                "repeat narrow/wide reflow does not manufacture a margin cell");
        }
    }

    term::Terminal_screen_model written_margin = make_model(4, 4);
    (void)written_margin.ingest(QByteArrayLiteral("abc") + wide_glyph +
        QByteArrayLiteral("x\x1b[1;4HZ\x1b[3;1H"));
    (void)written_margin.resize({4, 7});
    ok &= check(written_margin.row_text(0).trimmed() ==
            QStringLiteral("abcZ") + QString::fromUtf8(wide_glyph) + QStringLiteral("x"),
        "real content written beyond an old early-wrap cut is retained");
    return ok;
}

bool test_reflow_origin_spans_are_cleared_on_mutation_and_replacement()
{
    bool ok = true;
    const auto stamp_source_rows = [](term::Terminal_screen_model& model)
    {
        (void)model.ingest(QByteArrayLiteral("abcdefgh"));
        term::Terminal_retained_line_provenance first_source =
            model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                0);
        term::Terminal_retained_line_provenance second_source =
            model.retained_line_provenance_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1);
        first_source.content_stamp_ms  = 1000;
        second_source.content_stamp_ms = 2000;
        model.set_active_grid_retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            0,
            first_source);
        model.set_active_grid_retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1,
            second_source);
        (void)model.resize({4, 3});
    };

    term::Terminal_screen_model mutated_model = make_model(4, 4);
    stamp_source_rows(mutated_model);
    ok &= check(mutated_model.retained_line_content_origin_spans_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1).size() == 2U,
        "mixed reflow row starts with two source-origin spans");
    (void)mutated_model.ingest(QByteArrayLiteral("\x1b[2;2HX"));
    const term::Terminal_retained_line_provenance mutated_provenance =
        mutated_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1);
    ok &= check(mutated_model.row_text(1).trimmed() == QStringLiteral("dXf") &&
            mutated_model.retained_line_content_origin_spans_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1).empty() &&
            mutated_provenance.content_stamp_ms > 0 &&
            mutated_provenance.content_stamp_is_unambiguous,
        "content mutation replaces old reflow spans with the row's new stamp");

    term::Terminal_screen_model replaced_model = make_model(4, 4);
    stamp_source_rows(replaced_model);
    (void)replaced_model.ingest(QByteArrayLiteral("\x1b[2;1H\x1b[L"));
    const term::Terminal_retained_line_provenance replaced_provenance =
        replaced_model.retained_line_provenance_for_testing(
            term::Terminal_buffer_id::PRIMARY,
            1);
    ok &= check(replaced_model.retained_line_content_origin_spans_for_testing(
                term::Terminal_buffer_id::PRIMARY,
                1).empty() &&
            replaced_provenance.content_stamp_ms == 0 &&
            replaced_provenance.content_stamp_is_unambiguous,
        "fresh replacement row has no stale content-origin spans");
    return ok;
}

}

int main()
{
    bool ok = true;
    ok &= test_config_validation();
    ok &= test_retained_history_capacity_override();
    ok &= test_oversize_retained_history_row_is_discarded();
    ok &= test_retained_history_row_cell_fields_round_trip();
    ok &= test_retained_search_source_preserves_stored_columns();
    ok &= test_structural_action_retention_can_be_disabled();
    ok &= test_printable_controls_wrap_and_scrollback();
    ok &= test_printable_ascii_span_semantics();
    ok &= test_single_width_bmp_span_semantics();
    ok &= test_erase_uses_current_style_for_blank_cells();
    ok &= test_utf8_replacement_and_snapshot();
    ok &= test_unicode_width_model();
    ok &= test_incremental_byte_stream_boundaries();
    ok &= test_osc_title_limit_and_clipboard_deny();
    ok &= test_string_payload_limits_and_recovery();
    ok &= test_dec_stored_macros();
    ok &= test_bounded_csi_recovery();
    ok &= test_unsupported_escape_does_not_leak();
    ok &= test_escape_intermediates_do_not_leak();
    ok &= test_bounded_escape_intermediate_recovery();
    ok &= test_exact_limit_escape_prefix_stays_pending();
    ok &= test_primary_soft_wrap_reflow_preserves_source_row_stamps();
    ok &= test_mixed_source_row_provenance_survives_reflow_round_trip();
    ok &= test_mixed_reflow_origin_spans_survive_scrollback_materialization();
    ok &= test_primary_one_column_reflow_restores_wide_glyph_and_cursors();
    ok &= test_wide_glyph_written_at_one_column_keeps_natural_width();
    ok &= test_one_column_wide_glyph_reaches_retained_history();
    ok &= test_no_autowrap_wide_variation_glyph_reaches_retained_history();
    ok &= test_no_autowrap_clipped_wide_glyph_survives_dch_history();
    ok &= test_reflow_cursors_do_not_insert_a_wide_wrap_margin();
    ok &= test_reflow_origin_spans_are_cleared_on_mutation_and_replacement();
    return ok ? 0 : 1;
}
