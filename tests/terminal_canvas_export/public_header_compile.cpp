#ifdef _WIN32
#include <windows.h>
#endif

#include "vnm_terminal/terminal_canvas_frame.h"

#include <optional>
#include <type_traits>

bool terminal_canvas_public_header_contract()
{
    static_assert(std::is_same_v<
        decltype(vnm_terminal::Terminal_canvas_frame{}.content_extent),
        std::optional<vnm_terminal::terminal_canvas_content_extent_t>>);
    static_assert(std::is_same_v<
        decltype(vnm_terminal::Terminal_canvas_frame{}.images),
        std::optional<vnm_terminal::Terminal_canvas_images>>);

    static_assert(std::is_same_v<
        decltype(vnm_terminal::Terminal_canvas_frame{}.wide_styles),
        std::optional<vnm_terminal::Terminal_canvas_wide_styles>>);

    const vnm_terminal::terminal_canvas_content_extent_t extent;
    const vnm_terminal::terminal_canvas_style_color_refs_t color_refs;
    return
        vnm_terminal::k_terminal_canvas_frame_api_version == 4U &&
        vnm_terminal::k_terminal_canvas_content_extent_version == 2U &&
        extent.record_version ==
            vnm_terminal::k_terminal_canvas_content_extent_version &&
        extent.active_buffer ==
            vnm_terminal::Terminal_canvas_buffer::PRIMARY_BUFFER &&
        extent.content_bottom_row_exclusive == 1 &&
        extent.scrollback_rows == 0 &&
        extent.offset_from_tail == 0 &&
        vnm_terminal::terminal_canvas_content_bottom_row_exclusive(2, 0, 1) == 2 &&
        vnm_terminal::terminal_canvas_content_extent_is_valid(extent, 2, 0, -1) &&
        vnm_terminal::terminal_canvas_color_references_are_valid(
            vnm_terminal::k_terminal_canvas_color_references_version,
            {&color_refs, 1U}, 1U, vnm_terminal::k_terminal_canvas_max_styles) &&
        vnm_terminal::k_terminal_canvas_max_rows == 32'768 &&
        vnm_terminal::k_terminal_canvas_max_columns == 32'768 &&
        vnm_terminal::k_terminal_canvas_max_cells         == 32'768U &&
        vnm_terminal::k_terminal_canvas_max_styles        == 256U &&
        vnm_terminal::k_terminal_canvas_max_wide_styles == 32'769U &&
        vnm_terminal::Terminal_canvas_wide_styles{}.record_version == 1U &&
        vnm_terminal::k_terminal_canvas_max_cell_text_utf16_code_units == 4'096 &&
        vnm_terminal::k_terminal_canvas_max_frame_text_utf8_bytes == 96 * 1'024;
}
