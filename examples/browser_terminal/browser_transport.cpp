#include "browser_transport.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QThread>
#include <algorithm>
#include <utility>

namespace term = vnm_terminal::internal;

namespace {

constexpr std::size_t k_output_chunk_bytes = 16U * 1024U;
constexpr qsizetype   k_input_chunk_bytes  = 64 * 1024;
constexpr std::size_t k_input_queue_bytes  = 1024U * 1024U;

}

Browser_transport::Browser_transport()
{
    m_ack_timer.setSingleShot(true);
    m_ack_timer.setInterval(0);
    connect(&m_ack_timer, &QTimer::timeout, this, &Browser_transport::acknowledge_output);
}

Browser_transport::~Browser_transport()
{
    if (m_socket > 0) {
        emscripten_websocket_close(m_socket, 1000, "Terminal closed");
        // Deleting the handle removes JS event handlers before this object dies.
        emscripten_websocket_delete(m_socket);
    }
}

void Browser_transport::connect_to_server(const QUrl& url, QString token)
{
    Q_ASSERT(thread() == QThread::currentThread());
    Q_ASSERT(m_socket == 0);
    m_token = std::move(token);
    const QByteArray encoded_url = url.toEncoded();
    EmscriptenWebSocketCreateAttributes attributes{};
    attributes.url                = encoded_url.constData();
    attributes.createOnMainThread = true;
    m_socket = emscripten_websocket_new(&attributes);
    if (m_socket <= 0) {
        fail(QStringLiteral("Could not create the terminal connection."));
        return;
    }

    emscripten_websocket_set_onopen_callback(m_socket, this,
        [](int, const EmscriptenWebSocketOpenEvent*, void* data) {
            auto* self = static_cast<Browser_transport*>(data);
            const bool sent = self->send_control({
                {QStringLiteral("type"), QStringLiteral("auth")},
                {QStringLiteral("token"), self->m_token},
            });
            self->m_token.clear();
            if (!sent) {
                self->fail(QStringLiteral("Could not authenticate the terminal connection."));
            }
            return true;
        });
    emscripten_websocket_set_onmessage_callback(m_socket, this,
        [](int, const EmscriptenWebSocketMessageEvent* event, void* data) {
            static_cast<Browser_transport*>(data)->receive(*event);
            return true;
        });
    emscripten_websocket_set_onerror_callback(m_socket, this,
        [](int, const EmscriptenWebSocketErrorEvent*, void* data) {
            static_cast<Browser_transport*>(data)->fail(
                QStringLiteral("The terminal connection failed."));
            return true;
        });
    emscripten_websocket_set_onclose_callback(m_socket, this,
        [](int, const EmscriptenWebSocketCloseEvent*, void* data) {
            static_cast<Browser_transport*>(data)->fail(
                QStringLiteral("The terminal connection closed before the shell exited."));
            return true;
        });
}

term::Terminal_backend_result Browser_transport::start(
    const term::Terminal_launch_config& config, term::Terminal_backend_callbacks callbacks)
{
    const auto validation = term::validate_backend_callbacks(callbacks);
    if (term::is_backend_rejection(validation)) {
        return validation;
    }
    if (m_state != State::AUTHENTICATED || !config.initial_grid_size) {
        return term::backend_reject(term::Terminal_backend_error_code::START_FAILED,
            QStringLiteral("The remote terminal is not ready to start."));
    }
    if (config.output_delivery_limits &&
        config.output_delivery_limits->hard_limit_bytes < k_output_chunk_bytes)
    {
        return term::backend_reject(term::Terminal_backend_error_code::OUTPUT_OVERFLOW,
            QStringLiteral("The terminal output budget cannot hold a server frame."));
    }
    const auto grid = *config.initial_grid_size;
    QJsonValue cell = QJsonValue::Null;
    if (m_cell_pixel_size) {
        cell = QJsonObject{{QStringLiteral("width"), m_cell_pixel_size->width},
                           {QStringLiteral("height"), m_cell_pixel_size->height}};
    }
    if (!send_control({
            {QStringLiteral("type"), QStringLiteral("start")},
            {QStringLiteral("columns"), grid.columns},
            {QStringLiteral("rows"), grid.rows},
            {QStringLiteral("cell_pixel_size"), cell},
        }))
    {
        return term::backend_reject(term::Terminal_backend_error_code::START_FAILED,
            QStringLiteral("Could not request the remote shell."));
    }
    m_callbacks = std::move(callbacks);
    m_state     = State::STARTING;
    return term::backend_accept();
}

bool Browser_transport::accepts_input() const
{
    return !m_stopping && (m_state == State::STARTING || m_state == State::RUNNING);
}

std::optional<term::terminal_cell_pixel_size_t> Browser_transport::fixed_cell_pixel_size() const
{
    return m_fixed_cell_pixel_size;
}

bool Browser_transport::owns_screen_buffers() const
{
    return m_owns_screen_buffers;
}

term::Terminal_backend_result Browser_transport::set_cell_pixel_size(term::terminal_cell_pixel_size_t size)
{
    if (!term::is_valid_cell_pixel_size(size) || m_state == State::CLOSED) {
        return term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED,
            QStringLiteral("The terminal cell size is invalid or the connection is closed."));
    }
    if ((m_state == State::STARTING || m_state == State::RUNNING) && !send_control({
            {QStringLiteral("type"), QStringLiteral("cell_size")},
            {QStringLiteral("width"), size.width},
            {QStringLiteral("height"), size.height},
        }))
    {
        return term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED,
            QStringLiteral("Could not update the remote terminal cell size."));
    }
    m_cell_pixel_size = size;
    return term::backend_accept();
}

term::Terminal_backend_result Browser_transport::write(QByteArray bytes)
{
    std::size_t queued = 0;
    if (!accepts_input() ||
        emscripten_websocket_get_buffered_amount(m_socket, &queued) != EMSCRIPTEN_RESULT_SUCCESS ||
        queued > k_input_queue_bytes ||
        (std::size_t)bytes.size() > k_input_queue_bytes - queued)
    {
        return term::backend_reject(term::Terminal_backend_error_code::WRITE_FAILED,
            QStringLiteral("The terminal connection cannot accept this input."));
    }

    for (qsizetype offset = 0; offset < bytes.size();) {
        const auto count = std::min(k_input_chunk_bytes, bytes.size() - offset);
        if (emscripten_websocket_send_binary(
                m_socket, bytes.data() + offset, (std::uint32_t)count) != EMSCRIPTEN_RESULT_SUCCESS)
        {
            if (offset == 0) {
                return term::backend_reject(term::Terminal_backend_error_code::WRITE_FAILED,
                    QStringLiteral("Could not send terminal input."));
            }
            // Some bytes were admitted: report a connection failure, never a
            // rejection that would permit the caller to replay the same input.
            fail(QStringLiteral("The connection failed while sending terminal input."));
            return term::backend_accept();
        }
        offset += count;
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_transport::resize(term::Terminal_backend_resize_request)
{
    return term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED,
        QStringLiteral("Remote resize requires asynchronous completion."));
}

term::Terminal_backend_resize_dispatch Browser_transport::dispatch_resize(
    term::Terminal_backend_resize_request request)
{
    if (!accepts_input() || !send_control({
            {QStringLiteral("type"), QStringLiteral("resize")},
            {QStringLiteral("id"), QString::number(request.transaction_id)},
            {QStringLiteral("columns"), request.grid_size.columns},
            {QStringLiteral("rows"), request.grid_size.rows},
        }))
    {
        return {term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED,
            QStringLiteral("Could not resize the remote terminal.")), false};
    }
    m_resizes.emplace(request.transaction_id, request);
    return {term::backend_accept(), true};
}

term::Terminal_backend_result Browser_transport::set_output_paused(bool paused)
{
    m_paused = paused;
    if (!m_paused) {
        deliver_output();
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_transport::interrupt()
{
    if (!accepts_input() || !send_control({{QStringLiteral("type"), QStringLiteral("interrupt")}})) {
        return term::backend_reject(term::Terminal_backend_error_code::INTERRUPT_FAILED,
            QStringLiteral("Could not interrupt the remote command."));
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_transport::terminate()
{
    if (m_state == State::CLOSED || m_stopping) {
        return term::backend_accept();
    }
    if (!send_control({{QStringLiteral("type"), QStringLiteral("terminate")}})) {
        return term::backend_reject(term::Terminal_backend_error_code::TERMINATE_FAILED,
            QStringLiteral("Could not close the remote shell."));
    }
    m_stopping = true;
    return term::backend_accept();
}

bool Browser_transport::send_control(const QJsonObject& message)
{
    const QByteArray bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
    return emscripten_websocket_send_utf8_text(m_socket, bytes.constData()) == EMSCRIPTEN_RESULT_SUCCESS;
}

void Browser_transport::receive(const EmscriptenWebSocketMessageEvent& event)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (m_state == State::CLOSED) {
        return;
    }
    if (event.isText) {
        // Emscripten includes the terminating NUL in text event lengths.
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(
            QByteArray(reinterpret_cast<const char*>(event.data), (qsizetype)event.numBytes - 1), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            fail(QStringLiteral("The terminal server sent an invalid control message."));
            return;
        }
        receive_control(document.object());
        return;
    }
    if (m_state != State::RUNNING || event.numBytes == 0 ||
        event.numBytes > k_output_chunk_bytes || m_unacknowledged_output != 0)
    {
        fail(QStringLiteral("The terminal server exceeded its output allowance."));
        return;
    }
    m_unacknowledged_output = event.numBytes;
    emit output_received((quint64)event.numBytes);
    m_pending_output = QByteArray(reinterpret_cast<const char*>(event.data), event.numBytes);
    deliver_output();
}

void Browser_transport::receive_control(const QJsonObject& message)
{
    const QString type = message.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("ready") && m_state == State::CONNECTING) {
        const auto fixed = message.value(QStringLiteral("fixed_cell_pixel_size"));
        if (!message.value(QStringLiteral("owns_screen_buffers")).isBool() ||
            message.value(QStringLiteral("backend")).toString().isEmpty() ||
            (!fixed.isNull() && !fixed.isObject()))
        {
            fail(QStringLiteral("The terminal backend capabilities are invalid."));
            return;
        }
        if (fixed.isObject()) {
            const auto cell = fixed.toObject();
            const term::terminal_cell_pixel_size_t size{
                cell.value(QStringLiteral("width")).toInt(),
                cell.value(QStringLiteral("height")).toInt()};
            if (!term::is_valid_cell_pixel_size(size)) {
                fail(QStringLiteral("The terminal backend cell size is invalid."));
                return;
            }
            m_fixed_cell_pixel_size = size;
        }
        m_owns_screen_buffers = message.value(QStringLiteral("owns_screen_buffers")).toBool();
        // Terminal_session reads these declarations during construction, before
        // start(). Publish authentication only after both are established.
        m_state = State::AUTHENTICATED;
        emit session_metadata(message);
        emit authenticated();
        return;
    }
    if (type == QStringLiteral("started") && m_state == State::STARTING) {
        m_state = State::RUNNING;
        return;
    }
    if (type == QStringLiteral("resized") && m_state == State::RUNNING) {
        bool valid_id = false;
        const auto id = message.value(QStringLiteral("id")).toString().toULongLong(&valid_id);
        const auto found = m_resizes.find(id);
        const auto error = message.value(QStringLiteral("error"));
        if (!valid_id || found == m_resizes.end() ||
            message.value(QStringLiteral("columns")).toInt() != found->second.grid_size.columns ||
            message.value(QStringLiteral("rows")).toInt() != found->second.grid_size.rows ||
            !message.value(QStringLiteral("superseded")).isBool() ||
            (!error.isNull() && !error.isString()))
        {
            fail(QStringLiteral("The terminal server acknowledged a different resize."));
            return;
        }
        const auto request = found->second;
        m_resizes.erase(found);
        const auto result = error.isString()
            ? term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED, error.toString())
            : term::backend_accept();
        m_callbacks->resize_completed({
            request, result, message.value(QStringLiteral("superseded")).toBool()});
        return;
    }
    if (type == QStringLiteral("exit") && m_state == State::RUNNING &&
        message.value(QStringLiteral("code")).isDouble() && m_unacknowledged_output == 0)
    {
        const int code = message.value(QStringLiteral("code")).toInt();
        const QString reported_reason = message.value(QStringLiteral("reason")).toString();
        term::Terminal_exit_reason reason;
        if (reported_reason == QStringLiteral("exited")) {
            reason = term::Terminal_exit_reason::EXITED;
        }
        else
        if (reported_reason == QStringLiteral("interrupted")) {
            reason = term::Terminal_exit_reason::INTERRUPTED;
        }
        else
        if (reported_reason == QStringLiteral("terminated")) {
            reason = term::Terminal_exit_reason::TERMINATED;
        }
        else
        if (reported_reason == QStringLiteral("failed_to_start")) {
            reason = term::Terminal_exit_reason::FAILED_TO_START;
        }
        else {
            fail(QStringLiteral("The terminal backend exit reason is invalid."));
            return;
        }
        m_state = State::CLOSED;
        m_callbacks->process_exited({reason, code});
        return;
    }
    if (type == QStringLiteral("error")) {
        fail(message.value(QStringLiteral("message")).toString());
        return;
    }
    fail(QStringLiteral("The terminal server sent an unexpected control message."));
}

void Browser_transport::deliver_output()
{
    if (m_paused || m_state != State::RUNNING) {
        return;
    }
    if (!m_pending_output.isEmpty()) {
        m_callbacks->output_received(std::exchange(m_pending_output, {}));
    }
    if (m_unacknowledged_output != 0) {
        // The session's queued ingress runs before new credit is returned.
        // A pause leaves the single outstanding frame unacknowledged.
        m_ack_timer.start();
    }
}

void Browser_transport::acknowledge_output()
{
    if (m_paused || m_state != State::RUNNING || m_unacknowledged_output == 0) {
        return;
    }
    if (!send_control({
            {QStringLiteral("type"), QStringLiteral("ack")},
            {QStringLiteral("bytes"), (int)m_unacknowledged_output},
        }))
    {
        fail(QStringLiteral("Could not acknowledge terminal output."));
        return;
    }
    m_unacknowledged_output = 0;
}

void Browser_transport::fail(QString message)
{
    if (m_state == State::CLOSED) {
        return;
    }
    const bool starting = m_state != State::RUNNING;
    m_state = State::CLOSED;
    m_ack_timer.stop();
    if (m_socket > 0) {
        emscripten_websocket_close(m_socket, 1000, "Terminal connection ended");
    }
    if (!m_callbacks) {
        emit connection_failed(std::move(message));
        return;
    }
    m_callbacks->error_reported({term::Terminal_backend_error_code::READ_FAILED, std::move(message)});
    m_callbacks->process_exited({
        starting ? term::Terminal_exit_reason::FAILED_TO_START : term::Terminal_exit_reason::TERMINATED, -1,
    });
}
