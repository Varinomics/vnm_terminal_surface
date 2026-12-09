#include "vnm_terminal/vnm_terminal_surface.h"
#include "vnm_terminal/internal/backend_contract.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>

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
        QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
        QCoreApplication::sendEvent(&surface, &key);
        ok &= check(state->written == QByteArrayLiteral("a"), "terminal input reaches the remote transport");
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
