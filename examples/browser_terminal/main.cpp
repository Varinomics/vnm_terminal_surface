#include "browser_metrics.h"
#include "browser_shell_backend.h"
#include "browser_transport.h"
#include "vnm_terminal/terminal_renderer_surface_format.h"
#include "vnm_terminal/vnm_terminal_surface.h"

#include <QColor>
#include <QDebug>
#include <QEvent>
#include <QGuiApplication>
#include <QInputMethod>
#include <QQuickWindow>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <emscripten/val.h>
#include <memory>
#include <string>
#include <utility>

namespace {

class Browser_window final : public QQuickWindow
{
public:
    void activate_input()
    {
        requestActivate();
        QGuiApplication::inputMethod()->show();
    }

protected:
    bool event(QEvent* event) override
    {
        const auto type = event->type();
        const bool handled = QQuickWindow::event(event);
        if (type == QEvent::MouseButtonRelease || type == QEvent::TouchEnd) {
            // Native focus changed on press; restore the input target before
            // the next keyboard event can arrive after this release.
            activate_input();
        }
        return handled;
    }
};

}

int main(int argc, char** argv)
{
    QGuiApplication application(argc, argv);
    vnm_terminal::apply_terminal_renderer_minimum_surface_format();
    const auto location = emscripten::val::global("location");
    const QUrl page_url(QString::fromStdString(location["href"].as<std::string>()));
    const bool browser_local_shell =
        application.arguments().contains(QStringLiteral("--browser-shell"));

    Browser_window window;
    window.setTitle(QStringLiteral("VNM Terminal"));
    window.setColor(QColor(QStringLiteral("#101214")));
    window.resize(960, 600);
    auto* surface = new VNM_TerminalSurface(window.contentItem());
    surface->set_text_renderer_mode(VNM_TerminalSurface::Text_renderer_mode::GLYPH);
    surface->set_font_size(15.0);
    const auto fit_surface = [&window, surface] {
        surface->setSize(window.size());
    };
    QObject::connect(&window, &QQuickWindow::widthChanged, surface, fit_surface);
    QObject::connect(&window, &QQuickWindow::heightChanged, surface, fit_surface);
    fit_surface();

    std::unique_ptr<Browser_metrics> metrics;
    if (QUrlQuery(page_url).queryItemValue(QStringLiteral("benchmark")) == QStringLiteral("1")) {
        metrics = std::make_unique<Browser_metrics>(*surface, window, browser_local_shell);
        install_browser_metrics_binding(*metrics);
    }
    window.show();
    surface->forceActiveFocus();
    QTimer::singleShot(0, &window, &Browser_window::activate_input);

    QObject::connect(surface, &VNM_TerminalSurface::backend_error, surface,
        [](VNM_TerminalSurface::Backend_error_code, const QString& message) {
            qDebug().noquote() << message;
        });
    std::unique_ptr<Browser_transport> transport;
    if (browser_local_shell) {
        const auto result = surface->start_transport_terminal(std::make_unique<Browser_shell_backend>());
        if (!result.accepted) {
            qDebug() << "Browser shell attachment failed.";
            if (metrics != nullptr) {
                metrics->record_host_error(QStringLiteral("Browser shell attachment failed."));
            }
        }
    }
    else {
        QUrl endpoint = page_url;
        const QString token = endpoint.fragment();
        endpoint.setScheme(endpoint.scheme() == QStringLiteral("https")
            ? QStringLiteral("wss") : QStringLiteral("ws"));
        endpoint.setPath(QStringLiteral("/terminal"));
        endpoint.setQuery(QString{});
        endpoint.setFragment(QString{});

        transport = std::make_unique<Browser_transport>();
        if (metrics != nullptr) {
            QObject::connect(transport.get(), &Browser_transport::output_received,
                metrics.get(), &Browser_metrics::record_received_output);
            QObject::connect(transport.get(), &Browser_transport::session_metadata,
                metrics.get(), &Browser_metrics::record_session_metadata);
            QObject::connect(transport.get(), &Browser_transport::connection_failed,
                metrics.get(), &Browser_metrics::record_host_error);
        }
        QObject::connect(transport.get(), &Browser_transport::authenticated, surface, [
                &transport,
                &metrics,
                surface
            ]()
            {
                const auto result = surface->start_transport_terminal(std::move(transport));
                if (!result.accepted) {
                    qDebug() << "Remote terminal attachment failed.";
                    if (metrics != nullptr) {
                        metrics->record_host_error(QStringLiteral("Remote terminal attachment failed."));
                    }
                }
            });
        QObject::connect(transport.get(), &Browser_transport::connection_failed, surface,
            [](const QString& message) { qDebug().noquote() << message; });
        transport->connect_to_server(endpoint, token);
    }
    return application.exec();
}
