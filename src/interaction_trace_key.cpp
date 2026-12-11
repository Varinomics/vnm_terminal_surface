#include "vnm_terminal/internal/interaction_trace.h"

#include <QKeyEvent>
#include <QStringList>

namespace vnm_terminal::internal {
namespace {

QString key_name(int key)
{
    switch (key) {
        case Qt::Key_Escape:    return QStringLiteral("Escape");
        case Qt::Key_Tab:       return QStringLiteral("Tab");
        case Qt::Key_Backtab:   return QStringLiteral("Backtab");
        case Qt::Key_Backspace: return QStringLiteral("Backspace");
        case Qt::Key_Return:    return QStringLiteral("Return");
        case Qt::Key_Enter:     return QStringLiteral("Enter");
        case Qt::Key_Insert:    return QStringLiteral("Insert");
        case Qt::Key_Delete:    return QStringLiteral("Delete");
        case Qt::Key_Home:      return QStringLiteral("Home");
        case Qt::Key_End:       return QStringLiteral("End");
        case Qt::Key_Left:      return QStringLiteral("Left");
        case Qt::Key_Up:        return QStringLiteral("Up");
        case Qt::Key_Right:     return QStringLiteral("Right");
        case Qt::Key_Down:      return QStringLiteral("Down");
        case Qt::Key_PageUp:    return QStringLiteral("PageUp");
        case Qt::Key_PageDown:  return QStringLiteral("PageDown");
        case Qt::Key_Control:   return QStringLiteral("Control");
        case Qt::Key_Shift:     return QStringLiteral("Shift");
        case Qt::Key_Alt:       return QStringLiteral("Alt");
        case Qt::Key_Meta:      return QStringLiteral("Meta");
        case Qt::Key_AltGr:     return QStringLiteral("AltGr");
        default:
            if (key >= Qt::Key_F1 && key <= Qt::Key_F35) {
                return QStringLiteral("F%1").arg(key - Qt::Key_F1 + 1);
            }
            return {};
    }
}

QString modifier_names(Qt::KeyboardModifiers modifiers)
{
    QStringList names;
    if (modifiers.testFlag(Qt::ShiftModifier))   { names.push_back(QStringLiteral("Shift"));   }
    if (modifiers.testFlag(Qt::ControlModifier)) { names.push_back(QStringLiteral("Control")); }
    if (modifiers.testFlag(Qt::AltModifier))     { names.push_back(QStringLiteral("Alt"));     }
    if (modifiers.testFlag(Qt::MetaModifier))    { names.push_back(QStringLiteral("Meta"));    }
    return names.isEmpty() ? QStringLiteral("none") : names.join(QLatin1Char('+'));
}


} // namespace

QString interaction_trace_key_summary(const QKeyEvent& event)
{
    const QString name = key_name(event.key());
    if (!name.isEmpty()) {
        return QStringLiteral("kind=control name=%1 modifiers=%2 autorepeat=%3")
            .arg(name, modifier_names(event.modifiers()))
            .arg(event.isAutoRepeat());
    }

    return QStringLiteral("kind=printable text_units=%1 autorepeat=%2")
        .arg(event.text().size())
        .arg(event.isAutoRepeat());
}

} // namespace vnm_terminal::internal
