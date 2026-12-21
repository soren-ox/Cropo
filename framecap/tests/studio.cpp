#include "controller.h"
#include "appearance_shadow.h"
#include "capturestudy.h"
#include <QtTest>
#include <QPainter>
#include <QTemporaryDir>
#include <QSettings>
#include <QApplication>
#include <QLabel>
#include <QScreen>
#include <QMouseEvent>
#include <QScrollArea>
#include <QCheckBox>
#include "liquidcontrols.h"
#include <QPainterPath>
#include <QSignalSpy>
#include <cmath>
#include <dwmapi.h>
#include "pins.h"

int main(int argc, char **argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setApplicationVersion("0.5.9.1");
    QImage fixture(1240, 860, QImage::Format_RGB32);
    fixture.fill(QColor("#ECECEF"));
    {
        QPainter p(&fixture);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        const char *colors[] = {"#28CE62", "#FF3964", "#FFCE00", "#3291ff", "#FF742C"};
        for (int j = 0; j < 3; ++j) {
            for (int i = -1; i < 4; ++i) {
                p.setBrush(QColor(colors[(1 + i + j * 2) % 5]));
                p.drawRoundedRect(QRectF(i * 384 + 130 - (j % 2) * 166, j * 280 + 75, 336, 185), 92,
                                  92);
            }
        }
    }
    app.setProperty("fixtureBackdrop", fixture);

    app.setProperty("fixtureWithoutDesktop", true);
    app.setStyle("Fusion");
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);
    app.setFont(QFont("Microsoft YaHei UI", 10));
    app.setStyleSheet(Appearance::styleSheet());
    app.setWindowIcon(applicationIcon());
    if (argc < 2) {
        return 2;
    }
    QDir dir(QString::fromLocal8Bit(argv[1]));
    dir.mkpath(".");
    QTemporaryDir temp;
    auto path = temp.filePath("settings.ini");
    QSettings config(path, QSettings::IniFormat);
    config.setValue("hotkey", "Ctrl+Shift+F20");
    config.sync();
    Controller c(path);

    auto find = [](QString name) -> QWidget * {
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->objectName() == name) {
                return w;
            }
        }
        return nullptr;
    };
    if (argc > 2 && QString::fromLocal8Bit(argv[2]) == "menus") {
        app.setProperty("fixtureWithoutDesktop", false);
        app.setProperty("verifySyntheticPatch", true);
        // Keep the private preview on the requested action even if a
        // physical mouse moves over this popup during its entrance.
        class PreviewInput final : public QObject {
            bool eventFilter(QObject *target, QEvent *event) override {
                return qobject_cast<SurfaceMenu *>(target) &&
                       (event->type() == QEvent::MouseMove || event->type() == QEvent::Leave ||
                        event->type() == QEvent::Enter);
            }
        } input;
        app.installEventFilter(&input);
        class Backdrop final : public QWidget {
          public:
            QImage img{":/resources/alpine.png"};
            bool light = false;
            Backdrop()
                : QWidget(nullptr, Qt::Tool | Qt::WindowStaysOnTopHint | Qt::FramelessWindowHint) {}
            void paintEvent(QPaintEvent *) override {
                QPainter p(this);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawImage(rect(), img);
                p.fillRect(rect(), light ? QColor(210, 236, 248, 136) : QColor(0, 32, 81, 56));
            }
        } background;
        background.setGeometry(40, 42, 818, 606);
        background.show();
        background.raise();
        background.activateWindow();
        QTest::qWait(260);
        DwmFlush();
        const auto origin = background.pos() + QPoint(136, 69);
        qInfo() << "fixture" << origin;
        auto *tray = qobject_cast<SurfaceMenu *>(find("trayMenu"));
        if (!tray) {
            return 20;
        }
        // Same label width and pin count as the example, with a private test hotkey.
        tray->actions().first()->setText(QStringLiteral("开始截图\tCtrl+Shift+A"));
        for (auto *a : tray->actions()) {
            if (a->objectName() == "recoverPins") {
                a->setEnabled(true);
                a->setText(QStringLiteral("恢复所有贴图操作 (1)"));
            }
            if (a->text().startsWith(QStringLiteral("关闭所有贴图"))) {
                a->setEnabled(true);
            }
        }
        QString error;
        QImage photo =
            background.img.scaled(1176, 820, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        PinWindow pin(photo);
        pin.setZoom(.75, {}, &error);
        RECT r{};
        GetWindowRect(reinterpret_cast<HWND>(background.winId()), &r);
        bool valid = true;
        auto expose = [&](SurfaceMenu *m, QString name, QString key) {
            if (!m || !m->isVisible()) {
                qWarning() << "invisible" << name;
                valid = false;
                return;
            }
            for (auto *a : m->actions()) {
                if (a->text().startsWith(key)) {
                    m->setActiveAction(a);
                }
            }
            QTest::qWait(490);
            DwmFlush();
            if (!m->isVisible() || !m->activeAction() ||
                !m->activeAction()->text().startsWith(key)) {
                qWarning() << "unset" << name << m->isVisible();
                valid = false;
                return;
            }
            const auto rect = m->actionGeometry(m->activeAction());
            qInfo() << name << m->geometry() << rect << m->property("gpuEdge")
                    << m->property("gpuSelection") << m->property("liquidLevel")
                    << m->property("liquidSource").value<QImage>().size();
            const auto before = m->property("liquidSource").value<QImage>();
            const auto face = m->grab().toImage();
            if (before.size() != face.size() || before.isNull() ||
                !m->property("clearGlass").toBool()) {
                valid = false;
                return;
            }
            QImage sample = before;
            QPainter p(&sample);
            p.drawImage(sample.rect(), face);
            p.end();
            const auto image = background.grab().toImage();
            const double scale = background.devicePixelRatioF();
            QImage comp(image.size(), QImage::Format_RGB32);
            QPainter draw(&comp);
            draw.drawImage(comp.rect(), image);
            RECT pos{};
            GetWindowRect(reinterpret_cast<HWND>(m->winId()), &pos);
            const QPoint base(r.left, r.top);
            const QPoint start = QPoint(pos.left, pos.top) - base;
            if (name == "Pin") {
                const auto target = pin.physicalGeometry().translated(-base);
                draw.drawImage(target, photo.scaled(target.size(), Qt::IgnoreAspectRatio,
                                                    Qt::SmoothTransformation));
            }
            const QRect destination(start, face.size());
            draw.end();
            // Confirm only the synthetic scene is behind the surface.
            if (!comp.rect().contains(destination)) {
                valid = false;
                return;
            }
            qint64 errorSum = 0;
            const auto ground = comp.copy(destination);
            for (int y = 0; y < ground.height(); ++y) {
                for (int x = 0; x < ground.width(); ++x) {
                    errorSum += std::abs(qGray(before.pixel(x, y)) - qGray(ground.pixel(x, y)));
                }
            }
            const auto errorMean = double(errorSum) / ground.width() / ground.height();
            qInfo() << "backdrop mean error" << errorMean;
            if (errorMean > 3) {
                valid = false;
                return;
            }
            sample.save(dir.filePath(name + ".png"));
            QPainter overlay(&comp);
            const auto halo = Appearance::Detail::cardShadow(face.size(), scale);
            const auto pad = (halo.width() - face.width()) / 2;
            overlay.drawImage(start - QPoint(pad, pad), halo);
            overlay.drawImage(destination, face);
            overlay.end();
            const int margin = qRound((name == "Pin" ? 16 : 38) * scale);
            comp.copy(
                    destination.adjusted(-margin, -margin, margin, margin).intersected(comp.rect()))
                .save(dir.filePath(name + "Scene.png"));

            qInfo()
                << "geometry" << destination << "center alpha"
                << face.pixelColor(face.width() / 2, face.height() - qRound(13 * scale)).alpha();
            const auto at = rect.center();
            if (m->actionAt(QPoint(20, at.y())) != m->activeAction() ||
                m->actionAt(QPoint(m->width() - 21, at.y())) != m->activeAction()) {
                valid = false;
            }
            if (face.pixelColor(0, 0).alpha() != 0 ||
                face.pixelColor(face.width() - 1, face.height() - 1).alpha() != 0) {
                valid = false;
            }
        };
        for (bool light : {false, true}) {
            background.light = light;
            background.update();
            QTest::qWait(150);
            DwmFlush();
            tray->popup(origin);
            QTest::qWait(125);
            expose(tray, light ? "TrayLight" : "Tray", QStringLiteral("历史与分组"));
            tray->hide();
            QTest::qWait(160);
            if (!tray->property("liquidSource").isNull()) {
                valid = false;
            }
        }

        if (!pin.open({r.left, r.top}, &error)) {
            return 21;
        }
        QTest::qWait(180);
        DwmFlush();
        SetForegroundWindow(pin.handle());
        QTest::qWait(250);
        bool pinSeen = false;
        QTimer::singleShot(0, &app, [&] {
            pinSeen = true;
            auto *m = qobject_cast<SurfaceMenu *>(find("pinMenu"));
            expose(m, "Pin", QStringLiteral("取消置顶"));
            if (m) {
                m->close();
            }
        });
        QTimer::singleShot(2000, &app, [&] {
            if (auto *m = find("pinMenu")) {
                m->close();
            }
        });
        const auto at = QPoint(r.left + 85, r.top + 44);
        SendMessageW(pin.handle(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin.handle()),
                     MAKELPARAM(at.x(), at.y()));
        qInfo() << "pinSeen" << pinSeen;
        background.hide();
        return valid && pinSeen ? 0 : 22;
    }
    c.showPanel();
    auto snap = [&](QWidget *w, QString name, int wait = 460) {
        if (!w) {
            qFatal("Missing target");
        }
        QTest::qWait(wait);
        const auto frame = w->grab().toImage();
        QImage composite(frame.size(), QImage::Format_RGB32);
        composite.fill(QColor("#C4D9F4"));
        QPainter p(&composite);
        QLinearGradient gradient(0, 0, frame.width(), frame.height());
        gradient.setColorAt(0, QColor("#a1cbf2"));
        gradient.setColorAt(.6, QColor("#d8e4f5"));
        gradient.setColorAt(1, QColor("#91bde5"));
        p.fillRect(composite.rect(), gradient);
        p.drawImage(composite.rect(), frame);
        p.end();
        if (!composite.save(dir.filePath(name + ".png"))) {
            qFatal("Snapshot failed");
        }
        if (name == "Home" || name == "Bar") {
            frame.save(dir.filePath(name + "Alpha.png"));
        }
        qInfo() << name << w->size() << w->devicePixelRatioF() << w->property("nativeGlass");
    };
    QWidget *home = find("alpinePanel");
    snap(home, "Home", 1350);
    if (argc > 2 && QString::fromLocal8Bit(argv[2]) == "options") {
        auto *prefs = home->findChild<QToolButton *>("capturePreferences");
        auto *tray = find("trayMenu");
        if (!prefs || !tray) return 90;
        prefs->click();
        auto *w = find("preferences");
        if (!w) return 91;
        snap(w, "Options");
        auto *frameToggle = w->findChild<QCheckBox *>("pinFrame");
        auto *action = tray->findChild<QAction *>("pinFrame");
        if (!frameToggle || !action || frameToggle->isChecked() || action->isChecked()) return 92;
        frameToggle->click();
        if (!action->isChecked()) return 93;
        snap(w, "FrameOn");
        action->trigger();
        if (frameToggle->isChecked()) return 94;
        w->close();
        return 0;
    }
    if (home->property("liquidEdge").value<QImage>().isNull()) {
        return 67;
    }
    auto *heroButton = home->findChild<QPushButton *>("capture");
    const auto crop = QRect(heroButton->mapTo(home, QPoint()) - QPoint(10, 5),
                            heroButton->size() + QSize(20, 10));
    home->grab(crop).save(dir.filePath("Primary.png"));
    qInfo() << "home background" << home->property("liquidGeometry") << home->property("gpuEdge")
            << QFontDatabase::families().contains("Geist");
    auto *scene = home->findChild<CaptureStudy *>();
    auto *brand = home->findChild<QPushButton *>("brand");
    if (!brand) {
        return 58;
    }
    QTest::mouseClick(brand, Qt::LeftButton);
    if (!brand->isChecked()) {
        return 59;
    }
    snap(home, "About", 380);
    QTest::mouseClick(brand, Qt::LeftButton);
    if (brand->isChecked()) {
        return 60;
    }
    qInfo() << "Lens GPU" << scene->property("gpuLens") << "Dock GPU" << scene->property("gpuDock");
    if (argc > 2 && QString::fromLocal8Bit(argv[2]) == "film") {
        dir.mkpath("frames");
        auto *capture = home->findChild<QPushButton *>("capture");
        if (!capture) {
            return 5;
        }
        // Leave pressed/released connected so ButtonMotion runs unmodified.
        // Disconnect only the final capture command in the preview executable.
        if (!QObject::disconnect(capture, &QPushButton::clicked, &c, &Controller::capture)) {
            return 8;
        }
        QSignalSpy pressed(capture, &QPushButton::pressed);
        QSignalSpy released(capture, &QPushButton::released);
        const QRectF button(capture->mapTo(home, QPoint()), capture->size());
        QWidget *prior = nullptr;
        const QList<QPointF> keys = {{152, 243},
                                     {281, 178},
                                     {387, 159},
                                     {469, 206},
                                     {548, 328},
                                     {409, 330},
                                     {248, 329},
                                     {button.center()},
                                     {button.center() + QPointF(17, -6)},
                                     {button.center() + QPointF(21, -5)},
                                     {283, 268},
                                     {309, 180},
                                     {212, 183},
                                     {152, 243}};
        for (int frame = 0; frame < 312; frame++) {
            QElapsedTimer elapsed;
            elapsed.start();
            const int k = frame / 24;
            double f = (frame % 24) / 24.;
            f = f * f * (3 - 2 * f);
            const QPointF pos = (1 - f) * keys.at(k) + f * keys.at(k + 1);
            auto *w = home->childAt(pos.toPoint());
            if (!w) {
                w = scene;
            }
            QPointF at = w->mapFrom(home, pos);
            if (prior != w) {
                if (prior) {
                    QEvent leave(QEvent::Leave);
                    app.sendEvent(prior, &leave);
                }
                QEnterEvent enter(at, pos, home->mapToGlobal(pos));
                app.sendEvent(w, &enter);
                prior = w;
            }
            const auto type = frame == 176   ? QEvent::MouseButtonPress
                              : frame == 202 ? QEvent::MouseButtonRelease
                                             : QEvent::MouseMove;
            QMouseEvent move(type, at, home->mapToGlobal(pos),
                             type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                             frame >= 176 && frame < 202 ? Qt::LeftButton : Qt::NoButton,
                             Qt::NoModifier);
            app.sendEvent(w, &move);
            app.processEvents();
            auto image = home->grab().toImage();
            QImage result(image.size(), QImage::Format_RGB32);
            result.fill(QColor("#DFEAF6"));
            QPainter painter(&result);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.drawImage(result.rect(), image);
            painter.scale(image.devicePixelRatio(), image.devicePixelRatio());
            painter.translate(pos);
            QPainterPath path;
            path.moveTo(0, 0);
            path.lineTo(0, 17);
            path.lineTo(4.2, 13.2);
            path.lineTo(7.3, 20);
            path.lineTo(10.4, 18.5);
            path.lineTo(7.4, 12);
            path.lineTo(13.6, 12);
            path.closeSubpath();
            painter.setBrush(QColor("#122137"));
            painter.setPen(QPen(Qt::white, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(path);
            painter.end();
            if (!result.save(
                    dir.filePath(QString("frames/f%1.bmp").arg(frame, 4, 10, QChar('0'))))) {
                return 7;
            }
            QTest::qWait(std::max(1, 16 - int(elapsed.elapsed())));
        }
        qInfo() << "Capture button press and release" << pressed.count() << released.count();
        return pressed.count() == 1 && released.count() == 1 ? 0 : 10;
    }
    if (!QObject::disconnect(scene, &CaptureStudy::activated, &c, &Controller::capture)) {
        return 16;
    }
    QSignalSpy clicked(scene, &CaptureStudy::activated);
    // Exercise the actual hero drag, including release outside the hit rectangle.
    if(!scene)return 71;
    const QPoint start(310,175);
    QTest::mousePress(scene, Qt::LeftButton, Qt::NoModifier, start);
    auto drag=[&](QPointF pos){
        QMouseEvent move(QEvent::MouseMove,pos,scene->mapToGlobal(pos),Qt::NoButton,
                         Qt::LeftButton,Qt::NoModifier);
        app.sendEvent(scene,&move);
    };
    drag({371,156});
    snap(home,"Orbit",30);
    drag({466,191});
    QTest::mouseRelease(scene, Qt::LeftButton, Qt::NoModifier, QPoint(466,191));
    if(!clicked.isEmpty())return 72;
    QTest::qWait(100);
    QTest::mouseClick(scene, Qt::LeftButton, Qt::NoModifier, QPoint(310, 188));
    if (clicked.count() != 1) {
        return 17;
    }
    QPointF dst(399, 180);
    QMouseEvent aim(QEvent::MouseMove, dst, scene->mapToGlobal(dst), Qt::NoButton, Qt::NoButton,
                    Qt::NoModifier);
    app.sendEvent(scene, &aim);
    snap(home, "Aim", 290);
    if (argc > 2) {
        return 0;
    }
    if (!Appearance::options().reducedMotion && !Appearance::options().reducedTransparency &&
        home->grab().toImage() == QImage(dir.filePath("HomeAlpha.png"))
                                      .convertToFormat(QImage::Format_ARGB32_Premultiplied)) {
        return 11;
    }
    const auto keyBox = home->findChild<QKeySequenceEdit *>();
    keyBox->setKeySequence(QKeySequence("Ctrl+Shift+F10"));
    snap(home, "KeyChange", 60);
    keyBox->setKeySequence(QKeySequence("Ctrl+Shift+F20"));
    home->findChild<QPushButton *>("customizeShortcuts")->click();
    auto *bindings = find("shortcutSettings");
    snap(bindings, "Keys");
    auto *rail=bindings->findChild<QWidget *>("categoryRail");
    if(!rail)return 73;
    const auto tabs=rail->findChildren<QPushButton *>();
    if(tabs.size()<2)return 74;
    tabs.at(1)->click();
    snap(bindings,"Category",450);
    auto *field=bindings->findChild<QKeySequenceEdit *>("binding_rectangle");
    auto *submit=bindings->findChild<QPushButton *>("capture");
    if(!field || !submit)return 75;
    field->setKeySequence(QKeySequence("Ctrl+C"));
    submit->click();
    snap(bindings,"Conflict",270);
    auto *hint=bindings->findChild<QLabel *>("bindingHint");
    if(!bindings->isVisible()||!hint||!hint->isVisible())return 76;
    field->setKeySequence(QKeySequence("R"));
    QTest::qWait(80);
    if(auto *left=bindings->findChild<QLabel *>("bindingHint");left&&left->isVisible())return 77;
    auto *copy=bindings->findChild<QKeySequenceEdit *>("binding_copy");
    if(!copy)return 81;
    copy->setKeySequence(QKeySequence("Ctrl+S"));
    submit->click();
    QTest::qWait(170);
    auto *focus=app.focusWidget();
    if(!bindings->isVisible()||!bindings->findChild<QLabel *>("bindingHint")
       || (focus && focus!=copy && !copy->isAncestorOf(focus)))return 82;
    copy->setKeySequence(QKeySequence("Ctrl+C"));
    bindings->close();
    QTest::qWait(30);
    home->findChild<QToolButton *>("capturePreferences")->click();
    {
        auto *w = find("preferences");
        if (!w || !w->isVisible()) {
            return 18;
        }
        {
            snap(w, "Options");
            auto *motion = w->findChild<QSlider *>("glass/motion");
            auto *trans = w->findChild<QSlider *>("glass/transparency");
            auto *frameToggle = w->findChild<QCheckBox *>("pinFrame");
            if (!motion || !trans || !frameToggle || frameToggle->isChecked() ||
                w->findChildren<QCheckBox *>().size() != 3) {
                return 12;
            }
            frameToggle->click();
            if (!frameToggle->isChecked()) return 12;
            frameToggle->click();
            QTest::mousePress(motion, Qt::LeftButton, Qt::NoModifier, {184, 44});
            snap(w, "SliderDown", 235);
            QTest::mouseRelease(motion, Qt::LeftButton, Qt::NoModifier, {184, 44});
            if (motion->value() < 35 || motion->value() > 45) {
                return 61;
            }
            motion->setValue(100);
            auto *toggle = w->findChild<QCheckBox *>();
            if (!toggle) {
                return 62;
            }
            bool on = toggle->isChecked();
            QTest::mousePress(toggle, Qt::LeftButton);
            snap(w, "SwitchDown", 240);
            QTest::mouseRelease(toggle, Qt::LeftButton);
            if (toggle->isChecked() == on) {
                return 63;
            }
            toggle->click();
            motion->setValue(0);
            trans->setValue(0);
            if (!Appearance::options().reducedMotion ||
                !Appearance::options().reducedTransparency) {
                return 13;
            }
            snap(home, "Reduced", 100);
            motion->setValue(100);
            trans->setValue(100);
            if (Appearance::options().reducedTransparency || Appearance::options().reducedMotion) {
                return 64;
            }
            w->close();
        }
    }
    home->hide();
    QImage photo(":/resources/alpine.png");
    AnnotationCanvas canvas;
    auto doc = std::make_shared<AnnotationDocument>(photo);
    canvas.setDocument(doc);
    EditorBar bar(&canvas);
    bar.setDimensions({1200, 800});
    bar.resize(bar.sizeHint());
    bar.setBackdrop(photo.copy(235, 360, 1024, 248));
    bar.show();
    canvas.setTool(MarkTool::Arrow);
    snap(&bar, "Bar");
    if (auto *combo = bar.findChild<QComboBox *>()) {
        combo->showPopup();
        auto *popup = combo->findChild<SurfaceMenu *>("comboOptions");
        if (!popup) {
            return 68;
        }
        snap(popup, "Combo", 440);
        popup->setActiveAction(popup->actions()[1]);
        QTest::keyClick(popup, Qt::Key_Down);
        qInfo() << "After Down" << popup->activeAction() << popup->isVisible();
        QTest::keyClick(popup, Qt::Key_Return);
        QTest::qWait(220);
        qInfo() << "After Enter" << combo->currentIndex();
        if (combo->currentIndex() != 2) {
            return 69;
        }
        QTest::qWait(60);
    }

    if (bar.size() != QSize(528, 90)) {
        return 66;
    }
    for (auto *b : bar.findChildren<QToolButton *>()) {
        if (!b->property("colorSwatch").toBool()) {
            continue;
        }
        QTest::mouseClick(b, Qt::LeftButton);
        QTest::mouseClick(b, Qt::LeftButton);
        if (!b->isChecked() || canvas.color() != b->property("swatchColor").value<QColor>()) {
            return 65;
        }
    }
    snap(&bar, "Black");
    bar.hide();
    EditorWindow editor(doc);
    editor.show();
    snap(&editor, "Editor");
    editor.hide();
    auto *store = c.findChild<HistoryStore *>();
    if (!store || !store->ready()) {
        return 9;
    }
    auto group = store->createGroup(QStringLiteral("设计参考"));
    for (auto area :
         {QRect(590, 452, 380, 295), QRect(812, 117, 682, 351), QRect(10, 143, 621, 712),
          QRect(0, 0, 1536, 1024), QRect(610, 30, 380, 260), QRect(250, 220, 850, 540)}) {
        auto id = store->remember(std::make_shared<AnnotationDocument>(photo.copy(area)));
        if (area.width() % 2 == 0) {
            store->moveEntry(id, group);
        }
    }
    store->flush();
    c.showHistory();
    auto *history = find("historyWindow");
    snap(history, "History", 700);
    auto *gallery = history->findChild<QListWidget *>("historyEntries");
    if (!gallery || gallery->count() != 6 ||
        gallery->visualItemRect(gallery->item(2)).top() !=
            gallery->visualItemRect(gallery->item(0)).top()) {
        return 14;
    }
    if (auto *change = history->findChild<QToolButton *>("viewToggle")) {
        change->click();
        snap(history, "Alternate", 350);
        if (gallery->viewMode() != QListView::ListMode) {
            return 15;
        }
    }
    auto *grid=history->findChild<QToolButton *>("viewGrid");
    if(!grid)return 78;
    for(int cycle=0;cycle<4;++cycle){
        grid->click();
        QTest::qWait(26);
        if(gallery->viewMode()!=QListView::IconMode)return 79;
        QTest::keyClick(grid,Qt::Key_Right);
        if(gallery->viewMode()!=QListView::ListMode)return 80;
    }
    grid->click();
    snap(history,"GridRestored",470);
    history->hide();
    if (auto *menu = qobject_cast<QMenu *>(find("trayMenu"))) {
        home->show();
        home->raise();
        home->activateWindow();
        QTest::qWait(500);
        menu->popup(home->mapToGlobal(QPoint(100, 32)));
        menu->setActiveAction(menu->actions()[1]);
        QTest::qWait(320);
        if(!menu->isVisible() || menu->property("liquidEdge").value<QImage>().isNull())return 83;
        menu->setActiveAction(menu->actions()[1]);
        snap(menu, "Menu");
        menu->hide();
        home->hide();
    }
    QImage text(610, 140, QImage::Format_RGB32);
    text.fill(Qt::white);
    QPainter p(&text);
    p.setPen(Qt::black);
    p.setFont(QFont("Segoe UI", 21));
    p.drawText(text.rect(), Qt::AlignCenter, "Cropo   /   1536 x 1024");
    p.end();
    OcrWindow ocr(text);
    ocr.show();
    ocr.recognize();
    snap(&ocr, "OCR", 1850);
    ocr.hide();
    Recorder recorder;
    RecordingWindow recording(&recorder);
    recording.show();
    snap(&recording, "Recording");
    recording.hide();
    qInfo() << "Done";
    return 0;
}
