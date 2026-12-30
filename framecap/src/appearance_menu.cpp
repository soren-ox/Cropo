#include "appearance_internal.h"
#include <QPainter>
#include <QPaintEvent>
#include <QPainterPath>
#include <QAction>
#include <QKeyEvent>
#include <QMouseEvent>
#include "control_lens.h"
#include <algorithm>
#include <cmath>

using namespace Appearance::Detail;

SurfaceMenu::SurfaceMenu(QWidget *parent) : QMenu(parent) {
    // Windows requires a frameless HWND for per-pixel alpha. Set both hints
    // before roundWindow() creates it; otherwise transparent corners turn black.
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    Appearance::polish(this);
    Appearance::roundWindow(this);
    registerSurface(this);
    selectionTimer_.setStep([this](double dt) {
        const auto bounds = [this] {
            return selectionGeometry().toAlignedRect().adjusted(-4, -5, 4, 6);
        };
        const auto previous = bounds();
        bool moving = false;
        const auto profile = objectName() == "comboOptions" ? Appearance::Motion::selectLens
                                                             : Appearance::Motion::menuLens;
        const auto opts = Appearance::options();
        for (auto *spring : {&selectionTop_, &selectionHeight_, &selectionOpacity_}) {
            spring->advance(dt, profile);
            if (spring->settled() || opts.reducedMotion || opts.highContrast) {
                spring->value = spring->target;
                spring->velocity = 0;
            } else {
                moving = true;
            }
        }
        if (!moving) {
            selectionTimer_.stop();
        }
        update(previous.united(bounds()).united(selectionRect_.adjusted(-4,-5,4,6)));
    });
}
void SurfaceMenu::mousePressEvent(QMouseEvent *event) {
    if (objectName() == "comboOptions" &&
        property("growthSource").toRect().contains(event->globalPosition().toPoint())) {
        // Clicking the trigger again dismisses this popup. Replaying that
        // press on the combo box would immediately open a second one.
        setAttribute(Qt::WA_NoMouseReplay);
    }
    QMenu::mousePressEvent(event);
}
void SurfaceMenu::keyPressEvent(QKeyEvent *event) {
    const int key = event->key();
    if (objectName() != "comboOptions" || event->modifiers() != Qt::NoModifier ||
        (key != Qt::Key_Home && key != Qt::Key_End &&
         key != Qt::Key_Up && key != Qt::Key_Down)) {
        QMenu::keyPressEvent(event);
        return;
    }
    const auto items = actions();
    const int count = int(items.size());
    const int step = key == Qt::Key_Home || key == Qt::Key_Down ? 1 : -1;
    int row = int(items.indexOf(activeAction()));
    if (key == Qt::Key_Home || key == Qt::Key_End || row < 0) row = step > 0 ? -1 : count;
    for (int i = 0; i < count; ++i) {
        row = (row + step + count) % count;
        auto *item = items.at(row);
        if (item->isVisible() && item->isEnabled() && !item->isSeparator()) {
            setActiveAction(item);
            break;
        }
    }
    event->accept();
}
namespace {
QString keyText(const QAction *a) {
    if (a->text().contains('\t')) {
        return a->text().section('\t', 1);
    }
    return a->shortcut().toString(QKeySequence::NativeText);
}
QString titleText(const QAction *a) {
    auto name = a->text().section('\t', 0, 0);
    return name.replace("&&", QChar(1)).remove('&').replace(QChar(1), '&');
}
QRect rowGeometry(const QMenu *menu, QAction *a) {
    auto r = menu->actionGeometry(a);
    if (r.isEmpty()) {
        return {};
    }
    // QMenu supplies vertical bounds and input. All horizontal positions,
    // including the icon column, use the same inset as the travelling lens.
    const int pad = Appearance::menuInset;
    if (r.width() >= menu->width() * .6 || menu->objectName() == "comboOptions") {
        r.setLeft(pad);
        r.setRight(menu->width() - 1 - pad);
    }
    return r.adjusted(0, 1, 0, -1);
}
} // namespace
QSize SurfaceMenu::sizeHint() const {
    auto size = QMenu::sizeHint();
    const auto fm = fontMetrics();
    int width = objectName() == "comboOptions" ? 112 : 218;
    for (auto *a : actions()) {
        if (!a->isVisible() || a->isSeparator()) {
            continue;
        }
        const auto key = keyText(a);
        width = std::max(
            width, 46 + fm.horizontalAdvance(titleText(a)) + 20 +
                       (key.isEmpty() ? (a->menu() ? 22 : 0) : fm.horizontalAdvance(key) + 24));
    }
    return QSize(std::max(width, size.width()), size.height());
}
void SurfaceMenu::syncSelection() {
    auto *action = activeAction();
    const QRect target = action && action->isEnabled() && !action->isSeparator()
                             ? rowGeometry(this, action)
                             : QRect();
    const bool reduced = Appearance::options().reducedMotion || Appearance::options().highContrast;
    if ((target.isEmpty() ? selectionOpacity_.target == 0
                          : target == selectionRect_ && selectionOpacity_.target == 1) &&
        !reduced) {
        return;
    }
    const auto previous = selectionGeometry();
    selectionOpacity_.target = target.isEmpty() ? 0 : 1;
    if (!target.isEmpty()) {
        selectionRect_ = target;
        if (reduced || selectionOpacity_.value < 0.01) {
            selectionTop_.value = target.top();
            selectionHeight_.value = target.height();
            selectionTop_.velocity = selectionHeight_.velocity = 0;
        }
        selectionTop_.target = target.top();
        selectionHeight_.target = target.height();
    }
    if (previous != selectionGeometry() && !previous.isEmpty())
        update(previous.toAlignedRect().adjusted(-4, -5, 4, 6));
    if (reduced) {
        selectionOpacity_.value = selectionOpacity_.target;
        selectionOpacity_.velocity = 0;
        selectionTimer_.stop();
    } else if (!selectionTimer_.isActive()) {
        selectionTimer_.start();
    }
}
QRectF SurfaceMenu::selectionGeometry() const {
    const auto motion = Appearance::options().motion;
    QRectF row(selectionRect_.left(),
               std::lerp(selectionTop_.target, selectionTop_.value, motion),
               selectionRect_.width(), selectionHeight_.value);
    if (objectName() == "comboOptions" && motion > 0) {
        const double stretch = std::min(3.5, std::abs(selectionTop_.velocity) * .003) * motion;
        row.adjust(0, -stretch, 0, stretch);
        if (row.top() < 4) row.moveTop(4);
        if (row.bottom() > height() - 4) row.moveBottom(height() - 4);
    }
    return row;
}
void SurfaceMenu::paintItem(QPainter &p, QAction *action, const QRect &r) {
    if (r.isEmpty()) {
        return;
    }
    p.save();
    p.setClipRect(r, Qt::IntersectClip);
    const int cy = r.y() + r.height() / 2;
    if (action->isSeparator()) {
        p.setPen(Qt::NoPen);
        p.fillRect(QRectF(r.left() + 10, cy - .4, r.width() - 20, .8), QColor(30, 30, 33, 38));
        p.restore();
        return;
    }
    const bool selected = activeAction() == action && action->isEnabled();
    const bool selector = objectName() == "comboOptions";
    const bool info = !action->isEnabled() && objectName() == "pinMenu";
    const auto opts = Appearance::options();
    const QColor color(Appearance::Design::ink);
    const QColor muted(Appearance::Design::secondaryInk);
    auto font = this->font();
    if (info) {
        font.setPixelSize(12);
    }
    if (selected || action == defaultAction()) {
        font.setWeight(QFont::DemiBold);
    }
    if (!action->isEnabled() && !info) {
        p.setOpacity(p.opacity() * (selector ? .40 : .57));
    }
    p.setFont(font);
    const int left = r.left() + 11;
    const QRect iconBox(left, cy - 9, 18, 18);
    if (!action->icon().isNull()) {
        auto glyph = action->icon().pixmap(QSize(48, 48), QIcon::Normal, QIcon::Off);
        // Keep the app mark in colour, tint only the monochrome action symbols.
        if (!action->property("brandIcon").toBool()) {
            QPainter tint(&glyph);
            tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
            tint.fillRect(glyph.rect(), color);
        }
        p.drawPixmap(iconBox, glyph);
    } else if (!selector && action->isCheckable() && action->isChecked()) {
        Appearance::icon("check", color).paint(&p, iconBox);
    } else if (info) {
        Appearance::icon(action->text().contains("px") ? "capture" : "settings", muted)
            .paint(&p, iconBox);
    }
    int right = r.right() - 11;
    if (selector) {
        if (action->isChecked()) {
            Appearance::icon("check", QColor(Appearance::Design::focus))
                .paint(&p, QRect(right - 15, cy - 8, 16, 16));
        }
        right -= 23;
    }
    if (action->menu()) {
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath arrow;
        arrow.moveTo(right - 8, cy - 4);
        arrow.lineTo(right - 4, cy);
        arrow.lineTo(right - 8, cy + 4);
        p.drawPath(arrow);
        right -= 18;
    }
    const auto key = keyText(action);
    if (!key.isEmpty()) {
        QFont keyFont("Geist");
        keyFont.setPixelSize(13);
        p.setFont(keyFont);
        p.setPen(selected ? color : muted);
        const int width = p.fontMetrics().horizontalAdvance(key) + 2;
        p.drawText(QRect(right - width, r.y(), width, r.height()),
                   Qt::AlignVCenter | Qt::AlignRight | Qt::TextSingleLine, key);
        right -= width + 12;
    }
    p.setFont(font);
    p.setPen(info ? muted : color);
    const int labelLeft = selector && action->icon().isNull() ? left : left + 28;
    const QRect label(labelLeft, r.y(), right - labelLeft + 1, r.height());
    const auto text = titleText(action);
    p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
               p.fontMetrics().elidedText(text, Qt::ElideRight, label.width()));
    if (opts.highContrast && selected) {
        p.setPen(QPen(QColor(0, 76, 174), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(1, 1, -1, -1), Appearance::menuSelectionRadius - 1,
                          Appearance::menuSelectionRadius - 1);
    }
    p.restore();
}

void SurfaceMenu::paintEvent(QPaintEvent *event) {
    syncSelection();
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    drawSurface(p, this);
    if (selectionOpacity_.value > .002 && selectionHeight_.value > 1) {
        const auto row = selectionGeometry();
        const double radius = std::min(row.height() * .5, double(Appearance::menuSelectionRadius));
        const auto opts = Appearance::options();
        const bool solid = opts.highContrast || opts.reducedTransparency;
        p.save();
        const double opacity = std::clamp(selectionOpacity_.value, 0., 1.);
        p.setOpacity(opacity);
        QPainterPath path;
        path.addRoundedRect(row, radius, radius);
        p.setClipPath(path, Qt::IntersectClip);
        const auto photo = property("liquidPlate").value<QImage>();
        if (!solid && !photo.isNull()) {
            const double dpr = devicePixelRatioF();
            const auto patch = QRectF(row.topLeft() * dpr, row.size() * dpr)
                                   .toAlignedRect()
                                   .intersected(photo.rect());
            if (patch != sampledRow_ || rowSource_ != photo.cacheKey() || rowLens_.isNull()) {
                sampledRow_ = patch;
                rowSource_ = photo.cacheKey();
                rowLens_=lensPatch(photo,row,radius,1.12);
            }
            p.setOpacity(opacity * .72);
            p.drawImage(row, rowLens_);
            p.setOpacity(opacity);
        }
        p.restore();
        p.save();
        p.setOpacity(opacity);
        Appearance::drawGlass(p, row, radius, Appearance::Glass::Accent, 0, {},
                              Appearance::Rim::Selection);
        p.restore();
    }
    const auto *effect = dynamic_cast<const EntranceEffect *>(graphicsEffect());
    for (auto *a : actions()) {
        if (!a->isVisible()) continue;
        const auto row = rowGeometry(this, a);
        if (!event->region().intersects(row)) continue;
        if (effect && effect->isSelector() && effect->progress() < .98) {
            double distance = row.center().y() / double(std::max(1, height()));
            if (effect->opensAbove()) distance = 1 - distance;
            const double t = std::clamp((effect->progress() - .45 - .22 * distance) / .31, 0., 1.);
            const double reveal = t * t * (3 - 2 * t);
            if (reveal <= 0) continue;
            p.save();
            p.setOpacity(reveal);
            p.translate(0, (effect->opensAbove() ? 3 : -3) * (1 - reveal));
            paintItem(p, a, row);
            p.restore();
        } else {
            paintItem(p, a, row);
        }
    }
}
void SurfaceMenu::hideEvent(QHideEvent *event) {
    selectionTimer_.stop();
    selectionRect_ = {};
    sampledRow_ = {};
    rowLens_ = {};
    selectionOpacity_ = {0, 0, 0};
    QMenu::hideEvent(event);
}
