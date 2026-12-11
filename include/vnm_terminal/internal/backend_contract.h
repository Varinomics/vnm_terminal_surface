#pragma once

#include "vnm_terminal/internal/metrics_contract.h"
#include "vnm_terminal/process_cpu_time.h"
#include "vnm_terminal/process_snapshot.h"
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QByteArray>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace vnm_terminal::internal {

enum class Terminal_environment_operation
{
    SET,
    UNSET,
};

enum class Terminal_process_state
{
    NOT_STARTED,
    STARTING,
    RUNNING,
    EXITED,
    FAILED,
};

enum class Terminal_exit_reason
{
    EXITED,
    INTERRUPTED,
    TERMINATED,
    FAILED_TO_START,
};

enum class Terminal_backend_error_code
{
    INVALID_LAUNCH_CONFIG,
    INVALID_INITIAL_GRID_SIZE,
    WORKING_DIRECTORY_UNAVAILABLE,
    START_FAILED,
    WRITE_FAILED,
    RESIZE_FAILED,
    INTERRUPT_FAILED,
    TERMINATE_FAILED,
    OUTPUT_OVERFLOW,
    CALLBACK_MISSING,
    READ_FAILED,
};

enum class Terminal_backend_result_code
{
    ACCEPTED,
    REJECTED,
};

enum class Terminal_process_group_policy
{
    BACKEND_DEFAULT,
    CREATE_NEW_SESSION,
};

struct Terminal_environment_edit
{
    Terminal_environment_operation         operation = Terminal_environment_operation::SET;
    QString                                name;
    QString                                value;
};

struct Terminal_identity
{
    QString                                term      = QStringLiteral("xterm-256color");
    QString                                colorterm = QStringLiteral("truecolor");
};

struct Terminal_termination_policy
{
    std::chrono::milliseconds              graceful_interval = std::chrono::milliseconds(1500);
    std::chrono::milliseconds              kill_interval     = std::chrono::milliseconds(500);
};

constexpr std::size_t k_terminal_default_output_queue_high_water_bytes =  64U * 1024U;
constexpr std::size_t k_terminal_default_output_queue_hard_limit_bytes = 256U * 1024U;

/**
 * Session output queue limits supplied to native backends at process start.
 *
 * Backends use these values to derive bounded read sizes, paused-output buffer
 * budgets, and paused-replay callback chunks. `hard_limit_bytes` is the maximum
 * downstream output queue budget; `high_water_bytes` is the threshold where the
 * session asks the backend to pause output delivery. When the hard limit leaves
 * room above high-water, native backends reserve space for at least one read
 * callback while deriving paused-output budgets.
 */
struct Terminal_backend_output_delivery_limits
{
    std::size_t                            high_water_bytes = 0U;
    std::size_t                            hard_limit_bytes = 0U;
};

struct Terminal_launch_config
{
    QStringList                            argv;
    QString                                working_directory;
    bool                                   inherit_environment = true;
    std::vector<Terminal_environment_edit> environment_edits;
    Terminal_identity                      identity;
    std::optional<terminal_grid_size_t>    initial_grid_size;
    Terminal_process_group_policy          process_group_policy =
        Terminal_process_group_policy::BACKEND_DEFAULT;
    Terminal_termination_policy            termination_policy;
    std::optional<Terminal_backend_output_delivery_limits>
                                           output_delivery_limits;
    std::optional<QString>                 windows_native_arguments = std::nullopt;
};

struct Terminal_effective_launch_config
{
    QStringList                            argv;
    QString                                working_directory;
    QProcessEnvironment                    environment;
    terminal_grid_size_t                   initial_grid_size;
    Terminal_process_group_policy process_group_policy =
        Terminal_process_group_policy::BACKEND_DEFAULT;
    Terminal_termination_policy            termination_policy;
    std::optional<Terminal_backend_output_delivery_limits>
                                           output_delivery_limits;
    std::optional<QString>                 windows_native_arguments = std::nullopt;
};

struct Terminal_backend_error
{
    Terminal_backend_error_code            code = Terminal_backend_error_code::START_FAILED;
    QString                                message;
};

struct Terminal_backend_result
{
    Terminal_backend_result_code           code = Terminal_backend_result_code::ACCEPTED;
    std::optional<Terminal_backend_error>  error;
    bool                                   native_dispatch_occurred = false;
    bool                                   start_outcome_determinate = true;
    // A rejected stop may already have revoked native input and begun cleanup.
    // Only a noncommitting rejection allows the session to restore readiness.
    bool                                   stop_committed = false;
    // A write refused because the backend has observed the child's exit: no
    // reader remains for the bytes. Any other refusal, from a failed writer or
    // a stop without a confirmed exit, is not this.
    bool                                   child_exited = false;
};

struct Terminal_backend_resize_request
{
    std::uint64_t                          transaction_id = 0U;
    terminal_grid_size_t                   grid_size;
};

struct Terminal_backend_resize_completion
{
    Terminal_backend_resize_request        request;
    Terminal_backend_result                result;
    bool                                    superseded = false;
};

struct Terminal_backend_resize_dispatch
{
    Terminal_backend_result                result;
    bool                                    completion_pending = false;
};

struct Terminal_backend_exit
{
    Terminal_exit_reason                   reason    = Terminal_exit_reason::EXITED;
    int                                    exit_code = 0;
};

struct Terminal_backend_callbacks
{
    std::function<void(QByteArray)>                output_received;
    std::function<void(Terminal_backend_exit)>     process_exited;
    std::function<void(Terminal_backend_error)>    error_reported;
    std::function<void(Terminal_backend_resize_completion)>
                                                resize_completed;
};

inline Terminal_backend_result backend_accept()
{
    return {};
}

inline Terminal_backend_result backend_start_accept()
{
    return {
        Terminal_backend_result_code::ACCEPTED,
        std::nullopt,
        true,
        true,
    };
}

inline Terminal_backend_result backend_reject(
    Terminal_backend_error_code    code,
    QString                        message)
{
    return {
        Terminal_backend_result_code::REJECTED,
        Terminal_backend_error{code, std::move(message)},
    };
}

inline Terminal_backend_result backend_write_after_child_exit(QString message)
{
    Terminal_backend_result result = backend_reject(
        Terminal_backend_error_code::WRITE_FAILED, std::move(message));
    result.child_exited = true;
    return result;
}

inline Terminal_backend_result backend_stop_error(QString message)
{
    Terminal_backend_result result = backend_reject(
        Terminal_backend_error_code::TERMINATE_FAILED, std::move(message));
    result.stop_committed = true;
    return result;
}

inline Terminal_backend_result backend_start_reject(
    Terminal_backend_error_code    code,
    QString                        message,
    bool                           native_dispatch_occurred,
    bool                           determinate = true)
{
    return {
        Terminal_backend_result_code::REJECTED,
        Terminal_backend_error{code, std::move(message)},
        native_dispatch_occurred,
        determinate,
    };
}

inline bool is_valid_backend_result(const Terminal_backend_result& result)
{
    if (result.code == Terminal_backend_result_code::ACCEPTED) {
        return !result.error.has_value() && result.start_outcome_determinate;
    }

    return result.error.has_value();
}

inline bool is_backend_rejection(const Terminal_backend_result& result)
{
    return result.code == Terminal_backend_result_code::REJECTED && result.error.has_value();
}

inline bool is_valid_environment_name(const QString& name)
{
    if (name.isEmpty() || name.contains(QChar(u'\0'))) {
        return false;
    }

#if defined(_WIN32)
    const qsizetype first_equals = name.indexOf(QChar(u'='));
    return
        first_equals < 0 ||
        (first_equals == 0 &&
         name.size() > 1 &&
         name.indexOf(QChar(u'='), 1) < 0);
#else
    return !name.contains(QChar(u'='));
#endif
}

inline bool environment_names_equal(const QString& lhs, const QString& rhs)
{
#if defined(_WIN32)
    return lhs.compare(rhs, Qt::CaseInsensitive) == 0;
#else
    return lhs == rhs;
#endif
}

inline Terminal_backend_result validate_launch_config(
    const Terminal_launch_config& config)
{
    if (config.argv.isEmpty() || config.argv.front().trimmed().isEmpty()) {
        return
            backend_reject(
                Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                QStringLiteral("argv must name an executable"));
    }

    // Both backends hand these strings to interfaces that stop at the first NUL:
    // CreateProcessW reads a null-terminated command line and directory, and
    // chdir() a null-terminated path. An embedded NUL therefore launches
    // something other than the configuration the caller validated, and because
    // CreateProcessW receives a null lpApplicationName the image name comes out
    // of that truncated command line. Rejecting here keeps both backends honest;
    // the POSIX one already refuses NUL in argv on its own, and neither one
    // checks the working directory.
    for (const QString& argument : config.argv) {
        if (argument.contains(QChar(u'\0'))) {
            return
                backend_reject(
                    Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                    QStringLiteral("argv values must not contain NUL"));
        }
    }

    if (config.windows_native_arguments.has_value()) {
#if !defined(_WIN32)
        return backend_reject(
            Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
            QStringLiteral("Windows native arguments are unsupported on this platform"));
#else
        if (config.argv.size() != 1 ||
            config.windows_native_arguments->contains(QChar(u'\0')))
        {
            return backend_reject(
                Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                QStringLiteral("Native arguments require one executable and no NUL"));
        }
#endif
    }

    if (config.working_directory.contains(QChar(u'\0'))) {
        return
            backend_reject(
                Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                QStringLiteral("working directory must not contain NUL"));
    }

    if (!config.initial_grid_size.has_value() ||
        !is_valid_grid_size(*config.initial_grid_size))
    {
        return
            backend_reject(
                Terminal_backend_error_code::INVALID_INITIAL_GRID_SIZE,
                QStringLiteral("initial terminal size must be positive before start"));
    }

    if (config.identity.term.trimmed().isEmpty()) {
        return
            backend_reject(
                Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                QStringLiteral("TERM identity must be non-empty"));
    }

    if (config.identity.term.contains(QChar(u'\0')) ||
        config.identity.colorterm.contains(QChar(u'\0')))
    {
        return
            backend_reject(
                Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                QStringLiteral("terminal identity values must not contain NUL"));
    }

    for (const Terminal_environment_edit& edit : config.environment_edits) {
        if (!is_valid_environment_name(edit.name)) {
            return
                backend_reject(
                    Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                    QStringLiteral("environment edit names are not valid on this platform"));
        }

        if (edit.operation == Terminal_environment_operation::SET &&
            edit.value.contains(QChar(u'\0')))
        {
            return
                backend_reject(
                    Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                    QStringLiteral("environment SET values must not contain NUL"));
        }

        if (environment_names_equal(edit.name, QStringLiteral("TERM")) &&
            (edit.operation == Terminal_environment_operation::UNSET ||
             edit.value.trimmed().isEmpty()))
        {
            return
                backend_reject(
                    Terminal_backend_error_code::INVALID_LAUNCH_CONFIG,
                    QStringLiteral("TERM must remain present in the launch environment"));
        }
    }

    return backend_accept();
}

inline QProcessEnvironment build_launch_environment(
    const Terminal_launch_config&  config,
    const QProcessEnvironment&     inherited)
{
    QProcessEnvironment environment =
        config.inherit_environment ? inherited : QProcessEnvironment();

    environment.remove(QStringLiteral("NO_COLOR"));
    environment.insert(QStringLiteral("TERM"), config.identity.term);
    if (config.identity.colorterm.isEmpty()) {
        environment.remove(QStringLiteral("COLORTERM"));
    }
    else {
        environment.insert(QStringLiteral("COLORTERM"), config.identity.colorterm);
    }

    for (const Terminal_environment_edit& edit : config.environment_edits) {
        if (edit.operation == Terminal_environment_operation::SET) {
            environment.insert(edit.name, edit.value);
        }
        else {
            environment.remove(edit.name);
        }
    }

    return environment;
}

inline std::optional<Terminal_effective_launch_config> make_effective_launch_config(
    const Terminal_launch_config&  config,
    const QProcessEnvironment&     inherited)
{
    if (is_backend_rejection(validate_launch_config(config))) {
        return std::nullopt;
    }

    return Terminal_effective_launch_config{
        config.argv,
        config.working_directory,
        build_launch_environment(config, inherited),
        *config.initial_grid_size,
        config.process_group_policy,
        config.termination_policy,
        config.output_delivery_limits,
        config.windows_native_arguments,
    };
}

inline Terminal_backend_result validate_backend_callbacks(
    const Terminal_backend_callbacks& callbacks)
{
    if (!callbacks.output_received || !callbacks.process_exited || !callbacks.error_reported) {
        return
            backend_reject(
                Terminal_backend_error_code::CALLBACK_MISSING,
                QStringLiteral("backend callbacks must all be provided"));
    }

    return backend_accept();
}

class Terminal_backend
{
public:
    virtual ~Terminal_backend() = default;

    virtual Terminal_backend_result start(
        const Terminal_launch_config&   config,
        Terminal_backend_callbacks      callbacks) = 0;

    // Admission is all-or-none: REJECTED queues and writes none of these
    // bytes. ACCEPTED admits the complete buffer; later asynchronous writer
    // failure may still prevent delivery to the child.
    virtual Terminal_backend_result write(
        QByteArray                      bytes) = 0;

    virtual Terminal_backend_result resize(
        Terminal_backend_resize_request request) = 0;

    // Backends with a blocking native resize can override this and report its
    // eventual result through resize_completed. The default keeps existing
    // synchronous backends and callers on the same contract.
    virtual Terminal_backend_resize_dispatch dispatch_resize(
        Terminal_backend_resize_request request)
    {
        return {resize(request), false};
    }

    virtual Terminal_backend_result set_output_paused(
        bool                            paused) = 0;

    virtual Terminal_backend_result interrupt() = 0;
    virtual Terminal_backend_result terminate() = 0;

    // Cumulative CPU with explicit native or observed family coverage.
    // Missing capability or a failed read is unavailable.
    virtual std::optional<process_cpu_time_t> process_cpu_time() const
    {
        return std::nullopt;
    }

    virtual std::optional<Process_snapshot> process_snapshot() const
    {
        return std::nullopt;
    }

    // A backend whose pseudoconsole places images on a cell of its own, with
    // no regard for the display, declares that cell here. The session then
    // reports it to the child as the cell pixel size and never forwards the
    // display's. std::nullopt means the child sees the display's cell.
    virtual std::optional<terminal_cell_pixel_size_t> fixed_cell_pixel_size() const
    {
        return std::nullopt;
    }

    // Receives the display's cell size in device pixels whenever it changes,
    // before start included. The backend reports it with the grid at start and
    // on every resize; a change while the child runs reaches the child without
    // a grid change or resize transaction.
    virtual Terminal_backend_result set_cell_pixel_size(
        terminal_cell_pixel_size_t      size)
    {
        (void)size;
        return backend_accept();
    }

    // A backend whose pseudoconsole keeps primary and alternate screen buffers
    // of its own, and positions the child's output by their rows, declares it
    // here. The session's model then changes its screens as that backend
    // changes its own, so both keep addressing the same rows.
    virtual bool owns_screen_buffers() const
    {
        return false;
    }
};

}
