#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>

class QQuickWindow;
class VNM_TerminalSurface;

// Optional host measurements. Surface-owned counters retain their existing
// lifetime semantics; this collector never resets the terminal or renderer.
class Browser_metrics final : public QObject
{
public:
    Browser_metrics(
        VNM_TerminalSurface&  surface,
        QQuickWindow&         window,
        bool                  browser_local_shell);

    void record_received_output(quint64 byte_count);
    void record_session_metadata(const QJsonObject& metadata);
    void record_host_error(const QString& message);
    QJsonObject snapshot() const;

private:
    quint64 elapsed_ns() const;

    VNM_TerminalSurface&  m_surface;
    QQuickWindow&         m_window;
    const bool            m_browser_local_shell;

    const std::chrono::steady_clock::time_point m_started;
    std::shared_ptr<std::atomic<quint64>> m_swapped_frames;

    QJsonObject m_session_metadata;
    quint64     m_received_bytes   = 0;
    quint64     m_received_packets = 0;
    std::optional<quint64> m_first_receive_elapsed_ns;
    std::optional<quint64> m_last_receive_elapsed_ns;

    bool                    m_process_started = false;
    std::optional<int>      m_exit_code;
    QString                 m_exit_reason;
    std::optional<quint64>  m_exit_elapsed_ns;

    quint64 m_backend_errors = 0;
    quint64 m_host_errors    = 0;
    QString m_last_backend_error;
    QString m_last_host_error;
};

// Implemented only in the WebAssembly binding; native tests use the collector.
void install_browser_metrics_binding(Browser_metrics& metrics);
