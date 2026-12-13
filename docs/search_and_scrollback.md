# Search And Scrollback

Terminal search is a session-owned view over published terminal content. The
public entry point is `VNM_TerminalSurface`; `Terminal_search_controller` keeps
match identity and `Terminal_render_snapshot::search_match_spans` carries only
the visible paint overlay. Search state is separate from selection state and
never changes selected text.

## Literal Match Semantics

Search uses a deliberately small contract:

- the query is a non-empty `QString` literal;
- matching is case-sensitive by default; `searchCaseSensitive = false` uses
  Qt's Unicode case-insensitive matching;
- matches are non-overlapping;
- each physical terminal row is searched independently;
- each reflow fragment is a physical row, so a match never crosses a fragment
  or row boundary;
- occupied cell text and interior gaps are searchable (gaps are spaces), while
  trailing unoccupied grid fill is not appended to the searchable row;
- a wide cell maps a match back to the complete cell width.

No regular expressions, normalization, or whole-word mode are applied. Hosts
that want a different query language can build it above this literal API
without changing terminal row identity rules.

## Public API

`searchQuery` is writable. `set_search_query()` replaces it and
`clear_search()` removes the query and all match overlays. `search_next()` and
`search_previous()` wrap at the ends and return `false` when no match can be
selected.

`searchCaseSensitive` is writable through `set_search_case_sensitive(bool)`.
Changing it rescans the existing query; case-insensitive matches retain the
original terminal cell spans, including wide cells.

Query evaluation runs asynchronously. Submitting a non-empty query or changing
its case mode publishes `SEARCHING` immediately. Rapid edits coalesce. As
output arrives, the worker can finish a scan privately and apply compatible
appends, evictions, and active-row edits. Counts, navigation, and highlights
become available only when the session accepts a complete result for the
latest query, case mode, and published content. Intermediate results cannot
choose the first match or replace the last accepted match during a refresh.

Once a query is complete, ordinary active-grid updates refresh its dirty rows
within the content publication. Counts, navigation, and highlights stay usable
without an intervening `SEARCHING` state, including when animation adds or
removes matches. Changed rows are searched again and receive their new proven
line handles; unchanged matches are retained, not painted from stale content.
This work is bounded by the active grid and does not scan retained history.
History changes, buffer changes, resets, and reflow still use the asynchronous
completion boundary above.

After a width change, search can reuse a retained row's matches when the same
complete cells and column spans remain searchable. Clipping a cell also hides
any gap before it that becomes trailing fill. Spaces written into cells remain
searchable while those cells are in view.

The observable result properties are:

- `searchResultState`: `INACTIVE`, `SOURCE_UNAVAILABLE`, `SEARCHING`,
  `NO_MATCH`, or `MATCH`;
- `searchMatchCount`: the number of matches in the retained public source;
- `currentSearchMatch`: a one-based display index, or zero when there is no
  current match.

The query, case mode, and result properties share `search_changed()`. The case
mode and a non-empty query are kept across session replacement; until the next
session has a safe published source, its state is `SOURCE_UNAVAILABLE`.

Activating or changing a query chooses the first match at or after the published
viewport, wrapping to the beginning when necessary, and reveals it. A refresh
of the same query preserves an exact surviving match identity and updates
visible highlights without moving the viewport. A manual viewport move or
accepted deferred scroll intent supersedes an undelivered query reveal;
ordinary content refreshes do not create a new reveal intent. Explicit search
navigation scrolls the primary viewport just enough to reveal the current
match. Alternate-screen search covers its published grid only because that
buffer has no scrollback.

## Source And Provenance Safety

Primary search incrementally maintains a compact corpus of the complete
retained public row set at proven content-publication boundaries. New-query and
structural source scans run away from the GUI thread and do not reconstruct
missing history from a visible render snapshot. Each match is tied to the active-buffer epoch,
retained history handle, and its ordinal within that retained logical line. The
physical row and columns are refreshed from the new safe corpus after content,
reflow, eviction, history reset, or buffer changes.

If the exact current identity survives a refresh, it remains current even when
reflow moves its fragment. If it does not survive, search selects the first
remaining match at or after the prior public row (with normal wrap). Evicted
matches disappear, active-buffer changes cannot reuse stale matches, and spans
are emitted only when their visible line provenance agrees with the match.

During DEC synchronized output, search never scans or publishes hidden live
content. An already-active search or a query first activated during a hold uses
the compact corpus from the last safe content publication. Completed visible
highlights and navigation are republished over that same safe snapshot.
Revealing an offscreen match materializes at most one viewport from live
backing, and only after every row handle, including its content generation,
exactly matches the published corpus. A rewritten retained row loses that
proof even if its text is unchanged. For rows that were active at publication,
the image revision, styles and hyperlink identities of occupied cells must
also match, including styled spaces and rows that have since entered history.
Search verifies that the current public viewport actually shows the match
before reusing it for a reveal. A newly materialized viewport uses the
published coordinates and mouse source. Its style and hyperlink tables include
only the default style and entries used by verified rows. A
successfully revealed viewport remains the release-visible viewport unless a
newer accepted viewport, input, query, or navigation action supersedes it. If no
safe source has been published, or eviction, reset, reflow, or mutation
prevents that exact bounded proof, the result is `SOURCE_UNAVAILABLE`; this is
intentionally different from `NO_MATCH`. Hidden output becomes searchable only
after the hold releases and a content snapshot is published.

## Images In Scrollback

A row that shows part of a sixel image keeps it when it scrolls into retained
history, inside the same byte budget as text, so image rows evict older history
sooner than text rows do. Search sees only a row's text. A row whose record
would exceed the ring's record limit, an eighth of its capacity, keeps its
text and drops its image, both when it is appended and when the capacity
shrinks. Such a shrink re-encodes the rows it keeps, so their retained history
handles change: a current search match on them no longer proves its identity,
and search resolves it again as after any other lost identity. A shrink also
drops the image of a row on either screen that exceeds the lowered
decoded-size cap, and the row keeps its text.

## Rendering

Visible matches use `search_match_spans`, distinct normal/current colors, and
the existing overlay render pass. Selection spans remain separate and take
paint precedence where the two overlap. This keeps a search highlight from
looking like selected, copyable terminal text.
