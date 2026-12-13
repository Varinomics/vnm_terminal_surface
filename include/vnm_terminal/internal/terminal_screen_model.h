#pragma once

#include "vnm_terminal/internal/csi_parameter_parsing.h"
#include "vnm_terminal/internal/metrics_contract.h"
#include "vnm_terminal/internal/parser_action.h"
#include "vnm_terminal/internal/render_snapshot.h"
#include "vnm_terminal/internal/terminal_byte_stream_parser.h"
#include "vnm_terminal/internal/terminal_hyperlink.h"
#include "vnm_terminal/internal/terminal_history_ring.h"
#include "vnm_terminal/internal/terminal_repaint_recovery.h"
#include "vnm_terminal/internal/terminal_search_row_text.h"
#include "vnm_terminal/internal/utf8_scan.h"
#include "vnm_terminal/internal/terminal_input_mode.h"
#include "vnm_terminal/internal/terminal_style.h"
#include <QByteArray>
#include <QByteArrayView>
#include <QChar>
#include <QImage>
#include <QString>
#include <QStringView>
#include <QtGlobal>
#include <algorithm>
#include <chrono>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace vnm_terminal::internal {

class Terminal_history_ring;
struct Terminal_history_row_record;
enum class Terminal_history_row_record_payload_kind : std::uint32_t;
enum class Terminal_history_row_record_image_decode;

using terminal_snapshot_style_id_map_t =
    std::map<terminal_text_style_lookup_key_t, Terminal_style_id>;
using terminal_hyperlink_identity_by_id_t = std::map<Terminal_hyperlink_id, QByteArray>;

// Text identity deliberately ignores presentation. A held reveal also has
// to prove the occupied cells' styles and links, even after row retirement
// has assigned different local IDs. Plain rows need no runs.
struct Terminal_search_row_presentation
{
    struct Run
    {
        int                 first_column = 0;
        int                 end_column   = 0;
        Terminal_text_style style;
        QByteArray          hyperlink_key;

        friend bool operator==(const Run&, const Run&) = default;
    };

    std::uint64_t    image_revision = 0U;
    std::vector<Run> runs;

    void append(
        int                        column,
        const Terminal_text_style& style,
        const QByteArray&          hyperlink_key);
};

struct Terminal_search_row_capture
{
    Terminal_search_row_presentation&                    presentation;
    std::optional<terminal_hyperlink_identity_by_id_t>& hyperlink_keys;
};

constexpr int         k_terminal_screen_model_max_rows    = 4096;
constexpr int         k_terminal_screen_model_max_columns = 4096;
constexpr std::size_t k_terminal_screen_model_max_cells   = 1024U * 1024U;

inline bool is_terminal_screen_model_grid_size_supported(terminal_grid_size_t grid_size)
{
    if (grid_size.rows <= 0 || grid_size.columns <= 0) {
        return false;
    }

    if (grid_size.rows    > k_terminal_screen_model_max_rows ||
        grid_size.columns > k_terminal_screen_model_max_columns)
    {
        return false;
    }

    const std::size_t rows    = static_cast<std::size_t>(grid_size.rows);
    const std::size_t columns = static_cast<std::size_t>(grid_size.columns);
    return rows <= k_terminal_screen_model_max_cells / columns;
}

enum class Terminal_text_area_resize_request_status
{
    NOT_REQUESTED,
    MALFORMED,
    UNSUPPORTED,
    SUPPORTED,
};

// Classifies already-parsed CSI parameter groups as the
// CSI 8 ; rows ; columns t text-area resize form. Declared here so the session's
// backend-output prescan and the model's control-sequence dispatch cannot drift
// apart about which byte run is a resize request. Accepts groups straight from
// parse_sgr_parameter_groups, so a multi-atom rows or columns group is reported
// as MALFORMED rather than assumed away. Defined in terminal_screen_model.cpp;
// linked into both translation units of this library.
Terminal_text_area_resize_request_status terminal_text_area_resize_request_status(
    const std::vector<Sgr_parameter_group>&    groups,
    terminal_grid_size_t&                      grid_size);

struct Terminal_screen_model_config
{
    terminal_grid_size_t   grid_size;
    int                    scrollback_limit                         = 1000;
    int                    tab_width                                = 8;
    bool                   recover_scrollback_from_primary_repaints = false;
    bool                   retain_structural_actions                = true;
    std::size_t            retained_history_capacity_bytes =
                               k_terminal_default_retained_history_capacity_bytes;
    Terminal_text_area_resize_policy text_area_resize_policy =
        Terminal_text_area_resize_policy::APPLICATION_CONTROLLED;
    // Must be positive when present. Without it no pixel geometry is known, so
    // the CSI 14 t and CSI 16 t pixel reports stay unsupported.
    std::optional<terminal_cell_pixel_size_t> cell_pixel_size;
    // Set for a backend that owns its screen buffers (ConPTY). The model then
    // changes its screens as that backend changes its own, so both keep
    // addressing the same rows:
    // - while the alternate screen is active, a resize leaves the primary at
    //   its size; the primary is resized once, to the size then current, when
    //   it is active again or before the alternate screen is replaced;
    // - a primary resize reflows a line's text without its trailing spaces,
    //   written or not, and keeps the attributes past the text in the row the
    //   text ends on; it keeps the last rows that hold text or the cursor, up
    //   to a screen from the cursor down, and a resize that changes the width
    //   and shrinks reflows the width first;
    // - a resize never moves a saved cursor; restoring it clamps it to the grid;
    // - a cleared alternate screen being entered starts at the cursor of the
    //   screen it is entered from;
    // - each screen keeps its saved cursor apart from its rows, and one never
    //   saved restores to home with default attributes; every 1049 entry saves
    //   the active screen's cursor and every 1049 return restores the
    //   primary's.
    bool                   backend_owns_screen_buffers              = false;
};

enum class Terminal_screen_model_config_status
{
    OK,
    INVALID_GRID_SIZE,
    INVALID_SCROLLBACK_LIMIT,
    INVALID_RETAINED_HISTORY_CAPACITY,
    INVALID_TAB_WIDTH,
    INVALID_CELL_PIXEL_SIZE,
};

Terminal_screen_model_config_status validate_terminal_screen_model_config(
    const Terminal_screen_model_config&    config);

struct Terminal_retained_line_provenance
{
    std::uint64_t                            retained_line_id   = 0U;
    std::uint64_t                            content_generation = 0U;
    Terminal_retained_line_provenance_source source =
        Terminal_retained_line_provenance_source::TERMINAL_STORAGE;
    // Wall-clock time of the last content change (ms since epoch). Zero means
    // either never-written content or that no single timestamp describes all
    // contributing source cells; content_stamp_is_unambiguous distinguishes
    // those cases. Stamped wherever content_generation advances; reset only
    // when a row becomes fresh blank fill
    // (replace_retained_line_id). Identity-only rebases must preserve it
    // (rebase_retained_line_id_preserving_content): renaming a line does not
    // make its content never-written.
    qint64                                   content_stamp_ms   = 0;
    // A reflowed physical row can contain cells from source rows with
    // different stamps. In that case content_stamp_ms is zero because no
    // single row-level timestamp is truthful; exact origins live on the row's
    // content-origin spans.
    bool                                     content_stamp_is_unambiguous = true;
};

struct terminal_retained_line_content_origin_span_t
{
    int                               first_column = 0;
    int                               cell_count   = 0;
    Terminal_retained_line_provenance origin;
};

enum class Terminal_retained_row_style_reference
{
    ROW_LOCAL_RESOLVED_STYLE,
};

enum class Terminal_retained_row_wrap_state
{
    HARD_BOUNDARY,
    SOFT_WRAP,
};

struct terminal_retained_row_record_metadata_t
{
    int                                   source_width = 0;
    Terminal_retained_row_style_reference style_reference =
        Terminal_retained_row_style_reference::ROW_LOCAL_RESOLVED_STYLE;
    Terminal_retained_row_wrap_state      wrap_state =
        Terminal_retained_row_wrap_state::HARD_BOUNDARY;
};

struct terminal_retained_history_cell_state_for_testing_t
{
    QString                              text;
    Terminal_render_cell_text_category  text_category =
        Terminal_render_cell_text_category::PRINTABLE_ASCII;
    int                                  display_width = 1;
    int                                  natural_display_width = 1;
    bool                                 wide_continuation = false;
    bool                                 occupied = false;
    Terminal_style_id                    style_id = k_default_terminal_style_id;
    Terminal_hyperlink_id                hyperlink_id = k_no_terminal_hyperlink_id;
    bool                                 protected_cell = false;
};

struct Terminal_retained_line_lookup_result
{
    Terminal_history_resolution_status resolution_status =
        Terminal_history_resolution_status::INVALID_HANDLE;
    bool exact_match = false;
    int  exact_logical_row = 0;
    bool nearest_successor = false;
    int  nearest_successor_logical_row = 0;
    bool nearest_predecessor = false;
    int  nearest_predecessor_logical_row = 0;
    bool retained_line_id_found = false;
    int  retained_line_id_match_count = 0;
    bool retained_line_content_generation_mismatch = false;
};

enum class Terminal_selection_survivor_proof_result
{
    EXACT,
    REPRESENTATION_MISMATCH,
    CONTENT_GENERATION_MISMATCH,
    PROOF_UNAVAILABLE,
    UNMATCHED_TAIL,
};

struct terminal_selection_line_successor_t
{
    terminal_history_handle_t old_handle;
    terminal_history_handle_t final_handle;
    int                       old_logical_row = 0;
    int                       final_logical_row = 0;
    int                       row_delta = 0;
};

struct terminal_selection_survivor_proof_t
{
    terminal_history_handle_t              old_handle;
    terminal_history_handle_t              candidate_predecessor_handle;
    terminal_history_handle_t              final_handle;
    Terminal_selection_survivor_proof_result result =
        Terminal_selection_survivor_proof_result::PROOF_UNAVAILABLE;
    int                                    old_logical_row = 0;
    int                                    final_logical_row = 0;
};

constexpr std::uint32_t k_terminal_selection_continuity_capability_version = 1U;

struct terminal_selection_continuity_capability_t
{
    std::uint32_t version = k_terminal_selection_continuity_capability_version;
    std::map<std::uint64_t, std::vector<terminal_selection_line_successor_t>>
        successors_by_old_retained_line_id;
    std::vector<terminal_selection_survivor_proof_t> survivor_proofs;
};

enum class Terminal_selection_attachment_resolution_status
{
    TRANSLATED,
    INVALID_LEASE,
    SOURCE_MISMATCH,
    BUFFER_MISMATCH,
    EPOCH_MISMATCH,
    GRID_REFLOW_MISMATCH,
    GRID_SIZE_MISMATCH,
    CAPABILITY_UNAVAILABLE,
    MISSING_LINE,
    CONTENT_GENERATION_MISMATCH,
    DUPLICATE_RESOLUTION,
    REORDERED_RESOLUTION,
    NONCONTIGUOUS_RESOLUTION,
    INCONSISTENT_ROW_DELTA,
    ENDPOINT_UNREPRESENTABLE,
};

const char* terminal_selection_attachment_resolution_status_token(
    Terminal_selection_attachment_resolution_status status) noexcept;

struct Terminal_selection_attachment_resolution
{
    Terminal_selection_attachment_resolution_status status =
        Terminal_selection_attachment_resolution_status::INVALID_LEASE;
    std::optional<terminal_selection_visual_lease_t> translated_lease;
    std::vector<int>                                 old_logical_rows;
    std::vector<int>                                 final_logical_rows;
    std::vector<int>                                 row_deltas;
};

enum class Terminal_backing_delta_kind
{
    BACKING_UNCHANGED,
    PRIMARY_HISTORY_APPENDED,
    PRIMARY_HISTORY_EVICTED,
    PRIMARY_HISTORY_CLEARED,
    PRIMARY_HISTORY_DISCARDED,
    // Every retained row was re-encoded: handles held from before no longer
    // resolve, and rows may have lost their images.
    PRIMARY_HISTORY_REWRITTEN,
    ACTIVE_GRID_RESIZED,
    COLUMN_REFLOWED,
    MODE_TRANSITIONED,
};

struct terminal_backing_delta_t
{
    Terminal_backing_delta_kind kind =
        Terminal_backing_delta_kind::BACKING_UNCHANGED;
    Terminal_buffer_id          buffer_id = Terminal_buffer_id::PRIMARY;
    Terminal_buffer_id          active_buffer_before = Terminal_buffer_id::PRIMARY;
    Terminal_buffer_id          active_buffer_after = Terminal_buffer_id::PRIMARY;
    terminal_grid_size_t        grid_size_before;
    terminal_grid_size_t        grid_size_after;
    int                         scrollback_rows_before = 0;
    int                         scrollback_rows_after = 0;
    int                         appended_scrollback_rows = 0;
    int                         evicted_scrollback_rows = 0;
    int                         discarded_scrollback_rows = 0;
};

enum class Terminal_recovery_proposal_reason
{
    PRIMARY_REPAINT_SHIFTED_VISIBLE_ROWS,
};

enum class Terminal_recovery_proposal_status
{
    ACCEPTED,
};

struct terminal_recovery_proposal_t
{
    Terminal_recovery_proposal_reason           reason =
        Terminal_recovery_proposal_reason::PRIMARY_REPAINT_SHIFTED_VISIBLE_ROWS;
    Terminal_recovery_proposal_status           status =
        Terminal_recovery_proposal_status::ACCEPTED;
    Terminal_retained_line_provenance_source    provenance_source =
        Terminal_retained_line_provenance_source::RECOVERED_PRIMARY_REPAINT;
    int                                         candidate_visible_rows = 0;
    int                                         recovered_row_count = 0;
    int                                         matched_prefix_rows = 0;
    int                                         unmatched_tail_rows = 0;
    int                                         anchored_suffix_rows = 0;
    bool                                        visible_row_identity_ambiguous = false;
};

enum class Terminal_recovery_attempt_status
{
    ACCEPTED,
    REJECTED,
    CANCELLED,
};

enum class Terminal_recovery_attempt_reason
{
    FULL_SHIFT_MATCH,
    PARTIAL_SHIFT_MATCH,
    NONMATCHING,
    REPEATED_ROW_AMBIGUOUS,
    RECOVERY_DISABLED,
    CANDIDATE_INVALIDATED,
    PARTIAL_ANCHORED_SHIFT_MATCH,
};

struct terminal_recovery_attempt_t
{
    Terminal_recovery_attempt_status status =
        Terminal_recovery_attempt_status::REJECTED;
    Terminal_recovery_attempt_reason reason =
        Terminal_recovery_attempt_reason::NONMATCHING;
    int candidate_visible_rows = 0;
    int recovered_row_count    = 0;
};

const char* terminal_recovery_attempt_status_token(
    Terminal_recovery_attempt_status status) noexcept;
const char* terminal_recovery_attempt_reason_token(
    Terminal_recovery_attempt_reason reason) noexcept;

constexpr std::size_t k_terminal_recovery_attempt_result_limit = 8U;

struct Terminal_screen_model_result
{
    std::vector<Parser_action> actions;
    std::vector<int>           dirty_rows;
    std::vector<terminal_backing_delta_t>
                               backing_deltas;
    std::vector<terminal_recovery_proposal_t>
                               recovery_proposals;
    std::vector<terminal_recovery_attempt_t>
                               recovery_attempts;
    std::optional<terminal_selection_continuity_capability_t>
                               selection_continuity;
    std::uint64_t              dropped_recovery_attempts = 0U;
    bool                       dirty_rows_have_stable_mutation_identity = true;
    bool                       terminal_content_changed     = false;
    bool                       active_buffer_changed        = false;
    bool                       grid_reflow_changed          = false;
    bool                       viewport_changed              = false;
    bool                       mode_state_changed            = false;
    bool                       mouse_reporting_mode_changed  = false;
    bool                       alternate_scroll_mode_changed = false;
    int                        scrollback_rows               = 0;
    int                        evicted_scrollback_rows       = 0;
    // How much of an ingest's bytes it parsed, and whether sixel placement
    // or macro replay waits: the caller hands the rest over again in a later
    // step, or resumes pending work with no bytes.
    qsizetype                  consumed_bytes                = 0;
    bool                       parser_work_pending           = false;
};

struct terminal_screen_model_resize_transition_t
{
    Terminal_screen_model_result result;
    terminal_grid_size_t         grid_size_before;
    terminal_grid_size_t         grid_size_after;
    std::uint64_t                sequence = 0U;
    std::size_t                  ordinal = 0U;
};

struct terminal_screen_model_text_area_resize_request_t
{
    terminal_grid_size_t grid_size;
    std::uint64_t        sequence = 0U;
    std::size_t          ordinal = 0U;
    bool                 model_grid_changed = false;
};

struct terminal_screen_model_trailing_changes_t
{
    bool terminal_content_changed     = false;
    bool active_buffer_changed        = false;
    bool grid_reflow_changed          = false;
    bool viewport_changed              = false;
    bool mode_state_changed            = false;
    bool mouse_reporting_mode_changed  = false;
    bool alternate_scroll_mode_changed = false;
};

struct terminal_screen_model_resize_transition_sink_t
{
    void* context = nullptr;
    void (*consume)(
        void*,
        const terminal_screen_model_resize_transition_t&) = nullptr;
    std::uint64_t sequence = 0U;
    terminal_screen_model_trailing_changes_t* trailing_changes = nullptr;
    void (*consume_text_area_resize_request)(
        void*,
        const terminal_screen_model_text_area_resize_request_t&) = nullptr;
};

struct Terminal_screen_model_dirty_row_stats
{
    bool                       enabled                     = false;
    std::uint64_t              mark_requests               = 0U;
    std::uint64_t              duplicate_mark_requests     = 0U;
    std::uint64_t              out_of_bounds_mark_requests = 0U;
    std::uint64_t              unique_pending_row_marks    = 0U;
    std::uint64_t              mark_all_dirty_calls        = 0U;
    std::uint64_t              dirty_rows_snapshot_calls   = 0U;
    std::uint64_t              dirty_rows_snapshot_rows    = 0U;
    std::uint64_t              collect_synchronized_calls  = 0U;
    std::uint64_t              collect_synchronized_rows   = 0U;
    std::uint64_t              publish_pending_calls       = 0U;
    std::uint64_t              published_unique_rows       = 0U;
    std::uint64_t              release_synchronized_calls  = 0U;
    std::uint64_t              released_synchronized_rows  = 0U;
    std::uint64_t              max_pending_dirty_rows      = 0U;
    std::uint64_t              max_synchronized_dirty_rows = 0U;
};

struct Terminal_screen_model_dirty_row_bucket_stats
{
    std::uint64_t              start_ms                    = 0U;
    std::uint64_t              end_ms                      = 0U;
    std::uint64_t              mark_requests               = 0U;
    std::uint64_t              duplicate_mark_requests     = 0U;
    std::uint64_t              out_of_bounds_mark_requests = 0U;
    std::uint64_t              unique_pending_row_marks    = 0U;
    std::uint64_t              mark_all_dirty_calls        = 0U;
    std::uint64_t              dirty_rows_snapshot_calls   = 0U;
    std::uint64_t              dirty_rows_snapshot_rows    = 0U;
    std::uint64_t              collect_synchronized_calls  = 0U;
    std::uint64_t              collect_synchronized_rows   = 0U;
    std::uint64_t              publish_pending_calls       = 0U;
    std::uint64_t              published_unique_rows       = 0U;
    std::uint64_t              release_synchronized_calls  = 0U;
    std::uint64_t              released_synchronized_rows  = 0U;
    std::uint64_t              max_pending_dirty_rows      = 0U;
    std::uint64_t              max_synchronized_dirty_rows = 0U;
};

struct Terminal_screen_model_dirty_row_timeline
{
    std::uint64_t              bucket_width_ms             = 100U;
    std::vector<Terminal_screen_model_dirty_row_bucket_stats>
                               buckets;
};

struct Terminal_screen_model_profile_stats
{
    bool                       enabled                                  = false;
    std::uint64_t              print_text_calls                         = 0U;
    std::uint64_t              printable_ascii_span_calls               = 0U;
    std::uint64_t              printable_ascii_span_characters          = 0U;
    std::uint64_t              printable_ascii_cells_written            = 0U;
    std::uint64_t              max_printable_ascii_span_characters      = 0U;
    std::uint64_t              printable_ascii_local_cells_inspected     = 0U;
    std::uint64_t              scalar_span_local_cells_inspected         = 0U;
    std::uint64_t              erase_row_range_calls                     = 0U;
    std::uint64_t              erase_row_cells_visited                   = 0U;
    std::uint64_t              erase_row_cells_replaced                  = 0U;
    std::uint64_t              erase_row_cells_already_erased             = 0U;
    std::uint64_t              erase_row_wide_span_cells                  = 0U;
    std::uint64_t              row_content_generation_comparisons       = 0U;
    std::uint64_t              row_content_generation_comparison_cells  = 0U;
    std::uint64_t              row_content_generation_advances          = 0U;
    std::uint64_t              wide_boundary_repairs_from_text_writes   = 0U;
    std::uint64_t              dirty_marks_from_text_writes             = 0U;
    std::uint64_t              line_wraps_from_text_writes              = 0U;
    std::uint64_t              scrollback_appends_from_text_writes      = 0U;
    std::uint64_t              render_snapshot_requests                 = 0U;
    std::uint64_t              render_snapshots_constructed             = 0U;
    std::uint64_t              render_snapshot_rows_visited             = 0U;
    std::uint64_t              render_snapshot_rows_materialized        = 0U;
    std::uint64_t              render_snapshot_rows_borrowed            = 0U;
    std::uint64_t              render_snapshot_rows_owned               = 0U;
    std::uint64_t              render_snapshot_rows_built_from_model_storage = 0U;
    std::uint64_t              render_snapshot_model_row_accessor_borrows = 0U;
    std::uint64_t              render_snapshot_cells_scanned            = 0U;
    std::uint64_t              render_snapshot_cells_emitted            = 0U;
    std::uint64_t              render_snapshot_compact_empty_text_cells  = 0U;
    std::uint64_t              render_snapshot_compact_ascii_text_cells  = 0U;
    std::uint64_t              render_snapshot_inline_single_bmp_text_cells = 0U;
    std::uint64_t              render_snapshot_fallback_qstring_copies   = 0U;
    std::uint64_t              render_snapshot_fallback_text_code_units_copied = 0U;
    std::uint64_t              render_snapshot_fallback_printable_ascii_copies = 0U;
    std::uint64_t              render_snapshot_fallback_other_ascii_copies = 0U;
    std::uint64_t              render_snapshot_fallback_single_non_ascii_copies = 0U;
    std::uint64_t              render_snapshot_fallback_multi_text_copies = 0U;
    std::uint64_t              render_snapshot_unoccupied_cells_skipped = 0U;
    std::uint64_t              render_snapshot_dirty_rows_requested     = 0U;
    std::uint64_t              render_snapshot_dirty_rows_visible       = 0U;
    std::uint64_t              render_snapshot_full_repaint_fallbacks   = 0U;
    std::uint64_t              render_snapshot_viewport_fallbacks       = 0U;
    std::uint64_t              render_snapshot_zero_dirty_publications  = 0U;
    std::uint64_t              max_render_snapshot_rows_visited         = 0U;
    std::uint64_t              max_render_snapshot_cells_emitted        = 0U;
    std::uint64_t              max_render_snapshot_fallback_text_units_per_cell = 0U;
};

struct terminal_screen_model_style_table_stats_t
{
    std::uint64_t              current_style_count = 0U;
    std::uint64_t              peak_style_count    = 0U;
    std::uint64_t              compaction_count    = 0U;
    std::uint64_t              reclaimed_styles    = 0U;
};

// Retention-estimate contract v3 models homogeneous full-width prefix-ASCII
// rows without a provenance-span table. Its record size is exact only for
// that baseline; post-reflow row-count projections are optimistic upper bounds.
constexpr std::uint32_t k_terminal_history_retention_estimate_contract_version = 3U;
constexpr std::uint64_t k_terminal_history_retention_target_rows = 205000U;

struct terminal_history_prefix_plain_ascii_retention_estimate_t
{
    std::uint32_t contract_version           = 0U;
    std::uint64_t source_width_columns       = 0U;
    std::uint64_t record_bytes               = 0U;
    std::uint64_t retained_rows              = 0U;
    std::uint64_t target_rows                = 0U;
    std::uint64_t max_columns_at_target_rows = 0U;
};

struct terminal_screen_model_hyperlink_table_stats_t
{
    std::uint64_t              compaction_count        = 0U;
    // Number of known IDs removed by pruning and identity deduplication.
    std::uint64_t              reclaimed_hyperlink_ids = 0U;
};

struct terminal_retained_history_diagnostics_t
{
    std::uint64_t              byte_budget                = 0U;
    std::uint64_t              retained_rows              = 0U;
    std::uint64_t              retained_record_bytes      = 0U;
    double                     average_retained_row_bytes = 0.0;

    std::uint64_t              payload_kind_generic_compact_rows    = 0U;
    std::uint64_t              payload_kind_prefix_plain_ascii_rows = 0U;

    std::uint64_t              current_style_count    = 0U;
    std::uint64_t              peak_style_count       = 0U;
    std::uint64_t              style_compaction_count = 0U;
    std::uint64_t              reclaimed_styles       = 0U;

    std::uint64_t              hyperlink_compaction_count = 0U;
    // Number of known IDs removed by pruning and identity deduplication.
    std::uint64_t              reclaimed_hyperlink_ids    = 0U;

    terminal_history_prefix_plain_ascii_retention_estimate_t
                               prefix_plain_ascii_estimate;
};

// Live retained-history ordinal window. Ordinals are assigned in append order
// and are contiguous over the live range, so first_ordinal identifies logical
// row 0 and end_ordinal is one past the newest retained row.
struct terminal_retained_history_ordinal_range_t
{
    std::uint64_t              first_ordinal = 0U;
    std::uint64_t              end_ordinal   = 0U;
};

struct terminal_selection_reconciliation_counters_t
{
    bool          enabled                              = false;
    std::uint64_t retained_line_lookup_requests        = 0U;
    std::uint64_t retained_lookup_cache_rebuilds       = 0U;
    std::uint64_t retained_lookup_history_rows_visited = 0U;
    std::uint64_t retained_lookup_active_grid_entries_visited = 0U;
    std::uint64_t retained_lookup_entry_revalidations  = 0U;
    std::uint64_t attachment_resolver_requests         = 0U;
    std::uint64_t attachment_resolver_line_resolutions = 0U;
    // One per successor-relation probe, not one per selected line: resolving a
    // line whose handle was replaced more than once in the same publication
    // probes once per link of that chain.
    std::uint64_t successor_relation_lookups           = 0U;
};

enum class Terminal_hyperlink_compaction_allocation_phase
{
    IDENTITY_TO_NEW_ID,
    OLD_TO_NEW_ID,
    ACTIVE_IDENTITY_REPLACEMENT,
    RECOVERY_CANDIDATE_IDENTITY_REPLACEMENT,
};

class Terminal_screen_model
{
public:
    explicit Terminal_screen_model(Terminal_screen_model_config config);

    Terminal_screen_model(const Terminal_screen_model&)            = delete;
    Terminal_screen_model& operator=(const Terminal_screen_model&) = delete;
    Terminal_screen_model(Terminal_screen_model&&)            = default;
    Terminal_screen_model& operator=(Terminal_screen_model&&) = default;

    // Applies bytes. With a budget, sixel decoding stops after the byte whose
    // work spends the budget, where a chunk could have ended, and placement
    // before a step the budget cannot pay for; the result says how much was
    // consumed and that work is pending. While a placement is pending, the only valid call
    // is one with no bytes, which continues it: nothing else is parsed, and
    // no other mutation (resize, capacity, scrollback, color or cell pixel
    // size) may run until it ends; the session completes pending work before
    // any of those. Without a budget everything runs.
    Terminal_screen_model_result ingest(
        QByteArrayView bytes,
        const terminal_screen_model_resize_transition_sink_t*
            resize_transition_sink = nullptr,
        Sixel_work_budget* sixel_work_budget = nullptr,
        std::size_t* macro_replay_bytes_remaining = nullptr);

    void begin_macro_expansion_scope() { m_parser.begin_macro_expansion_scope(); }
    void end_macro_expansion_scope()   { m_parser.end_macro_expansion_scope(); }
    bool parser_work_pending() const
    {
        return m_sixel_placement.has_value() || m_parser.macro_work_pending();
    }
    Terminal_utf8_scan_state utf8_scan_state_at_frontier() const
    {
        return m_parser.utf8_scan_state_at_frontier();
    }

    // A placement waits either unstarted, with the screen as it was, or
    // started, partly placed: then nothing may be published until it ends,
    // which the model's changes hold like synchronized output.
    bool sixel_placement_pending() const { return m_sixel_placement.has_value(); }
    bool sixel_placement_started() const
    {
        return m_sixel_placement.has_value() && m_sixel_placement->started;
    }
    Terminal_screen_model_result resize(
        terminal_grid_size_t grid_size,
        const terminal_screen_model_resize_transition_sink_t*
            resize_transition_sink = nullptr);
    Terminal_screen_model_result set_scrollback_limit(int limit);
    Terminal_screen_model_result set_retained_history_capacity_bytes(
        std::size_t capacity_bytes);
    Terminal_screen_model_result set_color_state(Terminal_color_state state);
    void set_primary_repaint_recovery_enabled(bool enabled);
    void set_text_area_resize_policy(Terminal_text_area_resize_policy policy);
    void set_cell_pixel_size(terminal_cell_pixel_size_t size);
    Terminal_screen_model_result force_release_synchronized_output(
        terminal_screen_model_trailing_changes_t* trailing_changes = nullptr);

    Terminal_render_snapshot render_snapshot(
        std::uint64_t                  sequence) const;

    Terminal_render_snapshot render_snapshot(
        const Terminal_render_snapshot_request&        request) const;

    // Current content and the latest explicit clear-page boundary. Native
    // storage and the alternate screen retain their backend coordinates.
    Terminal_presentation_mapping presentation_mapping() const;

    Terminal_selection_result selected_text(
        const Terminal_selection_range&                selection) const;

    Terminal_selection_result selected_text(
        Terminal_buffer_id                             buffer_id,
        const Terminal_selection_range&                selection,
        std::span<const terminal_selection_line_lease_t>
                                                       descriptors) const;

    std::vector<terminal_selection_line_lease_t> selection_line_leases(
        Terminal_buffer_id                             buffer_id,
        const Terminal_selection_range&                range) const;

    QString visible_text() const;
    QString row_text(int row) const;
    void apply_action(const Parser_action& action);

    terminal_grid_position_t cursor_position() const;
    terminal_grid_size_t grid_size() const;
    Terminal_buffer_id active_buffer_id() const;
    const Terminal_mode_state& mode_state() const;
    Terminal_input_mode_state input_mode_state() const;
    const QString& title() const;
    const QString& icon_name() const;
    int scrollback_size() const;
    bool retained_line_descriptors_match(
        Terminal_buffer_id             buffer_id,
        const Terminal_selection_range& range,
        std::span<const terminal_selection_line_lease_t>
                                       descriptors) const;
    Terminal_retained_line_lookup_result retained_line_lookup(
        Terminal_buffer_id             buffer_id,
        terminal_history_handle_t      history_handle) const;
    void watch_selection_cells(terminal_selection_visual_lease_t& lease, bool drag_anchor = false);
    void clear_selection_cell_watch(bool drag_anchor = false);
    Terminal_retained_line_lookup_result selection_line_lookup(
        Terminal_buffer_id buffer_id,
        terminal_history_handle_t& handle,
        const std::shared_ptr<Selection_cell_continuity>& continuity) const;
    Terminal_selection_attachment_resolution resolve_selection_attachment(
        const terminal_selection_visual_lease_t& prior_lease,
        const terminal_selection_source_identity_t& target_source,
        const Terminal_screen_model_result& publication) const;
    std::optional<terminal_history_handle_t> retained_history_handle_at_logical_row(
        Terminal_buffer_id             buffer_id,
        int                            logical_row) const;
    terminal_retained_history_ordinal_range_t
        retained_history_ordinal_range() const;
    // Emits the searchable text of one logical row exactly as a published render
    // snapshot emits that row: a cell contributes iff it is occupied, is not a
    // wide continuation and has non-empty text; each skipped column before a
    // contributing cell contributes one space; there is no trailing pad. Columns
    // are those of the row projected to the live grid geometry. Returns false
    // when the row does not exist.
    bool search_row_text(
        Terminal_buffer_id             buffer_id,
        int                            logical_row,
        Terminal_search_row_text&      out_text) const;
    // Emits the row in its stored geometry. Retained rows preserve this compact
    // source so capability-owned consumers can project later geometry without
    // revisiting the full model. Capture active-row presentation in the
    // same pass when the session needs it for held reveals.
    bool search_source_row_text(
        Terminal_buffer_id             buffer_id,
        int                            logical_row,
        Terminal_search_row_text&      out_text,
        Terminal_search_row_capture*   active_capture = nullptr) const;
    void discard_retained_lookup_cache_for_testing() const;
    bool retained_history_storage_allocated_for_testing() const;
    Terminal_retained_line_provenance retained_line_provenance_for_testing(
        Terminal_buffer_id             buffer_id,
        int                            logical_row) const;
    std::vector<terminal_retained_line_content_origin_span_t>
        retained_line_content_origin_spans_for_testing(
            Terminal_buffer_id         buffer_id,
            int                        logical_row) const;
    void set_active_grid_retained_line_provenance_for_testing(
        Terminal_buffer_id                    buffer_id,
        int                                   active_grid_row,
        Terminal_retained_line_provenance     provenance);
    std::optional<terminal_retained_row_record_metadata_t>
        retained_row_record_metadata_for_testing(
            Terminal_buffer_id         buffer_id,
            int                        logical_row) const;
    std::optional<std::vector<terminal_retained_history_cell_state_for_testing_t>>
        retained_history_row_cells_for_testing(
            Terminal_buffer_id         buffer_id,
            int                        logical_row) const;
    // A retained row's slice comes back decoded from its history record.
    std::shared_ptr<const Terminal_image_slice> image_slice_for_testing(
        Terminal_buffer_id             buffer_id,
        int                            logical_row) const;
    void set_next_hyperlink_id_for_testing(Terminal_hyperlink_id id);
    Terminal_hyperlink_id current_hyperlink_id_for_testing() const;
    Terminal_hyperlink_id next_hyperlink_id_for_testing() const;
    terminal_hyperlink_identity_by_id_t active_hyperlink_identity_keys_by_id_for_testing() const;
    void fail_next_hyperlink_compaction_allocation_for_testing(
        Terminal_hyperlink_compaction_allocation_phase phase);
    void set_style_table_limits_for_testing(
        std::size_t                  compaction_threshold,
        std::size_t                  count_cap);
    terminal_screen_model_style_table_stats_t style_table_stats() const;
    terminal_retained_history_diagnostics_t retained_history_diagnostics() const;
    void set_selection_reconciliation_counters_enabled(bool enabled) const;
    void reset_selection_reconciliation_counters() const;
    terminal_selection_reconciliation_counters_t
        selection_reconciliation_counters() const;
    void set_dirty_row_stats_enabled(bool enabled);
    Terminal_screen_model_dirty_row_stats dirty_row_stats() const;
    Terminal_screen_model_dirty_row_timeline dirty_row_timeline() const;
    void set_profile_stats_enabled(bool enabled);
    Terminal_screen_model_profile_stats profile_stats() const;

private:
    struct Cell
    {
        QString                        text              = QStringLiteral(" ");
        Terminal_render_cell_text_category
                                       text_category     = Terminal_render_cell_text_category::PRINTABLE_ASCII;
        int                            display_width     = 1;
        bool                           wide_continuation = false;
        bool                           occupied          = false;
        Terminal_style_id              style_id          = k_default_terminal_style_id;
        Terminal_hyperlink_id          hyperlink_id      = k_no_terminal_hyperlink_id;
        int                            natural_display_width = 1;
        bool                           protected_cell    = false;
    };

    struct Terminal_screen_row
    {
        std::vector<Cell>                  cells;
        Terminal_retained_line_provenance  retained_line_provenance;
        std::vector<terminal_retained_line_content_origin_span_t>
                                            content_origin_spans;
        // Zero is a hard boundary; otherwise this many cells continue into
        // the next row. A wide glyph can leave an unused cell at the margin.
        int                               soft_wrap_columns = 0;
        // Null when the row shows no image, a moved-from row included. The
        // row owns its image; it moves and dies with the row.
        std::shared_ptr<const Terminal_image_slice>
                                            image_slice;
    };

    struct retained_row_record_t
    {
        Terminal_screen_row                         row;
        std::vector<Terminal_text_style>            style_table;
        std::map<Terminal_hyperlink_id, QByteArray> hyperlink_identity_keys;
        terminal_retained_row_record_metadata_t      metadata;
    };

    struct retained_history_append_result_t
    {
        std::optional<terminal_history_handle_t> appended_handle;
        std::uint64_t                            appended_ordinal = 0U;
        std::vector<terminal_history_handle_t>   evicted_handles;
        bool                                     record_discarded = false;
        // The row kept its text without its image, which made the record too large.
        bool                                     image_slice_dropped = false;
    };

    struct Retained_history_capacity_resize_result
    {
        std::vector<terminal_history_handle_t>   evicted_handles;
        // The rows kept were re-encoded, so every retained record has a new
        // handle; ordinals and row sequences are unchanged.
        bool                                     retained_handles_replaced = false;
    };

    struct active_grid_row_t
    {
        int value = 0;
    };

    struct primary_backing_row_t
    {
        int value = 0;
    };

    struct viewport_row_t
    {
        int value = 0;
    };

    struct Viewport_row_cells
    {
        const std::vector<Cell>*                  borrowed_cells = nullptr;
        std::vector<Cell>                         owned_cells;
        std::optional<std::vector<Terminal_text_style>>
                                                owned_style_table;
        std::optional<std::map<Terminal_hyperlink_id, QByteArray>>
                                                owned_hyperlink_identity_keys;
        Terminal_retained_line_provenance        provenance;
        // Null when the row shows no image.
        std::shared_ptr<const Terminal_image_slice>
                                                image_slice;

        const std::vector<Cell>& cells() const
        {
            return borrowed_cells != nullptr ? *borrowed_cells : owned_cells;
        }

        const std::map<Terminal_hyperlink_id, QByteArray>* hyperlink_identity_keys() const
        {
            return owned_hyperlink_identity_keys.has_value()
                ? &*owned_hyperlink_identity_keys
                : nullptr;
        }

        const std::vector<Terminal_text_style>* style_table() const
        {
            return owned_style_table.has_value()
                ? &*owned_style_table
                : nullptr;
        }

        bool materialized() const { return borrowed_cells == nullptr; }
    };

    enum class Retained_lookup_location_kind
    {
        PRIMARY_HISTORY,
        ACTIVE_GRID,
    };

    struct retained_lookup_index_entry_t
    {
        Retained_lookup_location_kind location_kind =
            Retained_lookup_location_kind::ACTIVE_GRID;
        std::uint64_t             history_ordinal = 0U;
        int                       active_grid_row = 0;
        terminal_history_handle_t history_handle;
        int                       history_match_count = 0;
        int                       active_grid_match_count = 0;
        int                       row_sequence_match_count = 0;
    };

    struct retained_lookup_index_t
    {
        std::map<std::uint64_t, retained_lookup_index_entry_t>
                                  history_by_row_sequence;
        std::map<std::uint64_t, retained_lookup_index_entry_t>
                                  active_grid_by_row_sequence;
    };

    struct Retained_history_storage
    {
        struct retained_history_index_entry_t
        {
            terminal_history_handle_t history_handle;
            Terminal_history_row_record_payload_kind payload_kind{};
            std::uint64_t             ordinal = 0U;
            // Lets a capacity shrink tell, without decoding, whether a record
            // too large for the new capacity could keep its text.
            bool                      has_image_section = false;
        };

        Retained_history_storage();
        ~Retained_history_storage();

        Retained_history_storage(const Retained_history_storage&)            = delete;
        Retained_history_storage& operator=(const Retained_history_storage&) = delete;
        Retained_history_storage(Retained_history_storage&&)            = default;
        Retained_history_storage& operator=(Retained_history_storage&&);

        void ensure_allocated();
        void reset();
        terminal_history_ring_resize_result_t resize_capacity(
            std::size_t capacity_bytes);
        void track_record_in_reserved_index_slot(
            terminal_history_handle_t                history_handle,
            Terminal_history_row_record_payload_kind payload_kind,
            bool                                     has_image_section) noexcept;
        void discard_index_prefix(std::size_t record_count) const noexcept;

        std::unique_ptr<Terminal_history_ring>
                                  ring;
        mutable std::deque<retained_history_index_entry_t>
                                  index;
        mutable std::uint64_t     prefix_plain_ascii_rows = 0U;
        std::uint64_t             next_ordinal = 0U;
        std::size_t               capacity_bytes =
                                      k_terminal_default_retained_history_capacity_bytes;
    };

    struct snapshot_row_t
    {
        int value = 0;
    };

    struct saved_cursor_state_t
    {
        terminal_grid_position_t       position;
        Terminal_text_style            style;
        Terminal_style_id              style_id            = k_default_terminal_style_id;
        bool                           pending_wrap        = false;
        bool                           origin_mode         = false;
        bool                           character_protected = false;
        bool                           valid               = false;
    };

    struct screen_buffer_state_t
    {
        std::vector<Terminal_screen_row> rows;
        saved_cursor_state_t           saved_cursor;
        terminal_grid_position_t       cursor;
        int                            scroll_top     = 0;
        int                            scroll_bottom  = 0;
        int                            scroll_left    = 0;
        int                            scroll_right   = 0;
        bool                           origin_mode    = false;
        bool                           pending_wrap   = false;
    };

    struct Primary_backing_buffer
    {
        Primary_backing_buffer();
        ~Primary_backing_buffer();

        Primary_backing_buffer(const Primary_backing_buffer&)            = delete;
        Primary_backing_buffer& operator=(const Primary_backing_buffer&) = delete;
        Primary_backing_buffer(Primary_backing_buffer&&)            = default;
        Primary_backing_buffer& operator=(Primary_backing_buffer&&);

        screen_buffer_state_t& active_grid_state();
        const screen_buffer_state_t& active_grid_state() const;
        bool retained_history_empty() const;
        int retained_history_size() const;
        std::optional<Terminal_history_row_record> decode_retained_history_record(
            std::size_t                              index,
            Terminal_history_row_record_image_decode image_decode) const;
        std::optional<retained_row_record_t> materialize_retained_history_record(
            std::size_t                              index,
            Terminal_history_row_record_image_decode image_decode) const;
        std::optional<terminal_history_handle_t> retained_history_handle_at_index(
            std::size_t index) const;

        retained_history_append_result_t append_retained_history_record(
            Terminal_history_row_record history_record);
        std::vector<terminal_history_handle_t>
            discard_oldest_retained_history_records(int row_count);
        Retained_history_capacity_resize_result
            resize_retained_history_capacity(std::size_t capacity_bytes);
        Retained_history_capacity_resize_result
            rebuild_retained_history_without_oversized_images(std::size_t capacity_bytes);
        void clear_retained_history();
        std::vector<terminal_history_handle_t>
            prune_retained_history_rows_outside_live_window() const;

        screen_buffer_state_t          active_grid;
        Retained_history_storage
                                       retained_history;
    };

    struct Alternate_active_grid
    {
        screen_buffer_state_t& active_grid_state();
        const screen_buffer_state_t& active_grid_state() const;

        screen_buffer_state_t          active_grid;
    };

    struct ingest_publication_t
    {
        std::set<int>                  dirty_rows;
        bool                           dirty_rows_have_stable_mutation_identity = true;
        bool                           terminal_content_changed     = false;
        bool                           active_buffer_changed        = false;
        bool                           grid_reflow_changed          = false;
        bool                           viewport_changed              = false;
        bool                           mode_state_changed            = false;
        bool                           mouse_reporting_mode_changed  = false;
        bool                           alternate_scroll_mode_changed = false;
    };

    struct result_change_overrides_t
    {
        std::optional<bool>            dirty_rows_have_stable_mutation_identity;
        std::optional<bool>            terminal_content_changed;
        std::optional<bool>            active_buffer_changed;
        std::optional<bool>            grid_reflow_changed;
        std::optional<bool>            viewport_changed;
        std::optional<bool>            mode_state_changed;
        std::optional<bool>            mouse_reporting_mode_changed;
        std::optional<bool>            alternate_scroll_mode_changed;
    };

    struct Resize_transition_scope
    {
        Resize_transition_scope(
            Terminal_screen_model& model,
            const terminal_screen_model_resize_transition_sink_t* sink,
            ingest_publication_t& publication);
        ~Resize_transition_scope();

        Resize_transition_scope(const Resize_transition_scope&) = delete;
        Resize_transition_scope& operator=(const Resize_transition_scope&) = delete;

        Terminal_screen_model& m_model;
    };

    struct primary_repaint_recovery_candidate_t
    {
        std::vector<Terminal_screen_row> rows;
        // The candidate rows are compared repeatedly while a repaint episode
        // is being reconstructed. Keep the current-geometry text projection
        // beside the captured cells so those retries do not rebuild the same
        // QStrings on every attempt.
        std::vector<QString>              text_rows;
        int                              text_row_columns = 0;
        std::map<Terminal_hyperlink_id, QByteArray>
                                     hyperlink_identity_keys;
        int                              scrollback_rows                 = 0;
        int                              unmatched_finish_budget         = 0;
        int                              pending_non_home_addressed_row  = -1;
        bool                             line_start_clear_before_text    = false;
        bool                             explicit_non_home_repaint_address = false;
        bool                             visible_row_identity_ambiguous = false;
        bool                             active                          = false;
    };

    struct primary_repaint_recovery_proposal_t
    {
        std::vector<Terminal_screen_row> rows;
        std::map<Terminal_hyperlink_id, QByteArray>
                                     hyperlink_identity_keys;
        terminal_recovery_proposal_t     metadata;
        int                              source_scrollback_rows = 0;
    };

    screen_buffer_state_t make_empty_buffer_state();
    screen_buffer_state_t make_entered_alternate_state(
        terminal_grid_position_t     entry_cursor,
        const saved_cursor_state_t&  alternate_saved_cursor);
    void restore_buffer_state(const screen_buffer_state_t& state);
    void save_active_buffer_state();
    screen_buffer_state_t& active_buffer_state();
    const screen_buffer_state_t& active_buffer_state() const;
    std::vector<Terminal_screen_row>& active_grid_rows();
    const std::vector<Terminal_screen_row>& active_grid_rows() const;
    void reflow_primary_rows(screen_buffer_state_t& state, int columns);
    void resize_buffer_state(
        screen_buffer_state_t& state, terminal_grid_size_t grid_size, bool primary);
    void resize_deferred_primary();
    void resize_primary_state(terminal_grid_size_t grid_size);
    terminal_grid_size_t primary_grid_size() const;
    static bool is_space_cell(const Cell& cell);
    void resize_rows(std::vector<Terminal_screen_row>& rows, terminal_grid_size_t grid_size);
    std::uint64_t next_retained_line_id();
    void replace_retained_line_id(
        Terminal_screen_row&                    row,
        Terminal_retained_line_provenance_source source =
            Terminal_retained_line_provenance_source::TERMINAL_STORAGE);
    void rebase_retained_line_id_preserving_content(
        Terminal_retained_line_provenance&       provenance,
        Terminal_retained_line_provenance_source source =
            Terminal_retained_line_provenance_source::TERMINAL_STORAGE);
    void replace_visible_retained_line_ids();
    void replace_row_with_erased_retained_line(Terminal_screen_row& row);
    int primary_content_bottom_row_exclusive() const;
    Terminal_render_snapshot render_snapshot_with_row_count(
        const Terminal_render_snapshot_request& request, int row_count) const;

    bool cells_have_same_selection_content(
        const Cell&                    left,
        const Cell&                    right) const;
    void record_selection_cell_mutation(const Terminal_screen_row& row, int first, int end);
    void transfer_selection_cell_watches(
        std::uint64_t old_id, std::uint64_t new_id, std::uint64_t preserved_generation);

    bool rows_have_same_selection_content(
        const std::vector<Cell>&       left,
        const std::vector<Cell>&       right) const;

    void advance_row_content_generation_if_changed(
        Terminal_screen_row&           row,
        const std::vector<Cell>&       before_cells);

    void advance_row_content_generation_with_change_flag(
        Terminal_screen_row&           row,
        bool                           selection_content_changed);

    bool printable_ascii_cell_changes_selection_content(
        const Terminal_screen_row&     row,
        int                            column,
        QChar                          text) const;

    bool printable_ascii_span_changes_selection_content(
        const Terminal_screen_row&     row,
        int                            first_column,
        QStringView                    text) const;

    bool single_width_bmp_cell_changes_selection_content(
        const Terminal_screen_row&     row,
        int                            column,
        QChar                          text) const;

    bool single_width_bmp_span_changes_selection_content(
        const Terminal_screen_row&     row,
        int                            first_column,
        QStringView                    text) const;

    bool scalar_span_changes_selection_content(
        const Terminal_screen_row&     row,
        terminal_grid_position_t       position,
        QStringView                    text,
        int                            display_width,
        int                            natural_display_width);

    bool scalar_span_clear_changes_selection_content(
        const Terminal_screen_row&     row,
        terminal_grid_position_t       position);

    std::vector<bool> default_tab_stops(int column_count) const;
    void reset_grid();

    void apply_action(
        const Parser_action&           action,
        std::vector<Parser_action>&    generated_actions,
        ingest_publication_t*          publication);

    void apply_control_sequence(
        const Parser_control_sequence& sequence,
        std::vector<Parser_action>&    generated_actions,
        ingest_publication_t*          publication);

    struct rectangular_area_t
    {
        int top = 0;
        int left = 0;
        int bottom = 0;
        int right = 0;
    };

    std::optional<rectangular_area_t> rectangular_area(
        int top, int left, int bottom, int right) const;
    void copy_rectangular_area(
        rectangular_area_t source, int destination_top, int destination_left);
    void fill_rectangular_area(rectangular_area_t area, QChar character);
    void erase_rectangular_area(rectangular_area_t area, bool selective);
    void change_rectangular_attributes(
        rectangular_area_t area, std::span<const int> attributes, bool reverse);

    Parser_action graphics_attribute_reply(
        int                            item,
        int                            action,
        int                            first_value,
        int                            second_value) const;

    void apply_sgr_sequence(
        const Terminal_sgr_sequence&   sequence);

    void apply_sgr_operation(
        Terminal_text_style&           style,
        const Terminal_sgr_operation&  operation);

    void set_current_style(
        const Terminal_text_style&     style);

    Terminal_style_id intern_style(
        const Terminal_text_style&     style);

    void compact_styles(
        const Terminal_text_style&     pending_style,
        bool                           preserve_current);

    void validate_live_style_ids() const;

    Parser_action make_color_query_reply(
        const Terminal_color_query&    query) const;

    Parser_action make_unsupported_control_diagnostic(
        const Parser_control_sequence& sequence) const;

    Parser_action make_private_mode_diagnostic(
        int                            mode,
        const Parser_control_sequence& sequence) const;

    bool apply_grid_resize(
        terminal_grid_size_t           grid_size,
        bool                           guard_primary_repaint_recovery);

    void reset_tab_stops();

    void put_scalar(
        QString                        text,
        char32_t                       codepoint);

    void put_text(
        QString                        text);

    template<bool ascii>
    void put_single_width_text(
        QStringView                    text);

    void write_printable_ascii_span(
        int                            row,
        int                            first_column,
        QStringView                    text);

    void write_printable_ascii_span_content(
        Terminal_screen_row&           row,
        int                            first_column,
        QStringView                    text);

    void write_printable_ascii_cell_content(
        Terminal_screen_row&           row,
        int                            column,
        QChar                          text);

    void write_single_width_bmp_span(
        int                            row,
        int                            first_column,
        QStringView                    text);

    void write_single_width_bmp_span_content(
        Terminal_screen_row&           row,
        int                            first_column,
        QStringView                    text);

    void write_single_width_bmp_cell_content(
        Terminal_screen_row&           row,
        int                            column,
        const QString&                 text);

    void put_spacing_scalar(
        QString                        text,
        int                            display_width);

    void append_zero_width_scalar(
        QString                        text);

    void install_cell_span(
        terminal_grid_position_t       position,
        QString                        text,
        int                            display_width,
        int                            natural_display_width,
        Terminal_style_id              style_id,
        Terminal_hyperlink_id          hyperlink_id,
        bool                           protected_cell);

    void place_cell_text(
        terminal_grid_position_t       position,
        QString                        text,
        int                            display_width,
        int                            natural_display_width);

    void clear_cell_span(
        terminal_grid_position_t       position);

    void clear_cell_at(
        terminal_grid_position_t       position);

    int cell_base_column_in_row(
        const Terminal_screen_row&     row,
        int                            column) const;

    void clear_cell_span_content(
        Terminal_screen_row&           row,
        int                            column);

    void clear_cell_at_content(
        Terminal_screen_row&           row,
        int                            column);

    Cell erased_cell() const;
    void fill_row_with_erased_cells(std::vector<Cell>& row) const;
    void erase_cell_at(terminal_grid_position_t position);
    void erase_row_range(int row, int first_column, int last_column);
    void clear_screen_before_cursor();
    void clear_screen_after_cursor();
    void erase_visible_screen();

    void erase_in_display(
        int                            mode);

    void erase_in_line(
        int                            mode);

    void erase_characters(
        int                            count);

    void insert_cells(
        int                            count);

    void delete_cells(
        int                            count);

    void clear_wide_continuation_boundary(
        std::vector<Cell>&             row,
        int                            column);

    void finalize_row_cell_mutation(
        Terminal_screen_row&           screen_row,
        const std::vector<Cell>&       before_cells);

    void break_soft_wrap_before(int row);

    void insert_lines(
        int                            count);

    void delete_lines(
        int                            count);

    terminal_grid_position_t cell_base_position(
        terminal_grid_position_t       position) const;

    void set_cursor_after_cell(
        terminal_grid_position_t       position,
        int                            display_width);

    void set_cursor_position(
        int                            row,
        int                            column);

    void set_cursor_address(
        int                            row_parameter,
        int                            column_parameter);

    void move_cursor_relative(
        int                            row_delta,
        int                            column_delta);

    void set_scroll_region(
        int                            top_parameter,
        int                            bottom_parameter);

    void set_horizontal_margins(
        int                            left_parameter,
        int                            right_parameter);

    void set_horizontal_margin_mode(bool enabled);

    int active_left_margin() const;
    int active_right_margin() const;
    int cursor_right_margin() const;
    int cursor_left_margin() const;

    void set_origin_mode(
        bool                           enabled);

    void set_autowrap_mode(
        bool                           enabled);

    void set_application_keypad_mode(
        bool                           enabled);

    void set_hyperlink(
        QByteArray                     identity_key);

    void set_synchronized_output_mode(
        bool                           enabled,
        ingest_publication_t*          publication);

    void apply_dec_private_mode(
        int                            mode,
        bool                           enabled,
        std::vector<Parser_action>&    generated_actions,
        const Parser_control_sequence& sequence,
        ingest_publication_t*          publication);

    void apply_mouse_tracking_mode(
        Terminal_mouse_tracking_mode   target,
        bool                           enabled);

    int dec_private_mode_status(
        int                            mode) const;

    void enter_alternate_screen(
        bool                           clear_alternate,
        int                            active_mode);

    bool leave_alternate_screen(
        bool                           clear_alternate);

    void save_cursor();
    void restore_cursor();
    void clear_current_tab_stop();
    void clear_all_tab_stops();
    std::optional<terminal_history_handle_t> append_scrollback_row(
        const Terminal_screen_row&               row,
        const char*                              append_path,
        std::optional<terminal_hyperlink_identity_by_id_t>& active_identity_keys,
        Terminal_retained_line_provenance_source source =
            Terminal_retained_line_provenance_source::TERMINAL_STORAGE,
        const terminal_hyperlink_identity_by_id_t* preserved_identity_keys = nullptr);
    enum class Row_insertion_order { TOP_FIRST, BOTTOM_FIRST };
    void move_rows_up(int top, int bottom, int count);
    void scroll_up_region(int top, int bottom, bool append_scrollback, int count = 1);
    void scroll_down_region(
        int top, int bottom, int count = 1,
        Row_insertion_order order = Row_insertion_order::BOTTOM_FIRST);
    void replace_row_segment(int target_row, const Terminal_screen_row* source_row);
    void shift_columns(int first_column, int count, bool insert);
    void repair_horizontal_margin_boundaries(
        Terminal_screen_row& row,
        int                  left,
        int                  end_column);
    void reverse_index();
    void back_index();
    void forward_index();
    void arm_primary_repaint_recovery_resize_guard();
    void cancel_primary_repaint_recovery_resize_guard();
    void advance_primary_repaint_recovery_resize_guard();
    void begin_primary_repaint_recovery_candidate();
    void finish_primary_repaint_recovery_candidate(bool discard_if_no_match);
    void cancel_primary_repaint_recovery_candidate(
        Terminal_recovery_attempt_reason reason =
            Terminal_recovery_attempt_reason::CANDIDATE_INVALIDATED);
    void accept_primary_repaint_recovery_proposal(
        const primary_repaint_recovery_proposal_t&     proposal);

    std::optional<primary_repaint_recovery_proposal_t>
        primary_repaint_recovery_proposal(
            const primary_repaint_recovery_candidate_t&    candidate,
            const terminal_repaint_recovery_shift_result_t& shift) const;

    terminal_repaint_recovery_shift_result_t primary_repaint_recovery_shift(
        const primary_repaint_recovery_candidate_t&    candidate) const;
    void record_recovery_attempt(terminal_recovery_attempt_t attempt);

    bool row_has_visible_text(
        const Terminal_screen_row&     row) const;

    void carriage_return();
    void line_feed();
    void wrap_line();
    void advance_row();
    void scroll_active_region_up();

    std::size_t sixel_raster_limit_bytes() const;

    // An image being placed a step at a time: the aspect-ratio clamp, then
    // each band with the scroll it needs, then the trailing scrolls, then the
    // cursor. Each step is paid for before it runs.
    struct Sixel_placement
    {
        QImage                     raster;
        terminal_cell_pixel_size_t cell;
        terminal_grid_position_t   origin;
        int                        decoded_aspect          = 1;
        int                        aspect                  = 1;
        int                        width                   = 0;
        int                        height                  = 0;
        int                        end_column              = 0;
        bool                       display_mode            = false;
        bool                       started                 = false;
        bool                       bands_done              = false;
        int                        band_count              = 0;
        int                        next_band               = 0;
        std::int64_t               final_cursor_y          = 0;
        std::int64_t               scroll_count            = 0;
        std::int64_t               scrolls                 = 0;
        std::int64_t               trailing_scrolls_left   = 0;
        std::size_t                refused_composite_bytes = 0U;
        std::uint64_t              total_cost              = 0U;
    };

    void place_sixel_image(
        const Screen_sixel_image_mutation& image,
        std::vector<Parser_action>&        generated_actions);
    std::uint64_t sixel_band_cost(const Sixel_placement& placement, int band) const;
    std::uint64_t sixel_composite_cost(const Sixel_placement& placement, int row) const;
    std::uint64_t sixel_scroll_cost() const;
    // Runs placement steps while the budget pays for them; true once done.
    bool advance_sixel_placement(std::vector<Parser_action>& generated_actions);

    // Returns the size of a composite refused over the decoded-size cap, zero
    // when none was.
    std::size_t place_image_band(
        const QImage&                  raster,
        int                            band_top,
        int                            row,
        int                            first_column,
        int                            end_column,
        terminal_cell_pixel_size_t     cell);

    std::shared_ptr<const Terminal_image_slice> make_image_slice(
        QImage                         pixels,
        int                            first_column,
        terminal_cell_pixel_size_t     cell_pixel_size);

    // Returns the size of the largest row image over the cap, zero when none
    // is; drops those images only when `apply` is set.
    std::size_t drop_row_images_over_cap(std::size_t cap_bytes, bool apply);

    std::shared_ptr<const Terminal_image_slice> image_slice_without_cells(
        const Terminal_screen_row&     row,
        int                            first_column,
        int                            end_column);
    std::shared_ptr<const Terminal_image_slice> image_slice_without_cells(
        const Terminal_screen_row&               row,
        std::span<const std::pair<int, int>>     column_ranges);

    std::shared_ptr<const Terminal_image_slice> image_slice_shifted(
        const Terminal_screen_row&     row,
        int                            from_column,
        int                            shift,
        int                            end_column);

    void backspace();
    void horizontal_tab();
    void mark_cursor_dirty();
    void mark_dirty(int row);
    void mark_dirty_rows(int first, int last);
    void size_dirty_row_flags();
    void reserve_dirty_row_marks(std::size_t marks);
    void mark_terminal_content_changed();
    void mark_active_buffer_changed();
    void mark_grid_reflow_changed();
    void mark_viewport_changed();
    void mark_mode_state_changed();
    void mark_mouse_reporting_mode_changed();
    void mark_alternate_scroll_mode_changed();
    void mark_all_dirty();
    void repair_wide_spans_in_row(std::vector<Cell>& row, int column_count) const;
    void clear_dirty();
    void clear_backing_deltas();
    void clear_recovery_proposals();
    void clear_selection_continuity();
    terminal_selection_continuity_capability_t& selection_continuity();
    void record_selection_successor(
        terminal_selection_line_successor_t successor);
    void finalize_selection_continuity_rows();
    void adopt_publication_changes(ingest_publication_t&& publication);
    void accumulate_publication_changes(
        ingest_publication_t&       target,
        const ingest_publication_t& source) const;
    void accumulate_pending_changes(ingest_publication_t& publication) const;
    void assign_trailing_changes(
        const ingest_publication_t&                    publication,
        terminal_screen_model_trailing_changes_t* trailing_changes) const;
    void emit_pending_resize_transition();
    void emit_text_area_resize_request(
        terminal_grid_size_t grid_size,
        bool                 model_grid_changed);
    Terminal_screen_model_result finalize_resize_transition_result(
        const ingest_publication_t& publication);
    Terminal_screen_model_result finalize_result(
        Terminal_screen_model_result   result,
        result_change_overrides_t      overrides = {});
    int compatibility_evicted_scrollback_rows() const;
    void record_backing_delta(terminal_backing_delta_t delta);
    void record_active_grid_delta(
        Terminal_backing_delta_kind    kind,
        terminal_grid_size_t           grid_size_before,
        terminal_grid_size_t           grid_size_after);
    void record_mode_transition_delta(
        Terminal_buffer_id             active_buffer_before,
        Terminal_buffer_id             active_buffer_after);
    void record_primary_history_delta(
        Terminal_backing_delta_kind    kind,
        int                            scrollback_rows_before,
        int                            scrollback_rows_after,
        int                            appended_scrollback_rows,
        int                            evicted_scrollback_rows,
        int                            discarded_scrollback_rows);
    void evict_oldest_scrollback_rows(int row_count);
    Terminal_screen_model_dirty_row_bucket_stats& dirty_row_stats_bucket() const;
    void update_pending_dirty_row_stats_watermark();
    void update_synchronized_dirty_row_stats_watermark();
    std::vector<int> dirty_rows() const;
    void collect_synchronized_changes();
    void publish_pending_changes(ingest_publication_t& publication);
    void release_synchronized_changes(ingest_publication_t& publication);
    Terminal_hyperlink_id next_hyperlink_id();
    Terminal_hyperlink_id active_hyperlink_id_for_identity(const QByteArray& identity_key);
    terminal_hyperlink_identity_by_id_t active_hyperlink_identity_keys_by_id() const;
    void retain_referenced_active_hyperlink_ids();
    void compact_hyperlink_ids();
    void fail_hyperlink_compaction_allocation_if_requested(
        Terminal_hyperlink_compaction_allocation_phase phase);

    Terminal_history_row_record seal_retained_row_record(
        const Terminal_screen_row&               screen_row,
        Terminal_retained_line_provenance_source source,
        const terminal_hyperlink_identity_by_id_t* preserved_identity_keys,
        std::optional<terminal_hyperlink_identity_by_id_t>& active_identity_keys);

    static retained_row_record_t retained_row_record_from_history_row_record(
        Terminal_history_row_record history_record);

    void materialize_retained_row_hyperlinks(
        Terminal_history_row_record& row,
        const terminal_hyperlink_identity_by_id_t* preserved_identity_keys,
        std::optional<terminal_hyperlink_identity_by_id_t>& active_identity_keys) const;

    void materialize_retained_row_styles(Terminal_history_row_record& row) const;

    int active_grid_row_count() const;
    int primary_active_grid_row_count() const;
    int primary_backing_row_count() const;
    int primary_backing_active_grid_first_row() const;
    bool active_grid_row_is_valid(active_grid_row_t row) const;
    bool primary_backing_row_is_valid(primary_backing_row_t row) const;
    const std::vector<Terminal_screen_row>& primary_active_grid_rows() const;
    const std::vector<Terminal_screen_row>& alternate_active_grid_rows() const;
    primary_backing_row_t primary_backing_row_from_active(active_grid_row_t row) const;
    std::optional<active_grid_row_t> active_grid_row_from_primary_backing(
        primary_backing_row_t          row) const;
    std::optional<primary_backing_row_t> primary_backing_row_from_viewport(
        const Terminal_viewport_state& viewport,
        viewport_row_t                 row) const;
    std::optional<viewport_row_t> viewport_row_from_primary_backing(
        const Terminal_viewport_state& viewport,
        primary_backing_row_t          row) const;
    viewport_row_t viewport_row_from_primary_backing_unbounded(
        const Terminal_viewport_state& viewport,
        primary_backing_row_t          row) const;
    snapshot_row_t snapshot_row_from_viewport(viewport_row_t row) const;
    std::optional<Terminal_screen_row> primary_backing_row(
        primary_backing_row_t          row) const;
    const Terminal_screen_row* alternate_active_row(
        active_grid_row_t              row) const;

    std::vector<int> viewport_dirty_rows(
        const Terminal_viewport_state& viewport,
        const std::vector<int>&        dirty_rows) const;

    std::vector<Cell> visual_row_projection_for_current_geometry(
        const std::vector<Cell>&       row) const;

    const std::vector<Cell>& row_cells_for_current_geometry(
        const std::vector<Cell>&       row,
        std::vector<Cell>&             visual_projection) const;

    void append_snapshot_cells_from_row(
        Terminal_render_snapshot&                      snapshot,
        const std::vector<Cell>&                       row,
        int                                            snapshot_row,
        const std::vector<Terminal_text_style>*        row_local_styles,
        const std::map<Terminal_hyperlink_id, QByteArray>* row_local_identity_keys,
        std::optional<terminal_snapshot_style_id_map_t>&
                                                       snapshot_style_ids,
        std::map<QByteArray, Terminal_hyperlink_id>&   snapshot_hyperlink_ids,
        std::optional<terminal_hyperlink_identity_by_id_t>&
                                                       active_identity_keys_by_id) const;

    Terminal_style_id snapshot_style_id_for_cell(
        Terminal_render_snapshot&                      snapshot,
        Terminal_style_id                              source_style_id,
        const std::vector<Terminal_text_style>*        row_local_styles,
        std::optional<terminal_snapshot_style_id_map_t>&
                                                       snapshot_style_ids) const;

    Terminal_hyperlink_id snapshot_hyperlink_id_for_cell(
        std::vector<Terminal_render_hyperlink_metadata>& metadata,
        std::map<QByteArray, Terminal_hyperlink_id>&   snapshot_hyperlink_ids,
        Terminal_hyperlink_id                          source_hyperlink_id,
        const std::map<Terminal_hyperlink_id, QByteArray>* row_local_identity_keys,
        std::optional<terminal_hyperlink_identity_by_id_t>&
                                                       active_identity_keys_by_id) const;

    QString row_text_from_cells(
        const std::vector<Cell>&       row,
        int                            first_column,
        int                            end_column) const;

    bool search_row_text_impl(
        Terminal_buffer_id             buffer_id,
        int                            logical_row,
        bool                           current_geometry,
        Terminal_search_row_text&      out_text,
        Terminal_search_row_capture*   active_capture) const;

    std::optional<std::vector<Cell>> logical_row_cells(
        Terminal_buffer_id             buffer_id,
        int                            logical_row) const;

    std::optional<Viewport_row_cells> viewport_row_cells(
        const Terminal_viewport_state& viewport,
        int                            viewport_row) const;

    bool retained_line_descriptor_logical_row(
        Terminal_buffer_id             buffer_id,
        terminal_selection_line_lease_t descriptor,
        int&                           logical_row) const;

    void refresh_active_grid_retained_lookup_index(
        Terminal_buffer_id             buffer_id);
    void refresh_active_grid_retained_lookup_indexes();
    void insert_primary_history_retained_lookup(
        terminal_history_handle_t      handle,
        std::uint64_t                  history_ordinal);
    void erase_retained_lookup_entry(
        Terminal_buffer_id             buffer_id,
        std::uint64_t                  retained_line_id);
    const retained_lookup_index_t& retained_lookup_index(
        Terminal_buffer_id             buffer_id) const;
    retained_lookup_index_t& mutable_retained_lookup_index(
        Terminal_buffer_id             buffer_id);
    std::optional<terminal_history_handle_t> retained_lookup_cache_live_handle(
        Terminal_buffer_id             buffer_id,
        int                            logical_row) const;
    std::optional<int> retained_lookup_index_entry_logical_row(
        Terminal_buffer_id             buffer_id,
        const retained_lookup_index_entry_t& entry) const;
    Terminal_history_resolution_status retained_lookup_index_entry_status(
        Terminal_buffer_id             buffer_id,
        const retained_lookup_index_entry_t& entry,
        int                            logical_row) const;

    bool selection_line_lease_logical_rows(
        Terminal_buffer_id             buffer_id,
        const Terminal_selection_range& range,
        std::span<const terminal_selection_line_lease_t>
                                       descriptors,
        std::vector<int>&              logical_rows) const;

    Terminal_selection_result selected_text_from_logical_rows(
        Terminal_buffer_id             buffer_id,
        const Terminal_selection_range& selection,
        std::span<const int>           logical_rows) const;

    bool render_selection_request_logical_rows(
        const Terminal_render_selection_request& request,
        Terminal_buffer_id             buffer_id,
        std::vector<int>&              logical_rows) const;

    struct History_growth_observation;
    std::shared_ptr<History_growth_observation>
                                    m_history_growth_observation;
    Terminal_screen_model_config    m_config;
    Terminal_byte_stream_parser     m_parser;
    Terminal_color_state            m_color_state;
    Terminal_text_style             m_current_style = make_default_terminal_text_style();
    Terminal_style_id               m_current_style_id = k_default_terminal_style_id;
    std::vector<Terminal_text_style>
                                    m_styles;
    std::map<terminal_text_style_lookup_key_t, Terminal_style_id>
                                    m_style_ids_by_value;
    std::size_t                     m_style_compaction_threshold =
                                        k_terminal_style_compaction_threshold;
    std::size_t                     m_style_count_cap = k_terminal_style_count_cap;
    std::size_t                     m_next_style_compaction_count =
                                        k_terminal_style_compaction_threshold;
    terminal_screen_model_style_table_stats_t
                                    m_style_table_stats{1U, 1U, 0U, 0U};
    terminal_screen_model_hyperlink_table_stats_t
                                    m_hyperlink_table_stats;
    Primary_backing_buffer          m_primary_backing;
    Alternate_active_grid           m_alternate_grid;
    // Dirty rows are marked repeatedly while one parser action is applied,
    // but the active grid is bounded to the configured row count.  Keep the
    // row list in reusable storage and use flags for O(1) duplicate checks;
    // publication still inserts the list into its ordered set at the API
    // boundary.
    std::vector<int>                m_dirty_rows;
    std::vector<unsigned char>      m_dirty_row_flags;
    std::vector<terminal_backing_delta_t>
                                    m_backing_deltas;
    std::vector<terminal_recovery_proposal_t>
                                    m_recovery_proposals;
    std::vector<terminal_recovery_attempt_t>
                                    m_recovery_attempts;
    std::uint64_t                   m_dropped_recovery_attempts = 0U;
    int                             m_last_dirty_row = -1;
    // Retained native logical row at which the latest explicitly cleared
    // primary page begins. History eviction rebases this boundary.
    int                             m_clear_page_start_row = 0;
    std::vector<bool>               m_tab_stops;
    saved_cursor_state_t            m_saved_cursor;
    terminal_grid_position_t        m_cursor;
    QString                         m_title;
    QString                         m_icon_name;
    Terminal_buffer_id              m_active_buffer_id = Terminal_buffer_id::PRIMARY;
    Terminal_mode_state             m_modes;
    // DECPAM/DECPNM/DECNKM affect input encoding only, so they stay outside
    // the render snapshot mode state and do not invalidate render output.
    bool                            m_application_keypad = false;
    // DECSDM (?80) only decides where later sixel images go, so it stays
    // outside the render snapshot mode state as well.
    bool                            m_sixel_display_mode = false;
    std::optional<Sixel_placement>  m_sixel_placement;
    // A started placement has collected its changes across calls, to be
    // released when it ends.
    bool                            m_sixel_placement_held = false;
    // The budget of the ingest in progress.
    Sixel_work_budget*              m_sixel_work_budget = nullptr;
    int                             m_active_alternate_mode = 0;
    Terminal_hyperlink_id           m_current_hyperlink_id = k_no_terminal_hyperlink_id;
    Terminal_hyperlink_id           m_next_hyperlink_id = 1U;
    std::optional<Terminal_hyperlink_compaction_allocation_phase>
                                     m_fail_next_hyperlink_compaction_allocation_phase_for_testing;
    std::uint64_t                   m_next_retained_line_id = 1U;
    retained_lookup_index_t         m_primary_retained_lookup_index;
    retained_lookup_index_t         m_alternate_retained_lookup_index;
    std::optional<terminal_selection_continuity_capability_t>
                                    m_selection_continuity;
    bool                            m_selection_continuity_published = false;
    const terminal_screen_model_resize_transition_sink_t*
                                    m_resize_transition_sink = nullptr;
    ingest_publication_t*           m_resize_transition_publication = nullptr;
    std::optional<std::pair<terminal_grid_size_t, terminal_grid_size_t>>
                                    m_pending_resize_transition;
    std::size_t                     m_resize_transition_ordinal = 0U;
    std::size_t                     m_text_area_resize_request_ordinal = 0U;
    bool                            m_skip_next_resize_transition_accumulation = false;
    mutable terminal_selection_reconciliation_counters_t
                                     m_selection_reconciliation_counters;
    std::map<QByteArray, Terminal_hyperlink_id>
                                     m_active_hyperlink_ids;
    std::size_t                     m_next_hyperlink_prune_count =
                                        k_terminal_hyperlink_prune_threshold;
    int                             m_scroll_top = 0;
    int                             m_scroll_bottom = 0;
    int                             m_scroll_left = 0;
    int                             m_scroll_right = 0;
    bool                            m_horizontal_margin_mode = false;
    bool                            m_origin_mode = false;
    bool                            m_character_protected = false;
    bool                            m_rectangular_attribute_extent = false;
    bool                            m_dec_1049_saved_primary_cursor = false;
    bool                            m_pending_wrap = false;
    bool                            m_viewport_changed = false;
    bool                            m_terminal_content_changed = false;
    bool                            m_active_buffer_changed = false;
    bool                            m_grid_reflow_changed = false;
    bool                            m_mode_state_changed = false;
    bool                            m_mouse_reporting_mode_changed = false;
    bool                            m_alternate_scroll_mode_changed = false;
    std::set<int>                   m_synchronized_dirty_rows;
    mutable Terminal_screen_model_dirty_row_stats
                                    m_dirty_row_stats;
    mutable Terminal_screen_model_dirty_row_timeline
                                    m_dirty_row_timeline;
    mutable std::chrono::steady_clock::time_point
                                    m_dirty_row_stats_start_time;
    mutable Terminal_screen_model_profile_stats
                                    m_profile_stats;
    int                             m_text_span_profile_depth = 0;
    bool                            m_synchronized_viewport_changed = false;
    bool                            m_synchronized_terminal_content_changed = false;
    bool                            m_synchronized_active_buffer_changed = false;
    bool                            m_synchronized_grid_reflow_changed = false;
    bool                            m_synchronized_mode_state_changed = false;
    bool                            m_synchronized_mouse_reporting_mode_changed = false;
    bool                            m_synchronized_alternate_scroll_mode_changed = false;
    ingest_publication_t            m_synchronized_selection_changes;
    int                             m_scrollback_evicted_rows = 0;
    int                             m_primary_repaint_recovery_resize_guard_remaining = 0;
    bool                            m_primary_repaint_recovery_episode_active = false;
    primary_repaint_recovery_candidate_t
                                     m_primary_repaint_recovery_candidate;
    std::array<std::map<std::uint64_t, std::shared_ptr<Selection_cell_continuity>>, 2>
                                     m_selection_cell_watches;
};

}
