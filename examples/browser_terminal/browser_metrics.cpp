#include "browser_metrics.h"

#include "vnm_terminal/diagnostics/metrics_json.h"
#include "vnm_terminal/internal/metrics_json_writers.h"
#include "vnm_terminal/internal/vnm_terminal_surface_render_bridge.h"
#include "vnm_terminal/vnm_terminal_surface.h"

#include <QGuiApplication>
#include <QJsonValue>
#include <QMetaEnum>
#include <QQuickWindow>
#include <QThread>

namespace diagnostics = vnm_terminal::diagnostics;
namespace term = vnm_terminal::internal;

namespace {

QJsonValue optional_counter(const std::optional<quint64>& value)
{
    return value.has_value() ? QJsonValue(QString::number(*value)) : QJsonValue::Null;
}

}

Browser_metrics::Browser_metrics(
    VNM_TerminalSurface&  surface,
    QQuickWindow&         window,
    bool                  browser_local_shell)
    : m_surface(surface),
      m_window(window),
      m_browser_local_shell(browser_local_shell),
      m_started(std::chrono::steady_clock::now()),
      m_swapped_frames(std::make_shared<std::atomic<quint64>>(0))
{
    // frameSwapped can run on the render thread. Its captured counter outlives
    // any in-flight callback even when the GUI-thread collector is destroyed.
    QObject::connect(&window, &QQuickWindow::frameSwapped, this, [
            frames = m_swapped_frames
        ]()
        {
            frames->fetch_add(1, std::memory_order_relaxed);
        },
        Qt::DirectConnection);
    QObject::connect(&surface, &VNM_TerminalSurface::process_started, this,
        [this] { m_process_started = true; });
    QObject::connect(&surface, &VNM_TerminalSurface::process_exited, this, [
            this
        ](
            VNM_TerminalSurface::Exit_reason reason,
            int                              code)
        {
            m_exit_code       = code;
            m_exit_reason     = QString::fromLatin1(
                QMetaEnum::fromType<VNM_TerminalSurface::Exit_reason>().valueToKey(
                    static_cast<int>(reason)));
            m_exit_elapsed_ns = elapsed_ns();
        });
    QObject::connect(&surface, &VNM_TerminalSurface::backend_error, this, [
            this
        ](
            VNM_TerminalSurface::Backend_error_code,
            const QString& message)
        {
            ++m_backend_errors;
            m_last_backend_error = message;
        });
}

void Browser_metrics::record_received_output(quint64 byte_count)
{
    Q_ASSERT(thread() == QThread::currentThread());
    Q_ASSERT(!m_browser_local_shell);
    m_received_bytes += byte_count;
    ++m_received_packets;
    m_last_receive_elapsed_ns = elapsed_ns();
    if (!m_first_receive_elapsed_ns.has_value()) {
        m_first_receive_elapsed_ns = m_last_receive_elapsed_ns;
    }
}

void Browser_metrics::record_session_metadata(const QJsonObject& metadata)
{
    Q_ASSERT(thread() == QThread::currentThread());
    m_session_metadata = metadata;
}

void Browser_metrics::record_host_error(const QString& message)
{
    Q_ASSERT(thread() == QThread::currentThread());
    ++m_host_errors;
    m_last_host_error = message;
}

quint64 Browser_metrics::elapsed_ns() const
{
    return static_cast<quint64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - m_started).count());
}

QJsonObject Browser_metrics::snapshot() const
{
    Q_ASSERT(thread() == QThread::currentThread());

    QJsonObject measurement;
    diagnostics::insert_json_counter(measurement, "elapsed_ns", elapsed_ns());
    measurement.insert(QStringLiteral("clock"), QStringLiteral("std::chrono::steady_clock"));
    measurement.insert(QStringLiteral("host_counter_scope"),
        QStringLiteral("since_collector_attachment_before_backend_start"));
    measurement.insert(QStringLiteral("atomic_across_threads"),        false);
    measurement.insert(QStringLiteral("final_display_drain_verified"), false);
    measurement.insert(QStringLiteral("physical_scanout_verified"),    false);
    measurement.insert(QStringLiteral("benchmark_result"),             QStringLiteral("unverified"));

    QJsonObject received;
    received.insert(QStringLiteral("available"), !m_browser_local_shell);
    received.insert(QStringLiteral("boundary"),
        QStringLiteral("validated_websocket_binary_payload_before_terminal_delivery"));
    received.insert(QStringLiteral("unavailable_reason"), m_browser_local_shell
        ? QJsonValue(QStringLiteral("browser_local_shell_has_no_websocket_receiver"))
        : QJsonValue::Null);
    if (m_browser_local_shell) {
        received.insert(QStringLiteral("bytes"),   QJsonValue::Null);
        received.insert(QStringLiteral("packets"), QJsonValue::Null);
    }
    else {
        diagnostics::insert_json_counter(received, "bytes",   m_received_bytes);
        diagnostics::insert_json_counter(received, "packets", m_received_packets);
    }
    received.insert(QStringLiteral("first_receive_elapsed_ns"),
        optional_counter(m_first_receive_elapsed_ns));
    received.insert(QStringLiteral("last_receive_elapsed_ns"),
        optional_counter(m_last_receive_elapsed_ns));

    QJsonObject backend;
    backend.insert(QStringLiteral("route"), m_browser_local_shell
        ? QStringLiteral("browser_local_wasmer") : QStringLiteral("native_websocket"));
    backend.insert(QStringLiteral("session_metadata"), m_session_metadata.isEmpty()
        ? QJsonValue::Null : QJsonValue(m_session_metadata));
    backend.insert(QStringLiteral("received_output"), received);
    backend.insert(QStringLiteral("process_state"), QString::fromLatin1(
        QMetaEnum::fromType<VNM_TerminalSurface::Process_state>().valueToKey(
            static_cast<int>(m_surface.process_state()))));
    backend.insert(QStringLiteral("ready"),                    m_surface.backend_ready());
    backend.insert(QStringLiteral("geometry_in_sync"),         m_surface.backend_geometry_in_sync());
    backend.insert(QStringLiteral("process_started_observed"), m_process_started);
    backend.insert(QStringLiteral("process_exited_observed"),  m_exit_code.has_value());
    backend.insert(QStringLiteral("exit_code"), m_exit_code.has_value()
        ? QJsonValue(*m_exit_code) : QJsonValue::Null);
    backend.insert(QStringLiteral("exit_reason"), m_exit_code.has_value()
        ? QJsonValue(m_exit_reason) : QJsonValue::Null);
    backend.insert(QStringLiteral("exit_observed_elapsed_ns"), optional_counter(m_exit_elapsed_ns));

    QJsonObject errors;
    diagnostics::insert_json_counter(errors, "backend_error_callbacks", m_backend_errors);
    diagnostics::insert_json_counter(errors, "host_error_events",        m_host_errors);
    errors.insert(QStringLiteral("last_backend_error"), m_backend_errors != 0
        ? QJsonValue(m_last_backend_error) : QJsonValue::Null);
    errors.insert(QStringLiteral("last_host_error"), m_host_errors != 0
        ? QJsonValue(m_last_host_error) : QJsonValue::Null);

    const auto cell = term::VNM_TerminalSurface_render_bridge::cell_metrics(m_surface);
    QJsonObject geometry;
    geometry.insert(QStringLiteral("rows"),                      m_surface.rows());
    geometry.insert(QStringLiteral("columns"),                   m_surface.columns());
    geometry.insert(QStringLiteral("surface_width_logical_px"),  m_surface.width());
    geometry.insert(QStringLiteral("surface_height_logical_px"), m_surface.height());
    geometry.insert(QStringLiteral("window_width_logical_px"),   m_window.width());
    geometry.insert(QStringLiteral("window_height_logical_px"),  m_window.height());
    geometry.insert(QStringLiteral("cell_width_logical_px"),     cell.width);
    geometry.insert(QStringLiteral("cell_height_logical_px"),    cell.height);
    geometry.insert(QStringLiteral("qt_device_pixel_ratio"),     m_window.effectiveDevicePixelRatio());
    geometry.insert(QStringLiteral("font_family"),               m_surface.font_family());
    geometry.insert(QStringLiteral("requested_font_size"),       m_surface.font_size());
    geometry.insert(QStringLiteral("effective_font_size"),       m_surface.effective_font_size());
    geometry.insert(QStringLiteral("scrollback_buffer_size_mib"),
        m_surface.scrollback_buffer_size_mib());

    QJsonObject runtime;
    runtime.insert(QStringLiteral("qt_version"),         QString::fromLatin1(qVersion()));
    runtime.insert(QStringLiteral("qt_compile_version"), QStringLiteral(QT_VERSION_STR));
    runtime.insert(QStringLiteral("qt_platform"),        QGuiApplication::platformName());
#ifdef VNM_BROWSER_BUILD_CONFIGURATION
    runtime.insert(QStringLiteral("build_configuration"),
        QStringLiteral(VNM_BROWSER_BUILD_CONFIGURATION));
#else
    runtime.insert(QStringLiteral("build_configuration"), QJsonValue::Null);
#endif

    QJsonObject presentation;
    presentation.insert(QStringLiteral("source"),    QStringLiteral("QQuickWindow::frameSwapped"));
    presentation.insert(QStringLiteral("semantics"), QStringLiteral("qt_frame_swapped_proxy"));
    diagnostics::insert_json_counter(presentation, "count",
        m_swapped_frames->load(std::memory_order_relaxed));
    presentation.insert(QStringLiteral("physical_scanout_verified"), false);

    QJsonObject out;
    out.insert(QStringLiteral("schema"),       QStringLiteral("vnm_terminal_browser_metrics_v1"));
    out.insert(QStringLiteral("measurement"),  measurement);
    out.insert(QStringLiteral("backend"),      backend);
    out.insert(QStringLiteral("errors"),       errors);
    out.insert(QStringLiteral("geometry"),     geometry);
    out.insert(QStringLiteral("runtime"),      runtime);
    out.insert(QStringLiteral("presentation"), presentation);
    diagnostics::insert_json_counter(out, "paint_completed_frames",
        m_surface.paint_completed_frame_count());
    diagnostics::insert_json_counter(out, "qsg_atlas_render_frames",
        m_surface.qsg_atlas_render_frame_count());

    QJsonObject atlas;
    diagnostics::append_atlas_metrics_json(m_surface, atlas);
    out.insert(QStringLiteral("qsg_atlas"), atlas);
    QJsonObject invalidation;
    diagnostics::append_render_invalidation_metrics_json(m_surface, invalidation);
    out.insert(QStringLiteral("render_invalidation"), invalidation);
    QJsonObject drain;
    diagnostics::append_backend_drain_metrics_json(m_surface, drain);
    out.insert(QStringLiteral("backend_drain"), drain);
    QJsonObject history;
    diagnostics::append_retained_history_metrics_json(m_surface, history);
    out.insert(QStringLiteral("retained_history"), history);
    return out;
}
