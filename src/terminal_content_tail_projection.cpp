#include "vnm_terminal/internal/terminal_content_tail_projection.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace vnm_terminal::internal {

namespace {

// Display rows consume each source in increasing order. Multiple selection
// ranges can supply spans out of order, so preserve their order within a row.
template <typename Span>
class Overlay_rows
{
public:
    explicit Overlay_rows(std::span<const Span> spans)
    :
        m_source(spans)
    {
        const auto by_row = [](const Span& a, const Span& b) { return a.row < b.row; };
        if (!std::is_sorted(spans.begin(), spans.end(), by_row)) {
            m_sorted.assign(spans.begin(), spans.end());
            std::stable_sort(m_sorted.begin(), m_sorted.end(), by_row);
        }
    }

    void append_row(int source_row, int display_row, std::vector<Span>& output)
    {
        const auto spans = m_sorted.empty() ? m_source : std::span<const Span>(m_sorted);
        while (m_next < spans.size() && spans[m_next].row <= source_row) {
            if (spans[m_next].row == source_row) {
                output.push_back(spans[m_next]);
                output.back().row = display_row;
            }
            ++m_next;
        }
    }

private:
    std::span<const Span> m_source;
    std::vector<Span>     m_sorted;
    std::size_t           m_next = 0;
};

struct Presentation_source
{
    explicit Presentation_source(const Terminal_render_snapshot& snapshot)
    :
        rows(snapshot),
        selection(snapshot.selection_spans),
        search(snapshot.search_match_spans),
        touch(snapshot.touch_selection
            ? std::span<const terminal_canvas_selection_span_t>(snapshot.touch_selection->spans)
            : std::span<const terminal_canvas_selection_span_t>{})
    {}

    Terminal_render_snapshot_row_content_view       rows;
    Overlay_rows<Terminal_render_selection_span>    selection;
    Overlay_rows<Terminal_render_search_match_span> search;
    Overlay_rows<terminal_canvas_selection_span_t>   touch;
};

bool presentation_is_identity(
    const Terminal_render_snapshot& source,
    const Terminal_viewport_state& viewport)
{
    if (viewport.visible_rows != source.grid_size.rows ||
        viewport.offset_from_tail != source.viewport.offset_from_tail)
    {
        return false;
    }
    const int first_native_row = render_snapshot_first_visible_logical_row(source);
    for (int row = 0; row < source.grid_size.rows; ++row) {
        if (presentation_requested_logical_row(viewport, row) != first_native_row + row) {
            return false;
        }
    }
    return true;
}

// Native source and consumer windows have independent heights and offsets.
// Resolve rows against actual immutable coverage, including rows before or
// after the native window when the consumer's window differs from it.
std::optional<std::vector<int>> resolved_logical_rows(
    const Terminal_render_snapshot& source,
    const Terminal_viewport_state& viewport)
{
    const int rows             = viewport.visible_rows;
    const int first_native_row = render_snapshot_first_visible_logical_row(source);
    const int native_end_row = first_native_row + source.grid_size.rows - source.uncovered_trailing_rows;
    const auto* coverage = render_snapshot_row_coverage_is_coherent(source)
        ? source.row_coverage_snapshot.get() : nullptr;
    const int coverage_first = coverage ? render_snapshot_first_visible_logical_row(*coverage) : first_native_row;
    const int coverage_end = coverage ? coverage_first + coverage->grid_size.rows : coverage_first;

    std::vector<int> logical_rows;
    logical_rows.reserve(static_cast<std::size_t>(rows));
    for (int row = 0; row < rows; ++row) {
        const int requested = presentation_requested_logical_row(viewport, row);
        if (requested < 0 ||
            (source.viewport.active_buffer == Terminal_buffer_id::ALTERNATE &&
             requested >= source.grid_size.rows))
        {
            logical_rows.push_back(-1);
            continue;
        }
        if ((requested >= first_native_row && requested < native_end_row) ||
            (coverage && requested >= coverage_first && requested < coverage_end))
        {
            logical_rows.push_back(requested);
            continue;
        }
        return std::nullopt;
    }
    return logical_rows;
}

}

bool render_snapshot_presentable(
    const Terminal_render_snapshot& source, int display_rows, int display_offset_from_tail)
{
    if (display_rows < 0 || display_offset_from_tail < -1) {
        return false;
    }
    if (source.display_source) {
        return ((display_rows == 0 || display_rows == source.grid_size.rows) &&
                (display_offset_from_tail < 0 || display_offset_from_tail == source.viewport.offset_from_tail)) ||
            render_snapshot_presentable(*source.display_source, display_rows, display_offset_from_tail);
    }
    Terminal_viewport_state viewport = source.viewport;
    viewport.visible_rows = display_rows > 0 ? display_rows : source.grid_size.rows;
    if (display_offset_from_tail >= 0) {
        viewport.offset_from_tail = display_offset_from_tail;
    }
    viewport.offset_from_tail = presentation_clamped_offset_from_tail(viewport);
    return resolved_logical_rows(source, viewport).has_value();
}

std::shared_ptr<const Terminal_render_snapshot> make_presented_snapshot(
    std::shared_ptr<const Terminal_render_snapshot> source,
    int display_rows,
    int display_offset_from_tail)
{
    if (!source || display_rows < 0 || display_offset_from_tail < -1) {
        return {};
    }
    if (source->display_source) {
        if ((display_rows > 0 && display_rows != source->grid_size.rows) ||
            (display_offset_from_tail >= 0 && display_offset_from_tail != source->viewport.offset_from_tail))
        {
            return make_presented_snapshot(source->display_source, display_rows, display_offset_from_tail);
        }
        return source;
    }

    Terminal_viewport_state viewport = source->viewport;
    viewport.visible_rows = display_rows > 0 ? display_rows : source->grid_size.rows;
    if (display_offset_from_tail >= 0) {
        viewport.offset_from_tail = display_offset_from_tail;
    }
    viewport.offset_from_tail = presentation_clamped_offset_from_tail(viewport);
    viewport.follow_tail = viewport.offset_from_tail == 0;

    // Availability first: a mapping that shows the native rows as they are
    // still needs every one of them.
    auto logical_rows = resolved_logical_rows(*source, viewport);
    if (!logical_rows.has_value()) {
        return {};
    }
    const bool touch_presentation_matches = !source->touch_selection ||
        (source->touch_selection->presentation &&
            source->touch_selection->presentation->visible_rows == viewport.visible_rows &&
            source->touch_selection->presentation->offset_from_tail == viewport.offset_from_tail);
    if (presentation_is_identity(*source, viewport) && touch_presentation_matches) {
        return source;
    }

    const int rows = viewport.visible_rows;
    const Terminal_render_snapshot* coverage = render_snapshot_row_coverage_is_coherent(*source)
        ? source->row_coverage_snapshot.get()
        : nullptr;
    // Frozen geometry-adapted frames render known cells without retained
    // identities; the presented frame then carries none either.
    const bool provenance_available =
        render_snapshot_visible_line_provenance_is_valid(*source) &&
        (!coverage || render_snapshot_visible_line_provenance_is_valid(*coverage));

    // Keep publication-wide state. Row data comes from the resolved window
    // below, so copying the native cells here would only discard them again.
    auto displayed = std::make_shared<Terminal_render_snapshot>();
    displayed->basis                       = source->basis;
    displayed->purpose                     = source->purpose;
    displayed->public_scroll_diagnostics   = source->public_scroll_diagnostics;
    displayed->grid_size                   = {rows, source->grid_size.columns};
    displayed->viewport                    = viewport;
    displayed->color_state                 = source->color_state;
    displayed->styles                      = source->styles;
    displayed->hyperlinks                  = source->hyperlinks;
    displayed->cursor                      = source->cursor;
    displayed->ime_preedit                 = source->ime_preedit;
    displayed->metadata                    = source->metadata;
    displayed->modes                       = source->modes;
    displayed->touch_selection             = source->touch_selection;
    displayed->mouse_input                 = source->mouse_input;
    displayed->native_content_bottom_row_exclusive = source->native_content_bottom_row_exclusive;
    displayed->clear_page_start_row        = source->clear_page_start_row;
    displayed->presentation_rows           = source->presentation_rows;
    displayed->presentation_offset_from_tail = source->presentation_offset_from_tail;
    displayed->uncovered_trailing_rows     = source->uncovered_trailing_rows;
    displayed->frozen_basis                = source->frozen_basis;
    displayed->display_source              = source;
    displayed->display_row_logical_rows    = std::move(*logical_rows);
    displayed->dirty_row_ranges            = {{0, rows}};

    // A taller display can consume both bodies. Coverage can overlap native
    // rows, so cap the reservation at the displayed grid.
    const auto window_cells = static_cast<std::size_t>(rows) * static_cast<std::size_t>(source->grid_size.columns);
    const auto extra_cells  = coverage && rows > source->grid_size.rows ? coverage->cells.size() : 0U;
    displayed->cells.reserve(std::min(window_cells, source->cells.size() + extra_cells));
    if (provenance_available) {
        displayed->visible_line_provenance.reserve(static_cast<std::size_t>(rows));
    }
    if (displayed->touch_selection) {
        displayed->touch_selection->presentation = terminal_touch_selection_presentation_t{
            .visible_rows = rows,
            .offset_from_tail = viewport.offset_from_tail,
        };
        // A coverage interval can supply text without touch identities.
        // Leave those slots empty so native targets stay at their drawn row.
        displayed->touch_selection->visible_rows.assign(static_cast<std::size_t>(rows), {});
        displayed->touch_selection->spans.clear();
        displayed->touch_selection->start.visible = false;
        displayed->touch_selection->end.visible = false;
    }

    Presentation_source native_rows(*source);
    std::optional<Presentation_source> coverage_rows;
    const auto coverage_style_offset = static_cast<Terminal_style_id>(displayed->styles.size());
    std::map<Terminal_hyperlink_id, Terminal_hyperlink_id> coverage_hyperlinks;
    if (coverage) {
        coverage_rows.emplace(*coverage);
        displayed->styles.insert(displayed->styles.end(), coverage->styles.begin(), coverage->styles.end());
        Terminal_hyperlink_id next_id = 1;
        for (const auto& link : displayed->hyperlinks) {
            next_id = std::max(next_id, link.hyperlink_id + 1);
        }
        for (auto link : coverage->hyperlinks) {
            coverage_hyperlinks.emplace(link.hyperlink_id, next_id);
            link.hyperlink_id = next_id++;
            displayed->hyperlinks.push_back(std::move(link));
        }
    }

    const int first_native_row = render_snapshot_first_visible_logical_row(*source);
    for (int row = 0; row < rows; ++row) {
        const int logical_row = displayed->display_row_logical_rows[static_cast<std::size_t>(row)];
        if (logical_row < 0) {
            if (provenance_available) {
                Terminal_render_line_provenance slot;
                slot.logical_row = -1;
                displayed->visible_line_provenance.push_back(slot);
            }
            continue;
        }

        const bool from_coverage = logical_row < first_native_row ||
            logical_row >= first_native_row + source->grid_size.rows - source->uncovered_trailing_rows;
        auto& content          = from_coverage ? *coverage_rows : native_rows;
        const auto& row_source = content.rows.snapshot();
        const int source_row   = logical_row - render_snapshot_first_visible_logical_row(row_source);
        for (auto cell : content.rows.row_at(source_row)) {
            cell.position.row = row;
            if (from_coverage) {
                cell.style_id += coverage_style_offset;
                if (cell.hyperlink_id != k_no_terminal_hyperlink_id) {
                    cell.hyperlink_id = coverage_hyperlinks.at(cell.hyperlink_id);
                }
            }
            displayed->cells.push_back(std::move(cell));
        }
        if (provenance_available) {
            displayed->visible_line_provenance.push_back(
                row_source.visible_line_provenance[static_cast<std::size_t>(source_row)]);
        }
        if (!row_source.visible_row_images.empty()) {
            set_render_snapshot_row_image(
                *displayed,
                row,
                row_source.visible_row_images[static_cast<std::size_t>(source_row)]);
        }
        content.selection.append_row(source_row, row, displayed->selection_spans);
        content.search.append_row(source_row, row, displayed->search_match_spans);
        if (displayed->touch_selection && row_source.touch_selection) {
            auto& touch = *displayed->touch_selection;
            const auto& original = *row_source.touch_selection;
            touch.visible_rows[static_cast<std::size_t>(row)] =
                original.visible_rows[static_cast<std::size_t>(source_row)];
            if (original.start.visible && original.start.row == source_row) {
                touch.start = {row, original.start.column, true};
            }
            if (original.end.visible && original.end.row == source_row) {
                touch.end = {row, original.end.column, true};
            }
            content.touch.append_row(source_row, row, touch.spans);
        }
    }

    const std::optional<int> cursor_row = presentation_display_row_for_logical_row(
        viewport, first_native_row + source->cursor.position.row);
    displayed->cursor.position.row = cursor_row.value_or(-1);
    displayed->cursor.visible = source->modes.cursor_visible && cursor_row.has_value() &&
        *cursor_row >= 0 && *cursor_row < rows;
    return displayed;
}

}
