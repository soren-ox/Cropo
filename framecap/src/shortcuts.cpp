#include "shortcuts.h"
namespace {
QKeySequence canonical(QKeySequence sequence) {
    if (sequence.count() != 1) {
        return sequence;
    }
    auto key = sequence[0].key();
    auto mods = sequence[0].keyboardModifiers() & ~Qt::KeypadModifier;
    if (key == Qt::Key_Enter) {
        key = Qt::Key_Return;
    }
    if (key == Qt::Key_Plus) {
        mods &= ~Qt::ShiftModifier;
    }
    return QKeySequence(QKeyCombination(mods, key));
}
} // namespace

Shortcuts &Shortcuts::instance() {
    static Shortcuts value;
    return value;
}
const QList<KeyAction> &Shortcuts::actions() {
    // Scopes: selection=1, annotation=2, pin=4, recording=8, text=16.
    static const QList<KeyAction> list = {
        {"capture", QStringLiteral("全局截图 / 停止录屏"), QStringLiteral("全局"), "Ctrl+Shift+A",
         31},
        {"history", QStringLiteral("打开截图历史"), QStringLiteral("全局"), "Ctrl+Shift+H", 31},
        {"copy", QStringLiteral("复制图片 / 未选区时取色"), QStringLiteral("截图与标注"), "Ctrl+C",
         7},
        {"save", QStringLiteral("保存 PNG"), QStringLiteral("截图与标注"), "Ctrl+S", 3},
        {"pin", QStringLiteral("截图转贴图 / 完成编辑"), QStringLiteral("截图与标注"), "Ctrl+T", 3},
        {"ocr", QStringLiteral("识别文字"), QStringLiteral("截图与标注"), "Ctrl+Shift+O", 7},
        {"undo", QStringLiteral("撤销"), QStringLiteral("截图与标注"), "Ctrl+Z", 3},
        {"redo", QStringLiteral("重做"), QStringLiteral("截图与标注"), "Ctrl+Shift+Z", 3},
        {"redoAlternate", QStringLiteral("重做（备用）"), QStringLiteral("截图与标注"), "Ctrl+Y",
         3},
        {"delete", QStringLiteral("删除标注 / 清空选区"), QStringLiteral("截图与标注"), "Delete",
         3},
        {"deleteAlternate", QStringLiteral("删除（备用）"), QStringLiteral("截图与标注"),
         "Backspace", 3},
        {"confirm", QStringLiteral("复制 / 确认 / 完成"), QStringLiteral("截图与标注"), "Return",
         3},
        {"cancel", QStringLiteral("取消 / 关闭 / 停止录屏"), QStringLiteral("截图与标注"), "Esc",
         31},
        {"all", QStringLiteral("选择整个桌面"), QStringLiteral("选区"), "Ctrl+A", 1},
        {"next", QStringLiteral("切换自动选区层级"), QStringLiteral("选区"), "Tab", 1},
        {"left", QStringLiteral("选区向左"), QStringLiteral("选区"), "Left", 1},
        {"right", QStringLiteral("选区向右"), QStringLiteral("选区"), "Right", 1},
        {"up", QStringLiteral("选区向上"), QStringLiteral("选区"), "Up", 1},
        {"down", QStringLiteral("选区向下"), QStringLiteral("选区"), "Down", 1},
        {"select", QStringLiteral("选择 / 移动标注"), QStringLiteral("标注工具"), "V", 3},
        {"rectangle", QStringLiteral("矩形"), QStringLiteral("标注工具"), "R", 3},
        {"ellipse", QStringLiteral("椭圆"), QStringLiteral("标注工具"), "O", 3},
        {"arrow", QStringLiteral("箭头"), QStringLiteral("标注工具"), "A", 3},
        {"pen", QStringLiteral("画笔"), QStringLiteral("标注工具"), "P", 3},
        {"text", QStringLiteral("文字"), QStringLiteral("标注工具"), "T", 3},
        {"textCommit", QStringLiteral("完成文字输入"), QStringLiteral("文字输入"), "Ctrl+Return",
         16},
        {"edit", QStringLiteral("编辑贴图标注"), QStringLiteral("贴图"), "Ctrl+E", 4},
        {"top", QStringLiteral("切换置顶"), QStringLiteral("贴图"), "Ctrl+T", 4},
        {"through", QStringLiteral("鼠标穿透"), QStringLiteral("贴图"), "Ctrl+I", 4},
        {"closePin", QStringLiteral("关闭贴图（备用）"), QStringLiteral("贴图"), "Delete", 4},
        {"zoomIn", QStringLiteral("放大"), QStringLiteral("贴图"), "+", 4},
        {"zoomOut", QStringLiteral("缩小"), QStringLiteral("贴图"), "-", 4},
        {"zoomReset", QStringLiteral("原始像素 100%"), QStringLiteral("贴图"), "0", 4},
        {"opacityUp", QStringLiteral("提高不透明度"), QStringLiteral("贴图"), "Alt+Up", 4},
        {"opacityDown", QStringLiteral("降低不透明度"), QStringLiteral("贴图"), "Alt+Down", 4},
        {"opacityReset", QStringLiteral("恢复不透明 100%"), QStringLiteral("贴图"), "Alt+0", 4}};
    return list;
}
QKeySequence Shortcuts::key(const QString &id) const {
    if (keys_.contains(id)) {
        return canonical(keys_[id]);
    }
    for (const auto &a : actions()) {
        if (a.id == id) {
            return QKeySequence(a.fallback, QKeySequence::PortableText);
        }
    }
    return {};
}
QString Shortcuts::hint(const QString &id) const {
    return key(id).toString(QKeySequence::NativeText);
}
bool Shortcuts::matches(const QString &id, const QKeyEvent *event) const {
    int k = event->key();
    if (k == Qt::Key_Enter) {
        k = Qt::Key_Return;
    }
    auto mods = event->modifiers() & ~Qt::KeypadModifier;
    // '+' requires Shift on common keyboards; its glyph already carries that.
    if (k == Qt::Key_Plus) {
        mods &= ~Qt::ShiftModifier;
    }
    return !key(id).isEmpty() && key(id) == QKeySequence(QKeyCombination(mods, Qt::Key(k)));
}
void Shortcuts::load(QSettings &s) {
    keys_.clear();
    for (const auto &a : actions()) {
        if (s.contains("shortcuts/" + a.id)) {
            keys_[a.id] =
                QKeySequence(s.value("shortcuts/" + a.id).toString(), QKeySequence::PortableText);
        }
    }
    keys_["capture"] =
        QKeySequence(s.value("hotkey", "Ctrl+Shift+A").toString(), QKeySequence::PortableText);
    // Legacy bindings take precedence over the new default, including Shift+Ctrl
    // combinations that are implicitly reserved by selection movement keys.
    QString error;
    if (!keys_.contains("history") && !validate(keys_, &error)) {
        keys_["history"] = QKeySequence();
    }
    emit changed();
}
bool Shortcuts::validate(const QMap<QString, QKeySequence> &keys, QString *error,
                         QString *badId) const {
    if (badId) {
        badId->clear();
    }
    // Pair checks run in ID order. Highlight the edited binding even when
    // the unchanged binding is the one that encounters the conflict.
    auto reject = [&](const KeyAction &action, const KeyAction *other = nullptr) {
        if (badId) {
            const auto changed = [&](const QString &id) {
                return keys.contains(id) && canonical(keys.value(id)) != key(id);
            };
            *badId = other && !changed(action.id) && changed(other->id) ? other->id : action.id;
        }
        return false;
    };
    for (const auto &a : actions()) {
        const auto k = canonical(keys.value(a.id, key(a.id)));
        if (a.id == "history" && k.isEmpty()) {
            continue;
        }
        if (k.count() != 1 || k[0].key() == Qt::Key_unknown || k[0].key() == 0) {
            *error = QStringLiteral("请为「%1」设置一个有效按键组合。").arg(a.label);
            return reject(a);
        }
        if (a.id == "left" || a.id == "right" || a.id == "up" || a.id == "down") {
            if (k[0].keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
                *error = QStringLiteral("选区方向按键请保留 Ctrl 和 Shift，供加速与调整尺寸使用。");
                return reject(a);
            }
            for (const auto &b : actions()) {
                if (a.id != b.id && (a.scope & b.scope)) {
                    for (const auto mods :
                         {Qt::KeyboardModifiers(Qt::ControlModifier),
                          Qt::KeyboardModifiers(Qt::ShiftModifier),
                          Qt::KeyboardModifiers(Qt::ControlModifier | Qt::ShiftModifier)}) {
                        if (QKeySequence(
                                QKeyCombination(k[0].keyboardModifiers() | mods, k[0].key())) ==
                            canonical(keys.value(b.id, key(b.id)))) {
                            *error = QStringLiteral("「%1」的加速 / 尺寸组合与「%2」冲突。")
                                         .arg(a.label, b.label);
                            return reject(a, &b);
                        }
                    }
                }
            }
        }
        if (k == QKeySequence("Alt+F4") || k == QKeySequence("Meta+L")) {
            *error = QStringLiteral("「%1」使用了系统保留组合。").arg(a.label);
            return reject(a);
        }
        for (const auto &b : actions()) {
            if (b.id < a.id && (a.scope & b.scope) && k == canonical(keys.value(b.id, key(b.id)))) {
                *error = QStringLiteral("「%1」与「%2」冲突。").arg(a.label, b.label);
                return reject(a, &b);
            }
        }
    }
    return true;
}
void Shortcuts::apply(const QMap<QString, QKeySequence> &keys, QSettings &settings) {
    keys_ = keys;
    for (auto it = keys.begin(); it != keys.end(); ++it) {
        settings.setValue("shortcuts/" + it.key(), it.value().toString(QKeySequence::PortableText));
    }
    settings.sync();
    emit changed();
}
