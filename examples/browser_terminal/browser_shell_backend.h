#pragma once

#include "vnm_terminal/internal/backend_contract.h"

#include <QObject>
#include <QTimer>
#include <cstdint>
#include <optional>

// The JavaScript adapter owns the browser-local runtime. All bridge callbacks
// enter on the Qt GUI thread and retire through a lifetime handle.
class Browser_shell_backend final : public QObject, public vnm_terminal::internal::Terminal_backend
{
public:
    Browser_shell_backend();
    ~Browser_shell_backend() override;

    vnm_terminal::internal::Terminal_backend_result start(
        const vnm_terminal::internal::Terminal_launch_config& config,
        vnm_terminal::internal::Terminal_backend_callbacks callbacks) override;
    vnm_terminal::internal::Terminal_backend_result write(QByteArray bytes) override;
    vnm_terminal::internal::Terminal_backend_result resize(
        vnm_terminal::internal::Terminal_backend_resize_request request) override;
    vnm_terminal::internal::Terminal_backend_result set_output_paused(bool paused) override;
    vnm_terminal::internal::Terminal_backend_result interrupt() override;
    vnm_terminal::internal::Terminal_backend_result terminate() override;

    static Browser_shell_backend* for_handle(std::uint32_t handle);
    void receive_output(const char* bytes, int size);
    void process_exited(int code);
    void fail(QString message);

private:
    void deliver_output();
    void acknowledge_output();
    bool accepts_input() const;

    std::uint32_t m_handle = 0;
    bool          m_started = false;
    bool          m_closed = false;
    bool          m_stopping = false;
    bool          m_paused = false;
    bool          m_output_pending = false;
    QByteArray    m_pending_output;
    QTimer        m_ack_timer;
    std::optional<vnm_terminal::internal::Terminal_backend_callbacks> m_callbacks;
};
