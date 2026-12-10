#pragma once

#include "vnm_terminal/internal/backend_contract.h"

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <emscripten/websocket.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>

// The development server owns one shell for the lifetime of this connection.
// Socket callbacks and the terminal session run on the Qt GUI thread.
class Browser_transport final : public QObject, public vnm_terminal::internal::Terminal_backend
{
    Q_OBJECT

public:
    Browser_transport();
    ~Browser_transport() override;

    void connect_to_server(const QUrl& url, QString token);

    vnm_terminal::internal::Terminal_backend_result start(
        const vnm_terminal::internal::Terminal_launch_config& config,
        vnm_terminal::internal::Terminal_backend_callbacks callbacks) override;
    vnm_terminal::internal::Terminal_backend_result write(QByteArray bytes) override;
    vnm_terminal::internal::Terminal_backend_result resize(
        vnm_terminal::internal::Terminal_backend_resize_request request) override;
    vnm_terminal::internal::Terminal_backend_resize_dispatch dispatch_resize(
        vnm_terminal::internal::Terminal_backend_resize_request request) override;
    vnm_terminal::internal::Terminal_backend_result set_output_paused(bool paused) override;
    vnm_terminal::internal::Terminal_backend_result interrupt() override;
    vnm_terminal::internal::Terminal_backend_result terminate() override;
    vnm_terminal::internal::Terminal_backend_result set_cell_pixel_size(
        vnm_terminal::internal::terminal_cell_pixel_size_t size) override;
    std::optional<vnm_terminal::internal::terminal_cell_pixel_size_t> fixed_cell_pixel_size() const override;
    bool owns_screen_buffers() const override;

signals:
    void authenticated();
    void connection_failed(QString message);
    void output_received(quint64 byte_count);
    void session_metadata(QJsonObject metadata);

private:
    enum class State
    {
        CONNECTING,
        AUTHENTICATED,
        STARTING,
        RUNNING,
        CLOSED,
    };

    bool send_control(const QJsonObject& message);
    void receive(const EmscriptenWebSocketMessageEvent& event);
    void receive_control(const QJsonObject& message);
    void deliver_output();
    void acknowledge_output();
    void fail(QString message);
    bool accepts_input() const;

    EMSCRIPTEN_WEBSOCKET_T m_socket = 0;
    State                 m_state = State::CONNECTING;
    QString               m_token;
    bool                  m_paused = false;
    bool                  m_stopping = false;
    bool                  m_owns_screen_buffers = false;
    std::optional<vnm_terminal::internal::terminal_cell_pixel_size_t> m_fixed_cell_pixel_size;
    std::optional<vnm_terminal::internal::terminal_cell_pixel_size_t> m_cell_pixel_size;
    QByteArray            m_pending_output;
    std::size_t           m_unacknowledged_output = 0;
    QTimer                m_ack_timer;

    std::optional<vnm_terminal::internal::Terminal_backend_callbacks> m_callbacks;
    std::map<std::uint64_t, vnm_terminal::internal::Terminal_backend_resize_request> m_resizes;
};
