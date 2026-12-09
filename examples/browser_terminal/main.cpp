#include "browser_transport.h"
#include "browser_shell_backend.h"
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
    window.show();
    surface->forceActiveFocus();
    QTimer::singleShot(0, &window, &Browser_window::activate_input);

    QObject::connect(surface, &VNM_TerminalSurface::backend_error, surface,
        [](VNM_TerminalSurface::Backend_error_code, const QString& message) {
            qDebug().noquote() << message;
        });
    std::unique_ptr<Browser_transport> transport;
    if (application.arguments().contains(QStringLiteral("--browser-shell"))) {
        const auto result = surface->start_transport_terminal(std::make_unique<Browser_shell_backend>());
        if (!result.accepted) {
            qDebug() << "Browser shell attachment failed.";
        }
    } else {
        const auto location = emscripten::val::global("location");
        QUrl endpoint(QString::fromStdString(location["href"].as<std::string>()));
        const QString token = endpoint.fragment();
        endpoint.setScheme(endpoint.scheme() == QStringLiteral("https")
            ? QStringLiteral("wss") : QStringLiteral("ws"));
        endpoint.setPath(QStringLiteral("/terminal"));
        endpoint.setQuery(QString{});
        endpoint.setFragment(QString{});

        transport = std::make_unique<Browser_transport>();
        QObject::connect(transport.get(), &Browser_transport::authenticated, surface, [&] {
            const auto result = surface->start_transport_terminal(std::move(transport));
            if (!result.accepted) {
                qDebug() << "Remote terminal attachment failed.";
            }
        });
        QObject::connect(transport.get(), &Browser_transport::connection_failed, surface,
            [](const QString& message) { qDebug().noquote() << message; });
        transport->connect_to_server(endpoint, token);
    }
    return application.exec();
}
