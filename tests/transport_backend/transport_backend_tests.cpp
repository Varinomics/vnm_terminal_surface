#include "vnm_terminal/vnm_terminal_surface.h"
#include "vnm_terminal/internal/backend_contract.h"
#include "vnm_terminal/internal/terminal_input_encoder.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QWheelEvent>

#include <iostream>
#include <memory>
#include <utility>

namespace term = vnm_terminal::internal;

namespace {

bool check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
    }
    return condition;
}

struct Transport_state
{
    term::Terminal_launch_config config;
    term::Terminal_backend_callbacks callbacks;
    QByteArray written;
    int start_count     = 0;
    int resize_count    = 0;
    int terminate_count = 0;
    int destroy_count   = 0;
};

class Test_transport final : public term::Terminal_backend
{
public:
    explicit Test_transport(std::shared_ptr<Transport_state> state)
    :
        m_state(std::move(state))
    {}

    ~Test_transport() override { ++m_state->destroy_count; }

    term::Terminal_backend_result start(
        const term::Terminal_launch_config& config, term::Terminal_backend_callbacks callbacks) override
    {
        ++m_state->start_count;
        m_state->config    = config;
        m_state->callbacks = std::move(callbacks);
        m_state->callbacks.output_received(QByteArrayLiteral("\x1b]2;Remote shell\x07hello\r\n"));
        return term::backend_accept();
    }

    term::Terminal_backend_result write(QByteArray bytes) override
    {
        m_state->written += bytes;
        return term::backend_accept();
    }

    term::Terminal_backend_result resize(term::Terminal_backend_resize_request) override
    {
        ++m_state->resize_count;
        return term::backend_accept();
    }

    term::Terminal_backend_result set_output_paused(bool) override { return term::backend_accept(); }
    term::Terminal_backend_result interrupt() override            { return term::backend_accept(); }

    term::Terminal_backend_result terminate() override
    {
        ++m_state->terminate_count;
        m_state->callbacks.process_exited({term::Terminal_exit_reason::TERMINATED, 0});
        return term::backend_accept();
    }

private:
    std::shared_ptr<Transport_state> m_state;
};

bool send_key(
    VNM_TerminalSurface& surface, Transport_state& state, QKeyEvent& event,
    const QByteArray& expected, const char* message)
{
    state.written.clear();
    event.ignore();
    QCoreApplication::sendEvent(&surface, &event);
    const bool ok = check(event.isAccepted() && state.written == expected, message);
    if (!ok) {
        std::cerr << "Expected " << expected.toHex().constData()
                  << ", received " << state.written.toHex().constData() << '\n';
    }
    return ok;
}

bool check_transport_input(VNM_TerminalSurface& surface, Transport_state& state)
{
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers, const QString& text,
                         const QByteArray& expected, const char* message) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers, text);
        return send_key(surface, state, event, expected, message);
    };
    bool ok = key(Qt::Key_A, Qt::NoModifier, QStringLiteral("a"), QByteArrayLiteral("a"),
        "transport text uses UTF-8 bytes on every viewer platform");
    const QString unicode = QStringLiteral("Gr\u00fc\u00dfe \U0001f642");
    ok &= key(Qt::Key_unknown, Qt::NoModifier, unicode, unicode.toUtf8(),
        "transport retains Unicode keyboard text");
    ok &= key(Qt::Key_C, Qt::ControlModifier, {}, QByteArray(1, '\x03'),
        "transport control input uses terminal control bytes");
    ok &= key(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"), QByteArrayLiteral("\r"),
        "transport Return uses a carriage return");
    ok &= key(Qt::Key_Return, Qt::ShiftModifier, QStringLiteral("\r"), QByteArrayLiteral("\n"),
        "transport Shift+Return uses the portable VT newline");
    ok &= key(Qt::Key_Return, Qt::ControlModifier | Qt::AltModifier, QStringLiteral("\r"),
        QByteArrayLiteral("\x1b\r"), "transport Ctrl+Alt+Return uses portable VT modifiers");
    ok &= key(Qt::Key_Up, Qt::NoModifier, {}, QByteArrayLiteral("\x1b[A"),
        "transport navigation uses VT escape sequences");
    ok &= key(Qt::Key_Up, Qt::ControlModifier, {}, QByteArrayLiteral("\x1b[1;5A"),
        "transport navigation preserves modifiers");
    ok &= key(Qt::Key_3, Qt::ControlModifier | Qt::AltModifier, {}, QByteArrayLiteral("\x1b\x1b"),
        "transport control chords preserve their Alt prefix");

#if defined(Q_OS_WIN)
    // Native metadata comes from the viewer's keyboard, not the remote host's
    // console. It must not select ConPTY record encoding for a transport.
    QKeyEvent native_text(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier,
        0x1eU, 0x41U, 0U, QStringLiteral("a"));
    ok &= send_key(surface, state, native_text, QByteArrayLiteral("a"),
        "Windows native text metadata still produces portable transport bytes");
    ok &= check(term::encode_terminal_key_event(native_text, {}) == QByteArrayLiteral(
        "\x1b[65;30;97;1;0;1_\x1b[65;30;0;0;0;1_"),
        "native Windows sessions retain balanced console key records");
    QKeyEvent native_control(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier,
        0x2eU, 0x43U, 0x2U, QString(QChar(3)));
    ok &= send_key(surface, state, native_control, QByteArray(1, '\x03'),
        "Windows native control metadata still produces a terminal control byte");
    QKeyEvent native_up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier,
        0xe048U, 0x26U, 0x01000000U, QString{});
    ok &= send_key(surface, state, native_up, QByteArrayLiteral("\x1b[A"),
        "Windows enhanced navigation metadata still produces VT input");
    QKeyEvent native_alt_control(QEvent::KeyPress, Qt::Key_3,
        Qt::ControlModifier | Qt::AltModifier, 0x04U, 0x33U, 0x6U, QString(QChar(27)));
    ok &= send_key(surface, state, native_alt_control, QByteArrayLiteral("\x1b\x1b"),
        "Windows native Alt-control metadata preserves the portable Alt prefix");
    QKeyEvent native_shift_return(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier,
        0x1cU, 0x0dU, 0x1U, QStringLiteral("\r"));
    ok &= send_key(surface, state, native_shift_return, QByteArrayLiteral("\n"),
        "Windows native Shift+Return metadata preserves the portable newline");
    QKeyEvent native_alt_control_return(QEvent::KeyPress, Qt::Key_Return,
        Qt::ControlModifier | Qt::AltModifier, 0x1cU, 0x0dU, 0x6U, QStringLiteral("\r"));
    ok &= send_key(surface, state, native_alt_control_return, QByteArrayLiteral("\x1b\r"),
        "Windows native Ctrl+Alt+Return metadata preserves portable VT modifiers");
#endif

    state.callbacks.output_received(QByteArrayLiteral("\x1b[?1h"));
    ok &= key(Qt::Key_Up, Qt::NoModifier, {}, QByteArrayLiteral("\x1bOA"),
        "transport navigation follows the application's cursor mode");
    state.callbacks.output_received(QByteArrayLiteral("\x1b[?1l\x1b[?2004h"));
    state.written.clear();
    ok &= check(surface.paste_text(QStringLiteral("first\nsecond")) &&
        state.written == QByteArrayLiteral("\x1b[200~first\rsecond\x1b[201~"),
        "transport paste retains bracketed-paste negotiation and newline normalization");

    state.callbacks.output_received(QByteArrayLiteral("\x1b[?1049h"));
    QCoreApplication::processEvents();
    surface.set_alternate_screen_wheel_policy(VNM_TerminalSurface::Alternate_screen_wheel_policy::CURSOR_KEYS);
    state.written.clear();
    QWheelEvent wheel(QPointF(20, 20), QPointF(20, 20), QPoint{}, QPoint(0, 120),
        Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    wheel.ignore();
    QCoreApplication::sendEvent(&surface, &wheel);
    ok &= check(wheel.isAccepted() && state.written == QByteArrayLiteral("\x1b[A\x1b[A\x1b[A"),
        "alternate-screen wheel keys use the transport's portable VT encoding");
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    bool ok = true;
    const auto state = std::make_shared<Transport_state>();
    {
        VNM_TerminalSurface surface;
        surface.setSize(QSizeF(640, 320));
        const auto started = surface.start_transport_terminal(std::make_unique<Test_transport>(state));
        ok &= check(started.accepted && !started.native_dispatch_occurred,
            "transport attachment does not dispatch a local native process");
        ok &= check(state->start_count == 1 && !state->config.inherit_environment &&
            state->config.environment_edits.empty() && state->config.working_directory.isEmpty(),
            "transport startup carries no local environment or working directory");
        ok &= check(state->config.initial_grid_size.has_value() &&
            state->config.output_delivery_limits.has_value(),
            "transport receives the surface grid and bounded output contract");
        ok &= check(surface.terminal_title() == QStringLiteral("Remote shell"),
            "remote output passes through the normal terminal parser");
        ok &= check_transport_input(surface, *state);
        surface.setSize(QSizeF(800, 400));
        surface.refresh_grid_from_item_geometry();
        ok &= check(state->resize_count > 0, "display geometry reaches the remote transport");
        const auto duplicate_state = std::make_shared<Transport_state>();
        const auto duplicate = surface.start_transport_terminal(std::make_unique<Test_transport>(duplicate_state));
        ok &= check(!duplicate.accepted && duplicate_state->start_count == 0 && duplicate_state->destroy_count == 1,
            "a live surface rejects a second transport without starting it");
        ok &= check(surface.terminate_process(), "explicit terminal close reaches the transport");
    }
    ok &= check(state->terminate_count == 1 && state->destroy_count == 1,
        "surface owns and retires the transport once");
    {
        VNM_TerminalSurface surface;
        ok &= check(!surface.start_transport_terminal({}).accepted,
            "missing transport fails without choosing a native backend");
    }
    if (ok) {
        std::cout << "Transport terminal checks passed.\n";
    }
    return ok ? 0 : 1;
}
