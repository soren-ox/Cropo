// Offline visual fixture. Usage: winter_preview.exe <output-directory>
// 240 frames at 30 fps. No controller, real screen capture, OCR or global input.
#include "capturestudy.h"
#include "editor.h"
#include "ocr.h"
#include "scanwave.h"
#include "../resources/cropo-mark.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFuture>
#include <QImageWriter>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
constexpr QSize size(960, 600);
constexpr int fps = 30;
const QPointF capturePoint(480, 520);
const QColor ink("#111318"), grey("#565d69"), blue("#0072ec");

QPainterPath lettering(const QString &text, QPointF leftCentre, int px,
                       QFont::Weight weight, double tracking = 0) {
    QFont f(QStringList{"Geist", "Microsoft YaHei UI"});
    f.setPixelSize(px);
    f.setWeight(weight);
    f.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
    QPainterPath path;
    path.addText(QPointF(), f, text);
    const auto bounds = path.boundingRect();
    path.translate(leftCentre.x() - bounds.left(), leftCentre.y() - bounds.center().y());
    return path;
}

void brand(QPainter &p) {
    p.save();
    p.translate(80, 62);
    p.scale(.040, .040);
    p.translate(-512, -512);
    p.fillPath(cropoMark(), ink);
    p.restore();
    p.fillPath(lettering("Cropo", {106, 64}, 27, QFont::DemiBold, -.95), ink);
}

QImage page(QVector<OcrLine> &captions) {
    QImage paper(size, QImage::Format_ARGB32_Premultiplied);
    paper.fill(QColor("#fbfbfc"));
    QPainter p(&paper);
    p.setRenderHint(QPainter::Antialiasing);
    brand(p);
    p.fillPath(lettering(QStringLiteral("English    →    简体中文"), {740, 63}, 16, QFont::Medium),
               grey);
    p.fillRect(QRect(64, 109, 832, 1), QColor("#dfe2e8"));
    // Author the fixture as paths, retaining exact ink boxes as synthetic OCR
    // input. The production fitter, colour sampler, eraser and canvas render it.
    const auto row = [&](QString english, QString chinese, int y, int px, QFont::Weight weight,
                         QColor colour, double tracking = 0, double x = 81.) {
        auto path = lettering(english, {x, double(y)}, px, weight, tracking);
        p.fillPath(path, colour);
        captions.append(OcrLine{chinese, {path.boundingRect().toAlignedRect()}});
    };
    row("Screenshot translation", QStringLiteral("截图翻译"), 196, 20, QFont::DemiBold, blue, -.35);
    row("Read it in Chinese.", QStringLiteral("直接阅读中文。"), 276, 86, QFont::DemiBold, ink, -4.5);
    row("Replace English text right where it appears.", QStringLiteral("在原来的位置将英文替换为中文。"),
        364, 29, QFont::Normal, grey, -.6);
    row("Double-click any line to edit the translation.", QStringLiteral("双击任意一行即可修改译文。"),
        410, 29, QFont::Normal, grey, -.6);
    p.fillRect(QRect(64, 490, 832, 1), QColor("#dfe2e8"));
    Appearance::icon("translate", blue).paint(&p, QRect(78, 523, 32, 32));
    row("Works offline", QStringLiteral("支持离线使用"), 540, 18, QFont::Medium, ink, -.25, 124.);
    p.end();
    return paper;
}

// Inject events only into the hidden scene. The OS pointer never moves.
void drag(CaptureStudy &scene, QEvent::Type type, QPointF point) {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent e(type, point, scene.mapToGlobal(point), button, held, Qt::NoModifier);
    QApplication::sendEvent(&scene, &e);
}

void heroFrame(QImage &out, CaptureStudy &scene, int frame) {
    if (frame == 38) drag(scene, QEvent::MouseButtonPress, {310, 175});
    if (frame > 38 && frame <= 68) {
        const double u = (frame - 38) / 30.;
        const double x = 310 + 68 * std::sin(3.14159265 * u * .86);
        const double y = 175 - 17 * std::sin(6.2831853 * u);
        drag(scene, frame == 68 ? QEvent::MouseButtonRelease : QEvent::MouseMove, {x, y});
    }
    if (frame == 69) {
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(scene.window(), &leave);
    }
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QLinearGradient sky(285, 0, 600, 610);
    sky.setColorAt(0, QColor("#ffffff"));
    sky.setColorAt(1, QColor("#eef3fa"));
    p.fillRect(out.rect(), sky);
    p.save();
    p.translate(480, 8);
    p.scale(1.78, 1.78);
    p.translate(-310, 0);
    // Show only the real interactive hero and snow, omitting the empty docks
    // that normally receive their controls from Controller.
    const auto region = QRegion(0, 0, 620, 275) - QRect(475, 0, 145, 88);
    scene.render(&p, {}, region, QWidget::DrawChildren);
    p.restore();
    brand(p);
    p.translate(capturePoint);
    const auto press = std::clamp((frame - 106.) / 6., 0., 1.);
    p.scale(1. - .055 * press, 1. - .055 * press);
    const QRectF button(-99, -30, 198, 60);
    Appearance::drawGlass(p, button, 30, Appearance::Glass::Accent, .2 + .6 * press, {.35, .18});
    Appearance::icon("capture", ink).paint(&p, QRect(-68, -13, 26, 26));
    p.fillPath(lettering(QStringLiteral("开始截图"), {-27, 0}, 22, QFont::DemiBold), ink);
}

// Dispatch Qt timers between samples. Keep PNG compression off the GUI thread,
// but bound the write queue so the preview never buffers the whole movie.
void waitUntil(const QElapsedTimer &elapsed, int index) {
    const auto delay = qRound(index * 1000. / fps) - elapsed.elapsed();
    if (delay > 0) {
        QEventLoop loop;
        QTimer::singleShot(int(delay), Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
    } else {
        QCoreApplication::processEvents();
    }
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    if (app.arguments().size() != 2) return 2;
    const QDir output(app.arguments().at(1));
    if (!output.mkpath(".")) return 3;
    app.setProperty("fixtureWithoutDesktop", true);
    app.setStyle("Fusion");
    app.setStyleSheet(Appearance::styleSheet());
    Appearance::setOptions({});
    QVector<OcrLine> captions;
    const QImage frozen = page(captions);
    const auto marks = translationMarks(frozen, captions);
    if (marks.size() != captions.size()) return 4;
    auto doc = std::make_shared<AnnotationDocument>(frozen);
    QWidget host;
    host.setAttribute(Qt::WA_DontShowOnScreen);
    host.setFixedSize(size);
    AnnotationCanvas canvas(&host);
    canvas.setGeometry(host.rect());
    canvas.setDocument(doc);
    canvas.hide();
    ScanLight light(&canvas);
    CaptureStudy scene(&host);
    host.show();
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    QApplication::setActiveWindow(&host);
    QT_WARNING_POP
    if (!host.isActiveWindow()) return 5;
    QList<QFuture<bool>> jobs;
    QElapsedTimer elapsed;
    elapsed.start();
    constexpr int freeze = 114, scan = 151, translate = scan + 39;
    for (int i = 0; i < 240; ++i) {
        waitUntil(elapsed, i);
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        if (i < freeze) {
            heroFrame(image, scene, i);
        } else {
            if (i == freeze) {
                scene.hide();
                canvas.show();
                ScanWave::reveal(&host, frozen, capturePoint);
            }
            if (i == scan) light.setRunning(true);
            if (i == translate) {
                if (!doc->addTranslations(marks)) return 6;
                light.complete();
            }
            image.fill(Qt::white);
            QPainter p(&image);
            host.render(&p, {}, {}, QWidget::DrawChildren);
            p.end();
            if (i == 239 && (light.isVisible() || image != doc->render())) return 7;
        }
        const auto path = output.filePath(QStringLiteral("frame-%1.png").arg(i, 4, 10, QChar('0')));
        jobs.append(QtConcurrent::run([image, path] {
            QImageWriter writer(path, "png");
            writer.setCompression(25);
            return writer.write(image);
        }));
        if (jobs.size() >= 5 && !jobs.takeFirst().result()) return 8;
    }
    for (auto &job : jobs) if (!job.result()) return 8;
    return 0;
}
