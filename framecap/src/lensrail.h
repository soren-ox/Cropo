#pragma once
#include "appearance.h"
#include "control_lens.h"
#include <QAbstractButton>
#include <QButtonGroup>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVariant>
#include <algorithm>
#include <cmath>

// Native buttons own focus, keyboard navigation and accessibility. One lens
// travels across the entire strip and carries its velocity through reversals.
class LensRail final : public QWidget {
  public:
    explicit LensRail(Qt::Orientation orientation, QWidget *parent = nullptr)
        : QWidget(parent), group_(new QButtonGroup(this)), vertical_(orientation == Qt::Vertical) {
        setObjectName(vertical_ ? "categoryRail" : "viewRail");
        setSizePolicy(QSizePolicy::Fixed, vertical_ ? QSizePolicy::Preferred : QSizePolicy::Fixed);
        group_->setExclusive(true);
        connect(group_, &QButtonGroup::idToggled, this, [this](int i, bool on) {
            if (on) {
                position_.target = i;
                if (!isVisible() || Appearance::options().reducedMotion) {
                    settle();
                } else {
                    clock_.start();
                }
                update();
            }
        });
        clock_.setStep([this](double dt) {
            position_.advance(dt, Appearance::Motion::toolbarLens);
            if (position_.settled() || Appearance::options().reducedMotion) {
                settle();
            }
            update();
        });
    }
    QButtonGroup *buttons() const {
        return group_;
    }
    void attach(QAbstractButton *button, int id) {
        button->setCheckable(true);
        button->setProperty("sharedLens", true);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->installEventFilter(this);
        group_->addButton(button, id);
    }

  protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            const int forward = vertical_ ? Qt::Key_Down : Qt::Key_Right;
            const int back = vertical_ ? Qt::Key_Up : Qt::Key_Left;
            const int dir = key->key() == forward ? 1 : key->key() == back ? -1 : 0;
            const int count = group_->buttons().size();
            if (dir && count && key->modifiers() == Qt::NoModifier) {
                const int at = group_->id(static_cast<QAbstractButton *>(object));
                if (auto *next = group_->button((at + dir + count) % count)) {
                    next->setFocus(Qt::TabFocusReason);
                    next->click();
                    return true;
                }
            }
        }
        return QWidget::eventFilter(object, event);
    }
    void hideEvent(QHideEvent *event) override {
        settle();
        railPatch_ = lensPatch_ = {};
        QWidget::hideEvent(event);
    }
    void paintEvent(QPaintEvent *) override {
        const int last = group_->buttons().size() - 1;
        if (last < 0 || !group_->button(0) || !group_->button(last)) {
            return;
        }
        const auto opts = Appearance::options();
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF bounds = group_->button(0)->geometry().united(group_->button(last)->geometry());
        const auto plate = window()->property("liquidPlate").value<QImage>();
        const QPoint offset = mapTo(window(), QPoint());
        auto draw = [&](QRectF box, double radius, bool selected) {
            if (!plate.isNull() && opts.transparency > 0) {
                p.save();
                QPainterPath clip;
                clip.addRoundedRect(box, radius, radius);
                p.setClipPath(clip);
                auto &patch = selected ? lensPatch_ : railPatch_;
                const auto sample = box.translated(offset);
                if (patch.key != plate.cacheKey() || patch.box != sample || patch.radius != radius) {
                    patch = {plate.cacheKey(), sample, radius,
                             Appearance::Detail::lensPatch(plate, sample, radius,
                                                            selected ? 1.17 : 1.02)};
                }
                p.drawImage(box, patch.image);
                p.restore();
            }
            p.save();
            p.setOpacity(selected ? 1. : .57);
            Appearance::drawGlass(p, box, radius,
                                  selected ? Appearance::Glass::Accent : Appearance::Glass::Clear,
                                  selected ? .28 : 0, {.34, .13},
                                  selected ? Appearance::Rim::Selection : Appearance::Rim::Window);
            p.restore();
        };
        draw(bounds, vertical_ ? 21. : bounds.height() / 2, false);
        const double pos =
            std::clamp(std::lerp(position_.target, position_.value, opts.motion), 0., double(last));
        const int i = int(pos);
        auto *from = group_->button(i);
        auto *to = group_->button(std::min(i + 1, last));
        if (!from || !to) {
            return;
        }
        QRectF lens = QRectF(from->geometry()).adjusted(3, 3, -3, -3);
        lens.translate(QPointF(to->pos() - from->pos()) * (pos - i));
        const double stretch = opts.motion * std::min(8., std::abs(position_.velocity) * .56);
        lens = vertical_ ? lens.adjusted(0, -stretch, 0, stretch)
                         : lens.adjusted(-stretch, 0, stretch, 0);
        lens = lens.intersected(bounds.adjusted(2, 2, -2, -2));
        draw(lens, std::min(19., lens.height() / 2), true);
    }

  private:
    struct Patch {
        qint64 key = 0;
        QRectF box;
        double radius = 0;
        QImage image;
    };
    Patch railPatch_, lensPatch_;
    void settle() {
        clock_.stop();
        position_.value = position_.target;
        position_.velocity = 0;
    }
    QButtonGroup *group_;
    SpringValue position_{0, 0, 0};
    Appearance::FrameTrack clock_;
    const bool vertical_;
};
