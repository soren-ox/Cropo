#include "appearance.h"
#include "optics.h"
#include "control_lens.h"
#include <QAbstractItemModel>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QStyleOptionButton>
#include <algorithm>
#include <cmath>

namespace {
bool canSelect(const QPersistentModelIndex &index) {
    return index.isValid() && index.flags().testFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
}
} // namespace

GlassComboBox::GlassComboBox(QWidget *parent) : QComboBox(parent) {
    timer_.setStep([this](double dt) {
        chevron_.advance(dt, Appearance::Motion::chevron);
        if (chevron_.settled() || Appearance::options().reducedMotion ||
            Appearance::options().highContrast) {
            chevron_.value = chevron_.target;
            chevron_.velocity = 0;
            timer_.stop();
        }
        update();
    });
}
void GlassComboBox::openChevron(bool open) {
    chevron_.target = open ? 1 : 0;
    if (Appearance::options().reducedMotion || Appearance::options().highContrast || !isVisible()) {
        chevron_.value = chevron_.target;
        chevron_.velocity = 0;
        timer_.stop();
    } else if (!timer_.isActive()) {
        timer_.start();
    }
    update();
}
void GlassComboBox::showPopup() {
    if (popup_ || !isEnabled() || count() == 0) {
        return;
    }
    if (isEditable() || count() > 16) {
        opensAbove_ = false;
        QComboBox::showPopup();
        openChevron(true);
        return;
    }
    auto *popup = new SurfaceMenu(this);
    popup_ = popup;
    const QRect trigger(mapToGlobal(QPoint()), size());
    popup->setObjectName("comboOptions");
    popup->setProperty("growthSource", trigger);
    popup->setMinimumWidth(std::max(112, width()));
    QAction *initial = nullptr;
    for (int i = 0; i < count(); ++i) {
        const QPersistentModelIndex index(model()->index(i, modelColumn(), rootModelIndex()));
        auto *action = popup->addAction(itemIcon(i), itemText(i).replace("&", "&&"));
        action->setCheckable(true);
        action->setChecked(currentIndex() == i);
        action->setEnabled(canSelect(index));
        if (action->isEnabled() && action->isChecked()) initial = action;
        connect(action, &QAction::triggered, this, [this, index] {
            // A model may have changed while the popup was open.
            if (index.model() != model() || index.parent() != rootModelIndex() ||
                !canSelect(index)) return;
            const auto row = index.row();
            const auto text = itemText(row);
            const QPointer<GlassComboBox> guard(this);
            setCurrentIndex(row);
            if (guard) emit activated(row);
            if (guard) emit textActivated(text);
        });
    }
    connect(popup, &QMenu::aboutToHide, this, [this, popup] {
        popup_.clear();
        popup->setObjectName(QString());
        openChevron(false);
        popup->deleteLater();
    });
    popup->ensurePolished();
    const auto menuSize = popup->sizeHint().expandedTo(popup->minimumSize());
    auto *monitor = QGuiApplication::screenAt(trigger.center());
    const auto area = (monitor ? monitor : screen())->availableGeometry();
    constexpr int gap = 12;
    const int below = area.bottom() - trigger.bottom();
    const int above = trigger.top() - area.top();
    opensAbove_ = below < menuSize.height() + gap && above > below;
    const int y = opensAbove_ ? trigger.top() - gap - menuSize.height() : trigger.bottom() + 1 + gap;
    const int x = trigger.left() + (trigger.width() - menuSize.width()) / 2;
    openChevron(true);
    popup->popup(QPoint(std::clamp(x, area.left(), std::max(area.left(), area.right() + 1 - menuSize.width())),
                        std::clamp(y, area.top(), std::max(area.top(), area.bottom() + 1 - menuSize.height()))));
    if (popup_ && initial) popup->setActiveAction(initial);
}
void GlassComboBox::hidePopup() {
    if (popup_) popup_->close();
    QComboBox::hidePopup();
    openChevron(false);
}
void GlassComboBox::paintEvent(QPaintEvent *event) {
    if (isEditable()) {
        QComboBox::paintEvent(event);
        return;
    }
    QPainter p(this);
    const double open = std::clamp(chevron_.value, 0., 1.);
    const double pull = 4 * open * (1 - open) * Appearance::options().motion;
    p.translate(0, (opensAbove_ ? -1. : 1.) * pull);
    const auto r = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.save();
    p.setOpacity(.68 * (1 - open));
    if (open < 1) Appearance::drawGlass(p, r, r.height() / 2, Appearance::Glass::Clear);
    p.setOpacity(.68 * open);
    if (open > 0) Appearance::drawGlass(p, r, r.height() / 2, Appearance::Glass::Accent);
    p.restore();
    p.setPen(QColor(Appearance::Design::ink));
    p.drawText(rect().adjusted(11, 0, -23, 0), Qt::AlignLeft | Qt::AlignVCenter,
               fontMetrics().elidedText(currentText(), Qt::ElideRight, width() - 34));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(palette().color(QPalette::ButtonText), 1.4, Qt::SolidLine, Qt::RoundCap,
                  Qt::RoundJoin));
    p.translate(width() - 13, height() / 2.0);
    p.rotate(180 * chevron_.value);
    p.drawLine(QPointF(-3, -1.5), QPointF(0, 1.5));
    p.drawLine(QPointF(0, 1.5), QPointF(3, -1.5));
}

// Motion is local paint transforms/opacity. Hit rectangles and layout never move.
// The controls share the on-demand frame clock.
class ButtonMotion : public QObject {
  public:
    explicit ButtonMotion(QAbstractButton *button) : QObject(button), button_(button) {
        button->setProperty("customPaint", true);
        button->setCursor(Qt::PointingHandCursor);
        hoverY_.target = hover_.target = press_.target = pullX_.target = pullY_.target = 0;
        selection_.value = selection_.target = button->isChecked() ? 1 : 0;
        button->setAttribute(Qt::WA_Hover);
        button->setMouseTracking(true);
        button->installEventFilter(this);
        connect(button, &QAbstractButton::pressed, this, [this] { retarget(); });
        connect(button, &QAbstractButton::released, this, [this] { retarget(); });
        connect(button, &QAbstractButton::toggled, this, [this] { retarget(); });
        timer_.setStep([this](double dt) {
            if (Appearance::options().reducedMotion) {
                snap();
                return;
            }
            hover_.advance(dt, Appearance::Motion::hoverX);
            hoverY_.advance(dt, Appearance::Motion::hoverY);
            // This spring changes the inset by only 1.35 logical pixels.
            // Stop once the remaining displacement and velocity together
            // cannot move it by even .02 px, including a late pointer enter.
            const auto profile = Appearance::Motion::hoverY;
            const double omega = 6.283185307179586 / profile.response;
            if (1.35 * std::hypot(hoverY_.value - hoverY_.target, hoverY_.velocity / omega) < .02) {
                hoverY_.value = hoverY_.target;
                hoverY_.velocity = 0;
            }
            press_.advance(dt, Appearance::Motion::press);
            selection_.advance(dt, Appearance::Motion::buttonSelection);
            pullX_.advance(dt, Appearance::Motion::drag);
            pullY_.advance(dt, Appearance::Motion::drag);
            if (contact_.isValid()) {
                // Use monotonic time rather than counting frame callbacks.
                // A stalled UI thread must not leave light behind on release.
                const double age = contact_.nsecsElapsed() / 1e9;
                const double tail = following_ ? 0. : std::max(0., age - std::max(.2, releaseAt_));
                glow_ = (1 - std::exp(-60 * age)) * std::exp(-5.5 * tail);
                spread_ = 1 - std::exp(-5 * age);
                if (!following_ && tail >= .94) {
                    contact_.invalidate();
                    glow_ = 0;
                    button_->setProperty("pressAnchor", QVariant());
                }
            }
            button_->update();
            if (hover_.settled() && press_.settled() && selection_.settled() && pullX_.settled() &&
                pullY_.settled() && hoverY_.settled() &&
                (following_ ? spread_ > .998 : glow_ < .006)) {
                snap();
            }
        });
    }
    void paint() {
        auto *b = button_;
        const auto options = Appearance::options();
        if (options.reducedMotion && timer_.isActive()) {
            snap();
        }
        QPainter p(b);
        p.setClipRect(QRectF(b->rect()).adjusted(.95, .95, -.95, -.95));
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!b->isEnabled()) {
            p.setOpacity(0.48);
        }
        const bool primary = b->objectName() == "capture" || b->property("confirm").toBool();
        const bool swatch = b->property("colorSwatch").toBool();
        const bool grouped = b->property("sharedLens").toBool();
        const bool brand = b->objectName() == "brand";
        const bool tint = primary || b->property("dangerGlass").toBool();
        const bool labelled = qobject_cast<QPushButton *>(b);
        const bool inlineAction = b->property("inline").toBool();
        const bool sidebar = b->property("sidebar").toBool();
        const bool faceAlways =
            (!inlineAction && (labelled || b->iconSize().width() <= 18)) && !swatch && !grouped;
        const double hovered = std::clamp(hover_.value, 0., 1.);
        const double pressed = std::clamp(press_.value, -.12, 1.08);
        const double selected = std::clamp(selection_.value, 0., 1.);
        const double motion = options.motion;
        const auto pull = QPointF(pullX_.value, pullY_.value) * motion;
        const double pad = labelled ? 4.5 : 3.5;
        const double dx =
            pad - motion * (1.45 * hover_.value + 1.18 * pressed + .35 * std::abs(pull.x()));
        const double dy =
            pad - motion * (1.35 * hoverY_.value + 1.12 * pressed + .35 * std::abs(pull.y()));
        QRectF r = QRectF(b->rect()).adjusted(dx, dy, -dx, -dy).translated(pull);
        r = r.intersected(QRectF(b->rect()).adjusted(1, 1, -1, -1));
        const double radius = std::min(r.width(), r.height()) * .5;
        const double active = std::max(hovered, std::max(grouped ? 0. : selected, glow_ * motion));
        if (!swatch && (tint || (!grouped && (faceAlways || active > .001)))) {
            p.save();
            if (!tint && !faceAlways) {
                p.setOpacity(p.opacity() * active * (brand ? .40 : 1.));
            }
            const auto material = b->property("dangerGlass").toBool() ? Appearance::Glass::Danger
                                  : (tint || (selected > .01 && !brand && !grouped) ||
                                     (inlineAction && !brand && hovered > .01))
                                      ? Appearance::Glass::Accent
                                      : Appearance::Glass::Clear;
            if (options.transparency > 0 && !grouped) {
                auto *parent = b->parentWidget();
                while (parent && !parent->isWindow() &&
                       !parent->property("liquidPlate").isValid()) {
                    parent = parent->parentWidget();
                }
                const auto source =
                    parent ? parent->property("liquidPlate").value<QImage>() : QImage();
                if (!source.isNull()) {
                    double scale = source.devicePixelRatio();
                    const auto region =
                        QRectF(b->mapTo(parent, r.topLeft()) * scale, r.size() * scale)
                            .toAlignedRect()
                            .intersected(source.rect());
                    if (!region.isEmpty()) {
                        if (lastRegion_ != region || sourceKey_ != source.cacheKey()) {
                            lastRegion_ = region;
                            sourceKey_ = source.cacheKey();
                            refraction_=Appearance::Detail::lensPatch(source,QRectF(b->mapTo(parent,r.topLeft()),r.size()),radius);
                        }
                        p.save();
                        QPainterPath path;
                        path.addRoundedRect(r, radius, radius);
                        p.setClipPath(path, Qt::IntersectClip);
                        p.setOpacity(.68 * p.opacity());
                        p.drawImage(r, refraction_);
                        p.restore();
                    }
                }
            }
            // Project the original contact into the animated lens. It never
            // jumps to another control or chases the cursor while dragging.
            const QPointF anchor((pressOrigin_.x() - r.left()) / r.width(),
                                 (pressOrigin_.y() - r.top()) / r.height());
            Appearance::drawGlass(p, r, radius, material, glow_ * motion, anchor,
                                  Appearance::Rim::Button, spread_);
            p.restore();
        }
        if (b->hasFocus() && keyboardFocus_) {
            p.setPen(QPen(QColor(18, 96, 185, options.highContrast ? 255 : 220), 1.5));
            p.setBrush(Qt::NoBrush);
            const auto focus = QRectF(b->rect()).adjusted(1, 1, -1, -1);
            p.drawRoundedRect(focus, focus.height() / 2, focus.height() / 2);
        }
        const double pulse = 1 + motion * (.025 * hovered - .064 * pressed);
        QPointF center = QRectF(b->rect()).center();
        p.translate(center + pull * .72);
        p.scale(pulse, pulse);
        p.translate(-center);
        if (swatch) {
            paintSwatch(p, selected, hovered, pressed);
            return;
        }
        p.setFont(b->font());
        const auto content = QRectF(b->rect()).adjusted(6, 0, -6, 0);
        QRectF textRect = content;
        if (!b->icon().isNull()) {
            const auto size = b->iconSize();
            QRect iconRect(QPoint(), size);
            if (b->text().isEmpty()) {
                iconRect.moveCenter(b->rect().center());
            } else {
                const int entire = size.width() + 7 + p.fontMetrics().horizontalAdvance(b->text());
                iconRect.moveLeft(
                    std::max(qRound(content.left()), qRound(content.center().x() - entire / 2.0)));
                if (sidebar) {
                    iconRect.moveLeft(15);
                }
                iconRect.moveTop(qRound(content.center().y() - size.height() / 2.0));
                textRect.setLeft(iconRect.right() + 8);
                textRect.setRight(
                    std::min(content.right(), textRect.left() + entire - size.width() - 7));
            }
            p.save();
            if (brand) {
                const QPointF c = QRectF(iconRect).center();
                p.translate(c);
                p.rotate(motion * (hover_.value * 9 - pressed * 18));
                p.scale(1 + motion * hover_.value * .05, 1 + motion * hover_.value * .05);
                p.translate(-c);
            }
            b->icon().paint(&p, iconRect, Qt::AlignCenter,
                            b->isEnabled() ? QIcon::Normal : QIcon::Disabled,
                            b->isChecked() ? QIcon::On : QIcon::Off);
            p.restore();
        }
        p.setPen(QColor(b->window()->property("smokedGlass").toBool() ? "#f5f5f7"
                                                                      : Appearance::Design::ink));
        p.drawText(textRect, Qt::AlignCenter | Qt::TextShowMnemonic, b->text());
    }

  protected:
    bool eventFilter(QObject *, QEvent *event) override {
        switch (event->type()) {
        case QEvent::FocusIn: {
            const auto reason = static_cast<QFocusEvent *>(event)->reason();
            keyboardFocus_ = reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                             reason == Qt::ShortcutFocusReason;
            button_->update();
            break;
        }
        case QEvent::MouseButtonPress: {
            keyboardFocus_ = false;
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton) {
                pressOrigin_ = mouse->position();
                following_ = true;
                contact_.start();
                releaseAt_ = 0;
                spread_ = 0;
                button_->setProperty("pressAnchor", pressOrigin_);
                animate();
            }
            break;
        }
        case QEvent::MouseMove:
            if (following_ && !(static_cast<QMouseEvent *>(event)->buttons() & Qt::LeftButton)) {
                // The release may have gone to a popup or another application.
                cancelContact();
                break;
            }
            if (following_ && !Appearance::options().reducedMotion) {
                const auto pos = static_cast<QMouseEvent *>(event)->position();
                auto delta = pos - pressOrigin_;
                if (button_->width() > button_->height() * 2.3) {
                    delta.setX(pos.x() - std::clamp(pos.x(), 0., double(button_->width())));
                }
                pullX_.target = 3.1*std::tanh(delta.x()/27.);
                pullY_.target = 2.65*std::tanh(delta.y()/24.);
                // The frame clock consumes the latest target. Painting once
                // per input report is wasteful on high polling-rate mice.
                if (!timer_.isActive()) animate();
            }
            break;
        case QEvent::MouseButtonRelease:
            if (static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton) {
                break;
            }

            if (contact_.isValid()) {
                releaseAt_ = contact_.nsecsElapsed() / 1e9;
            }
            following_ = false;
            pullX_.target = pullY_.target = 0;
            animate();
            break;
        case QEvent::Enter:
            hovered_ = true;
            retarget();
            break;
        case QEvent::Leave:
            hovered_ = false;
            retarget();
            break;
        case QEvent::EnabledChange:
            if (button_->isEnabled()) {
                break;
            }
            [[fallthrough]];
        case QEvent::WindowDeactivate:
        case QEvent::UngrabMouse:
        case QEvent::Hide:
            cancelContact();
            break;
        default:
            break;
        }
        return false;
    }

  private:
    void cancelContact() {
        if (following_) button_->setDown(false);
        following_ = hovered_ = false;
        hoverY_.target = hover_.target = press_.target = pullX_.target = pullY_.target = 0;
        snap();
    }
    void paintSwatch(QPainter &p, double selected, double hover, double press) const {
        const auto opt = Appearance::options();
        const QColor color = button_->property("swatchColor").value<QColor>();
        const auto center = QRectF(button_->rect()).center();
        const double d = 20 * (1 + opt.motion * (.08 * hover + .12 * press));
        const double scale = button_->devicePixelRatioF();
        QRectF disc(0, 0, d, d);
        disc.moveCenter(center);
        double cap = std::min(26., d * (1 + .2 * std::max(selected, hover)));
        QRectF bubble(0, 0, cap, cap);
        bubble.moveCenter(center);
        QImage texture(QSize(qRound(cap * scale), qRound(cap * scale)), QImage::Format_RGB32);
        texture.fill(QColor("#F1F1F4"));
        QPainter q(&texture);
        q.setRenderHint(QPainter::Antialiasing);
        q.scale(scale, scale);
        q.translate(-bubble.topLeft());
        q.setBrush(color);
        q.setPen(Qt::NoPen);
        q.drawEllipse(disc);
        if (selected > .001) {
            q.setPen(
                QPen(color.lightness() > 205 || color.name() == Appearance::Design::annotationYellow
                         ? QColor(Appearance::Design::ink)
                         : QColor(Qt::white),
                     2.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const auto a = center + QPointF(-5, 0), b = center + QPointF(-1.5, 3.4),
                       c = center + QPointF(5.5, -4.1);
            q.drawLine(a, a + (b - a) * std::min(1., selected * 3.));
            if (selected > 1. / 3.) {
                q.drawLine(b, b + (c - b) * ((selected * 3 - 1) * .5));
            }
        }
        q.end();
        QPainterPath shape;
        shape.addEllipse(bubble);
        p.save();
        p.setClipPath(shape, Qt::IntersectClip);
        p.drawImage(bubble, texture);
        if (opt.transparency > 0) {
            auto refracted =
                Optics::render(texture, texture.rect(), texture.size(), cap * .5 * scale, true,
                               nullptr, Optics::Backend::Software);
            p.setOpacity(p.opacity() * (.24 + .61 * selected));
            p.drawImage(bubble, refracted);
        }
        p.restore();
        if (opt.transparency > 0) {
            p.setOpacity(p.opacity() * (.26 + .44 * std::max(selected, hover)));
            Appearance::drawGlass(p, bubble, cap * .5, Appearance::Glass::Clear, .22 + press * .45,
                                  {.24, .12});
        } else if (selected > .01) {
            p.setPen(QPen(QColor(Appearance::Design::ink), 1));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(bubble);
        }
    }
    void snap() {
        timer_.stop();
        button_->setProperty("interactionAnimating", false);
        if (!following_ || Appearance::options().reducedMotion) {
            glow_ = 0;
            contact_.invalidate();
            button_->setProperty("pressAnchor", QVariant());
        }
        for (auto *spring : {&hover_, &press_, &selection_, &pullX_, &pullY_, &hoverY_}) {
            spring->value = spring->target;
            spring->velocity = 0;
        }
        button_->update();
    }
    void animate() {
        if (Appearance::options().reducedMotion || !button_->isVisible()) {
            snap();
            return;
        }
        if (!timer_.isActive()) {
            button_->setProperty("interactionAnimating", true);
            timer_.start();
        }
        button_->update();
    }
    void retarget() {
        hover_.target = hovered_ && button_->isEnabled() ? 1 : 0;
        hoverY_.target = hover_.target;
        press_.target = button_->isDown() && button_->isEnabled() ? 1 : 0;
        selection_.target = button_->isChecked() ? 1 : 0;
        animate();
    }
    QAbstractButton *button_;
    SpringValue hover_, press_, selection_, pullX_, pullY_;
    Appearance::FrameTrack timer_;
    QPointF pressOrigin_;
    SpringValue hoverY_;
    QElapsedTimer contact_;
    double glow_ = 0, releaseAt_ = 0, spread_ = 0;
    QRect lastRegion_;
    qint64 sourceKey_ = 0;
    QImage refraction_;
    bool hovered_ = false, keyboardFocus_ = false, following_ = false;
};
ActionButton::ActionButton(QWidget *parent)
    : QPushButton(parent), motion_(new ButtonMotion(this)) {}
ActionButton::ActionButton(const QString &text, QWidget *parent)
    : QPushButton(text, parent), motion_(new ButtonMotion(this)) {}
void ActionButton::paintEvent(QPaintEvent *) {
    motion_->paint();
}
ActionToolButton::ActionToolButton(QWidget *parent)
    : QToolButton(parent), motion_(new ButtonMotion(this)) {}
void ActionToolButton::paintEvent(QPaintEvent *) {
    motion_->paint();
}
