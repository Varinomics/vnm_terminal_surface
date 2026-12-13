#pragma once

#include "vnm_terminal/terminal_canvas_frame.h"

#include <QQuickItem>
#include <QString>
#include <memory>

class QQuickWindow;
class QScreen;
class QTouchEvent;

namespace vnm_terminal::internal {
class VNM_TerminalCanvas_render_bridge;
class Terminal_touch_controller;
struct Terminal_render_snapshot;
}

class VNM_TerminalCanvas : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QString fontFamily
        READ font_family WRITE set_font_family NOTIFY font_family_changed)
    Q_PROPERTY(QString fontStyle
        READ font_style WRITE set_font_style NOTIFY font_style_changed)
    Q_PROPERTY(int fontWeight
        READ font_weight WRITE set_font_weight NOTIFY font_weight_changed)
    Q_PROPERTY(bool fontItalic
        READ font_italic WRITE set_font_italic NOTIFY font_italic_changed)
    Q_PROPERTY(qreal fontSize
        READ font_size WRITE set_font_size NOTIFY font_size_changed)
    Q_PROPERTY(bool authoritativeCellMetricsEnabled
        READ authoritative_cell_metrics_enabled
        WRITE set_authoritative_cell_metrics_enabled
        NOTIFY authoritative_cell_metrics_enabled_changed)
    Q_PROPERTY(int rows READ rows NOTIFY frame_changed)
    Q_PROPERTY(int presentationRows READ presentation_rows
        WRITE set_presentation_rows NOTIFY presentation_rows_changed)
    Q_PROPERTY(int columns READ columns NOTIFY frame_changed)
    Q_PROPERTY(qreal cellHeight READ cell_height NOTIFY frame_changed)
    Q_PROPERTY(bool contentExtentAvailable
        READ content_extent_available NOTIFY frame_changed)
    Q_PROPERTY(int contentBottomRowExclusive
        READ content_bottom_row_exclusive NOTIFY frame_changed)
    Q_PROPERTY(int scrollbackRows READ scrollback_rows NOTIFY frame_changed)
    Q_PROPERTY(int viewportOffsetFromTail
        READ viewport_offset_from_tail NOTIFY frame_changed)
    Q_PROPERTY(bool alternateScreen READ alternate_screen NOTIFY frame_changed)
    Q_PROPERTY(qulonglong frameSequence READ frame_sequence NOTIFY frame_changed)
    Q_PROPERTY(qulonglong frameGeneration
        READ frame_generation NOTIFY frame_changed)
    Q_PROPERTY(bool renderReady READ render_ready NOTIFY render_status_changed)
    Q_PROPERTY(qulonglong renderedFrameGeneration
        READ rendered_frame_generation NOTIFY render_status_changed)
    Q_PROPERTY(qulonglong renderedFrameSequence
        READ rendered_frame_sequence NOTIFY render_status_changed)
    Q_PROPERTY(qulonglong renderedPublicationGeneration
        READ rendered_publication_generation NOTIFY render_status_changed)
    Q_PROPERTY(QString renderError READ render_error NOTIFY render_error_changed)
    Q_PROPERTY(bool touchSelectionEnabled READ touch_selection_enabled
        WRITE set_touch_selection_enabled NOTIFY touch_selection_enabled_changed)
    Q_PROPERTY(QRectF touchViewport READ touch_viewport
        WRITE set_touch_viewport NOTIFY touch_viewport_changed)

public:
    explicit VNM_TerminalCanvas(QQuickItem* parent = nullptr);
    ~VNM_TerminalCanvas() override;

    VNM_TerminalCanvas(const VNM_TerminalCanvas&) = delete;
    VNM_TerminalCanvas& operator=(const VNM_TerminalCanvas&) = delete;

    QString font_family() const;
    void set_font_family(const QString& font_family);

    QString font_style() const;
    void set_font_style(const QString& font_style);

    int font_weight() const;
    void set_font_weight(int font_weight);

    bool font_italic() const;
    void set_font_italic(bool font_italic);

    qreal font_size() const;
    void set_font_size(qreal font_size);

    bool authoritative_cell_metrics_enabled() const;
    void set_authoritative_cell_metrics_enabled(bool enabled);

    int rows() const;
    // Consumer capacity; zero uses the frame's native rows. A new capacity
    // takes effect only when the immutable frame covers its requested rows.
    int presentation_rows() const;
    void set_presentation_rows(int rows);
    int columns() const;
    qreal cell_height() const;
    bool content_extent_available() const;
    // Extent value accessors are meaningful only while availability is true;
    // otherwise they return neutral values.
    // The presentation bottom also includes supported visible image rows;
    // the frame's text/cursor extent record retains its own wire semantics.
    int content_bottom_row_exclusive() const;
    int scrollback_rows() const;
    int viewport_offset_from_tail() const;
    bool alternate_screen() const;
    qulonglong frame_sequence() const;
    qulonglong frame_generation() const;
    bool render_ready() const;
    qulonglong rendered_frame_generation() const;
    qulonglong rendered_frame_sequence() const;
    qulonglong rendered_publication_generation() const;
    QString render_error() const;

    // The host owns this route. Changing it cancels the current contact.
    vnm_terminal::Terminal_tap_policy terminal_tap_policy() const;
    void set_terminal_tap_policy(vnm_terminal::Terminal_tap_policy policy);
    bool touch_selection_enabled() const;
    void set_touch_selection_enabled(bool enabled);
    QRectF touch_viewport() const;
    void set_touch_viewport(QRectF viewport);
    Q_INVOKABLE qulonglong request_touch_selection_copy(qulonglong generation);
    Q_INVOKABLE bool touch_selection_active() const;
    Q_INVOKABLE void activate_terminal_tap();
    Q_INVOKABLE bool dismiss_touch_selection(qulonglong generation = 0U);
    Q_INVOKABLE void request_touch_padding_menu(QPointF position);
    void cancel_touch_gesture();
    void complete_touch_selection_request(
        const vnm_terminal::Terminal_touch_selection_result& result);

    // The item copies and validates the immutable frame on its owning thread.
    // A rejected base frame leaves the last accepted canvas installed. Invalid
    // image records become image-local INVALID status while text is installed.
    bool set_canvas_frame(
        std::shared_ptr<const vnm_terminal::Terminal_canvas_frame> frame);
    std::shared_ptr<const vnm_terminal::Terminal_canvas_frame>
        canvas_frame() const;

signals:
    void font_family_changed();
    void font_style_changed();
    void font_weight_changed();
    void font_italic_changed();
    void font_size_changed();
    void authoritative_cell_metrics_enabled_changed();
    void frame_changed();
    void presentation_rows_changed();
    void render_status_changed();
    void render_error_changed();
    void cursor_blink_phase_changed(bool visible);
    void touch_selection_enabled_changed();
    void touch_viewport_changed();
    void terminal_tapped(const vnm_terminal::terminal_tap_t& tap);
    void touch_selection_requested(const vnm_terminal::Terminal_touch_selection_request& request);
    void touch_selection_completed(const vnm_terminal::Terminal_touch_selection_result& result);
    void touch_context_menu_requested(
        vnm_terminal::Terminal_touch_menu menu, QRectF anchor, qulonglong selection_generation);
    void touch_context_menu_dismissed();
    void touch_selection_notice(QString reason);

protected:
    virtual bool touch_paste_available() const { return true; }
    QSGNode* updatePaintNode(QSGNode* old_node, UpdatePaintNodeData*) override;
    void releaseResources() override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void touchEvent(QTouchEvent* event) override;
    void touchUngrabEvent() override;

private:
    friend class vnm_terminal::internal::VNM_TerminalCanvas_render_bridge;

    bool install_presentation(
        std::shared_ptr<const vnm_terminal::Terminal_canvas_frame>              frame,
        std::shared_ptr<const vnm_terminal::internal::Terminal_render_snapshot> native_snapshot);
    void bind_window_signals(QQuickWindow* window);
    void bind_screen_signals(QScreen* screen);
    void refresh_font_metrics();
    void refresh_render_state();
    void refresh_render_status();
    void refresh_cursor_blink(bool was_enabled);
    void toggle_cursor_blink_phase();

    struct Private;
    std::unique_ptr<Private> m_private;
    std::unique_ptr<vnm_terminal::internal::Terminal_touch_controller> m_touch_controller;
    QString                  m_font_family;
    QString                  m_font_style;
    int                      m_font_weight = 400;
    bool                     m_font_italic = false;
    qreal                    m_font_size = 13.0;
    bool                     m_authoritative_cell_metrics_enabled = false;
    int                      m_presentation_rows = 0;
};
