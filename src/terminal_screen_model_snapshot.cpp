#include "vnm_terminal/internal/terminal_screen_model.h"

#include "vnm_terminal/internal/hierarchical_profiler.h"
#include "vnm_terminal/internal/render_snapshot.h"
#include "vnm_terminal/internal/terminal_history_row_record_codec.h"
#include "vnm_terminal/terminal_canvas_frame.h"

#include <QByteArray>
#include <QChar>
#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace vnm_terminal::internal {

static_assert(
    k_terminal_image_slice_column_limit == k_terminal_screen_model_max_columns,
    "a snapshot accepts a slice exactly as far right as the model can place one");

namespace {

bool is_high_surrogate(QChar character)
{
    const ushort code_unit = character.unicode();
    return code_unit >= 0xd800U && code_unit <= 0xdbffU;
}

bool is_low_surrogate(QChar character)
{
    const ushort code_unit = character.unicode();
    return code_unit >= 0xdc00U && code_unit <= 0xdfffU;
}

bool is_single_unicode_scalar(QStringView text)
{
    if (text.size() == 1) {
        return !is_high_surrogate(text[0]) && !is_low_surrogate(text[0]);
    }

    return text.size() == 2 &&
        is_high_surrogate(text[0]) &&
        is_low_surrogate(text[1]);
}

QByteArray uri_from_hyperlink_identity_key(const QByteArray& identity_key)
{
    constexpr qsizetype uri_prefix_size = 4;
    constexpr qsizetype id_prefix_size  = 3;

    if (identity_key.startsWith(QByteArrayLiteral("uri:"))) {
        return identity_key.sliced(uri_prefix_size);
    }

    if (identity_key.startsWith(QByteArrayLiteral("id:"))) {
        const qsizetype separator = identity_key.indexOf('\x1f', id_prefix_size);
        if (separator >= 0 && separator + 1 < identity_key.size()) {
            return identity_key.sliced(separator + 1);
        }
    }

    return {};
}

}

Terminal_render_snapshot Terminal_screen_model::render_snapshot(std::uint64_t sequence) const
{
    Terminal_viewport_state viewport;
    viewport.active_buffer   = m_active_buffer_id;
    viewport.visible_rows    = m_config.grid_size.rows;
    viewport.scrollback_rows = m_active_buffer_id == Terminal_buffer_id::PRIMARY
        ? m_primary_backing.retained_history_size()
        : 0;

    Terminal_render_snapshot_request request;
    request.sequence                     = sequence;
    request.viewport                     = viewport;
    request.dirty_rows                   = dirty_rows();
    request.viewport_changed             = m_viewport_changed;
    request.mouse_reporting_mode_changed = m_mouse_reporting_mode_changed;
    return render_snapshot(request);
}

Terminal_render_snapshot Terminal_screen_model::render_snapshot(
    const Terminal_render_snapshot_request& request) const
{
    return render_snapshot_with_row_count(request, m_config.grid_size.rows);
}

Terminal_render_snapshot Terminal_screen_model::render_snapshot_with_row_count(
    const Terminal_render_snapshot_request& request,
    int row_count) const
{
    VNM_TERMINAL_PROFILE_SCOPE("Terminal_screen_model::render_snapshot");

#if VNM_TERMINAL_PROFILING_ENABLED
    if (m_profile_stats.enabled) {
        ++m_profile_stats.render_snapshot_requests;
        m_profile_stats.render_snapshot_dirty_rows_requested +=
            static_cast<std::uint64_t>(request.dirty_rows.size());
        if (request.viewport_changed) {
            ++m_profile_stats.render_snapshot_full_repaint_fallbacks;
            ++m_profile_stats.render_snapshot_viewport_fallbacks;
        }
    }
#endif

    Terminal_viewport_state viewport = request.viewport;
    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::viewport");

        viewport.active_buffer = m_active_buffer_id;
        viewport.visible_rows  = row_count;
        if (viewport.active_buffer == Terminal_buffer_id::ALTERNATE) {
            viewport.scrollback_rows  = 0;
            viewport.offset_from_tail = 0;
            viewport.follow_tail      = true;
        }
        else {
            viewport.scrollback_rows = scrollback_size();
            viewport.offset_from_tail =
                std::clamp(viewport.offset_from_tail, 0, viewport.scrollback_rows);
            viewport.follow_tail = viewport.offset_from_tail == 0;
        }
    }

    Terminal_render_snapshot snapshot =
        make_empty_render_snapshot(
            {row_count, m_config.grid_size.columns},
            viewport,
            request.sequence,
            request.publication_generation);
    snapshot.mouse_input               = request.mouse_input;
    snapshot.basis                     = request.basis;
    snapshot.purpose                   = request.purpose;
    snapshot.public_scroll_diagnostics = request.public_scroll_diagnostics;
    if (m_active_buffer_id == Terminal_buffer_id::PRIMARY) {
        snapshot.native_content_bottom_row_exclusive = primary_content_bottom_row_exclusive();
        snapshot.clear_page_start_row = m_clear_page_start_row;
    }
    snapshot.viewport.presentation = make_presentation_mapping(
        viewport.active_buffer,
        viewport.scrollback_rows,
        snapshot.native_content_bottom_row_exclusive,
        snapshot.clear_page_start_row);
    snapshot.presentation_rows = request.presentation_rows > 0
        ? request.presentation_rows : row_count;
    snapshot.presentation_offset_from_tail = request.presentation_offset_from_tail >= 0
        ? request.presentation_offset_from_tail : viewport.offset_from_tail;
    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::metadata");

        snapshot.cells.reserve(
            static_cast<std::size_t>(row_count) *
            static_cast<std::size_t>(m_config.grid_size.columns));
        snapshot.color_state                       = m_color_state;
        snapshot.styles                            = m_styles;
        snapshot.cursor.position                   = m_cursor;
        snapshot.cursor.shape                      = request.cursor_shape;
        snapshot.cursor.visible                    = m_modes.cursor_visible;
        snapshot.cursor.blink_enabled              = request.cursor_blink_enabled;
        snapshot.ime_preedit                       = request.ime_preedit;
        snapshot.metadata.processed_backend_callback_epoch =
            request.processed_backend_callback_epoch;
        snapshot.metadata.backend_geometry_in_sync = request.backend_geometry_in_sync;
        snapshot.metadata.row_origin_generation    = request.row_origin_generation;
        snapshot.metadata.visual_bell_active       = request.visual_bell_active;
        snapshot.metadata.mouse_reporting_mode_changed =
            request.mouse_reporting_mode_changed;
        snapshot.modes = m_modes;
    }

    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::dirty_rows");

        snapshot.dirty_row_ranges = compact_dirty_row_ranges(
            viewport_dirty_rows(viewport, request.dirty_rows),
            row_count,
            request.viewport_changed);
#if VNM_TERMINAL_PROFILING_ENABLED
        if (m_profile_stats.enabled) {
            std::uint64_t visible_dirty_rows = 0U;
            for (const Terminal_render_dirty_row_range& range : snapshot.dirty_row_ranges) {
                visible_dirty_rows += static_cast<std::uint64_t>(range.row_count);
            }
            m_profile_stats.render_snapshot_dirty_rows_visible += visible_dirty_rows;
            if (visible_dirty_rows == 0U) {
                ++m_profile_stats.render_snapshot_zero_dirty_publications;
            }
        }
#endif
    }

    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::append_rows");

#if VNM_TERMINAL_PROFILING_ENABLED
        const std::size_t snapshot_cells_before_append = snapshot.cells.size();
        std::uint64_t rows_visited                     = 0U;
        std::uint64_t rows_with_cells                  = 0U;
        std::uint64_t rows_borrowed                    = 0U;
        std::uint64_t rows_owned                       = 0U;
#endif
        {
            VNM_TERMINAL_PROFILE_SCOPE(
                "Terminal_screen_model::render_snapshot::append_rows::reserve");

            snapshot.visible_line_provenance.reserve(
                static_cast<std::size_t>(row_count));
        }
        std::map<QByteArray, Terminal_hyperlink_id> snapshot_hyperlink_ids;
        std::optional<terminal_snapshot_style_id_map_t> snapshot_style_ids;
        std::optional<terminal_hyperlink_identity_by_id_t>
            active_identity_keys_by_id;
        for (int row = 0; row < row_count; ++row) {
#if VNM_TERMINAL_PROFILING_ENABLED
            ++rows_visited;
#endif
            const viewport_row_t viewport_row{row};
            const snapshot_row_t snapshot_row = [&]() {
                VNM_TERMINAL_PROFILE_SCOPE(
                    "Terminal_screen_model::render_snapshot::append_rows::snapshot_row");

                return snapshot_row_from_viewport(viewport_row);
            }();

            std::optional<Viewport_row_cells> row_cells;
            {
                VNM_TERMINAL_PROFILE_SCOPE(
                    "Terminal_screen_model::render_snapshot::append_rows::viewport_row_cells");

                row_cells = viewport_row_cells(viewport, row);
            }
            if (row_cells.has_value()) {
#if VNM_TERMINAL_PROFILING_ENABLED
                ++rows_with_cells;
                if (row_cells->materialized()) {
                    ++rows_owned;
                }
                else {
                    ++rows_borrowed;
                }
#endif
                VNM_TERMINAL_PROFILE_SCOPE(
                    "Terminal_screen_model::render_snapshot::append_rows::append_cells");

                append_snapshot_cells_from_row(
                    snapshot,
                    row_cells->cells(),
                    snapshot_row.value,
                    row_cells->style_table(),
                    row_cells->hyperlink_identity_keys(),
                    snapshot_style_ids,
                    snapshot_hyperlink_ids,
                    active_identity_keys_by_id);
                set_render_snapshot_row_image(
                    snapshot,
                    snapshot_row.value,
                    std::move(row_cells->image_slice));
            }

            if (row_cells.has_value()) {
                const Terminal_retained_line_provenance& provenance = row_cells->provenance;
                std::optional<primary_backing_row_t> backing_row;
                {
                    VNM_TERMINAL_PROFILE_SCOPE(
                        "Terminal_screen_model::render_snapshot::append_rows::provenance::backing_row");

                    backing_row = primary_backing_row_from_viewport(viewport, viewport_row);
                }
                {
                    VNM_TERMINAL_PROFILE_SCOPE(
                        "Terminal_screen_model::render_snapshot::append_rows::provenance::append");

                    const int logical_row =
                        backing_row.has_value() ? backing_row->value : row;
                    snapshot.visible_line_provenance.push_back({
                        static_cast<std::int64_t>(logical_row),
                        provenance.retained_line_id,
                        provenance.content_generation,
                        provenance.content_stamp_ms,
                        provenance.source,
                    });
                }
            }
        }
#if VNM_TERMINAL_PROFILING_ENABLED
        if (m_profile_stats.enabled) {
            const std::uint64_t cells_emitted = static_cast<std::uint64_t>(
                snapshot.cells.size() - snapshot_cells_before_append);
            ++m_profile_stats.render_snapshots_constructed;
            m_profile_stats.render_snapshot_rows_visited      += rows_visited;
            m_profile_stats.render_snapshot_rows_materialized += rows_with_cells;
            m_profile_stats.render_snapshot_rows_borrowed     += rows_borrowed;
            m_profile_stats.render_snapshot_rows_owned        += rows_owned;
            m_profile_stats.render_snapshot_rows_built_from_model_storage +=
                rows_with_cells;
            m_profile_stats.render_snapshot_model_row_accessor_borrows +=
                rows_borrowed;
            m_profile_stats.render_snapshot_cells_scanned     +=
                rows_with_cells *
                static_cast<std::uint64_t>(m_config.grid_size.columns);
            m_profile_stats.render_snapshot_cells_emitted     += cells_emitted;
            m_profile_stats.max_render_snapshot_rows_visited =
                std::max(
                    m_profile_stats.max_render_snapshot_rows_visited,
                    rows_visited);
            m_profile_stats.max_render_snapshot_cells_emitted =
                std::max(
                    m_profile_stats.max_render_snapshot_cells_emitted,
                    cells_emitted);
        }
#endif
    }

    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::primary_cursor");

        if (viewport.active_buffer == Terminal_buffer_id::PRIMARY) {
            const primary_backing_row_t cursor_backing_row =
                primary_backing_row_from_active(active_grid_row_t{m_cursor.row});
            const viewport_row_t cursor_viewport_row =
                viewport_row_from_primary_backing_unbounded(viewport, cursor_backing_row);
            snapshot.cursor.position.row = cursor_viewport_row.value;
            snapshot.cursor.visible =
                snapshot.cursor.visible                                &&
                snapshot.cursor.position.row >= 0                      &&
                snapshot.cursor.position.row < row_count;
        }
    }

    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::render_snapshot::selections");

        if (render_snapshot_visible_line_provenance_is_valid(snapshot)) {
            for (const Terminal_render_selection_request& selection_request : request.selections) {
                std::vector<int> selected_logical_rows;
                if (!render_selection_request_logical_rows(
                        selection_request,
                        viewport.active_buffer,
                        selected_logical_rows))
                {
                    continue;
                }

                const Terminal_selection_range& selection = selection_request.range;
                const terminal_grid_position_t start = normalized_selection_start(selection);
                const terminal_grid_position_t end   = normalized_selection_end(selection);

                for (std::size_t index = 0U; index < selected_logical_rows.size(); ++index) {
                    const int logical_row = selected_logical_rows[index];
                    int row = logical_row;
                    if (viewport.active_buffer == Terminal_buffer_id::PRIMARY) {
                        const std::optional<viewport_row_t> converted_row =
                            viewport_row_from_primary_backing(
                                viewport,
                                primary_backing_row_t{logical_row});
                        if (!converted_row.has_value()) {
                            continue;
                        }

                        row = converted_row->value;
                    }
                    if (row < 0 || row >= row_count) {
                        continue;
                    }

                    const int first_column = index == 0U ? start.column : 0;
                    const int end_column   =
                        index + 1U == selected_logical_rows.size()
                            ? end.column
                            : m_config.grid_size.columns;
                    if (first_column >= 0                          &&
                        first_column <= m_config.grid_size.columns &&
                        end_column   >= 0                          &&
                        end_column   <= m_config.grid_size.columns &&
                        end_column   >  first_column)
                    {
                        snapshot.selection_spans.push_back({
                            selection,
                            row,
                            first_column,
                            end_column - first_column,
                        });
                    }
                }
            }
        }
    }

    // Both consumer windows resolve against this same immutable model state.
    // A short document's top-aligned window and independent consumer offsets
    // can need rows after the native window as well as rows before it.
    if (request.include_row_coverage && viewport.active_buffer == Terminal_buffer_id::PRIMARY) {
        const auto native_range = presentation_requested_row_range(snapshot.viewport);
        Terminal_viewport_state consumer = snapshot.viewport;
        consumer.visible_rows = snapshot.presentation_rows;
        consumer.offset_from_tail = snapshot.presentation_offset_from_tail;
        const auto consumer_range = presentation_requested_row_range(consumer);
        int first_row = viewport.scrollback_rows;
        int end_row = 0;
        for (const auto range : {native_range, consumer_range}) {
            if (range.row_count > 0) {
                first_row = std::min(first_row, range.first_row);
                end_row = std::max(end_row, range.first_row + range.row_count);
            }
        }
        const int native_first = viewport.scrollback_rows - viewport.offset_from_tail;
        if (end_row > first_row &&
            (first_row < native_first || end_row > native_first + row_count))
        {
            Terminal_render_snapshot_request coverage_request = request;
            coverage_request.include_row_coverage = false;
            coverage_request.viewport = viewport;
            coverage_request.viewport.offset_from_tail = viewport.scrollback_rows - first_row;
            coverage_request.viewport_changed = true;
            auto coverage = render_snapshot_with_row_count(coverage_request, end_row - first_row);
            coverage.viewport.presentation = {};
            snapshot.row_coverage_snapshot =
                std::make_shared<const Terminal_render_snapshot>(std::move(coverage));
        }
    }
    return snapshot;
}

int Terminal_screen_model::primary_content_bottom_row_exclusive() const
{
    // The logical cursor already extends the content through its row.
    const int cursor_bottom = terminal_canvas_content_bottom_row_exclusive(
        m_config.grid_size.rows, 0, m_cursor.row);
    const auto& active_rows = primary_active_grid_rows();
    std::vector<Cell> projected;
    for (int row = m_config.grid_size.rows - 1; row >= cursor_bottom; --row) {
        const auto& active = active_rows[static_cast<std::size_t>(row)];
        const auto& cells = row_cells_for_current_geometry(active.cells, projected);
        if ((active.image_slice && active.image_slice->first_column < m_config.grid_size.columns) ||
            std::any_of(cells.begin(), cells.end(), [](const Cell& cell) {
                return cell.occupied && !cell.wide_continuation;
            }))
        {
            return row + 1;
        }
    }
    return cursor_bottom;
}

Terminal_presentation_mapping Terminal_screen_model::presentation_mapping() const
{
    if (m_active_buffer_id != Terminal_buffer_id::PRIMARY) {
        return {};
    }
    return make_presentation_mapping(
        m_active_buffer_id,
        scrollback_size(),
        primary_content_bottom_row_exclusive(),
        m_clear_page_start_row);
}

Terminal_screen_model::snapshot_row_t
Terminal_screen_model::snapshot_row_from_viewport(viewport_row_t row) const
{
    return {row.value};
}

std::vector<int> Terminal_screen_model::viewport_dirty_rows(
    const Terminal_viewport_state& viewport,
    const std::vector<int>&        dirty_rows) const
{
    if (viewport.active_buffer == Terminal_buffer_id::ALTERNATE) {
        return dirty_rows;
    }

    std::vector<int> viewport_rows;
    for (int dirty_row : dirty_rows) {
        const primary_backing_row_t backing_row =
            primary_backing_row_from_active(active_grid_row_t{dirty_row});
        const std::optional<viewport_row_t> viewport_row =
            viewport_row_from_primary_backing(viewport, backing_row);
        if (viewport_row.has_value()) {
            viewport_rows.push_back(viewport_row->value);
        }
    }

    return viewport_rows;
}

void Terminal_screen_model::append_snapshot_cells_from_row(
    Terminal_render_snapshot&                  snapshot,
    const std::vector<Cell>&                   row,
    int                                        snapshot_row,
    const std::vector<Terminal_text_style>*    row_local_styles,
    const std::map<Terminal_hyperlink_id, QByteArray>* row_local_identity_keys,
    std::optional<terminal_snapshot_style_id_map_t>&
                                             snapshot_style_ids,
    std::map<QByteArray, Terminal_hyperlink_id>& snapshot_hyperlink_ids,
    std::optional<terminal_hyperlink_identity_by_id_t>&
                                             active_identity_keys_by_id) const
{
    VNM_TERMINAL_PROFILE_SCOPE(
        "Terminal_screen_model::append_snapshot_cells_from_row");

    std::vector<Cell> visual_projection;
    const std::vector<Cell>& visual_row = [&]() -> const std::vector<Cell>& {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::append_snapshot_cells_from_row::geometry_projection");

        return row_cells_for_current_geometry(row, visual_projection);
    }();

    const int column_count = m_config.grid_size.columns;
    {
        VNM_TERMINAL_PROFILE_SCOPE(
            "Terminal_screen_model::append_snapshot_cells_from_row::scan_cells");

        {
            VNM_TERMINAL_PROFILE_SCOPE(
                "Terminal_screen_model::append_snapshot_cells_from_row::scan_cells::loop");

#if VNM_TERMINAL_PROFILING_ENABLED
            const bool profile_enabled = m_profile_stats.enabled;
#endif
            // Retained source IDs are local to this row. Snapshot IDs stay
            // stable after their first resolution while its cells are appended.
            Terminal_style_id     previous_source_style_id = k_default_terminal_style_id;
            Terminal_style_id     previous_snapshot_style_id = k_default_terminal_style_id;
            Terminal_hyperlink_id previous_source_hyperlink_id = k_no_terminal_hyperlink_id;
            Terminal_hyperlink_id previous_snapshot_hyperlink_id = k_no_terminal_hyperlink_id;
            for (int column = 0; column < column_count; ++column) {
                const Cell& cell = visual_row[static_cast<std::size_t>(column)];
                if (!cell.occupied) {
#if VNM_TERMINAL_PROFILING_ENABLED
                    if (profile_enabled) {
                        ++m_profile_stats.render_snapshot_unoccupied_cells_skipped;
                    }
#endif
                    continue;
                }

                Terminal_render_cell_text snapshot_text =
                    Terminal_render_cell_text::from_source_cell(
                        cell.text,
                        cell.display_width,
                        cell.wide_continuation);
                const Terminal_render_cell_text_category snapshot_text_category =
                    snapshot_text.category();

#if VNM_TERMINAL_PROFILING_ENABLED
                if (profile_enabled) {
                    switch (snapshot_text.storage()) {
                        case Terminal_render_cell_text_storage::EMPTY:
                            ++m_profile_stats.render_snapshot_compact_empty_text_cells;
                            break;
                        case Terminal_render_cell_text_storage::INLINE_PRINTABLE_ASCII:
                            ++m_profile_stats.render_snapshot_compact_ascii_text_cells;
                            break;
                        case Terminal_render_cell_text_storage::INLINE_SINGLE_BMP:
                            ++m_profile_stats.render_snapshot_inline_single_bmp_text_cells;
                            break;
                        case Terminal_render_cell_text_storage::FALLBACK_QSTRING: {
                            const QString* fallback_text =
                                snapshot_text.fallback_qstring_or_null();
                            const QStringView text(*fallback_text);
                            const std::uint64_t code_units =
                                static_cast<std::uint64_t>(text.size());
                            ++m_profile_stats.render_snapshot_fallback_qstring_copies;
                            m_profile_stats.
                                render_snapshot_fallback_text_code_units_copied +=
                                    code_units;
                            m_profile_stats.
                                max_render_snapshot_fallback_text_units_per_cell =
                                    std::max(
                                        m_profile_stats.
                                            max_render_snapshot_fallback_text_units_per_cell,
                                        code_units);

                            if (snapshot_text_category ==
                                Terminal_render_cell_text_category::PRINTABLE_ASCII)
                            {
                                ++m_profile_stats.
                                    render_snapshot_fallback_printable_ascii_copies;
                            }
                            else
                            if (snapshot_text_category ==
                                Terminal_render_cell_text_category::OTHER_ASCII)
                            {
                                ++m_profile_stats.
                                    render_snapshot_fallback_other_ascii_copies;
                            }
                            else
                            if (is_single_unicode_scalar(text)) {
                                ++m_profile_stats.
                                    render_snapshot_fallback_single_non_ascii_copies;
                            }
                            else {
                                ++m_profile_stats.render_snapshot_fallback_multi_text_copies;
                            }
                            break;
                        }
                    }
                }
#endif

                Terminal_style_id style_id = previous_snapshot_style_id;
                if (cell.style_id != previous_source_style_id) {
                    style_id = snapshot_style_id_for_cell(
                        snapshot,
                        cell.style_id,
                        row_local_styles,
                        snapshot_style_ids);
                    // An unresolved nondefault ID must keep reaching the
                    // resolver's bounds check and assertion on later cells.
                    if (cell.style_id == k_default_terminal_style_id ||
                        style_id != k_default_terminal_style_id)
                    {
                        previous_source_style_id = cell.style_id;
                        previous_snapshot_style_id = style_id;
                    }
                }
                Terminal_hyperlink_id hyperlink_id = previous_snapshot_hyperlink_id;
                if (cell.hyperlink_id != previous_source_hyperlink_id) {
                    hyperlink_id = snapshot_hyperlink_id_for_cell(
                        snapshot.hyperlinks,
                        snapshot_hyperlink_ids,
                        cell.hyperlink_id,
                        row_local_identity_keys,
                        active_identity_keys_by_id);
                    if (cell.hyperlink_id == k_no_terminal_hyperlink_id ||
                        hyperlink_id != k_no_terminal_hyperlink_id)
                    {
                        previous_source_hyperlink_id = cell.hyperlink_id;
                        previous_snapshot_hyperlink_id = hyperlink_id;
                    }
                }

                snapshot.cells.push_back({
                    { snapshot_row, column },
                    std::move(snapshot_text),
                    hyperlink_id,
                    cell.display_width,
                    cell.wide_continuation,
                    style_id,
                    snapshot_text_category,
                });
            }
        }
    }
}

std::optional<Terminal_screen_model::Viewport_row_cells>
Terminal_screen_model::viewport_row_cells(
    const Terminal_viewport_state& viewport,
    int                            viewport_row) const
{
    const viewport_row_t row{viewport_row};
    if (row.value < 0 || row.value >= viewport.visible_rows) {
        return std::nullopt;
    }

    if (viewport.active_buffer == Terminal_buffer_id::ALTERNATE) {
        const Terminal_screen_row* active_row =
            alternate_active_row(active_grid_row_t{row.value});
        return active_row != nullptr
            ? std::optional<Viewport_row_cells>(Viewport_row_cells{
                .borrowed_cells = &active_row->cells,
                .provenance     = active_row->retained_line_provenance,
                .image_slice    = active_row->image_slice,
            })
            : std::nullopt;
    }

    const std::optional<primary_backing_row_t> backing_row =
        primary_backing_row_from_viewport(viewport, row);
    if (!backing_row.has_value()) {
        return std::nullopt;
    }

    if (backing_row->value < scrollback_size()) {
        std::optional<retained_row_record_t> retained_record;
        {
            VNM_TERMINAL_PROFILE_SCOPE(
                "Terminal_screen_model::viewport_row_cells::retained_history_materialize");
            // A history row's image exists only as its record's pixels, so a
            // visible one is decoded into a new slice with its stored revision.
            retained_record = m_primary_backing.materialize_retained_history_record(
                static_cast<std::size_t>(backing_row->value),
                Terminal_history_row_record_image_decode::DECODE_PIXELS);
        }
        if (!retained_record.has_value()) {
            return std::nullopt;
        }

        Viewport_row_cells result;
        result.owned_cells = std::move(retained_record->row.cells);
        result.owned_style_table =
            std::move(retained_record->style_table);
        result.owned_hyperlink_identity_keys =
            std::move(retained_record->hyperlink_identity_keys);
        result.provenance  = retained_record->row.retained_line_provenance;
        result.image_slice = std::move(retained_record->row.image_slice);
        return result;
    }

    const active_grid_row_t active_row{
        backing_row->value - primary_backing_active_grid_first_row(),
    };
    const Terminal_screen_row& active =
        primary_active_grid_rows()[static_cast<std::size_t>(active_row.value)];
    return Viewport_row_cells{
        .borrowed_cells = &active.cells,
        .provenance     = active.retained_line_provenance,
        .image_slice    = active.image_slice,
    };
}

Terminal_style_id Terminal_screen_model::snapshot_style_id_for_cell(
    Terminal_render_snapshot&                  snapshot,
    Terminal_style_id                          source_style_id,
    const std::vector<Terminal_text_style>*    row_local_styles,
    std::optional<terminal_snapshot_style_id_map_t>&
                                             snapshot_style_ids) const
{
    if (source_style_id == k_default_terminal_style_id) {
        return k_default_terminal_style_id;
    }

    if (row_local_styles == nullptr) {
        if (static_cast<std::size_t>(source_style_id) < snapshot.styles.size()) {
            return source_style_id;
        }

        Q_ASSERT(false);
        return k_default_terminal_style_id;
    }

    const std::size_t row_local_index =
        static_cast<std::size_t>(source_style_id - 1U);
    if (row_local_index >= row_local_styles->size()) {
        Q_ASSERT(false);
        return k_default_terminal_style_id;
    }

    const Terminal_text_style& style = (*row_local_styles)[row_local_index];
    if (!snapshot_style_ids.has_value()) {
        snapshot_style_ids.emplace();
        for (std::size_t index = 0U; index < snapshot.styles.size(); ++index) {
            snapshot_style_ids->emplace(
                terminal_text_style_lookup_key(snapshot.styles[index]),
                static_cast<Terminal_style_id>(index));
        }
    }

    const terminal_text_style_lookup_key_t key =
        terminal_text_style_lookup_key(style);
    const auto found = snapshot_style_ids->find(key);
    if (found != snapshot_style_ids->end()) {
        return found->second;
    }

    snapshot.styles.push_back(style);
    const Terminal_style_id snapshot_style_id =
        static_cast<Terminal_style_id>(snapshot.styles.size() - 1U);
    snapshot_style_ids->emplace(key, snapshot_style_id);
    return snapshot_style_id;
}

Terminal_hyperlink_id Terminal_screen_model::snapshot_hyperlink_id_for_cell(
    std::vector<Terminal_render_hyperlink_metadata>& metadata,
    std::map<QByteArray, Terminal_hyperlink_id>&     snapshot_hyperlink_ids,
    Terminal_hyperlink_id                            source_hyperlink_id,
    const std::map<Terminal_hyperlink_id, QByteArray>* row_local_identity_keys,
    std::optional<terminal_hyperlink_identity_by_id_t>&
                                                       active_identity_keys_by_id) const
{
    if (source_hyperlink_id == k_no_terminal_hyperlink_id) {
        return k_no_terminal_hyperlink_id;
    }

    const QByteArray* identity_key = nullptr;
    if (row_local_identity_keys != nullptr) {
        const auto row_local_found =
            row_local_identity_keys->find(source_hyperlink_id);
        if (row_local_found != row_local_identity_keys->end()) {
            identity_key = &row_local_found->second;
        }
    }
    else {
        if (!active_identity_keys_by_id.has_value()) {
            active_identity_keys_by_id = active_hyperlink_identity_keys_by_id();
        }

        const auto active_found =
            active_identity_keys_by_id->find(source_hyperlink_id);
        if (active_found != active_identity_keys_by_id->end()) {
            identity_key = &active_found->second;
        }
    }

    if (identity_key == nullptr) {
        Q_ASSERT(false);
        return k_no_terminal_hyperlink_id;
    }

    const auto found = snapshot_hyperlink_ids.find(*identity_key);
    if (found != snapshot_hyperlink_ids.end()) {
        return found->second;
    }

    const Terminal_hyperlink_id snapshot_hyperlink_id =
        static_cast<Terminal_hyperlink_id>(snapshot_hyperlink_ids.size() + 1U);
    snapshot_hyperlink_ids.emplace(*identity_key, snapshot_hyperlink_id);
    metadata.push_back({
        snapshot_hyperlink_id,
        *identity_key,
        uri_from_hyperlink_identity_key(*identity_key),
    });
    return snapshot_hyperlink_id;
}

}
