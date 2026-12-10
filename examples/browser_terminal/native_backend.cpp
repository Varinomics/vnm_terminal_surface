#include "vnm_terminal/internal/backend_contract.h"
#include "vnm_terminal/internal/posix_pty_backend.h"
#include "vnm_terminal/internal/windows_conpty_backend.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QtEndian>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#endif

namespace term = vnm_terminal::internal;

namespace {

constexpr qsizetype k_output_bytes = 16 * 1024;
constexpr quint32   k_input_bytes  = 64 * 1024;
constexpr quint32   k_control_bytes = 1024 * 1024;
constexpr qsizetype k_pending_output_bytes = 4 * 1024 * 1024;

bool read_exact(char* bytes, std::size_t count)
{
    std::size_t offset = 0;
    while (offset != count) {
        const auto received = std::fread(bytes + offset, 1, count - offset, stdin);
        if (received == 0) {
            if (offset != 0 || std::ferror(stdin)) {
                throw std::runtime_error("The backend input packet is incomplete.");
            }
            return false;
        }
        offset += received;
    }
    return true;
}

struct Backend_packet
{
    char       kind;
    QByteArray bytes;
};

std::optional<Backend_packet> read_packet()
{
    char header[5];
    if (!read_exact(header, sizeof(header))) {
        return std::nullopt;
    }
    const auto count = qFromBigEndian<quint32>(header + 1);
    const auto limit = header[0] == 'B' ? k_input_bytes : k_control_bytes;
    if ((header[0] != 'B' && header[0] != 'J') || count == 0 || count > limit) {
        throw std::runtime_error("The backend input packet is invalid.");
    }
    QByteArray bytes((qsizetype)count, Qt::Uninitialized);
    if (!read_exact(bytes.data(), count)) {
        throw std::runtime_error("The backend input packet has no payload.");
    }
    return Backend_packet{header[0], std::move(bytes)};
}

QJsonObject control_message(const QByteArray& bytes)
{
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        throw std::runtime_error("The backend control packet is invalid.");
    }
    return document.object();
}

term::terminal_grid_size_t grid_size(const QJsonObject& message)
{
    const int columns = message.value(QStringLiteral("columns")).toInt();
    const int rows    = message.value(QStringLiteral("rows")).toInt();
    if (columns < 1 || columns > 1000 || rows < 1 || rows > 1000) {
        throw std::runtime_error("Terminal dimensions must be integers between 1 and 1000.");
    }
    return {rows, columns};
}

term::terminal_cell_pixel_size_t cell_size(const QJsonObject& message)
{
    const term::terminal_cell_pixel_size_t size{
        message.value(QStringLiteral("width")).toInt(),
        message.value(QStringLiteral("height")).toInt()};
    if (!term::is_valid_cell_pixel_size(size)) {
        throw std::runtime_error("Terminal cell dimensions must be positive integers.");
    }
    return size;
}

QString exit_reason(term::Terminal_exit_reason reason)
{
    switch (reason) {
        case term::Terminal_exit_reason::EXITED:          return QStringLiteral("exited");
        case term::Terminal_exit_reason::INTERRUPTED:     return QStringLiteral("interrupted");
        case term::Terminal_exit_reason::TERMINATED:      return QStringLiteral("terminated");
        case term::Terminal_exit_reason::FAILED_TO_START: return QStringLiteral("failed_to_start");
        default: throw std::runtime_error("The native backend returned an unknown exit reason.");
    }
}

class Browser_backend
{
public:
    explicit Browser_backend(term::Terminal_launch_config config)
    :
        m_config(std::move(config))
    {
#if defined(_WIN32)
        m_backend = term::make_windows_conpty_backend();
#else
        m_backend = term::make_posix_pty_backend();
#endif
    }

    ~Browser_backend()
    {
        close_credit();
        // After the barrier, callbacks observe closed and cannot enter the
        // facade while its destructor transfers native cleanup ownership.
        {
            const std::lock_guard lock(m_callback_calls);
        }
        m_backend.reset();
    }

    void announce()
    {
        QJsonValue cell = QJsonValue::Null;
        if (const auto fixed = m_backend->fixed_cell_pixel_size()) {
            cell = QJsonObject{{QStringLiteral("width"), fixed->width},
                               {QStringLiteral("height"), fixed->height}};
        }
        send_control({
            {QStringLiteral("type"), QStringLiteral("ready")},
#if defined(_WIN32)
            {QStringLiteral("backend"), QStringLiteral("windows_conpty")},
#else
            {QStringLiteral("backend"), QStringLiteral("posix_pty")},
#endif
            {QStringLiteral("fixed_cell_pixel_size"), cell},
            {QStringLiteral("owns_screen_buffers"), m_backend->owns_screen_buffers()},
        });
    }

    bool receive(char kind, QByteArray bytes)
    {
        if (kind == 'B' && m_start_requested) {
            const auto result = m_backend->write(std::move(bytes));
            // Credited exit-tail output can still generate a terminal reply.
            // With a confirmed absent reader, ignore those already-admitted
            // bytes and keep draining output before reporting native exit.
            if (result.child_exited) {
                return true;
            }
            return accepted(result);
        }
        if (kind != 'J') {
            throw std::runtime_error("The backend packet kind is invalid.");
        }
        const auto message = control_message(bytes);
        const auto type    = message.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("start") && !m_start_requested) {
            m_start_requested = true;
            m_config.initial_grid_size = grid_size(message);
            const auto cell = message.value(QStringLiteral("cell_pixel_size"));
            if (!cell.isNull() && !cell.isUndefined()) {
                if (!cell.isObject()) {
                    throw std::runtime_error("The terminal cell size is invalid.");
                }
                if (!accepted(m_backend->set_cell_pixel_size(cell_size(cell.toObject())))) {
                    return false;
                }
            }
            term::Terminal_backend_callbacks callbacks;
            callbacks.output_received = [this](QByteArray output) { deliver_output(std::move(output)); };
            callbacks.error_reported = [this](term::Terminal_backend_error failure) {
                report_error(failure.message);
            };
            callbacks.process_exited = [this](term::Terminal_backend_exit exit) {
                bool drained = false;
                {
                    std::lock_guard lock(m_credit_mutex);
                    if (m_closed) {
                        return;
                    }
                    m_exit = exit;
                    drained = m_started && m_pending_bytes == 0 && m_queued_output.isEmpty();
                }
                if (drained) {
                    send_exit(exit);
                }
            };
            callbacks.resize_completed = [this](term::Terminal_backend_resize_completion completion) {
                complete_resize(completion);
            };
            // Native start failures already report through error_reported.
            if (term::is_backend_rejection(m_backend->start(m_config, std::move(callbacks)))) {
                return false;
            }
            if (!send_control({{QStringLiteral("type"), QStringLiteral("started")}})) {
                return false;
            }
            QByteArray next;
            std::optional<term::Terminal_backend_exit> exit;
            {
                std::lock_guard lock(m_credit_mutex);
                m_started = true;
                next = take_output_locked();
                if (m_pending_bytes == 0) {
                    exit = m_exit;
                }
            }
            if (!next.isEmpty()) {
                return send_packet('B', next);
            }
            if (exit) {
                return send_exit(*exit);
            }
            return true;
        }
        if (!m_start_requested) {
            throw std::runtime_error("A backend start request was expected.");
        }
        if (type == QStringLiteral("ack")) {
            QByteArray next;
            std::optional<term::Terminal_backend_exit> exit;
            {
                std::lock_guard lock(m_credit_mutex);
                const auto count = message.value(QStringLiteral("bytes")).toInt();
                if (m_pending_bytes == 0 || count != m_pending_bytes) {
                    throw std::runtime_error("The backend output acknowledgement is invalid.");
                }
                m_pending_bytes = 0;
                next = take_output_locked();
                exit = m_exit;
            }
            if (!next.isEmpty()) {
                return send_packet('B', next);
            }
            if (exit) {
                return send_exit(*exit);
            }
            return accepted(m_backend->set_output_paused(false));
        }
        if (type == QStringLiteral("resize")) {
            bool valid_id = false;
            const auto id = message.value(QStringLiteral("id")).toString().toULongLong(&valid_id);
            if (!valid_id || id == 0) {
                throw std::runtime_error("The terminal resize identifier is invalid.");
            }
            const term::Terminal_backend_resize_request request{id, grid_size(message)};
            const auto dispatch = m_backend->dispatch_resize(request);
            if (!dispatch.completion_pending) {
                complete_resize({request, dispatch.result, false});
            }
            return true;
        }
        if (type == QStringLiteral("cell_size")) {
            return accepted(m_backend->set_cell_pixel_size(cell_size(message)));
        }
        if (type == QStringLiteral("interrupt")) {
            return accepted(m_backend->interrupt());
        }
        if (type == QStringLiteral("terminate")) {
            return accepted(m_backend->terminate());
        }
        throw std::runtime_error("The backend control message is unknown.");
    }

    void report_error(const QString& message)
    {
        send_control({{QStringLiteral("type"), QStringLiteral("error")},
                      {QStringLiteral("message"), message}});
    }

private:
    bool accepted(const term::Terminal_backend_result& result)
    {
        if (term::is_backend_rejection(result)) {
            report_error(result.error->message);
            return false;
        }
        return true;
    }

    void close_credit()
    {
        std::lock_guard lock(m_credit_mutex);
        m_closed = true;
    }

    bool send_packet(char kind, const QByteArray& bytes)
    {
        const std::lock_guard lock(m_wire_mutex);
        char header[5];
        header[0] = kind;
        qToBigEndian<quint32>((quint32)bytes.size(), header + 1);
        if (std::fwrite(header, 1, sizeof(header), stdout) != sizeof(header) ||
            std::fwrite(bytes.constData(), 1, (std::size_t)bytes.size(), stdout) != (std::size_t)bytes.size() ||
            std::fflush(stdout) != 0)
        {
            close_credit();
            return false;
        }
        return true;
    }

    bool send_control(const QJsonObject& message)
    {
        return send_packet('J', QJsonDocument(message).toJson(QJsonDocument::Compact));
    }

    bool send_exit(term::Terminal_backend_exit exit)
    {
        return send_control({
            {QStringLiteral("type"), QStringLiteral("exit")},
            {QStringLiteral("code"), exit.exit_code},
            {QStringLiteral("reason"), exit_reason(exit.reason)},
        });
    }

    QByteArray take_output_locked()
    {
        if (!m_started || m_pending_bytes != 0) {
            return {};
        }
        auto next = m_queued_output.left(k_output_bytes);
        m_queued_output.remove(0, next.size());
        m_pending_bytes = next.size();
        return next;
    }

    void deliver_output(QByteArray bytes)
    {
        QByteArray next;
        bool overflow = false;
        {
            std::lock_guard lock(m_credit_mutex);
            if (m_closed) {
                return;
            }
            overflow = bytes.size() > k_pending_output_bytes - m_queued_output.size();
            if (!overflow) {
                m_queued_output.append(bytes);
                next = take_output_locked();
            }
        }
        if (overflow) {
            report_error(QStringLiteral("The native output queue is full."));
            close_credit();
            return;
        }
        // Pause before publishing credit-bearing output. Native callbacks must
        // return so the owned backend can drain its pipe during resize/stop.
        // During exit drain the backend ignores pause, so retain that bounded
        // tail until the browser acknowledges it before publishing exit.
        {
            // Pause can synchronously replay tail output during native exit.
            const std::lock_guard call_lock(m_callback_calls);
            {
                const std::lock_guard lock(m_credit_mutex);
                if (m_closed) {
                    return;
                }
            }
            accepted(m_backend->set_output_paused(true));
        }
        if (!next.isEmpty()) {
            send_packet('B', next);
        }
    }

    void complete_resize(const term::Terminal_backend_resize_completion& completion)
    {
        send_control({
            {QStringLiteral("type"), QStringLiteral("resized")},
            {QStringLiteral("id"), QString::number(completion.request.transaction_id)},
            {QStringLiteral("columns"), completion.request.grid_size.columns},
            {QStringLiteral("rows"), completion.request.grid_size.rows},
            {QStringLiteral("superseded"), completion.superseded},
            {QStringLiteral("error"), completion.result.error
                ? QJsonValue(completion.result.error->message) : QJsonValue(QJsonValue::Null)},
        });
    }

    term::Terminal_launch_config            m_config;
    std::unique_ptr<term::Terminal_backend> m_backend;
    std::recursive_mutex                    m_callback_calls;
    std::mutex                              m_wire_mutex;
    std::mutex                              m_credit_mutex;
    qsizetype                               m_pending_bytes = 0;
    QByteArray                              m_queued_output;
    std::optional<term::Terminal_backend_exit> m_exit;
    bool                                    m_start_requested = false;
    bool                                    m_started = false;
    bool                                    m_closed = false;
};

}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    try {
        // The parent configures argv through UTF-8 JSON, preserving Windows
        // Unicode arguments without Qt or C runtime command-line rewriting.
        auto packet = read_packet();
        if (!packet || packet->kind != 'J') {
            throw std::runtime_error("A server launch configuration was expected.");
        }
        const auto message = control_message(packet->bytes);
        if (message.value(QStringLiteral("type")) != QStringLiteral("configure") ||
            !message.value(QStringLiteral("argv")).isArray() ||
            !message.value(QStringLiteral("cwd")).isString())
        {
            throw std::runtime_error("The server launch configuration is invalid.");
        }
        term::Terminal_launch_config config;
        for (const auto argument : message.value(QStringLiteral("argv")).toArray()) {
            if (!argument.isString()) {
                throw std::runtime_error("Native command arguments must be strings.");
            }
            config.argv.append(argument.toString());
        }
        config.working_directory = message.value(QStringLiteral("cwd")).toString();
        Browser_backend backend(std::move(config));
        backend.announce();
        try {
            while ((packet = read_packet())) {
                if (!backend.receive(packet->kind, std::move(packet->bytes))) {
                    return 1;
                }
            }
        }
        catch (const std::exception& error) {
            backend.report_error(QString::fromLocal8Bit(error.what()));
            return 1;
        }
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
