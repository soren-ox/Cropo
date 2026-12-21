#include "liquidcontrols.h"
#include "optics.h"
#include <QPainter>
#include <QPainterPath>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <algorithm>
#include <cmath>

namespace {
using namespace Appearance;
constexpr Motion::SpringProfile travel{6.2831853 / 15, .7}, drag{6.2831853 / 40, 1},
    slide{6.2831853 / 30, 1};
void finish(SpringValue &s) {
    s.value = s.target;
    s.velocity = 0;
}
double unit(double v) {
    return std::clamp(v, 0., 1.);
}
void paintTrack(QPainter &p, const QRectF &track, double value, bool toggle) {
    QPainterPath rail;
    rail.addRoundedRect(track, track.height() / 2, track.height() / 2);
    p.fillPath(rail, QColor("#C6C5C9"));
    p.save();
    if (toggle) {
        p.setOpacity(p.opacity() * unit(value));
    } else {
        p.setClipRect(QRectF(track.topLeft(), QSizeF(track.width() * unit(value), track.height())),
                      Qt::IntersectClip);
    }
    p.fillPath(rail, QColor(Design::accent));
    p.restore();
}
void paintThumb(QWidget *w, QPainter &p, QRectF rail, QRectF knob, double amount, double fraction,
                bool toggle) {
    const auto opt = options();
    const double clear = unit(amount) * opt.transparency;
    const double r = knob.height() * .5;
    p.save();
    p.setPen(Qt::NoPen);
    // A fully pressed slider leaves just over one pixel under the thumb.
    // Let the penumbra taper into that space instead of chopping it off
    // at the bottom of the widget (visible at fractional display scales).
    const double shadowRoom = unit((w->height() - knob.bottom() - .35) / 3.17);
    for (int i = 1; i <= 4; ++i) {
        p.setBrush(QColor(28, 29, 36, 4 * (5 - i)));
        const double spread = i * .48;
        const QRectF shadow = knob.adjusted(-spread, 1.25 - spread, spread,
                                            (1.25 + spread) * shadowRoom);
        p.drawRoundedRect(shadow, r + spread, shadow.height() / 2);
    }
    QPainterPath lens;
    lens.addRoundedRect(knob, r, r);
    if (clear > .001) {
        const double scale = w->devicePixelRatioF();
        QImage texture(knob.size().toSize() * scale, QImage::Format_RGB32);
        texture.fill(QColor("#F3F3F5"));
        QPainter q(&texture);
        q.setRenderHint(QPainter::Antialiasing);
        q.scale(scale, scale);
        q.translate(-knob.topLeft());
        const auto face = w->window()->property("liquidPlate").value<QImage>();
        if (!face.isNull()) {
            q.drawImage(-w->mapTo(w->window(), QPoint()), face);
        }
        paintTrack(q, rail, fraction, toggle);
        q.end();
        const auto bent =
            Optics::render(texture, texture.rect(), texture.size(), r * scale, true, nullptr,
                           Optics::Backend::Software, Optics::Profile::Thumb);
        p.save();
        p.setClipPath(lens, Qt::IntersectClip);
        p.drawImage(knob, bent);
        p.setOpacity(p.opacity() * .62);
        drawGlass(p, knob, r, Glass::Clear, .55, {.32, .18}, Rim::Window);
        p.restore();
    }
    QLinearGradient white(knob.topLeft(), knob.bottomLeft());
    white.setColorAt(0, QColor(251, 251, 253, qRound((1 - clear) * 255)));
    white.setColorAt(.6, QColor(255, 255, 255, qRound((1 - clear) * 255)));
    white.setColorAt(1, QColor(248, 248, 250, qRound((1 - clear) * 255)));
    p.fillPath(lens, white);
    if (w->hasFocus() && w->testAttribute(Qt::WA_KeyboardFocusChange)) {
        p.setPen(QPen(QColor("#0064cc"), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(knob.adjusted(-1, -1, 1, 1), r + 1, r + 1);
    }
    p.restore();
}
} // namespace
LiquidSwitch::LiquidSwitch(const QString &title, QWidget *parent) : QCheckBox(parent) {
    setAccessibleName(title);
    setFixedSize(88, 46);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    connect(this, &QCheckBox::toggled, this, [this](bool on) {
        position_.target = on ? 1 : 0;
        animate();
    });
    clock_.setStep([this](double dt) {
        position_.advance(dt, dragging_ ? drag : travel);
        open_.target = held_ || std::abs(position_.target - position_.value) > .08;
        open_.advance(dt, Motion::press);
        if (options().reducedMotion || (position_.settled() && open_.settled())) {
            finish(position_);
            finish(open_);
            clock_.stop();
        }
        update();
    });
}
void LiquidSwitch::animate() {
    open_.target = held_ || std::abs(position_.value - position_.target) > .08;
    if (!isVisible() || options().reducedMotion) {
        finish(position_);
        open_ = {0, 0, 0};
        clock_.stop();
    } else {
        clock_.start();
    }
    update();
}
bool LiquidSwitch::hitButton(const QPoint &pos) const {
    return rect().contains(pos);
}
void LiquidSwitch::keyPressEvent(QKeyEvent *e) {
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        click();
        e->accept();
        return;
    }
    QCheckBox::keyPressEvent(e);
}
void LiquidSwitch::resetDrag() {
    held_ = dragging_ = false;
    setDown(false);
    position_.target = isChecked() ? 1. : 0.;
    animate();
}
bool LiquidSwitch::event(QEvent *e) {
    if (e->type() == QEvent::WindowDeactivate || e->type() == QEvent::Hide ||
        e->type() == QEvent::UngrabMouse || e->type() == QEvent::EnabledChange) {
        if (held_) {
            resetDrag();
        }
        if (e->type() == QEvent::Hide) {
            finish(position_);
            open_ = {0, 0, 0};
            clock_.stop();
        }
    }
    return QCheckBox::event(e);
}
void LiquidSwitch::mousePressEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton) {
        e->ignore();
        return;
    }
    held_ = true;
    dragging_ = false;
    setDown(true);
    startX_ = lastX_ = e->position().x();
    origin_ = position_.value;
    velocity_ = 0;
    sample_.start();
    animate();
}
void LiquidSwitch::mouseMoveEvent(QMouseEvent *e) {
    if (!held_) {
        return;
    }
    if (!(e->buttons() & Qt::LeftButton)) {
        resetDrag();
        return;
    }
    double x = e->position().x();
    if (std::abs(x - startX_) > 3) {
        dragging_ = true;
    }
    if (!dragging_) {
        return;
    }
    const double dt = std::max(1., sample_.nsecsElapsed() / 1e6);
    velocity_ = (x - lastX_) / dt;
    sample_.restart();
    lastX_ = x;
    const auto next = unit(origin_ + (x - startX_) / 22.);
    if (next == position_.target) return;
    position_.target = next;
    if (options().reducedMotion) animate();
    else clock_.start();
}
void LiquidSwitch::mouseReleaseEvent(QMouseEvent *e) {
    if (!held_ || e->button() != Qt::LeftButton) {
        return;
    }
    const double x = e->position().x();
    const bool drag = dragging_ || std::abs(x - startX_) > 3;
    held_ = dragging_ = false;
    setDown(false);
    if (drag) {
        // A compressed sequence can deliver the final movement only on release.
        bool on = std::abs(x - lastX_) <= 3 && sample_.elapsed() < 80 && std::abs(velocity_) > .11
                      ? velocity_ > 0
                      : origin_ + (x - startX_) / 22. > .5;
        setChecked(on);
        emit clicked(on);
    } else if (hitButton(e->position().toPoint())) {
        click();
    }
    resetDrag();
}
void LiquidSwitch::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled()) {
        p.setOpacity(.42);
    }
    const auto motion = options().motion;
    const double t = unit(std::lerp(position_.target, position_.value, motion));
    const double opening = std::clamp(open_.value, 0., 1.08) * motion;
    QRectF track(12, 9, 64, 28);
    paintTrack(p, track, t, true);
    const double growth = 1 + .55 * opening;
    QRectF knob(0, 0, 81 * 28. / 60 * growth, 51 * 28. / 60 * growth);
    knob.moveCenter(QPointF(33 + t * 22, 23));
    paintThumb(this, p, track, knob, opening, t, true);
}

LiquidSlider::LiquidSlider(const QString &title, QWidget *parent)
    : QSlider(Qt::Horizontal, parent) {
    setAccessibleName(title);
    setRange(0, 100);
    setPageStep(10);
    setSingleStep(1);
    setFixedHeight(68);
    setMinimumWidth(260);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    connect(this, &QSlider::valueChanged, this, [this](int n) {
        setCounter(qRound(position_.target * 100), n);
        position_.target = n / 100.;
        animate();
    });
    clock_.setStep([this](double dt) {
        const bool onlyReels = position_.settled() && open_.settled();
        position_.advance(dt, slide);
        open_.advance(dt, Motion::press);
        const auto opts = options();
        const bool rolling = !opts.reducedMotion && advanceCounter(dt / opts.motion);
        if (opts.reducedMotion || (position_.settled() && open_.settled() && !rolling)) {
            finish(position_);
            finish(open_);
            settleCounter();
            clock_.stop();
        }
        if (onlyReels && !opts.reducedMotion) {
            update(width() - 40, 0, 40, 20);
        } else {
            update();
        }
    });
}
void LiquidSlider::settleCounter() {
    int n = value();
    for (auto &reel : reels_) {
        reel = {};
        reel.digit = n % 10;
        reel.position = reel.digit;
        n /= 10;
    }
}
void LiquidSlider::setCounter(int oldValue, int n) {
    // Follow the direction of the slider, including 9→0 and 0→9. Retarget
    // from the current fractional position, even if the drag just reversed.
    const int dir = n < oldValue ? -1 : 1;
    const int last = n >= 100 ? 2 : n >= 10 ? 1 : 0;
    int place = 1;
    for (int i = 0; i < int(reels_.size()); ++i, place *= 10) {
        auto &r = reels_[i];
        const int digit = n / place % 10;
        if (i > last) {
            r = {};
            continue;
        }
        if (digit == r.digit) {
            continue;
        }
        r.entering = i > 0 && oldValue < place;
        r.carried = r.rolling;
        r.digit = digit;
        r.from = std::fmod(10 + r.position, 10.);
        r.travel = dir * std::fmod(10 + dir * (digit - r.from), 10.);
        if (r.carried && std::abs(r.travel) > 9.5) {
            r.travel -= dir * 10;
        }
        // One step is 130 ms. Limit long seeks so a scrub never builds a
        // queue of stale readings. Only isolated changes stagger columns.
        const bool scrub = r.carried || isSliderDown();
        r.elapsed = scrub ? 0 : -.09 * (last - i);
        r.duration = std::clamp(.13 * std::abs(r.travel), .035, scrub ? .20 : .39);
        r.rolling = true;
    }
}
bool LiquidSlider::advanceCounter(double dt) {
    bool active = false;
    for (auto &r : reels_) {
        if (!r.rolling) {
            continue;
        }
        r.elapsed += dt;
        const double t = unit(r.elapsed / r.duration);
        const double eased = r.carried ? t : t * t * (3 - 2 * t);
        r.position = r.from + r.travel * eased;
        if (r.elapsed >= r.duration + .74) {
            r.position = r.digit;
            r.rolling = false;
        }
        active |= r.rolling;
    }
    return active;
}
void LiquidSlider::paintCounter(QPainter &p, double motion) const {
    // Keep the font and tabular spacing fixed at rest. Only moving digits
    // rotate, with dimmer, smaller neighbours at the back of the drum.
    const int count = value() >= 100 ? 3 : value() >= 10 ? 2 : 1;
    const double cell = std::max(8, p.fontMetrics().horizontalAdvance(QLatin1Char('0')));
    p.save();
    p.setClipRect(QRectF(width() - 40, 0, 40, 20), Qt::IntersectClip);
    for (int i = 0; i < count; ++i) {
        const auto &r = reels_[i];
        const double x = width() - 4 - cell * (i + .5);
        const double pos = motion > 0 && r.rolling ? r.position : r.digit;
        const double land = unit((r.elapsed - r.duration) / .74);
        const double bounce = r.rolling && r.elapsed >= r.duration
                                  ? std::exp(-3 * land) * std::cos(9.424778 * land) * (1 - land)
                                  : 0;
        const double spread = r.rolling ? unit(r.elapsed / .09) *
                                              unit(1 - (r.elapsed - r.duration) / .20) * motion
                                        : 0;
        const int low = int(std::floor(pos));
        for (int d = low - 1; d <= low + 2; ++d) {
            const double delta = d - pos, distance = std::abs(delta);
            if (distance >= 1.45) {
                continue;
            }
            const int digit = (d + 10) % 10;
            if (r.entering && digit == 0) {
                continue;
            }
            const bool target = digit == r.digit;
            const double opacity = unit(1 - .83 * distance) *
                                   (1 - (1 - spread) * unit((distance - .45) / .55));
            if (opacity < .005) {
                continue;
            }
            const double lift = target ? -1.4 * bounce * motion : 0;
            const double size = 1 - .30 * std::min(1., distance) - .06 * spread -
                                (target ? .045 * bounce * motion : 0);
            p.save();
            p.setOpacity(p.opacity() * opacity);
            p.translate(x, 10 + 11.5 * std::sin(.872665 * delta) + lift);
            p.scale(size, size);
            p.drawText(QRectF(-8, -10, 16, 20), Qt::AlignCenter, QString::number(digit));
            p.restore();
        }
    }
    p.restore();
}
void LiquidSlider::animate() {
    open_.target = isSliderDown() ? 1 : 0;
    if (!isVisible() || options().reducedMotion) {
        finish(position_);
        finish(open_);
        settleCounter();
        clock_.stop();
    } else {
        clock_.start();
    }
    update();
}
QRectF LiquidSlider::track() const {
    return {58, 38, width() - 116., 12};
}
void LiquidSlider::seek(double x) {
    const auto rail = track();
    setValue(qRound(100 * unit((x - offset_ - rail.left()) / rail.width())));
}
void LiquidSlider::mousePressEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton || e->position().y() < 21) {
        e->ignore();
        return;
    }
    const auto rail = track();
    const double delta = e->position().x() - (rail.left() + value() * .01 * rail.width());
    offset_ = std::abs(delta) < 24.75 ? delta : 0.;
    setSliderDown(true);
    animate();
    seek(e->position().x());
}
void LiquidSlider::mouseMoveEvent(QMouseEvent *e) {
    if (isSliderDown()) {
        if (e->buttons() & Qt::LeftButton) {
            seek(e->position().x());
        } else {
            setSliderDown(false);
            animate();
        }
    }
}
void LiquidSlider::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && isSliderDown()) {
        seek(e->position().x());
        setSliderDown(false);
        animate();
    }
}
bool LiquidSlider::event(QEvent *event) {
    if (event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate ||
        event->type() == QEvent::UngrabMouse || event->type() == QEvent::EnabledChange) {
        if (isSliderDown()) {
            setSliderDown(false);
            animate();
        }
        if (event->type() == QEvent::Hide) {
            finish(position_);
            open_ = {0, 0, 0};
            settleCounter();
            clock_.stop();
        }
    }
    return QSlider::event(event);
}
void LiquidSlider::paintEvent(QPaintEvent *event) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QFont f = font();
    f.setWeight(QFont::Medium);
    f.setPixelSize(13);
    p.setFont(f);
    p.setPen(QColor(Design::ink));
    p.drawText(QRect(4, 0, width() - 44, 20), Qt::AlignVCenter | Qt::AlignLeft, accessibleName());
    p.setPen(QColor(Design::secondaryInk));
    const double motion = options().motion;
    paintCounter(p, motion);
    if (event->rect().bottom() < 20) {
        return;
    }
    p.setPen(QPen(QColor(Design::secondaryInk), 1.5, Qt::SolidLine, Qt::RoundCap));
    for (int side : {-1, 1}) {
        QPointF c(side < 0 ? 10 : width() - 10, 44);
        if (objectName() == "glass/motion") {
            p.drawLine(c + QPointF(-5, 0), c + QPointF(5, 0));
            if (side > 0) {
                p.drawLine(c + QPointF(0, -5), c + QPointF(0, 5));
            }
        } else {
            p.setBrush(side < 0 ? QColor(Design::secondaryInk) : QColor(0, 0, 0, 0));
            p.drawEllipse(c, 5.7, 5.7);
        }
    }
    const auto rail = track();
    const double t = unit(std::lerp(position_.target, position_.value, motion));
    paintTrack(p, rail, t, false);
    double opening = std::clamp(open_.value, 0., 1.03) * motion;
    double speed = std::clamp(position_.velocity * rail.width() / 1050., -1., 1.) * opening;
    const double k = rail.height() / 32.;
    const double w = k * (132 + 113 * opening) * (1 + .04 * std::abs(speed));
    const double h = k * (68 + 52 * opening) * (1 - .04 * std::abs(speed));
    QRectF knob(0, 0, w, h);
    const double x = std::clamp(rail.left() + rail.width() * t + speed * 22 * k, w * .5 + 21,
                                width() - w * .5 - 21);
    knob.moveCenter(QPointF(x, rail.center().y()));
    paintThumb(this, p, rail, knob, opening, t, false);
}
