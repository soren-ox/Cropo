#include "appearance_internal.h"
#include <QApplication>
#include <QHelpEvent>
#include <QLabel>
#include <QScreen>
#include <QPointer>
#include <QToolTip>
#include <QVBoxLayout>
#include <algorithm>

namespace {
using namespace Appearance::Detail;
class HintPopup : public QWidget {
  public:
    HintPopup()
        : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
        setObjectName("framecapHint");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 10, 14, 10);
        label = new QLabel(this);
        label->setStyleSheet(QStringLiteral("color:%1;background:transparent;border:0;font-size:"
                                            "12px;font-family:'Geist','Microsoft YaHei UI';")
                                 .arg(QLatin1StringView(Appearance::Design::ink)));
        layout->addWidget(label);
        Appearance::roundWindow(this);
        registerSurface(this);
    }
    QLabel *label;

  protected:
    void paintEvent(QPaintEvent *) override {
        paintSurface(this);
    }
};
class HintFilter : public QObject {
  public:
    explicit HintFilter(QObject *parent) : QObject(parent) {
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (popup) {
                popup->hide();
            }
        });
    }
    ~HintFilter() override {
        delete popup;
    }

  protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::ToolTip) {
            if (QApplication::mouseButtons() != Qt::NoButton) return true;
            auto *target = qobject_cast<QWidget *>(object);
            if (!target || target->toolTip().isEmpty()) {
                return false;
            }
            if (!popup) {
                popup = new HintPopup;
            }
            popup->label->setText(target->toolTip());
            popup->adjustSize();
            auto point = static_cast<QHelpEvent *>(event)->globalPos() + QPoint(12, 18);
            if (auto *screen = QGuiApplication::screenAt(point)) {
                const auto area = screen->availableGeometry().adjusted(6, 6, -6, -6);
                point.setX(std::clamp(point.x(), area.left(),
                                      std::max(area.left(), area.right() - popup->width() + 1)));
                point.setY(std::clamp(point.y(), area.top(),
                                      std::max(area.top(), area.bottom() - popup->height() + 1)));
            }
            popup->move(point);
            QToolTip::hideText();
            popup->show();
            timer.start(4500);
            owner = target;
            return true;
        }
        if (!popup || !popup->isVisible()) return false;
        auto *widget = event->type() == QEvent::Hide ? qobject_cast<QWidget *>(object) : nullptr;
        const bool ownerHidden = event->type() == QEvent::Hide && owner && widget &&
                                 (widget == owner || widget->isAncestorOf(owner));
        if (ownerHidden || (event->type() == QEvent::Leave && object == owner) ||
             event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress ||
             event->type() == QEvent::Wheel || event->type() == QEvent::ApplicationDeactivate) {
            popup->hide();
            timer.stop();
        }
        return false;
    }

  private:
    QPointer<HintPopup> popup;
    QPointer<QWidget> owner;
    QTimer timer;
};
} // namespace

void Appearance::Detail::installHintFilter() {
    static QPointer<HintFilter> hints;
    if (!hints) {
        hints = new HintFilter(qApp);
        qApp->installEventFilter(hints);
    }
}
