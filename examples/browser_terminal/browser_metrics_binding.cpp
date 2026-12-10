#include "browser_metrics.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QPointer>
#include <emscripten.h>
#include <emscripten/version.h>

namespace {

QPointer<Browser_metrics> active_metrics;
QByteArray serialized_snapshot;

}

extern "C" EMSCRIPTEN_KEEPALIVE const char* vnm_browser_metrics_snapshot()
{
    if (active_metrics.isNull()) {
        return nullptr;
    }
    QJsonObject snapshot = active_metrics->snapshot();
    QJsonObject runtime = snapshot.value(QStringLiteral("runtime")).toObject();
    runtime.insert(QStringLiteral("emscripten_version"), QStringLiteral("%1.%2.%3")
        .arg(__EMSCRIPTEN_major__).arg(__EMSCRIPTEN_minor__).arg(__EMSCRIPTEN_tiny__));
    snapshot.insert(QStringLiteral("runtime"), runtime);
    serialized_snapshot = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
    return serialized_snapshot.constData();
}

EM_JS(void, install_browser_metrics_api, (), {
    let baseline = null;
    let visibility_changes = 0;
    let hidden_seen = document.visibilityState !== "visible";
    document.addEventListener("visibilitychange", () => {
        ++visibility_changes;
        hidden_seen ||= document.visibilityState !== "visible";
    });
    const snapshot = () => {
        const pointer = _vnm_browser_metrics_snapshot();
        if (!pointer) throw new Error("Browser metrics collector is unavailable");
        const report = JSON.parse(UTF8ToString(pointer));
        report.browser = {
            user_agent: navigator.userAgent,
            cross_origin_isolated: globalThis.crossOriginIsolated === true,
            device_pixel_ratio: globalThis.devicePixelRatio,
            visibility_state: document.visibilityState,
            visibility_changes: String(visibility_changes),
            hidden_seen,
            logical_processors: navigator.hardwareConcurrency ?? null,
            wasm_heap_bytes: String(HEAPU8.byteLength),
            process_cpu: null,
            process_memory: null,
            process_resources_unavailable_reason: "requires_external_browser_process_measurement",
        };
        return report;
    };
    globalThis.vnm_terminal_benchmark = Object.freeze({
        snapshot,
        begin() {
            baseline = snapshot();
            return baseline;
        },
        download() {
            const capture = {
                schema: "vnm_terminal_browser_capture_v1",
                baseline,
                sample: snapshot(),
                benchmark_result: "unverified",
            };
            const blob = new Blob([JSON.stringify(capture, null, 2)], {type: "application/json"});
            const url = URL.createObjectURL(blob);
            const link = document.createElement("a");
            link.href = url;
            link.download = "browser-metrics.json";
            link.click();
            setTimeout(() => URL.revokeObjectURL(url), 0);
            return capture;
        },
    });
});

void install_browser_metrics_binding(Browser_metrics& metrics)
{
    Q_ASSERT(active_metrics.isNull());
    active_metrics = &metrics;
    install_browser_metrics_api();
}
