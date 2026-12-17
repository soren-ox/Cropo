#pragma once
#include <QAction>
#include <QCursor>
#include <QMenu>
#include <QVariant>

namespace Appearance {
// Record the trigger in global logical coordinates before the new surface
// is shown. Only retain the rectangle, as the menu may be transient.
inline QRect growthSource(QObject *trigger) {
    if (auto *button = qobject_cast<QWidget *>(trigger)) {
        return {button->mapToGlobal(QPoint()), button->size()};
    }
    if (auto *action = qobject_cast<QAction *>(trigger)) {
        for (auto *object : action->associatedObjects()) {
            if (auto *menu = qobject_cast<QMenu *>(object)) {
                const QRect row = menu->actionGeometry(action);
                if (row.isValid()) {
                    return {menu->mapToGlobal(row.topLeft()), row.size()};
                }
            }
        }
        return {QCursor::pos(), QSize(1, 1)};
    }
    return {};
}
} // namespace Appearance
