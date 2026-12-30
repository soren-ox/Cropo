#include "launchertabs.h"
#include "appearance_shadow.h"
#include "control_lens.h"
#include <QApplication>
#include <QDynamicPropertyChangeEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
constexpr int margin = 55, pitch = 114, pad = 10;
constexpr int top = 20, height = 82;
constexpr QRect bar(margin, top, pitch * 4 + 2 * pad, height);
constexpr double center(int i) { return margin + pad + pitch * (i + .5); }
struct TabTone {
    QColor ink, accent, shell, selection;
    QColor rimStart, rimLeft, rimRight, rimEnd;
    QColor lensStart, lensCenter, lensEnd, lensRim;
};
const TabTone lightTone{
    QColor(Appearance::Design::ink), QColor("#0055b3"), Qt::white, QColor(0, 0, 0, 19),
    QColor(99, 125, 148, 45), QColor(130, 145, 158, 9),
    QColor(97, 118, 138, 14), QColor(88, 110, 132, 48),
    QColor(245, 251, 255, 180), QColor(241, 248, 255, 139),
    QColor(215, 235, 255, 166), QColor(65, 121, 181, 60)
};
const TabTone darkTone{
    Qt::white, QColor("#7ac0ff"), QColor(41, 42, 46), QColor(0, 0, 0, 87),
    QColor(188, 208, 230, 90), QColor(169, 182, 196, 10),
    QColor(110, 119, 131, 8), QColor(203, 215, 231, 82),
    QColor(121, 185, 244, 66), QColor(20, 33, 48, 108),
    QColor(77, 128, 169, 60), QColor(165, 208, 247, 80)
};

class TabAction final : public QPushButton {
  public:
    using QPushButton::QPushButton;
  protected:
    void paintEvent(QPaintEvent *) override {} // Composited in LauncherTabs.
};
} // namespace

LauncherTabs::LauncherTabs(QWidget *parent) : QWidget(parent) {
    setObjectName("launcherTabs");
    setGeometry(17, 262, 2 * margin + bar.width(), 2 * top + bar.height());
    const char *ids[] = {"capture", "recordRegion", "pastePin", "panelHistory"};
    const QString titles[] = {QStringLiteral("开始截图"), QStringLiteral("选区录屏"),
                              QStringLiteral("剪贴板贴图"), QStringLiteral("截图历史")};
    for (int i = 0; i < 4; ++i) {
        auto *b = new TabAction(titles[i], this);
        buttons_[i] = b;
        b->setObjectName(ids[i]);
        b->setAccessibleName(i ? titles[i] : QStringLiteral("开始区域截图"));
        b->setAutoDefault(false);
        // Also receive a move with no buttons if Windows drops the release.
        b->setMouseTracking(true);
        b->setCursor(Qt::PointingHandCursor);
        const int left = i == 0 ? bar.x() : bar.x() + pad + i * pitch;
        b->setGeometry(left, bar.y(), pitch + (i == 0 || i == 3 ? pad : 0), bar.height());
        b->installEventFilter(this);
        connect(b, &QPushButton::clicked, this, [this, i] { select(Item(i)); });
    }
    refreshTone();
    motion_.setStep([this](double dt) { step(dt); });
    reset();
    window()->installEventFilter(this);
}

void LauncherTabs::refreshTone() {
    // Swap glyphs only when the panel changes tone, leaving the active
    // command, lens position and spring velocities untouched.
    smoked_ = window()->property("smokedGlass").toBool();
    const auto &tone = smoked_ ? darkTone : lightTone;
    const char *symbols[] = {"capture", "record", "paste", "history"};
    for (int i = 0; i < 4; ++i) {
        normal_[i] = Appearance::icon(symbols[i], tone.ink).pixmap(48, 48);
        accent_[i] = Appearance::icon(symbols[i], tone.accent).pixmap(48, 48);
    }
    update();
}

void LauncherTabs::select(Item item) {
    // Tray actions and global shortcuts also change the current command.
    // Keep keyboard focus in sync only if it was inside the bar.
    if (auto *focus = window()->focusWidget(); focus && isAncestorOf(focus))
        buttons_[item]->setFocus(Qt::OtherFocusReason);
    selected_ = item;
    retarget(center(item), 0);
}

void LauncherTabs::reset() {
    motion_.stop();
    pressed_ = keyboard_ = -1;
    dragging_ = false;
    raised_.invalidate();
    x_ = {center(selected_), 0, center(selected_)};
    lift_ = zoom_ = pull_ = {0, 0, 0};
}

void LauncherTabs::hideEvent(QHideEvent *event) {
    reset();
    patch_ = {};
    plateKey_ = 0;
    QWidget::hideEvent(event);
}

void LauncherTabs::retarget(double position, double pull) {
    x_.target = position;
    zoom_.target = pressed_ >= 0 ? 1 : 0;
    pull_.target = pull;
    if (pressed_ >= 0) lift_.target = 1;
    if (Appearance::options().reducedMotion || !isVisible()) {
        motion_.stop();
        raised_.invalidate();
        lift_ = zoom_ = pull_ = {0, 0, 0};
        x_ = {position, 0, position};
        update();
    } else {
        motion_.start();
    }
}

void LauncherTabs::step(double dt) {
    using Appearance::Motion::SpringProfile;
    if (pressed_ < 0 && (!raised_.isValid() ||
        (raised_.elapsed() >= 220 && std::abs(x_.value - x_.target) < 8))) {
        lift_.target = 0;
        raised_.invalidate();
    }
    bool live = pressed_ < 0 && raised_.isValid();
    auto run = [&](SpringValue &s, SpringProfile profile) {
        s.advance(dt, profile);
        if (s.settled()) s = {s.target, 0, s.target};
        else live = true;
    };
    run(x_, {dragging_ ? .2 : .4, .85});
    run(lift_, {.25, 1});
    run(zoom_, pressed_ >= 0 ? SpringProfile{.314,.625} : SpringProfile{.36,.60});
    run(pull_, {pressed_ >= 0 ? .18 : .36, pressed_ >= 0 ? .85 : .60});
    if (!live) motion_.stop();
    update();
}

int LauncherTabs::hit(QPointF p) const {
    if (!QRectF(bar).contains(p)) return -1;
    const int i = std::clamp(int((p.x() - margin - pad) / pitch), 0, 3);
    return buttons_[i]->isEnabled() ? i : -1;
}

void LauncherTabs::release(int index) {
    if (pressed_ < 0) return;
    pressed_ = -1;
    dragging_ = false;
    if (index < 0) {
        raised_.invalidate();
        retarget(center(selected_), 0);
    } else {
        // Commit only the item under the final release, even if the lens
        // still carries velocity from a quick reversal.
        buttons_[index]->setFocus(Qt::MouseFocusReason);
        buttons_[index]->click();
    }
}

bool LauncherTabs::eventFilter(QObject *object, QEvent *event) {
    const auto type = event->type();
    if (object == window()) {
        if (type == QEvent::WindowDeactivate) release(-1);
        if (type == QEvent::DynamicPropertyChange &&
            static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "smokedGlass")
            refreshTone();
        return false;
    }
    const auto it = std::find(buttons_.begin(), buttons_.end(), object);
    if (it == buttons_.end()) return false;
    const int i = int(it - buttons_.begin());
    auto *b = buttons_[i];
    if (type == QEvent::EnabledChange || type == QEvent::UngrabMouse) {
        if (pressed_ == i) release(-1);
        update();
    } else if (type == QEvent::FocusOut) {
        keyboard_ = -1;
        update();
    } else if (type == QEvent::FocusIn) {
        const auto reason = static_cast<QFocusEvent *>(event)->reason();
        if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason) {
            keyboard_ = i;
            update();
        }
    } else if (type == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Escape && pressed_ >= 0) {
            release(-1);
            return true;
        }
        if (pressed_ >= 0) return true;
        if (key == Qt::Key_Left || key == Qt::Key_Right) {
            const int delta = key == Qt::Key_Left ? -1 : 1;
            for (int j = 1; j <= 4; ++j) {
                auto *next = buttons_[(i + delta * j + 4) % 4];
                if (!next->isEnabled()) continue;
                next->setFocus(Qt::TabFocusReason);
                break;
            }
            return true;
        }
        if (key == Qt::Key_Enter || key == Qt::Key_Return) {
            if (!static_cast<QKeyEvent *>(event)->isAutoRepeat()) b->click();
            return true;
        }
    } else if (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick ||
               type == QEvent::MouseMove || type == QEvent::MouseButtonRelease) {
        auto *e = static_cast<QMouseEvent *>(event);
        const auto p = b->mapTo(this, e->position());
        if (type == QEvent::MouseMove) {
            if (pressed_ < 0) return false;
            if (!(e->buttons() & Qt::LeftButton)) {
                release(-1);
                return true;
            }
            if ((p - origin_).manhattanLength() >= QApplication::startDragDistance()) dragging_ = true;
            if (dragging_) {
                const double overflow = p.x() - std::clamp(p.x(), double(bar.x()), double(bar.x()+bar.width()));
                retarget(std::clamp(p.x(), center(0), center(3)), 32 * std::tanh(overflow / 74));
            }
            return true;
        }
        if (e->button() != Qt::LeftButton) return false;
        if (type == QEvent::MouseButtonRelease) {
            release(hit(p));
        } else if (b->isEnabled() && hit(p) == i) {
            keyboard_ = -1;
            pressed_ = i;
            dragging_ = false;
            origin_ = p;
            raised_.restart();
            retarget(center(i), 0);
        }
        return true;
    }
    return false;
}

void LauncherTabs::paintEvent(QPaintEvent *) {
    const auto options = Appearance::options();
    const auto &tone = smoked_ ? darkTone : lightTone;
    const double lift = std::clamp(lift_.value, 0., 1.) * options.motion;
    const double pull = pull_.value * options.motion;
    const double z = 1 + .039 * zoom_.value * options.motion;
    const auto plate = window()->property("liquidPlate").value<QImage>();
    if (plateKey_ != plate.cacheKey()) {
        plateKey_ = plate.cacheKey();
        const QRect area(mapTo(window(), bar.topLeft()), bar.size());
        patch_ = Appearance::Detail::lensPatch(plate, area, bar.height() * .5);
    }
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto mid = QRectF(bar).center();
    p.translate(mid + QPointF(pull * .5, 0));
    p.scale(z + std::abs(pull) / bar.width(), z);
    p.translate(-mid);

    const double r = bar.height() * .5;
    QPainterPath shell;
    shell.addRoundedRect(QRectF(bar), r, r);
    p.setPen(Qt::NoPen);
    if (options.transparency > 0) Appearance::Detail::drawPillShadow(p, bar, smoked_);
    p.save();
    p.setClipPath(shell);
    if (!patch_.isNull() && options.transparency > 0) p.drawImage(bar, patch_);
    auto wash = tone.shell;
    wash.setAlpha(255 - qRound((smoked_ ? 72 : 77) * options.transparency));
    p.fillRect(bar, wash);
    QLinearGradient shine(bar.topLeft(), bar.bottomRight());
    shine.setColorAt(0, tone.rimStart);
    shine.setColorAt(.26, tone.rimLeft);
    shine.setColorAt(.68, tone.rimRight);
    shine.setColorAt(1, tone.rimEnd);
    p.strokePath(shell, QPen(shine, 2.2));
    p.restore();

    // A single constant-size displacement map for the shared bar. While
    // lifted, the lens magnifies a moving crop without rebuilding the map.
    const double w = pitch + 10 + 20 * lift;
    const double h = bar.height() - 10 + 20 * lift;
    const double cx = x_.value;
    const QRectF lens(cx - w * .5, mid.y() - h * .5, w, h);
    QPainterPath pill;
    pill.addRoundedRect(lens, h/2, h/2);
    p.fillPath(pill, tone.selection);
    if (lift > 0 && options.transparency > 0) {
        p.save();
        p.setClipPath(pill);
        p.setOpacity(lift * options.transparency);
        if (!patch_.isNull()) {
            const double dpr = patch_.devicePixelRatio();
            const double k = dpr / (1. + .22 * lift);
            QRectF source(0, 0, w * k, h * k);
            source.moveCenter(QPointF((cx - bar.x()) * dpr, patch_.height() * .5));
            source.moveLeft(std::clamp(source.left(), 0., patch_.width() - source.width()));
            p.drawImage(lens, patch_, source);
        }
        QLinearGradient gleam(lens.topLeft(), lens.bottomLeft());
        gleam.setColorAt(0, tone.lensStart);
        gleam.setColorAt(.46, tone.lensCenter);
        gleam.setColorAt(1, tone.lensEnd);
        p.fillPath(pill, gleam);
        p.strokePath(pill, QPen(tone.lensRim, 2.5));
        p.restore();
    }
    auto label = font();
    label.setPixelSize(13);
    label.setWeight(QFont::DemiBold);
    label.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    label.setHintingPreference(QFont::PreferNoHinting);
    p.setFont(label);
    for (int i = 0; i < 4; ++i) {
        const double distance = std::abs(cx - center(i)) / pitch;
        const double amount = std::clamp(1. - distance, 0., 1.);
        const auto *b = buttons_[i];
        p.save();
        p.translate(center(i), mid.y());
        if (!b->isEnabled()) p.setOpacity(.38);
        if (keyboard_ == i) {
            p.setPen(QPen(tone.accent, 1.6));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(-55, -34, 110, 68), 34, 34);
        }
        const double magnify = 1. + .16 * lift * amount;
        p.scale(magnify, magnify);
        const double mix = std::clamp((amount - .26) / .48, 0., 1.);
        const QRectF symbol(-17, -27, 34, 34);
        const auto opacity = p.opacity();
        if (mix < 1) {
            p.setOpacity(opacity * (1-mix));
            p.drawPixmap(symbol, normal_[i], normal_[i].rect());
        }
        if (mix > 0) {
            p.setOpacity(opacity * mix);
            p.drawPixmap(symbol, accent_[i], accent_[i].rect());
        }
        p.setOpacity(opacity);
        const auto channel = [mix](int start, int end) {
            return start - qRound((start - end) * mix);
        };
        p.setPen(QColor(channel(tone.ink.red(), tone.accent.red()),
                        channel(tone.ink.green(), tone.accent.green()),
                        channel(tone.ink.blue(), tone.accent.blue())));
        p.drawText(QRectF(-54, 8, 108, 20), Qt::AlignCenter, b->text());
        p.restore();
    }
}
