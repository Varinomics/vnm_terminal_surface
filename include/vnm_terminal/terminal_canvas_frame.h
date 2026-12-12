#pragma once

#include "vnm_terminal/terminal_touch_selection.h"
#include "vnm_terminal/terminal_mouse_input.h"

#include <QByteArray>
#include <QChar>
#include <QImage>
#include <QString>
#include <QStringView>
#include <QtGlobal>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace vnm_terminal {

inline constexpr std::uint32_t k_terminal_canvas_frame_api_version = 4U;
inline constexpr std::uint16_t k_terminal_canvas_content_extent_version = 2U;
inline constexpr qreal k_terminal_canvas_max_font_pixel_size = 1'024.0;
inline constexpr std::size_t   k_terminal_canvas_max_cells         = 32'768U;
// A canvas axis is bounded by the same allocation budget as the complete
// grid. The compact worker wire uses unsigned 16-bit row/gap fields, and the
// cell budget is the tighter bound. Requiring the grid area to fit below
// prevents either axis from becoming an independent, lower presentation cap.
inline constexpr int k_terminal_canvas_wire_axis_max =
    static_cast<int>(std::numeric_limits<std::uint16_t>::max());
inline constexpr int k_terminal_canvas_axis_max =
    k_terminal_canvas_max_cells <
            static_cast<std::size_t>(k_terminal_canvas_wire_axis_max)
        ? static_cast<int>(k_terminal_canvas_max_cells)
        : k_terminal_canvas_wire_axis_max;
inline constexpr int k_terminal_canvas_max_rows = k_terminal_canvas_axis_max;
inline constexpr int k_terminal_canvas_max_columns = k_terminal_canvas_axis_max;
inline constexpr std::size_t   k_terminal_canvas_max_styles        = 256U;
inline constexpr std::uint16_t k_terminal_canvas_wide_styles_version = 1U;
inline constexpr std::size_t k_terminal_canvas_max_wide_styles =
    k_terminal_canvas_max_cells + 1U;
inline constexpr qsizetype k_terminal_canvas_max_cell_text_utf16_code_units =
    4'096;
// The 96 KiB text budget leaves the surrounding 128 KiB wire envelope room
// for geometry, styles, cursor state, framing, and other capability metadata.
inline constexpr qsizetype k_terminal_canvas_max_frame_text_utf8_bytes =
    96 * 1'024;

inline constexpr bool terminal_canvas_grid_fits_cell_budget(
    int rows,
    int columns)
{
    return rows > 0 && columns > 0 &&
        static_cast<std::size_t>(rows) <=
            k_terminal_canvas_max_cells / static_cast<std::size_t>(columns);
}

// Count without encoding so canvas budget checks do not allocate per cell.
// Malformed UTF-16 or an unrepresentable byte count has no result; callers
// retain their own invalid-text policy.
inline std::optional<qsizetype> terminal_canvas_text_utf8_size(QStringView text)
{
    qsizetype bytes = 0;
    for (qsizetype offset = 0; offset < text.size(); ++offset) {
        const QChar code_unit = text.at(offset);
        qsizetype scalar_bytes = 1;
        if (code_unit.unicode() >= 0x80U) {
            if (code_unit.unicode() < 0x800U) {
                scalar_bytes = 2;
            }
            else
            if (code_unit.isHighSurrogate()) {
                if (offset + 1 == text.size() || !text.at(offset + 1).isLowSurrogate()) {
                    return std::nullopt;
                }
                ++offset;
                scalar_bytes = 4;
            }
            else
            if (code_unit.isLowSurrogate()) {
                return std::nullopt;
            }
            else {
                scalar_bytes = 3;
            }
        }
        if (scalar_bytes > std::numeric_limits<qsizetype>::max() - bytes) {
            return std::nullopt;
        }
        bytes += scalar_bytes;
    }
    return bytes;
}

enum class Terminal_canvas_cursor_shape
{
    BLOCK,
    BAR,
    UNDERLINE,
};

enum class Terminal_canvas_buffer : std::uint8_t
{
    PRIMARY_BUFFER,
    ALTERNATE_BUFFER,
};

// Semantic extent for one enclosing frame. Interpret fields only when
// record_version is known; an unknown version leaves only this capability
// unavailable and does not invalidate the base frame. Incoherent fields in a
// known record version invalidate the complete enclosing frame.
//
// In version 2, content_bottom_row_exclusive is a frame-relative exclusive row,
// never a global logical row. It is exactly the maximum of one row, the last
// exported semantic cell row plus one, and a visible in-range cursor row plus one.
// This legacy advisory extent uses native-window paint visibility, independently
// of the blink phase. Primary presentation uses the independently versioned
// semantic endpoint below, which includes the logical cursor even when hidden.
// An out-of-range cursor contributes nothing. The bottom is in [1, frame.rows],
// scrollback_rows is in
// [0, INT_MAX - (frame.rows - 1)], and offset_from_tail is in
// [0, scrollback_rows]. PRIMARY_BUFFER carries that shared viewport state.
// ALTERNATE_BUFFER requires zero scrollback and offset; it retains the honestly
// derived bottom even though presentation anchors the full frame grid.
struct terminal_canvas_content_extent_t
{
    std::uint16_t         record_version =
        k_terminal_canvas_content_extent_version;
    int                   content_bottom_row_exclusive = 1;
    int                   scrollback_rows = 0;
    int                   offset_from_tail = 0;
    Terminal_canvas_buffer active_buffer =
        Terminal_canvas_buffer::PRIMARY_BUFFER;

    bool operator==(const terminal_canvas_content_extent_t&) const = default;
};

// The caller supplies a positive row count and -1 for a hidden cursor.
inline int terminal_canvas_content_bottom_row_exclusive(
    int rows, int occupied_bottom, int cursor_row)
{
    const int cursor_bottom = cursor_row >= 0 && cursor_row < rows
        ? cursor_row + 1
        : 0;
    return std::clamp(
        std::max({1, occupied_bottom, cursor_bottom}),
        1,
        rows);
}

// Unknown nonzero versions remain opaque. Geometry, cell order, and cursor
// admission belong to the enclosing frame's validator.
inline bool terminal_canvas_content_extent_is_valid(
    const terminal_canvas_content_extent_t& extent,
    int                                    rows,
    int                                    occupied_bottom,
    int                                    cursor_row)
{
    if (extent.record_version == 0U || rows <= 0) {
        return false;
    }
    if (extent.record_version != k_terminal_canvas_content_extent_version) {
        return true;
    }
    return
        extent.content_bottom_row_exclusive ==
            terminal_canvas_content_bottom_row_exclusive(rows, occupied_bottom, cursor_row) &&
        extent.scrollback_rows >= 0 && extent.offset_from_tail >= 0 &&
        extent.offset_from_tail <= extent.scrollback_rows &&
        extent.scrollback_rows <= std::numeric_limits<int>::max() - (rows - 1) &&
        static_cast<std::uint8_t>(extent.active_buffer) <=
            static_cast<std::uint8_t>(Terminal_canvas_buffer::ALTERNATE_BUFFER) &&
        (extent.active_buffer != Terminal_canvas_buffer::ALTERNATE_BUFFER ||
            (extent.scrollback_rows == 0 && extent.offset_from_tail == 0));
}

enum class Terminal_canvas_style_attribute : std::uint16_t
{
    BOLD      = 1U << 0U,
    FAINT     = 1U << 1U,
    ITALIC    = 1U << 2U,
    UNDERLINE = 1U << 3U,
    BLINK     = 1U << 4U,
    INVERSE   = 1U << 5U,
    INVISIBLE = 1U << 6U,
    STRIKE    = 1U << 7U,
};

struct Terminal_canvas_style
{
    // Colors are resolved from terminal default, palette, or truecolor
    // references. Presentation attributes and reverse_video remain separate
    // so a renderer applies FAINT/INVERSE/INVISIBLE exactly once.
    quint32       foreground_rgba = 0xffffffffU;
    quint32       background_rgba = 0xff000000U;
    std::uint16_t attributes      = 0U;
    bool operator==(const Terminal_canvas_style&) const = default;
};

inline constexpr std::uint16_t k_terminal_canvas_color_references_version = 1U;
inline constexpr std::uint16_t k_terminal_canvas_color_default = 256U;
inline constexpr std::uint16_t k_terminal_canvas_color_rgba = 257U;

struct terminal_canvas_style_color_refs_t
{
    std::uint16_t foreground = k_terminal_canvas_color_default;
    std::uint16_t background = k_terminal_canvas_color_default;

    bool operator==(const terminal_canvas_style_color_refs_t&) const = default;
};

// Entries share the enclosing frame's style indices. Selectors 0..255 refer
// to palette slots; RGBA preserves the corresponding resolved style color.
// The first entry is the reserved default style and uses DEFAULT for both
// channels. Known records cover every style; invalid records invalidate the
// enclosing frame. The record shares the frame's publication identity and is
// installed or cleared with it. Unknown versions leave only local color-scheme
// selection unavailable.
struct Terminal_canvas_color_references
{
    std::uint16_t record_version = k_terminal_canvas_color_references_version;
    std::vector<terminal_canvas_style_color_refs_t> styles;

    bool operator==(const Terminal_canvas_color_references&) const = default;
};

// A span keeps the record contract independent of the transport's container.
// Unknown nonzero versions still obey the enclosing frame's resource limit.
inline bool terminal_canvas_color_references_are_valid(
    std::uint16_t                                         record_version,
    std::span<const terminal_canvas_style_color_refs_t>    styles,
    std::size_t                                           frame_style_count,
    std::size_t                                           style_limit)
{
    if (record_version == 0U || styles.size() > style_limit) {
        return false;
    }
    if (record_version != k_terminal_canvas_color_references_version) {
        return true;
    }
    if (styles.size() != frame_style_count || styles.empty() ||
        styles.front().foreground != k_terminal_canvas_color_default ||
        styles.front().background != k_terminal_canvas_color_default)
    {
        return false;
    }
    return std::all_of(styles.begin(), styles.end(), [](const auto& refs) {
        return refs.foreground <= k_terminal_canvas_color_rgba &&
            refs.background <= k_terminal_canvas_color_rgba;
    });
}

// A wide palette needs one style per exported cell plus the reserved default.
// Its marker and complete known color references belong to the same frame;
// removing either would lose the admission contract or color selectors.
// An unknown version makes this canvas frame unavailable.
struct Terminal_canvas_wide_styles
{
    std::uint16_t record_version = k_terminal_canvas_wide_styles_version;
    bool operator==(const Terminal_canvas_wide_styles&) const = default;
};

struct Terminal_canvas_cell
{
    int           row           = 0;
    int           column        = 0;
    int           display_width = 1;
    std::uint16_t style_index   = 0U;
    QString       text;
    bool operator==(const Terminal_canvas_cell&) const = default;
};

namespace internal {

// Native frames retain Qt's replacement count for malformed UTF-16. Wire
// readers with a stricter policy can reject it via terminal_canvas_text_utf8_size.
inline qsizetype canvas_text_bytes(const QString& text)
{
    const auto bytes = terminal_canvas_text_utf8_size(text);
    return bytes ? *bytes : text.toUtf8().size();
}

// Both callers bound the grid first. Ordered, nonoverlapping cells therefore
// fit the same grid budget when expanded into wide-cell continuations.
inline bool canvas_cells_are_valid(
    std::span<const Terminal_canvas_cell> cells,
    int                                   rows,
    int                                   columns,
    std::size_t                           style_count)
{
    int previous_row     = -1;
    int previous_end     =  0;
    qsizetype text_bytes =  0;
    for (const auto& cell : cells) {
        if (cell.row < 0 || cell.row >= rows || cell.row < previous_row ||
            cell.column < 0 || cell.display_width < 1 ||
            cell.display_width > columns || cell.column > columns - cell.display_width ||
            (cell.row == previous_row && cell.column < previous_end) ||
            cell.style_index >= style_count ||
            cell.text.size() > k_terminal_canvas_max_cell_text_utf16_code_units)
        {
            return false;
        }
        text_bytes += canvas_text_bytes(cell.text);
        if (text_bytes > k_terminal_canvas_max_frame_text_utf8_bytes) {
            return false;
        }
        previous_row = cell.row;
        previous_end = cell.column + cell.display_width;
    }
    return true;
}

} // namespace internal

struct Terminal_canvas_cursor
{
    int                          row           = 0;
    int                          column        = 0;
    Terminal_canvas_cursor_shape shape         = Terminal_canvas_cursor_shape::BLOCK;
    bool                         visible       = false;
    bool                         blink_enabled = false;

    bool operator==(const Terminal_canvas_cursor&) const = default;
};

inline constexpr std::uint16_t k_terminal_canvas_images_version = 1U;
inline constexpr int k_terminal_canvas_image_column_limit = 4'096;

enum class Terminal_canvas_images_status
{
    AVAILABLE,
    INVALID,
    OVER_LIMIT,
};

// One row's immutable RGBA8888 premultiplied pixels, measured against the
// physical cell where they were placed. A narrower receiving grid clips the
// slice; it does not change its original scale or first column. Revisions
// identify source pixels and may repeat across independent source processes.
struct Terminal_canvas_image_slice
{
    int           row               = 0;
    int           first_column      = 0;
    int           cell_pixel_width  = 0;
    int           cell_pixel_height = 0;
    std::uint64_t revision          = 0U;
    QImage        pixels;
    bool operator==(const Terminal_canvas_image_slice&) const = default;
};

// The record shares the enclosing frame's identity and is installed or cleared
// with it. Unknown versions leave only images unavailable. A known unavailable
// status carries no rows, so a failed transfer cannot masquerade as a partial
// image. Transport owners impose their own decoded-byte budgets.
struct Terminal_canvas_images
{
    std::uint16_t record_version = k_terminal_canvas_images_version;
    Terminal_canvas_images_status status = Terminal_canvas_images_status::AVAILABLE;
    std::vector<Terminal_canvas_image_slice> rows;
    bool operator==(const Terminal_canvas_images&) const = default;
};

inline bool terminal_canvas_images_are_valid(
    const Terminal_canvas_images& images,
    int                           frame_rows)
{
    if (images.record_version != k_terminal_canvas_images_version) {
        return true;
    }
    switch (images.status) {
        case Terminal_canvas_images_status::INVALID:
        case Terminal_canvas_images_status::OVER_LIMIT:
            return images.rows.empty();
        case Terminal_canvas_images_status::AVAILABLE:
            break;
        default:
            return false;
    }
    int previous_row = -1;
    for (const Terminal_canvas_image_slice& slice : images.rows) {
        if (slice.row <= previous_row || slice.row >= frame_rows ||
            slice.revision == 0U || slice.pixels.isNull() ||
            slice.pixels.format() != QImage::Format_RGBA8888_Premultiplied ||
            slice.pixels.bytesPerLine() != static_cast<qint64>(slice.pixels.width()) * 4 ||
            slice.cell_pixel_width <= 0 || slice.cell_pixel_height <= 0 ||
            slice.pixels.height() > slice.cell_pixel_height || slice.first_column < 0)
        {
            return false;
        }
        const std::int64_t column_span =
            (static_cast<std::int64_t>(slice.pixels.width()) + slice.cell_pixel_width - 1) /
            slice.cell_pixel_width;
        if (slice.first_column + column_span > k_terminal_canvas_image_column_limit) {
            return false;
        }
        previous_row = slice.row;
    }
    return true;
}

inline constexpr std::uint16_t k_terminal_canvas_row_coverage_version = 1U;

enum class Terminal_canvas_row_coverage_status
{
    AVAILABLE,
    INVALID,
    OVER_LIMIT,
};

// This immutable interval supplies terminal rows outside the native frame.
// Its position and height are independent of the backend grid. Selection carries
// exactly these rows while its source geometry remains the native frame's.
struct Terminal_canvas_row_coverage
{
    std::uint16_t record_version = k_terminal_canvas_row_coverage_version;
    Terminal_canvas_row_coverage_status status = Terminal_canvas_row_coverage_status::AVAILABLE;
    int first_logical_row = 0;
    int rows = 0;
    std::vector<Terminal_canvas_style> styles;
    std::optional<Terminal_canvas_color_references> color_references;
    std::vector<Terminal_canvas_cell> cells;
    std::optional<Terminal_canvas_images> images;
    std::optional<Terminal_canvas_selection> selection;
    std::optional<Terminal_canvas_wide_styles> wide_styles;
    bool operator==(const Terminal_canvas_row_coverage&) const = default;
};

inline bool terminal_canvas_row_coverage_is_valid(
    const Terminal_canvas_row_coverage& coverage,
    int                                 frame_rows,
    int                                 frame_columns,
    int                                 scrollback_rows)
{
    if (coverage.record_version != k_terminal_canvas_row_coverage_version) {
        return true;
    }
    switch (coverage.status) {
        case Terminal_canvas_row_coverage_status::INVALID:
        case Terminal_canvas_row_coverage_status::OVER_LIMIT:
            return coverage.first_logical_row == 0 && coverage.rows == 0 &&
                coverage.styles.empty() && coverage.cells.empty() &&
                !coverage.color_references && !coverage.images && !coverage.selection && !coverage.wide_styles;
        case Terminal_canvas_row_coverage_status::AVAILABLE:
            break;
        default:
            return false;
    }
    if (coverage.first_logical_row < 0 || coverage.rows <= 0 ||
        coverage.first_logical_row > scrollback_rows ||
        (std::int64_t)coverage.first_logical_row + coverage.rows >
            (std::int64_t)scrollback_rows + frame_rows ||
        !terminal_canvas_grid_fits_cell_budget(coverage.rows, frame_columns) ||
        coverage.cells.size() > (std::size_t)coverage.rows * (std::size_t)frame_columns ||
        coverage.styles.empty() || coverage.styles.size() > k_terminal_canvas_max_wide_styles)
    {
        return false;
    }
    if (coverage.wide_styles) {
        if (coverage.wide_styles->record_version == k_terminal_canvas_wide_styles_version &&
            (!coverage.color_references ||
                coverage.color_references->record_version != k_terminal_canvas_color_references_version))
        {
            return false;
        }
    }
    else
    if (coverage.styles.size() > k_terminal_canvas_max_styles) {
        return false;
    }
    constexpr std::uint16_t known_attributes =
        (std::uint16_t)Terminal_canvas_style_attribute::BOLD |
        (std::uint16_t)Terminal_canvas_style_attribute::FAINT |
        (std::uint16_t)Terminal_canvas_style_attribute::ITALIC |
        (std::uint16_t)Terminal_canvas_style_attribute::UNDERLINE |
        (std::uint16_t)Terminal_canvas_style_attribute::BLINK |
        (std::uint16_t)Terminal_canvas_style_attribute::INVERSE |
        (std::uint16_t)Terminal_canvas_style_attribute::INVISIBLE |
        (std::uint16_t)Terminal_canvas_style_attribute::STRIKE;
    if (coverage.styles.front().attributes != 0U) {
        return false;
    }
    for (const auto& style : coverage.styles) {
        if ((style.attributes & ~known_attributes) != 0U) {
            return false;
        }
    }
    if (coverage.color_references &&
        coverage.color_references->record_version == k_terminal_canvas_color_references_version)
    {
        if (coverage.color_references->styles.size() != coverage.styles.size()) {
            return false;
        }
        for (const auto& refs : coverage.color_references->styles) {
            if (refs.foreground > k_terminal_canvas_color_rgba || refs.background > k_terminal_canvas_color_rgba) {
                return false;
            }
        }
        const auto& defaults = coverage.color_references->styles.front();
        if (defaults.foreground != k_terminal_canvas_color_default ||
            defaults.background != k_terminal_canvas_color_default)
        {
            return false;
        }
    }
    return internal::canvas_cells_are_valid(coverage.cells, coverage.rows, frame_columns, coverage.styles.size()) &&
        (!coverage.images || terminal_canvas_images_are_valid(*coverage.images, coverage.rows)) &&
        (!coverage.selection || terminal_canvas_selection_is_valid(
            *coverage.selection, coverage.rows, frame_columns, frame_rows));
}

inline constexpr std::uint16_t k_terminal_canvas_presentation_version = 2U;

enum class Terminal_canvas_presentation_policy : std::uint8_t
{
    NATIVE,
    CONTENT_TAIL,
};

// The frame's presentation mapping record: which native row each display row
// presents. Interpret it only when record_version is known and the content
// extent is available; otherwise only this capability is unavailable and a
// receiver shows the native frame. Incoherent fields in a known version
// invalidate the complete enclosing frame.
//
// The frame's own rows are native logical rows from the content extent's
// scrollback_rows - offset_from_tail on. CONTENT_TAIL presents native rows
// through the current semantic content end, including the logical cursor even
// when hidden. For consumer capacity N it appends max(0, N - (end -
// clear_page_start)) unused slots after the end, so a document from the clear
// page that fits starts on the top row; the history before the clear page
// stays in the scroll range. The alternate screen retains NATIVE geometry.
// Coverage is the first covered_rows of the native frame plus its attached
// native logical interval. Endpoint, clear page, coverage, and cells
// belong to the same immutable publication, including while output is held.
struct Terminal_canvas_presentation
{
    std::uint16_t                       record_version = k_terminal_canvas_presentation_version;
    Terminal_canvas_presentation_policy policy         = Terminal_canvas_presentation_policy::NATIVE;
    int                                 content_end_row_exclusive = 0;
    int                                 clear_page_start_row      = 0;
    int                                 covered_rows   = 0;
    int                                 visible_rows   = 1;
    int                                 offset_from_tail = 0;
    bool                                frozen         = false;
    bool                                logical_cursor_visible = true;
    bool operator==(const Terminal_canvas_presentation&) const = default;
};

// Field coherence of a known record against its frame; the receiver checks
// that the coverage supplies every requested row.
inline bool terminal_canvas_presentation_is_valid(
    const Terminal_canvas_presentation& presentation,
    int                                 frame_rows,
    int                                 scrollback_rows,
    int                                 offset_from_tail)
{
    if (presentation.record_version != k_terminal_canvas_presentation_version) {
        return true;
    }
    switch (presentation.policy) {
        case Terminal_canvas_presentation_policy::NATIVE:
            if (presentation.content_end_row_exclusive != 0 || presentation.clear_page_start_row != 0) {
                return false;
            }
            break;
        case Terminal_canvas_presentation_policy::CONTENT_TAIL:
            if (presentation.content_end_row_exclusive <= scrollback_rows ||
                (std::int64_t)presentation.content_end_row_exclusive >
                    (std::int64_t)scrollback_rows + frame_rows ||
                presentation.clear_page_start_row < 0 ||
                presentation.clear_page_start_row > scrollback_rows)
            {
                return false;
            }
            break;
        default:
            return false;
    }
    return
        frame_rows > 0 && scrollback_rows >= 0 &&
        offset_from_tail >= 0 && offset_from_tail <= scrollback_rows &&
        presentation.covered_rows >= 0 && presentation.covered_rows <= frame_rows &&
        presentation.visible_rows > 0 && presentation.visible_rows <= k_terminal_canvas_max_rows &&
        presentation.offset_from_tail >= 0;
}

struct Terminal_canvas_frame
{
    std::uint32_t                    api_version = k_terminal_canvas_frame_api_version;
    int                              rows        = 0;
    int                              columns     = 0;
    qreal                            font_size   = 13.0;
    QString                          font_family;
    QString                          font_style;
    int                              font_weight = 400;
    bool                             font_italic = false;
    qreal                            cell_width  = 0.0;
    qreal                            cell_height = 0.0;
    qreal                            content_width  = 0.0;
    qreal                            content_height = 0.0;
    std::uint64_t                    sequence               = 0U;
    std::uint64_t                    publication_generation = 0U;
    std::uint64_t                    row_origin_generation  = 0U;
    quint32                          default_foreground_rgba = 0xffffffffU;
    quint32                          default_background_rgba = 0xff000000U;
    quint32                          cursor_rgba             = 0xffffffffU;
    bool                             reverse_video           = false;
    // This record, cells, and cursor share the frame's sequence and generations
    // and must be installed, replaced, or cleared atomically. Absence makes only
    // the semantic-extent capability unavailable.
    std::optional<terminal_canvas_content_extent_t> content_extent;
    std::optional<Terminal_canvas_color_references> color_references;
    std::optional<Terminal_canvas_images> images;
    std::optional<Terminal_canvas_selection> selection;
    std::optional<terminal_canvas_mouse_input_t> mouse_input;
    std::vector<Terminal_canvas_style> styles;
    std::vector<Terminal_canvas_cell>  cells;
    Terminal_canvas_cursor             cursor;
    std::optional<Terminal_canvas_wide_styles> wide_styles;
    std::optional<Terminal_canvas_row_coverage> row_coverage;
    std::optional<Terminal_canvas_presentation> presentation;
};

// Capability-local admission: malformed/unknown mouse metadata cannot make
// terminal text unavailable or retain eligibility from a different publication.
inline bool terminal_canvas_mouse_input_is_valid(const Terminal_canvas_frame& frame)
{
    if (!frame.mouse_input ||
        frame.mouse_input->record_version != k_terminal_canvas_mouse_input_version ||
        !frame.content_extent ||
        frame.content_extent->record_version != k_terminal_canvas_content_extent_version)
    {
        return false;
    }
    const auto& source = frame.mouse_input->source;
    return source.session_epoch != 0U && source.mapping_generation != 0U &&
        source.rows == frame.rows && source.columns == frame.columns &&
        source.row_origin_generation == frame.row_origin_generation &&
        source.scrollback_rows == frame.content_extent->scrollback_rows &&
        ((source.buffer == Terminal_mouse_buffer::ALTERNATE_SCREEN &&
            frame.content_extent->active_buffer == Terminal_canvas_buffer::ALTERNATE_BUFFER) ||
         (source.buffer == Terminal_mouse_buffer::PRIMARY_SCREEN &&
            frame.content_extent->active_buffer == Terminal_canvas_buffer::PRIMARY_BUFFER));
}

// Zero rejects an unsupported marker instead of interpreting it as the
// unmarked 256-style contract. Callers still validate cells and color references.
inline std::size_t terminal_canvas_style_limit(const Terminal_canvas_frame& frame)
{
    if (!frame.wide_styles) {
        return k_terminal_canvas_max_styles;
    }
    if (frame.wide_styles->record_version != k_terminal_canvas_wide_styles_version) {
        return 0U;
    }
    return frame.cells.size() < k_terminal_canvas_max_cells
        ? frame.cells.size() + 1U
        : k_terminal_canvas_max_wide_styles;
}

} // namespace vnm_terminal
