#include "browser_shell_backend.h"

#include <QThread>
#include <emscripten.h>
#include <map>
#include <utility>

namespace term = vnm_terminal::internal;

namespace {

constexpr int k_output_chunk_bytes = 16 * 1024;
constexpr int k_input_queue_bytes  = 1024 * 1024;

std::map<std::uint32_t, Browser_shell_backend*>& active_backends()
{
    static std::map<std::uint32_t, Browser_shell_backend*> backends;
    return backends;
}

}

extern "C" {

EMSCRIPTEN_KEEPALIVE void vnm_browser_shell_output(std::uint32_t handle, const char* data, int size)
{
    if (auto* backend = Browser_shell_backend::for_handle(handle)) {
        backend->receive_output(data, size);
    }
}

EMSCRIPTEN_KEEPALIVE void vnm_browser_shell_exit(std::uint32_t handle, int code)
{
    if (auto* backend = Browser_shell_backend::for_handle(handle)) {
        backend->process_exited(code);
    }
}

EMSCRIPTEN_KEEPALIVE void vnm_browser_shell_error(std::uint32_t handle, const char* data, int size)
{
    if (auto* backend = Browser_shell_backend::for_handle(handle)) {
        backend->fail(QString::fromUtf8(data, size));
    }
}

}

EM_JS(int, start_browser_shell, (std::uint32_t handle, int columns, int rows), {
    const runtime = Module.vnm_browser_shell;
    if (!runtime) return 0;
    if (!Module.vnm_shell_bridges) Module.vnm_shell_bridges = new Map();
    const bridges = Module.vnm_shell_bridges;
    const state = {runtime, credit: null};
    bridges.set(handle, state);
    const send_bytes = (callback, bytes) => {
        const pointer = _malloc(bytes.length);
        try {
            HEAPU8.set(bytes, pointer);
            callback(handle, pointer, bytes.length);
        } finally {
            _free(pointer);
        }
    };
    const fail = (message) => {
        if (!bridges.has(handle)) return;
        const bytes = new TextEncoder().encode(String(message).slice(0, 4096));
        send_bytes(_vnm_browser_shell_error, bytes);
    };
    try {
        Promise.resolve(runtime.start({columns, rows}, {
            output(bytes) {
                if (!bridges.has(handle)) return Promise.resolve();
                if (state.credit) return Promise.reject(new Error("Concurrent terminal output"));
                return new Promise(resolve => {
                    state.credit = resolve;
                    send_bytes(_vnm_browser_shell_output, bytes);
                });
            },
            exit(code) {
                if (bridges.has(handle)) _vnm_browser_shell_exit(handle, code);
            },
            error: fail,
        })).catch(fail);
        return 1;
    } catch (error) {
        bridges.delete(handle);
        console.error(error);
        return 0;
    }
});

EM_JS(void, dispose_browser_shell, (std::uint32_t handle), {
    const bridges = Module.vnm_shell_bridges;
    const state = bridges?.get(handle);
    if (!state) return;
    bridges.delete(handle);
    state.credit?.();
    Promise.resolve(state.runtime.dispose()).catch(console.error);
});

EM_JS(void, acknowledge_browser_output, (std::uint32_t handle), {
    const state = Module.vnm_shell_bridges?.get(handle);
    if (!state) return;
    const credit = state.credit;
    state.credit = null;
    credit?.();
});

EM_JS(int, write_browser_shell, (std::uint32_t handle, const char* data, int size), {
    const state = Module.vnm_shell_bridges?.get(handle);
    return state && state.runtime.write(HEAPU8.slice(data, data + size)) ? 1 : 0;
});

EM_JS(int, resize_browser_shell, (std::uint32_t handle, int columns, int rows), {
    const state = Module.vnm_shell_bridges?.get(handle);
    return state && state.runtime.resize(columns, rows) ? 1 : 0;
});

EM_JS(int, stop_browser_shell, (std::uint32_t handle, int interrupt), {
    const state = Module.vnm_shell_bridges?.get(handle);
    return state && (interrupt ? state.runtime.interrupt() : state.runtime.terminate()) ? 1 : 0;
});

Browser_shell_backend::Browser_shell_backend()
{
    static std::uint32_t next_handle = 0;
    do {
        m_handle = ++next_handle;
    } while (m_handle == 0 || active_backends().contains(m_handle));
    active_backends().emplace(m_handle, this);
    m_ack_timer.setSingleShot(true);
    m_ack_timer.setInterval(0);
    connect(&m_ack_timer, &QTimer::timeout, this, &Browser_shell_backend::acknowledge_output);
}

Browser_shell_backend::~Browser_shell_backend()
{
    active_backends().erase(m_handle);
    dispose_browser_shell(m_handle);
}

Browser_shell_backend* Browser_shell_backend::for_handle(std::uint32_t handle)
{
    const auto found = active_backends().find(handle);
    return found == active_backends().end() ? nullptr : found->second;
}

term::Terminal_backend_result Browser_shell_backend::start(
    const term::Terminal_launch_config& config, term::Terminal_backend_callbacks callbacks)
{
    const auto validation = term::validate_backend_callbacks(callbacks);
    if (term::is_backend_rejection(validation)) {
        return validation;
    }
    if (m_started || m_closed || !config.initial_grid_size ||
        !term::is_valid_grid_size(*config.initial_grid_size))
    {
        return term::backend_reject(term::Terminal_backend_error_code::START_FAILED,
            QStringLiteral("The browser shell cannot start with this terminal size."));
    }
    if (config.output_delivery_limits &&
        config.output_delivery_limits->hard_limit_bytes < k_output_chunk_bytes)
    {
        return term::backend_reject(term::Terminal_backend_error_code::OUTPUT_OVERFLOW,
            QStringLiteral("The terminal output budget cannot hold a browser shell frame."));
    }
    m_callbacks = std::move(callbacks);
    m_started = true;
    const auto grid = *config.initial_grid_size;
    if (!start_browser_shell(m_handle, grid.columns, grid.rows)) {
        m_started = false;
        m_callbacks.reset();
        return term::backend_reject(term::Terminal_backend_error_code::START_FAILED,
            QStringLiteral("The browser shell adapter is unavailable."));
    }
    return term::backend_accept();
}

bool Browser_shell_backend::accepts_input() const
{
    return m_started && !m_closed && !m_stopping;
}

term::Terminal_backend_result Browser_shell_backend::write(QByteArray bytes)
{
    if (!accepts_input() || bytes.size() > k_input_queue_bytes ||
        !write_browser_shell(m_handle, bytes.constData(), (int)bytes.size()))
    {
        return term::backend_reject(term::Terminal_backend_error_code::WRITE_FAILED,
            QStringLiteral("The browser shell cannot accept this input."));
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_shell_backend::resize(term::Terminal_backend_resize_request request)
{
    if (!accepts_input() || !term::is_valid_grid_size(request.grid_size) ||
        !resize_browser_shell(m_handle, request.grid_size.columns, request.grid_size.rows))
    {
        return term::backend_reject(term::Terminal_backend_error_code::RESIZE_FAILED,
            QStringLiteral("The browser shell could not resize its terminal."));
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_shell_backend::set_output_paused(bool paused)
{
    m_paused = paused;
    if (!m_paused) {
        deliver_output();
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_shell_backend::interrupt()
{
    if (!accepts_input() || !stop_browser_shell(m_handle, true)) {
        return term::backend_reject(term::Terminal_backend_error_code::INTERRUPT_FAILED,
            QStringLiteral("The browser shell could not interrupt its command."));
    }
    return term::backend_accept();
}

term::Terminal_backend_result Browser_shell_backend::terminate()
{
    if (m_closed || m_stopping) {
        return term::backend_accept();
    }
    if (!m_started || !stop_browser_shell(m_handle, false)) {
        return term::backend_reject(term::Terminal_backend_error_code::TERMINATE_FAILED,
            QStringLiteral("The browser shell could not terminate."));
    }
    m_stopping = true;
    return term::backend_accept();
}

void Browser_shell_backend::receive_output(const char* bytes, int size)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (m_closed) {
        return;
    }
    if (!m_started || size <= 0 || size > k_output_chunk_bytes || m_output_pending) {
        fail(QStringLiteral("The browser shell exceeded its output allowance."));
        return;
    }
    m_pending_output = QByteArray(bytes, size);
    m_output_pending = true;
    deliver_output();
}

void Browser_shell_backend::deliver_output()
{
    if (m_paused || m_closed || !m_started) {
        return;
    }
    if (!m_pending_output.isEmpty()) {
        m_callbacks->output_received(std::exchange(m_pending_output, {}));
    }
    if (m_output_pending) {
        m_ack_timer.start();
    }
}

void Browser_shell_backend::acknowledge_output()
{
    if (m_paused || m_closed || !m_output_pending) {
        return;
    }
    m_output_pending = false;
    acknowledge_browser_output(m_handle);
}

void Browser_shell_backend::process_exited(int code)
{
    if (m_closed) {
        return;
    }
    if (!m_started || m_output_pending) {
        fail(QStringLiteral("The browser shell exited before its output drained."));
        return;
    }
    m_closed = true;
    m_callbacks->process_exited({m_stopping ? term::Terminal_exit_reason::TERMINATED
                                          : term::Terminal_exit_reason::EXITED, code});
}

void Browser_shell_backend::fail(QString message)
{
    if (m_closed || !m_callbacks) {
        return;
    }
    m_closed = true;
    m_ack_timer.stop();
    dispose_browser_shell(m_handle);
    const auto callbacks = *m_callbacks;
    callbacks.error_reported({term::Terminal_backend_error_code::READ_FAILED, std::move(message)});
    callbacks.process_exited({term::Terminal_exit_reason::TERMINATED, -1});
}
