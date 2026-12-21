#include "shortcuts.h"
#include "selection.h"
#include "ocr.h"
#include "scanwave.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QWindow>
#include <QClipboard>
#include <algorithm>
#include <cmath>

namespace {
const QColor outsideSelection(6, 19, 41, 116);
QFont hintFont() {
    return QFont(QStringList{"Geist", "Microsoft YaHei UI"}, 10);
}
}

SelectionSession::SelectionSession(CaptureFrame frame, QObject *parent)
    : QObject(parent), frame_(std::move(frame)) {
    const QPoint cursor = physicalCursor();
    for (const auto &monitor : frame_.monitors) {
        auto *overlay = new SelectionOverlay(this, monitor);
        overlays_.append(overlay);
        if (monitor.physical.contains(cursor)) {
            active_ = overlay;
        }
    }
    if (!active_ && !overlays_.isEmpty()) {
        active_ = overlays_.first();
    }
}
SelectionSession::~SelectionSession() {
    dragging_ = false; // Deactivation during teardown must not refresh sibling overlays.
    qDeleteAll(overlays_);
}
void SelectionSession::show() {
    for (auto *view : overlays_) {
        view->show();
        view->raise();
    }
    refresh();
    if (active_) {
        active_->activateWindow();
        active_->setFocus();
        SetForegroundWindow(reinterpret_cast<HWND>(active_->winId()));
    }
}
void SelectionSession::reveal(QPoint physicalOrigin) {
    const auto opt = Appearance::options();
    if (recording_ || dragging_ || !selection_.isEmpty() || !frame_.valid() ||
        opt.reducedMotion || opt.highContrast || opt.motion <= 0) {
        return;
    }
    // A single wave travels in desktop pixels, including across monitors of
    // different scales. The centre can lie outside all but the trigger screen.
    dismissReveal();
    double radius = 0, band = 0;
    for (auto *view : overlays_) {
        const auto &monitor = view->monitor();
        if (!view->isVisible() || monitor.physical.isEmpty() || view->size().isEmpty()) continue;
        // Choose the width on the trigger display, then hold it fixed in
        // physical pixels. The crest travels radius + band on every display.
        if (band == 0 || monitor.physical.contains(physicalOrigin)) {
            const double shortSide = std::min(view->width(), view->height());
            band = std::clamp(.37 * shortSide, 28., 360.) * monitor.physical.width() / view->width();
        }
        const QRectF bounds(monitor.physical);
        const auto dx = std::max(std::abs(bounds.left() - physicalOrigin.x()),
                                 std::abs(bounds.right() - physicalOrigin.x()));
        const auto dy = std::max(std::abs(bounds.top() - physicalOrigin.y()),
                                 std::abs(bounds.bottom() - physicalOrigin.y()));
        radius = std::max(radius, std::hypot(dx, dy));
    }
    for (auto *view : overlays_) {
        const auto &monitor = view->monitor();
        if (!view->isVisible() || monitor.physical.isEmpty() || view->size().isEmpty()) continue;
        const auto centre = physicalToLocal(physicalOrigin, monitor, view->size());
        const double scale = double(view->width()) / monitor.physical.width();
        view->prepareReveal();
        // Share the frozen buffer on a single display. Never sample the
        // overlay: its mask, magnifier and toolbars are not desktop pixels.
        const QImage frozen = monitor.physical == frame_.physicalDesktop
                                  ? frame_.pixels
                                  : cropFrame(frame_, monitor.physical);
        if (auto *wave = ScanWave::reveal(view, frozen, centre, radius * scale, band * scale)) {
            reveals_.append(QPointer<ScanWave>(wave));
        }
    }
    // Crop, prefilter and warm up all lenses before starting any display's
    // timeline. All child paints are still queued on the GUI thread.
    QElapsedTimer sharedClock;
    sharedClock.start();
    for (const auto &wave : reveals_) {
        if (wave) wave->syncClock(sharedClock);
    }
}
void SelectionSession::dismissReveal() {
    for (const auto &wave : reveals_) {
        if (wave) {
            wave->hide();
            wave->deleteLater();
        }
    }
    reveals_.clear();
}
void SelectionSession::hide() {
    dismissReveal();
    for (auto *view : overlays_) {
        view->hide();
    }
}
QImage SelectionSession::selectedImage() const {
    return document_ ? document_->render() : QImage();
}
void SelectionSession::refresh() {
    if (!dragging_ && selection_.isEmpty()) {
        document_.reset();
    }
    if (!dragging_ && !selection_.isEmpty() &&
        (!document_ || document_->source().size() != selection_.size() ||
         original_ != selection_)) {
        document_ = std::make_shared<AnnotationDocument>(cropFrame(frame_, selection_));
        original_ = selection_;
    }
    for (auto *view : overlays_) {
        view->refresh(view == active_, dragging_);
    }
}
void SelectionSession::clear() {
    document_.reset();
    selection_ = {};
    dragging_ = false;
    moving_ = false;
    resizing_ = 0;
    refresh();
}
void SelectionSession::setRecordingMode(bool enabled) {
    recording_ = enabled;
    for (auto *view : overlays_) {
        view->setRecordingMode(enabled);
    }
}
void SelectionSession::hover(QPoint point) {
    if (dragging_ || !selection_.isEmpty()) {
        return;
    }
    const auto previous = candidate_;
    auto list = automatic_ ? targetCandidates(frame_.targets, point, frame_.physicalDesktop)
                           : QList<QRect>();
    if (list != candidates_) {
        candidates_ = std::move(list);
        candidateIndex_ = 0;
    }
    candidate_ = candidates_.isEmpty() ? QRect() : candidates_.at(candidateIndex_);
    if (previous != candidate_) {
        for (auto *view : overlays_) {
            view->updateAperture(previous, candidate_);
        }
    }
}
void SelectionSession::press(SelectionOverlay *view, QPoint p) {
    dismissReveal();
    cancelDrag();
    if (document_ && view->canvas()->selectionLocked()) {
        return;
    }
    active_ = view;
    anchor_ = p;
    original_ = selection_;
    moving_ = false;
    resizing_ = 0;
    hover(p);
    pressedCandidate_ =
        QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier) ? QRect() : candidate_;
    const int tolerance = std::max(4, qRound(6 * view->devicePixelRatioF()));
    const int left = selection_.x(), right = left + selection_.width(), top = selection_.y(),
              bottom = top + selection_.height();
    if (!selection_.isEmpty() && p.y() >= top - tolerance && p.y() <= bottom + tolerance &&
        p.x() >= left - tolerance && p.x() <= right + tolerance) {
        if (std::abs(p.x() - left) <= tolerance) {
            resizing_ |= 1;
        } else if (std::abs(p.x() - right) <= tolerance) {
            resizing_ |= 2;
        }
        if (std::abs(p.y() - top) <= tolerance) {
            resizing_ |= 4;
        } else if (std::abs(p.y() - bottom) <= tolerance) {
            resizing_ |= 8;
        }
        moving_ = !resizing_ && selection_.contains(p);
    }
    if (!moving_ && !resizing_) {
        selection_ = {};
    }
    dragging_ = true;
    refresh();
}
void SelectionSession::cancelDrag(SelectionOverlay *owner) {
    if (!dragging_ || (owner && owner != active_)) return;
    // A native capture transfer can swallow the release. Restore the last
    // completed selection and its document without raising an inactive window.
    dragging_ = moving_ = false;
    resizing_ = 0;
    selection_ = original_;
    candidate_ = pressedCandidate_ = {};
    refresh();
}
void SelectionSession::move(QPoint p) {
    if (!dragging_) {
        return;
    }
    const auto previous = selection_;
    const QPoint delta = p - anchor_;
    const auto bounds = frame_.physicalDesktop;
    if (moving_) {
        selection_ = moveWithin(original_, delta, bounds);
    } else if (resizing_) {
        int l = original_.x(), r = l + original_.width(), t = original_.y(),
            b = t + original_.height();
        if (resizing_ & 1) {
            l += delta.x();
        }
        if (resizing_ & 2) {
            r += delta.x();
        }
        if (resizing_ & 4) {
            t += delta.y();
        }
        if (resizing_ & 8) {
            b += delta.y();
        }
        selection_ = selectionBetween({l, t}, {r, b}, bounds);
    } else {
        selection_ = selectionBetween(anchor_, p, bounds);
    }
    // Press already hid the toolbars and canvases. While dragging, only
    // the aperture moves, except at zero size where the hint and loupe return.
    if (selection_ == previous) return;
    for (auto *view : overlays_) {
        if (previous.isEmpty() != selection_.isEmpty()) {
            view->update();
        } else if (!selection_.isEmpty()) {
            view->updateAperture(previous, selection_);
        }
    }
}
void SelectionSession::release(SelectionOverlay *, QPoint p) {
    if (!dragging_) return;
    move(p);
    const int threshold = active_ ? std::max(4, qRound(4 * active_->devicePixelRatioF())) : 4;
    if (!moving_ && !resizing_ && !pressedCandidate_.isEmpty() &&
        (p - anchor_).manhattanLength() < threshold) {
        selection_ = pressedCandidate_;
    }
    dragging_ = false;
    candidate_ = {};
    pressedCandidate_ = {};
    for (auto *view : overlays_) {
        if (view->monitor().physical.contains(p)) {
            active_ = view;
        }
    }
    refresh();
    if (active_) {
        active_->activateWindow();
        active_->setFocus();
    }
}
void SelectionSession::requestOutput(bool save) {
    if (!dragging_ && !selection_.isEmpty()) {
        emit outputRequested(save);
    }
}
void SelectionSession::requestPin() {
    if (!dragging_ && !selection_.isEmpty()) {
        emit pinRequested();
    }
}
void SelectionSession::requestOcr() {
    if (!recording_ && !dragging_ && !selection_.isEmpty()) {
        emit ocrRequested();
    }
}
void SelectionSession::requestTranslation() {
    if (!recording_ && !dragging_ && !selection_.isEmpty()) {
        emit translationRequested();
    }
}
void SelectionSession::inspecting(bool active) {
    for (auto *view : overlays_) {
        view->inspecting(active);
    }
    if (!active) {
        refresh();
        if (active_) {
            active_->activateWindow();
            active_->setFocus();
        }
    }
}
void SelectionSession::scanning(bool active) {
    for (auto *view : overlays_) {
        view->scanning(active);
    }
}
void SelectionSession::scanSucceeded() {
    for (auto *view : overlays_) {
        view->scanSucceeded();
    }
}
void SelectionSession::key(QKeyEvent *e) {
    dismissReveal();
    if (Shortcuts::instance().matches("next", e) && selection_.isEmpty() && !dragging_ &&
        !candidates_.isEmpty()) {
        candidateIndex_ = (candidateIndex_ + 1) % candidates_.size();
        candidate_ = candidates_.at(candidateIndex_);
        refresh();
        return;
    }
    if (Shortcuts::instance().matches("ocr", e)) {
        requestOcr();
        return;
    }
    if (selection_.isEmpty() && Shortcuts::instance().matches("copy", e)) {
        const auto point = physicalCursor() - frame_.physicalDesktop.topLeft();
        if (frame_.pixels.rect().contains(point)) {
            QApplication::clipboard()->setText(
                frame_.pixels.pixelColor(point).name(QColor::HexRgb).toUpper());
        }
        return;
    }
    if (!recording_ && active_ && document_ && active_->canvas()->handleKey(e)) {
        refresh();
        return;
    }
    if (Shortcuts::instance().matches("cancel", e)) {
        emit cancelled();
        return;
    }
    if (Shortcuts::instance().matches("copy", e) || Shortcuts::instance().matches("confirm", e)) {
        requestOutput(false);
        return;
    }
    if (Shortcuts::instance().matches("save", e)) {
        requestOutput(true);
        return;
    }
    if (Shortcuts::instance().matches("pin", e)) {
        requestPin();
        return;
    }
    if (document_ && active_ && active_->canvas()->selectionLocked()) {
        return;
    }
    if (Shortcuts::instance().matches("all", e)) {
        selection_ = frame_.physicalDesktop;
        refresh();
        return;
    }
    if (Shortcuts::instance().matches("delete", e) ||
        Shortcuts::instance().matches("deleteAlternate", e)) {
        clear();
        return;
    }
    if (dragging_ || selection_.isEmpty()) {
        return;
    }
    QPoint delta;
    QKeyEvent direction(e->type(), e->key(),
                        e->modifiers() & ~(Qt::ControlModifier | Qt::ShiftModifier));
    if ((Shortcuts::instance().matches("left", e) ||
         Shortcuts::instance().matches("left", &direction))) {
        delta = {-1, 0};
    } else if ((Shortcuts::instance().matches("right", e) ||
                Shortcuts::instance().matches("right", &direction))) {
        delta = {1, 0};
    } else if ((Shortcuts::instance().matches("up", e) ||
                Shortcuts::instance().matches("up", &direction))) {
        delta = {0, -1};
    } else if ((Shortcuts::instance().matches("down", e) ||
                Shortcuts::instance().matches("down", &direction))) {
        delta = {0, 1};
    } else {
        return;
    }
    if (e->modifiers().testFlag(Qt::ControlModifier)) {
        delta *= 10;
    }
    if (e->modifiers().testFlag(Qt::ShiftModifier)) {
        const auto size = selection_.size() + QSize(delta.x(), delta.y());
        const auto bounds = frame_.physicalDesktop;
        selection_.setSize(
            {std::clamp(size.width(), 1, bounds.x() + bounds.width() - selection_.x()),
             std::clamp(size.height(), 1, bounds.y() + bounds.height() - selection_.y())});
    } else {
        selection_ = moveWithin(selection_, delta, frame_.physicalDesktop);
    }
    refresh();
}

SelectionOverlay::SelectionOverlay(SelectionSession *session, MonitorInfo monitor)
    : session_(session), monitor_(std::move(monitor)) {
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setWindowTitle(QStringLiteral("Cropo · 选区 · %1").arg(monitor_.name));
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::CrossCursor);
    winId();
    windowHandle()->setScreen(monitor_.screen);
    setGeometry(monitor_.logical);
    canvas_ = new AnnotationCanvas(this);
    canvas_->hide();
    bar_ = new EditorBar(canvas_, this);
    connect(canvas_, &AnnotationCanvas::outputRequested, session, &SelectionSession::requestOutput);
    connect(canvas_, &AnnotationCanvas::pinRequested, session, &SelectionSession::requestPin);
    connect(canvas_, &AnnotationCanvas::ocrRequested, session, &SelectionSession::requestOcr);
    connect(canvas_, &AnnotationCanvas::translateRequested, session, &SelectionSession::requestTranslation);
    connect(canvas_, &AnnotationCanvas::doneRequested, session, &SelectionSession::cancelled);
    connect(canvas_, &AnnotationCanvas::toolChanged, this, [this] {
        canvas_->setAttribute(Qt::WA_TransparentForMouseEvents, !canvas_->selectionLocked());
        update();
    });
    bar_->hide();
    cursor_ = physicalCursor();
}
void SelectionOverlay::inspecting(bool active) {
    if (active) {
        bar_->hide();
    } else {
        scanning(false);
    }
    update();
}
void SelectionOverlay::scanning(bool active) {
    if (active && !light_ && canvas_->geometry().intersects(rect())) {
        light_ = new ScanLight(canvas_);
    }
    if (light_) {
        light_->setRunning(active && canvas_->geometry().intersects(rect()));
    }
}
void SelectionOverlay::scanSucceeded() {
    if (light_ && canvas_->geometry().intersects(rect())) light_->complete();
}
QString SelectionOverlay::hintText() const {
    const auto &keys = Shortcuts::instance();
    if (session_->recordingMode()) {
        return QStringLiteral("拖动选区  ·  %1 开始录制  ·  %2 取消")
            .arg(keys.hint("confirm"), keys.hint("cancel"));
    }
    if (!session_->automaticSelection()) {
        return QStringLiteral("拖动选择截图范围    ·    %1 取消").arg(keys.hint("cancel"));
    }
    return QStringLiteral("拖动选区 · 单击自动选区 · %1 切换 · Shift 手动 · %2 取消")
        .arg(keys.hint("next"), keys.hint("cancel"));
}
QRect SelectionOverlay::hintRect(const QString &text) const {
    const int w = QFontMetrics(hintFont(), this).horizontalAdvance(text) + 36;
    return {(width() - w) / 2, 28, w, 42};
}
QImage SelectionOverlay::refracted(LensPatch &cache, QRect box, double radius) const {
    const auto opts = Appearance::options();
    if (opts.reducedTransparency || opts.highContrast || opts.transparency <= 0) return {};
    const auto &frame = session_->frame();
    const auto top = localToPhysical(box.topLeft(), monitor_, size());
    const auto end = localToPhysical(box.bottomRight(), monitor_, size());
    const auto area = QRect(top, end)
                          .translated(-frame.physicalDesktop.topLeft())
                          .intersected(frame.pixels.rect());
    if (area.isEmpty()) return {};
    // Each overlay belongs to one immutable CaptureFrame. The clear lens uses
    // only that frame's pixels and geometry. Text, colour and zoom stay live.
    if (cache.source != area || cache.logicalSize != box.size() || cache.radius != radius ||
        cache.image.isNull()) {
        const auto patch = frame.pixels.copy(area);
        cache = {area, box.size(), radius,
                 Appearance::refractBackdrop(patch, patch.rect(), box.size(), radius,
                                             Appearance::Glass::Clear)};
    }
    return cache.image;
}
void SelectionOverlay::prepareReveal() {
    if (active_) {
        const auto box = hintRect(hintText());
        refracted(hintLens_, box, box.height() / 2.0);
    }
    if (monitor_.physical.contains(cursor_)) {
        refracted(loupeLens_, loupeRect(), Appearance::radius);
    }
}
QRect SelectionOverlay::loupeRect() const {
    const auto local = physicalToLocal(cursor_, monitor_, size()).toPoint();
    return {std::clamp(local.x() + 24, 12, std::max(12, width() - 184)),
            std::clamp(local.y() + 24, 12, std::max(12, height() - 210)), 172, 198};
}
QRectF SelectionOverlay::localRect(QRect r) const {
    return QRectF(
        physicalToLocal(r.topLeft(), monitor_, size()),
        physicalToLocal(QPointF(r.x() + r.width(), r.y() + r.height()), monitor_, size()));
}
void SelectionOverlay::updateAperture(QRect before, QRect after) {
    // Include both outlines and all eight moving handles, even when the
    // rounded logical bounds agree at a fractional display scale.
    constexpr int pad = 6;
    const QRect a = localRect(before).toAlignedRect();
    const QRect b = localRect(after).toAlignedRect();
    QRegion dirty;
    if (!before.isEmpty()) dirty |= a.adjusted(-pad, -pad, pad, pad);
    if (!after.isEmpty()) dirty |= b.adjusted(-pad, -pad, pad, pad);
    const QRect interior = a.intersected(b).adjusted(pad, pad, -pad, -pad);
    if (!interior.isEmpty()) dirty -= interior;
    dirty &= rect();
    if (!dirty.isEmpty()) update(dirty);
}
void SelectionOverlay::refresh(bool active, bool dragging) {
    active_ = active;
    const auto r = session_->selection();
    if (!dragging && session_->document()) {
        if (canvas_->document() != session_->document()) {
            canvas_->setDocument(session_->document());
        }
        const auto local = localRect(r);
        const auto geometry = local.toAlignedRect();
        canvas_->setGeometry(geometry);
        canvas_->setImageViewport(QRectF(local.topLeft() - geometry.topLeft(), local.size()));
        canvas_->show();
        canvas_->setAttribute(Qt::WA_TransparentForMouseEvents, !canvas_->selectionLocked());
    } else {
        canvas_->hide();
        if (!dragging && canvas_->document()) canvas_->setDocument({});
    }
    if (active && !dragging && !r.isEmpty()) {
        bar_->setDimensions(r.size());
        bar_->adjustSize();
        const auto local = localRect(r);
        int x = qRound(local.center().x() - bar_->width() / 2.0);
        int y = qRound(local.bottom()) + 12;
        if (y + bar_->height() > height() - 12) {
            y = qRound(local.top()) - bar_->height() - 12;
        }
        x = std::clamp(x, 12, std::max(12, width() - bar_->width() - 12));
        y = std::clamp(y, 12, std::max(12, height() - bar_->height() - 12));
        bar_->move(x, y);
        const auto toPhysical = [&](QRect logical) {
            const auto topLeft = localToPhysical(logical.topLeft(), monitor_, size());
            const auto bottomRight = localToPhysical(
                QPointF(logical.x() + logical.width(), logical.y() + logical.height()), monitor_,
                size());
            return QRect(topLeft,
                         QSize(bottomRight.x() - topLeft.x(), bottomRight.y() - topLeft.y()));
        };
        const QRect sample = toPhysical(bar_->geometry());
        if (sample != backdropSample_ || r != backdropSelection_) {
            backdropSample_ = sample;
            backdropSelection_ = r;
            const auto &frame = session_->frame();
            constexpr int pad = Appearance::glassSamplePadding;
            const QRect region = toPhysical(bar_->geometry().adjusted(-pad, -pad, pad, pad))
                                     .intersected(monitor_.physical);
            auto image = frame.pixels.copy(region.translated(-frame.physicalDesktop.topLeft()));
            {
                QPainter painter(&image);
                painter.fillRect(image.rect(), outsideSelection);
                const auto bright = r.intersected(region);
                if (!bright.isEmpty()) {
                    painter.drawImage(bright.translated(-region.topLeft()), frame.pixels,
                                      bright.translated(-frame.physicalDesktop.topLeft()));
                }
            }
            bar_->setBackdrop(image, sample.translated(-region.topLeft()));
        }
        if (bar_->isHidden()) {
            bar_->reveal();
        }
        bar_->raise();
    } else {
        bar_->hide();
    }
    update();
}
void SelectionOverlay::paintEvent(QPaintEvent *) {
    QPainter p(this);
    const auto &frame = session_->frame();
    const QRect source(monitor_.physical.topLeft() - frame.physicalDesktop.topLeft(),
                       monitor_.physical.size());
    p.drawImage(rect(), frame.pixels, source);
    const auto selection = session_->selection();
    const auto aperture = localRect(selection.isEmpty() ? session_->candidate() : selection);
    if (aperture.isEmpty()) {
        p.fillRect(rect(), outsideSelection);
    } else {
        QPainterPath shade;
        shade.addRect(rect());
        shade.addRect(aperture.intersected(rect()));
        p.fillPath(shade, outsideSelection);
    }
    if (bar_->isVisible()) {
        Appearance::drawToolbarShadow(p, bar_->geometry(), aperture.toAlignedRect());
    }
    if (selection.isEmpty() && !aperture.isEmpty()) {
        p.setPen(QPen(QColor(Appearance::Design::selectionFocus), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(aperture.adjusted(1, 1, -1, -1));
    }
    if (!selection.isEmpty()) {
        const QRectF local = aperture;
        QPainterPath outline;
        outline.addRect(local);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(QColor(Appearance::Design::selectionStroke), 3));
        p.setBrush(Qt::NoBrush);
        p.drawPath(outline);
        p.setPen(QPen(QColor(Appearance::Design::annotationWhite), 1));
        p.drawPath(outline);
        p.setPen(QPen(QColor(Appearance::Design::selectionStroke), 1));
        p.setBrush(QColor(Appearance::Design::selectionHandle));
        const QList<QPointF> handles = {local.topLeft(),
                                        local.topRight(),
                                        local.bottomLeft(),
                                        local.bottomRight(),
                                        {local.center().x(), local.top()},
                                        {local.center().x(), local.bottom()},
                                        {local.left(), local.center().y()},
                                        {local.right(), local.center().y()}};
        for (const auto &point : handles) {
            p.setRenderHint(QPainter::Antialiasing);
            p.drawEllipse(QRectF(point.x() - 3.5, point.y() - 3.5, 7, 7));
        }
    }
    auto glass = [&](LensPatch &cache, QRect box, double radius) {
        const auto image = refracted(cache, box, radius);
        if (!image.isNull()) {
            p.save();
            QPainterPath mask;
            mask.addRoundedRect(box, radius, radius);
            p.setRenderHints(QPainter::SmoothPixmapTransform | QPainter::Antialiasing);
            p.setClipPath(mask, Qt::IntersectClip);
            p.drawImage(box, image);
            p.fillRect(box, QColor(255, 255, 255, 208));
            p.restore();
        }
        Appearance::drawGlass(p, QRectF(box).adjusted(.75, .75, -.75, -.75), radius,
                              Appearance::Glass::Clear);
    };
    if (active_ && selection.isEmpty()) {
        const auto text = hintText();
        const auto box = hintRect(text);
        p.setFont(hintFont());
        glass(hintLens_, box, box.height() / 2.0);
        p.setPen(QColor(Appearance::Design::ink));
        p.drawText(box, Qt::AlignCenter, text);
    }
    if (selection.isEmpty() && monitor_.physical.contains(cursor_)) {
        const auto box = loupeRect();
        const auto point = cursor_ - frame.physicalDesktop.topLeft();
        p.setRenderHint(QPainter::Antialiasing);
        glass(loupeLens_, box, Appearance::radius);
        const QRectF pixels(box.x() + Appearance::inset, box.y() + Appearance::inset, 156, 120);
        QPainterPath clip;
        clip.addRoundedRect(pixels, Appearance::controlRadius, Appearance::controlRadius);
        p.save();
        p.setClipPath(clip);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        p.fillRect(pixels, Qt::white);
        p.drawImage(pixels, frame.pixels, QRect(point - QPoint(6, 4), QSize(13, 9)));
        p.restore();
        if (frame.pixels.rect().contains(point)) {
            p.setFont(QFont(QStringList{"Geist", "Microsoft YaHei UI"}, 9));
            p.setPen(QColor(Appearance::Design::secondaryInk));
            p.drawText(QRect(box.x() + 12, box.y() + 133, 148, 20), Qt::AlignLeft,
                       QString("X %1   Y %2").arg(cursor_.x()).arg(cursor_.y()));
            const auto color = frame.pixels.pixelColor(point);
            p.setFont(QFont("Consolas", 13, QFont::DemiBold));
            p.setPen(QColor(Appearance::Design::ink));
            p.drawText(QRect(box.x() + 12, box.y() + 154, 148, 22), Qt::AlignLeft,
                       color.name().toUpper());
            p.setBrush(color);
            p.drawEllipse(QRectF(box.right() - 28, box.top() + 156, 15, 15));
            p.setFont(QFont(QStringList{"Geist", "Microsoft YaHei UI"}, 9));
            p.setPen(QColor(Appearance::Design::secondaryInk));
            p.drawText(QRect(box.x() + 12, box.y() + 176, 148, 16), Qt::AlignLeft,
                       Shortcuts::instance().hint("copy") + QStringLiteral(" 复制色值"));
        }
    }
}
void SelectionOverlay::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::RightButton) {
        emit session_->cancelled();
        return;
    }
    if (e->button() == Qt::LeftButton) {
        session_->press(this, localToPhysical(e->position(), monitor_, size()));
    }
}
void SelectionOverlay::mouseMoveEvent(QMouseEvent *e) {
    if (!(e->buttons() & Qt::LeftButton)) session_->cancelDrag();
    movePointer(localToPhysical(e->position(), monitor_, size()));
}
QRect SelectionOverlay::movePointer(QPoint physical) {
    const auto old = loupeRect();
    cursor_ = physical;
    session_->move(cursor_);
    session_->hover(cursor_);
    // The caustic shadow extends below the lens. Repaint the old shadow as well.
    const auto damage = (QRegion(old.adjusted(-6, -6, 6, 6)) |
                         loupeRect().adjusted(-6, -6, 6, 6)).intersected(rect());
    if (session_->selection().isEmpty()) {
        update(damage);
    }
    return damage.boundingRect();
}
void SelectionOverlay::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        session_->release(this, localToPhysical(e->position(), monitor_, size()));
    }
}
void SelectionOverlay::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        session_->requestOutput(false);
    }
}
bool SelectionOverlay::event(QEvent *e) {
    if (e->type() == QEvent::UngrabMouse || e->type() == QEvent::WindowDeactivate ||
        e->type() == QEvent::Hide) {
        session_->cancelDrag(this);
    }
    if (e->type() == QEvent::Leave && monitor_.physical.contains(cursor_)) {
        // The next mouse move on a different display goes to its own overlay.
        // Remove this display's old magnifier instead of leaving a ghost.
        if (session_->selection().isEmpty()) update(loupeRect().adjusted(-6, -6, 6, 6));
        cursor_ = monitor_.physical.topLeft() - QPoint(1, 1);
    }
    // QWidget normally consumes Tab for focus traversal before keyPressEvent.
    if (e->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(e);
        if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
            session_->key(key);
            return true;
        }
    }
    return QWidget::event(e);
}
void SelectionOverlay::keyPressEvent(QKeyEvent *e) {
    session_->key(e);
}
