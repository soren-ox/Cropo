#include "appearance_internal.h"
#include <QApplication>
#include <QFontDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QSettings>
#include <windows.h>
#include <dwmapi.h>

namespace {
Appearance::Options preferences;
Appearance::Options systemPreferences;
bool systemPreferencesReady = false;
} // namespace

using Appearance::Detail::nativeBackdrop;

Appearance::Options Appearance::options() {
    if (!systemPreferencesReady) {
        refreshSystemOptions();
    }
    auto value = preferences;
    value.reducedMotion |= systemPreferences.reducedMotion;
    value.highContrast |= systemPreferences.highContrast;
    value.reducedTransparency |= systemPreferences.reducedTransparency;
    value.reducedMotion |= value.motion <= 0;
    value.reducedTransparency |= value.transparency <= 0;
    if (value.reducedMotion) {
        value.motion = 0;
    }
    if (value.reducedTransparency || value.highContrast) {
        value.transparency = 0;
    }
    return value;
}
void Appearance::refreshSystemOptions() {
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    HIGHCONTRASTW contrast{sizeof(HIGHCONTRASTW), 0, nullptr};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
    QSettings system(
        "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        QSettings::NativeFormat);
    systemPreferences = {!animations, bool(!system.value("EnableTransparency", 1).toBool()),
                         bool(contrast.dwFlags & HCF_HIGHCONTRASTON)};
    systemPreferencesReady = true;
}
void Appearance::setOptions(Options value) {
    value.motion = std::clamp(value.motion, 0., 1.);
    value.transparency = std::clamp(value.transparency, 0., 1.);
    const auto before = options();
    preferences = value;
    const auto after = options();
    if (before.motion == after.motion && before.transparency == after.transparency &&
        before.highContrast == after.highContrast) return;
    const bool changeMode = (before.transparency > 0) != (after.transparency > 0);
    for (auto *w : QApplication::topLevelWidgets()) {
        if (w->property("nativeSurface").toBool()) {
            if (changeMode) nativeBackdrop(w);
            if (w->isVisible()) w->update();
        }
    }
}

QString Appearance::styleSheet() {
    static const int geist = QFontDatabase::addApplicationFont(":/resources/Geist.ttf");
    Q_UNUSED(geist);

    return QStringLiteral(
               "QWidget{color:%2;font-family:'Geist','Microsoft YaHei UI';font-size:13px;}"
               "QLabel{background:transparent;border:0;}"
               "QWidget#alpinePanel "
               "QPushButton#brand{font-size:23px;font-weight:700;padding:0;}"
               "QLabel[look=hero]{font-size:31px;font-weight:700;color:%2;}"
               "QLabel[look=title]{font-size:22px;font-weight:700;color:%2;}"
               "QLabel[look=section]{font-size:14px;font-weight:700;color:%2;}"
               "QLabel[look=secondaryText]{font-size:12px;color:%3;}"
               "QWidget#alpinePanel QLineEdit{background:rgba(20,20,28,19);border:0;"
               "border-radius:14px;font:600 13px 'Geist';color:%2;padding:0 5px;}"
               "QWidget#alpinePanel QLineEdit:focus{background:rgba(0,110,245,42);}"
               "QWidget#alpinePanel[smokedGlass=true] QLineEdit{background:rgba(10,10,14,105);"
               "color:#f5f5f7;}"
               "QWidget#alpinePanel[smokedGlass=true] QLineEdit:focus{background:#184a75;}"
               "QWidget#alpinePanel QPushButton{font-size:14px;font-weight:500;}"
               "QWidget#alpinePanel QPushButton#customizeShortcuts{font-size:13px;font-weight:400;}"
               "QComboBox QAbstractItemView::item{min-height:30px;padding:2px 9px;}"
               "QFrame#optionsGroup{background:%17;border:1px solid "
               "transparent;border-radius:16px;}"
               "QWidget#shortcutSettings QKeySequenceEdit QLineEdit{font:600 13px "
               "'Geist';border-radius:10px;}"
               "QScrollArea#bindingScroll{background:%17;border:1px solid "
               "transparent;border-radius:16px;}"
               "QWidget#bindingContent{background:transparent;border:0;}"
               "QFrame[look=bindingRow]:hover{background:%18;border-radius:10px;}"
               "QScrollBar:vertical{width:8px;background:transparent;margin:5px 1px;}"
               "QScrollBar::handle:vertical{background:%5;border-radius:3px;min-height:24px;}"
               "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
               "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;"
               "}"
               "QToolButton,QPushButton{background:transparent;border:1px solid "
               "transparent;border-radius:%1px;}"
               "QPushButton{padding:0 18px;} QToolButton{padding:0;}"
               "QToolButton:hover,QPushButton:hover{background:%6;}"
               "QToolButton:checked,QPushButton#capture{color:%2;background:%7;border-"
               "color:%7;}"
               "QToolButton:focus,QPushButton:focus,QComboBox:focus,QKeySequenceEdit:focus{border:"
               "1px solid %8;}"
               "QToolButton:disabled,QPushButton:disabled{color:%9;background:transparent;}"
               "QPushButton#capture{font-weight:600;} QPushButton#secondary{background:%6;}"
               "QKeySequenceEdit,QLineEdit,QComboBox,QSpinBox{background:%10;border:1px solid "
               "%11;border-radius:%1px;padding:0 10px;}"
               "QKeySequenceEdit{background:transparent;border:0;padding:0;}"
               "QKeySequenceEdit QLineEdit{background:%10;border:1px solid "
               "%11;border-radius:%1px;padding:0 10px;}"
               "QKeySequenceEdit QLineEdit:focus,QLineEdit:focus{border-color:%8;background:white;}"
               "QComboBox{padding-right:7px;} QComboBox::drop-down{border:0;width:20px;} "
               "QComboBox::down-arrow{image:none;width:0;height:0;border:0;}"
               "QComboBox QAbstractItemView{background:%4;border:1px solid "
               "%12;selection-background-color:%7;outline:0;padding:4px;}"
               "SurfaceMenu{background:transparent;border:0;padding:7px 8px;}"
               "SurfaceMenu::item{padding:10px 21px;border-radius:%1px;} "
               "SurfaceMenu::item:selected{background:transparent;color:%7;}"
               "SurfaceMenu::item:disabled{color:%13;} "
               "SurfaceMenu::separator{height:1px;background:%14;margin:4px 9px;}"
               "QToolTip{color:%2;background:%4;border:1px solid %12;padding:6px;}"
               "QFileDialog,QMessageBox{background:qlineargradient(x1:0,y1:0,x2:.85,y2:1,stop:0 "
               "#FAFAFB,stop:.56 %15,stop:1 #EAEAEC);}"
               "QFileDialog "
               "QAbstractItemView{border-radius:12px;background:rgba(255,255,255,179);border:1px "
               "solid "
               "transparent;selection-background-color:#CBE4FF;selection-color:%2;"
               "padding:5px;}"
               "QFileDialog QHeaderView::section{background:#EFF6FE;border:0;padding:6px;}"
               "QFileDialog QLineEdit,QFileDialog QComboBox{min-height:30px;}"
               "QFileDialog QToolButton{border-radius:12px;min-height:26px;}"
               "QFileDialog QPushButton:default,QMessageBox "
               "QPushButton:default{background:%7;color:%2;}"
               "QFileDialog QPushButton,QMessageBox "
               "QPushButton{min-height:30px;background:%4;border:1px solid %12;}"
               "QFileDialog QPushButton:hover,QMessageBox QPushButton:hover{background:%16;}"
               // Custom-painted buttons own every visual state. A stylesheet base
               // left underneath a scaled face looks like a stationary cut-out frame.
               "QPushButton[customPaint=\"true\"],QToolButton[customPaint=\"true\"],QPushButton#"
               "capture[customPaint=\"true\"],QPushButton#secondary[customPaint=\"true\"]{"
               "background:transparent;border:0;}")
        .arg(controlRadius)
        .arg(QLatin1StringView(Appearance::Design::ink),
             QLatin1StringView(Appearance::Design::secondaryInk),
             QLatin1StringView(Appearance::Design::controlPanel),
             QLatin1StringView(Appearance::Design::scrollThumb),
             QLatin1StringView(Appearance::Design::controlHover),
             QLatin1StringView(Appearance::Design::accent),
             QLatin1StringView(Appearance::Design::focus),
             QLatin1StringView(Appearance::Design::disabledButtonInk),
             QLatin1StringView(Appearance::Design::inputFace),
             QLatin1StringView(Appearance::Design::inputEdge),
             QLatin1StringView(Appearance::Design::outline),
             QLatin1StringView(Appearance::Design::disabledMenuInk),
             QLatin1StringView(Appearance::Design::separator),
             QLatin1StringView(Appearance::Design::panel),
             QLatin1StringView(Appearance::Design::rowHover),
             QLatin1StringView(Appearance::Design::listFace),
             QLatin1StringView(Appearance::Design::listHover));
}
void Appearance::roundWindow(QWidget *w) {
    const bool custom = w->testAttribute(Qt::WA_TranslucentBackground);
    const int preference = custom ? 1 : 2;
    const auto handle = reinterpret_cast<HWND>(w->winId());
    DwmSetWindowAttribute(handle, 33, &preference, sizeof(preference));
    const BOOL immediate = TRUE;
    DwmSetWindowAttribute(handle, DWMWA_TRANSITIONS_FORCEDISABLED, &immediate, sizeof(immediate));
    if (custom) {
        const COLORREF none = 0xfffffffe;
        DwmSetWindowAttribute(handle, 34, &none, sizeof(none));
    }
}
void Appearance::polish(QWidget *w) {
    w->setStyleSheet(styleSheet());
    Detail::installHintFilter();
}
QIcon Appearance::icon(const QString &name, QColor color) {
    const auto key = QStringLiteral("cropo-icon/%1/%2").arg(name).arg(color.rgba());
    QPixmap image;
    if (QPixmapCache::find(key, &image)) return QIcon(image);
    image = QPixmap(48, 48);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.scale(2, 2);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (name == "settings") {
        for (int i : {0, 1, 2}) {
            const int y = 5 + 7 * i;
            const int x = i == 1 ? 15 : 9;
            p.drawLine(3, y, x - 3, y);
            p.drawLine(x + 3, y, 21, y);
            p.drawEllipse(QPointF(x, y), 2.45, 2.45);
        }
    } else if (name == "grid") {
        for (int x : {4, 13}) {
            for (int y : {4, 13}) {
                p.drawRoundedRect(QRectF(x, y, 7, 7), 1.8, 1.8);
            }
        }
    } else if (name == "list") {
        for (int y : {6, 12, 18}) {
            p.drawPoint(4, y);
            p.drawLine(9, y, 20, y);
        }
    } else if (name == "minus") {
        p.drawLine(5, 12, 19, 12);
    } else if (name == "plus") {
        p.drawLine(5, 12, 19, 12);
        p.drawLine(12, 5, 12, 19);
    } else if (name == "more") {
        p.setBrush(color);
        for (int x : {5, 12, 19}) {
            p.drawEllipse(QPointF(x, 12), 0.8, 0.8);
        }
    } else if (name == "stop") {
        p.setBrush(color);
        p.drawRoundedRect(QRectF(6, 6, 12, 12), 2.5, 2.5);
    } else if (name == "rectangle") {
        p.drawRoundedRect(QRectF(4, 5, 16, 14), 2, 2);
    } else if (name == "ellipse") {
        p.drawEllipse(QRectF(4, 4, 16, 16));
    } else if (name == "arrow") {
        p.drawLine(4, 19, 19, 4);
        p.drawLine(10, 4, 19, 4);
        p.drawLine(19, 4, 19, 13);
    } else if (name == "pen") {
        p.drawLine(5, 18, 16, 5);
        p.drawLine(16, 5, 19, 8);
        p.drawLine(19, 8, 8, 21);
        p.drawLine(5, 18, 4, 22);
        p.drawLine(4, 22, 8, 21);
    } else if (name == "text") {
        p.drawLine(5, 5, 19, 5);
        p.drawLine(12, 5, 12, 20);
        p.drawLine(8, 20, 16, 20);
    } else if (name == "translate") {
        // Interlocking language tiles. Leave the shared corner transparent.
        QPainterPath tile;
        tile.moveTo(10, 10);
        tile.lineTo(10, 4);
        tile.quadTo(10, 2, 12, 2);
        tile.lineTo(20, 2);
        tile.quadTo(22, 2, 22, 4);
        tile.lineTo(22, 12);
        tile.quadTo(22, 14, 20, 14);
        tile.lineTo(14, 14);
        p.drawPath(tile);
        p.drawRoundedRect(QRectF(2, 10, 12, 12), 2.1, 2.1);
        p.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF{{13.7, 10.1}, {16.3, 4.85}, {18.9, 10.1}});
        p.drawLine(QPointF(14.8, 8.4), QPointF(17.9, 8.4));
        p.drawLine(QPointF(7.65, 12.55), QPointF(8.15, 13.65));
        p.drawLine(QPointF(4.95, 14), QPointF(11.05, 14));
        QPainterPath glyph;
        glyph.moveTo(9.85, 14.1);
        glyph.quadTo(9.1, 17.6, 5.3, 19.1);
        glyph.moveTo(6.35, 15.3);
        glyph.quadTo(7.8, 18.1, 10.7, 19.1);
        p.drawPath(glyph);
    } else if (name == "ocr") {
        p.drawLine(3, 8, 3, 3);
        p.drawLine(3, 3, 8, 3);
        p.drawLine(16, 3, 21, 3);
        p.drawLine(21, 3, 21, 8);
        p.drawLine(3, 16, 3, 21);
        p.drawLine(3, 21, 8, 21);
        p.drawLine(16, 21, 21, 21);
        p.drawLine(21, 21, 21, 16);
        p.drawLine(8, 8, 16, 8);
        p.drawLine(12, 8, 12, 17);
        p.drawLine(9, 17, 15, 17);
    } else if (name == "undo" || name == "redo") {
        if (name == "redo") {
            p.translate(24, 0);
            p.scale(-1, 1);
        }
        p.drawArc(QRectF(5, 7, 14, 12), -50 * 16, 225 * 16);
        p.drawLine(4, 5, 4, 11);
        p.drawLine(4, 11, 10, 11);
    } else if (name == "save") {
        p.drawRoundedRect(QRectF(5, 14, 14, 7), 2, 2);
        p.drawLine(12, 3, 12, 16);
        p.drawLine(8, 12, 12, 16);
        p.drawLine(12, 16, 16, 12);
    } else if (name == "pin") {
        p.drawLine(7, 4, 17, 4);
        p.drawLine(8, 4, 8, 11);
        p.drawLine(16, 4, 16, 11);
        p.drawLine(8, 11, 5, 15);
        p.drawLine(5, 15, 19, 15);
        p.drawLine(19, 15, 16, 11);
        p.drawLine(12, 15, 12, 22);
    } else if (name == "moon") {
        QPainterPath moon;
        moon.moveTo(10, 3);
        moon.cubicTo(5.9, 3.9, 3, 7.5, 3, 12);
        moon.cubicTo(3, 17, 7, 21, 12, 21);
        moon.cubicTo(16.5, 21, 20.1, 18.1, 21, 14);
        moon.cubicTo(13.5, 16.6, 7.4, 10.5, 10, 3);
        p.drawPath(moon);
    } else if (name == "sun") {
        p.translate(12, 12);
        p.drawEllipse(QPointF(), 4.4, 4.4);
        for (int i = 0; i < 8; ++i) {
            p.drawLine(QPointF(0, -7.4), QPointF(0, -10));
            p.rotate(45);
        }
    } else if (name == "close") {
        p.drawLine(6, 6, 18, 18);
        p.drawLine(18, 6, 6, 18);
    } else if (name == "check") {
        p.drawLine(4, 12, 10, 18);
        p.drawLine(10, 18, 20, 6);
    } else if (name == "capture") {
        p.drawLines(QList<QLineF>{QLineF(3, 8, 3, 3), QLineF(3, 3, 8, 3), QLineF(16, 3, 21, 3),
                                  QLineF(21, 3, 21, 8), QLineF(3, 16, 3, 21), QLineF(3, 21, 8, 21),
                                  QLineF(16, 21, 21, 21), QLineF(21, 21, 21, 16)});
    } else if (name == "paste") {
        p.drawRoundedRect(QRectF(5, 6, 14, 15), 2, 2);
        p.drawRoundedRect(QRectF(9, 3, 6, 5), 1.5, 1.5);
        p.drawLines(QList<QLineF>{QLineF(9, 14, 11, 16), QLineF(11, 16, 15, 12)});
    } else if (name == "record") {
        p.drawEllipse(QRectF(4, 4, 16, 16));
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(9, 9, 6, 6));
    } else if (name == "history") {
        // A stack of captures. Leave the gaps transparent over a moving lens.
        p.drawLine(QPointF(6, 3.5), QPointF(18, 3.5));
        p.drawRoundedRect(QRectF(2.75, 6.75, 18.5, 14), 3.5, 3.5);
        QPainterPath ridge;
        ridge.moveTo(3.25, 18.1);
        ridge.lineTo(6.5, 15);
        ridge.quadTo(7.5, 14, 8.6, 15);
        ridge.lineTo(10, 16.25);
        ridge.lineTo(14.1, 12.2);
        ridge.quadTo(15.4, 10.9, 16.75, 12.2);
        ridge.lineTo(21, 16.5);
        p.drawPath(ridge);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(8, 11), 1.35, 1.35);
    } else if (name == "keyboard") {
        p.drawRoundedRect(QRectF(3, 6, 18, 12), 2, 2);
        p.drawPoints(QList<QPoint>{QPoint(7, 10), QPoint(12, 10), QPoint(17, 10)});
        p.drawLine(8, 14, 16, 14);
    } else if (name == "corners") {
        p.drawRoundedRect(QRectF(4, 4, 16, 16), 6, 6);
    } else {
        QPainterPath path;
        path.moveTo(5, 3);
        path.lineTo(18, 13);
        path.lineTo(12, 14);
        path.lineTo(9, 20);
        path.closeSubpath();
        p.drawPath(path);
    }
    p.end();
    QPixmapCache::insert(key, image);
    return QIcon(image);
}
