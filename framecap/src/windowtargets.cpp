#include "core.h"
#include <dwmapi.h>
#include <algorithm>

namespace {
QRect windowBounds(HWND window) {
    RECT r{};
    if (GetAncestor(window, GA_ROOT) == window &&
        SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        return {r.left, r.top, r.right - r.left, r.bottom - r.top};
    }
    if (!GetWindowRect(window, &r)) {
        return {};
    }
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}
struct Snapshot {
    QList<WindowTarget> targets;
    QRect desktop;
    HWND root = nullptr;
    QRect rootBounds;
    int roots = 0;
};
} // namespace
QList<WindowTarget> snapshotWindowTargets(const QRect &desktop) {
    Snapshot state;
    state.desktop = desktop;
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto &s = *reinterpret_cast<Snapshot *>(data);
            if (++s.roots > 512 || s.targets.size() >= 4096) {
                return FALSE;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (pid == GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window)) {
                return TRUE;
            }
            DWORD cloaked = 0;
            DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (cloaked) {
                return TRUE;
            }
            wchar_t cls[128]{};
            GetClassNameW(window, cls, 128);
            const QString name = QString::fromWCharArray(cls);
            if (name == "Progman" || name == "WorkerW") {
                return TRUE;
            }
            auto bounds = windowBounds(window).intersected(s.desktop);
            if (bounds.isEmpty()) {
                return TRUE;
            }
            s.root = window;
            s.rootBounds = bounds;
            s.targets.append({bounds, reinterpret_cast<quintptr>(window), false});
            EnumChildWindows(
                window,
                [](HWND child, LPARAM value) -> BOOL {
                    auto &s = *reinterpret_cast<Snapshot *>(value);
                    if (s.targets.size() >= 4096) {
                        return FALSE;
                    }
                    if (!IsWindowVisible(child)) {
                        return TRUE;
                    }
                    auto bounds = windowBounds(child).intersected(s.rootBounds);
                    // Clip through every HWND ancestor: scroll containers may hide most of a
                    // control.
                    for (HWND p = GetParent(child); p && p != s.root && !bounds.isEmpty();
                         p = GetParent(p)) {
                        bounds = bounds.intersected(windowBounds(p));
                    }
                    if (bounds.width() < 3 || bounds.height() < 3 || bounds == s.rootBounds) {
                        return TRUE;
                    }
                    s.targets.append({bounds, reinterpret_cast<quintptr>(s.root), true});
                    return TRUE;
                },
                data);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&state));
    return state.targets;
}
QList<QRect> targetCandidates(const QList<WindowTarget> &targets, QPoint point,
                              const QRect &desktop) {
    quintptr root = 0;
    QRect top;
    for (const auto &t : targets) {
        if (!t.child && t.bounds.intersected(desktop).contains(point)) {
            root = t.root;
            top = t.bounds.intersected(desktop);
            break;
        }
    }
    if (!root || top.isEmpty()) {
        return {};
    }
    QList<QRect> result;
    for (const auto &t : targets) {
        if (t.root == root && t.child) {
            const auto r = t.bounds.intersected(top);
            if (r.contains(point) && !result.contains(r)) {
                result.append(r);
            }
        }
    }
    std::stable_sort(result.begin(), result.end(), [](QRect a, QRect b) {
        return qint64(a.width()) * a.height() < qint64(b.width()) * b.height();
    });
    if (!result.contains(top)) {
        result.append(top);
    }
    return result;
}
