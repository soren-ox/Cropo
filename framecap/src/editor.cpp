#include "shortcuts.h"
#include "editor.h"
#include "core.h"
#include "ocr.h"
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include "control_lens.h"
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QScopedValueRollback>
#include <QtMath>
#include <algorithm>

namespace {
QPointF fitOffset(const QRectF &r, QSize size) {
    QPointF offset;
    if (r.width() <= size.width()) {
        offset.setX(std::clamp(r.left(), 0.0, size.width() - r.width()) - r.left());
    }
    if (r.height() <= size.height()) {
        offset.setY(std::clamp(r.top(), 0.0, size.height() - r.height()) - r.top());
    }
    return offset;
}
}

AnnotationCanvas::AnnotationCanvas(QWidget *parent)
    : QWidget(parent), text_(new QPlainTextEdit(this)) {
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    text_->setObjectName("annotationText");
    text_->setAccessibleName(QStringLiteral("标注文字，Ctrl+Enter 提交，Esc 取消"));
    // A document can still be empty while the IME owns a preedit string. A
    // placeholder painted here would overlap that string and its caret.
    text_->setPlaceholderText({});
    const auto textHint = [this] {
        const auto hint = QStringLiteral("%1 完成文字 · %2 取消")
                              .arg(Shortcuts::instance().hint("textCommit"),
                                   Shortcuts::instance().hint("cancel"));
        text_->setToolTip(hint);
        text_->setAccessibleName(QStringLiteral("标注文字，") + hint);
    };
    connect(&Shortcuts::instance(), &Shortcuts::changed, this, textHint);
    textHint();
    text_->setFrameShape(QFrame::NoFrame);
    text_->setLineWrapMode(QPlainTextEdit::NoWrap);
    text_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_->viewport()->setAutoFillBackground(false);
    text_->viewport()->setAttribute(Qt::WA_OpaquePaintEvent, false);
    text_->setTabChangesFocus(false);
    text_->document()->setDocumentMargin(0);
    text_->hide();
    text_->installEventFilter(this);
    connect(text_, &QPlainTextEdit::textChanged, this, [this] {
        if (!text_->isHidden()) {
            layoutText();
        }
    });
}
void AnnotationCanvas::setDocument(DocumentPtr document) {
    cancelText();
    if (document_) {
        disconnect(document_.get(), nullptr, this, nullptr);
        disconnect(document_->history(), nullptr, this, nullptr);
    }
    document_ = std::move(document);
    selected_ = -1;
    dragging_ = moving_ = false;
    movingInk_ = {};
    if (document_) {
        connect(document_.get(), &AnnotationDocument::changed, this, [this] {
            // A shared document can change during a gesture. Its old index
            // must never be applied to a different mark on mouse release.
            dragging_ = moving_ = false;
            movingInk_ = {};
            selected_ = -1;
            update();
            emit toolChanged();
        });
    }
    if (document_) {
        connect(document_->history(), &QUndoStack::indexChanged, this,
                [this] { emit toolChanged(); });
    }
    update();
    emit toolChanged();
}
bool AnnotationCanvas::selectionLocked() const {
    return document_ && (tool_ != MarkTool::Select || document_->history()->count() > 0);
}
QRectF AnnotationCanvas::imageRect() const {
    if (!document_ || document_->source().isNull()) {
        return {};
    }
    if (!viewport_.isEmpty()) {
        return viewport_;
    }
    const QSizeF size = document_->source().size();
    const double scale = std::min(width() / size.width(), height() / size.height());
    const QSizeF shown = size * scale;
    return {(width() - shown.width()) / 2, (height() - shown.height()) / 2, shown.width(),
            shown.height()};
}
QPointF AnnotationCanvas::toImage(QPointF p) const {
    const auto r = imageRect();
    if (r.isEmpty()) {
        return {};
    }
    return {(p.x() - r.x()) * document_->source().width() / r.width(),
            (p.y() - r.y()) * document_->source().height() / r.height()};
}
void AnnotationCanvas::setTool(MarkTool tool) {
    commitText();
    dragging_ = moving_ = false;
    tool_ = tool;
    selected_ = -1;
    const auto shape = tool == MarkTool::Select ? Qt::ArrowCursor
                       : tool == MarkTool::Text ? Qt::IBeamCursor
                                                : Qt::CrossCursor;
    if (cursor().shape() != shape) setCursor(shape);
    setFocus();
    update();
    emit toolChanged();
}
void AnnotationCanvas::setColor(QColor color) {
    color_ = color;
    styleSelection();
    emit toolChanged();
}
void AnnotationCanvas::setWidth(double value) {
    width_ = value;
    styleSelection();
    emit toolChanged();
}
void AnnotationCanvas::setFontSize(double value) {
    fontSize_ = value;
    styleSelection();
    emit toolChanged();
}
void AnnotationCanvas::styleSelection() {
    if (!text_->isHidden()) {
        draft_.color = color_;
        draft_.fontSize = fontSize_;
        layoutText();
        return;
    }
    if (!document_ || selected_ < 0 || selected_ >= document_->marks().size()) {
        return;
    }
    auto mark = document_->marks()[selected_];
    mark.color = color_;
    mark.width = width_;
    mark.fontSize = fontSize_;
    const int index = selected_;
    document_->replace(index, fitted(mark));
    selected_ = index;
    update();
}
Annotation AnnotationCanvas::fitted(Annotation mark) const {
    const auto offset = fitOffset(annotationBounds(mark), document_->source().size());
    return translated(std::move(mark), offset);
}
void AnnotationCanvas::paintEvent(QPaintEvent *) {
    if (!document_ || imageRect().isEmpty()) {
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto r = imageRect();
    const double scale = r.width() / document_->source().width();
    p.translate(r.topLeft());
    p.scale(scale, scale);
    if ((dragging_ && moving_) || (!text_->isHidden() && textIndex_ >= 0)) {
        p.setClipPath(document_->canvasPath());
        const int omitted = dragging_ ? selected_ : textIndex_;
        p.drawImage(0, 0, document_->renderWithoutInk(omitted));
    } else if (document_->marks().isEmpty() && !document_->rounded()) {
        // A plain selection already owns the original full-resolution image.
        p.drawImage(0, 0, document_->source());
    } else {
        p.drawImage(0, 0, document_->render());
    }
    if (dragging_) {
        p.save();
        p.setClipPath(document_->canvasPath());
        if (moving_) {
            p.translate(moveOffset_);
            p.fillPath(movingInk_, draft_.color);
        } else {
            p.fillPath(annotationInk(draft_), draft_.color);
        }
        p.restore();
    }
    if (selected_ >= 0 && selected_ < document_->marks().size()) {
        const auto inkBounds = dragging_ && moving_ ? movingBounds_.translated(moveOffset_)
                                                     : annotationBounds(document_->marks()[selected_]);
        const auto bounds = inkBounds.adjusted(-3 / scale, -3 / scale, 3 / scale, 3 / scale);
        p.setPen(QPen(QColor(Appearance::Design::annotationBlue), 1 / scale, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bounds, 3 / scale, 3 / scale);
    }
}
void AnnotationCanvas::mousePressEvent(QMouseEvent *e) {
    if (!document_ || e->button() != Qt::LeftButton || !imageRect().contains(e->position())) {
        return;
    }
    commitText();
    setFocus();
    const auto p = toImage(e->position());
    start_ = p;
    if (tool_ == MarkTool::Text) {
        const int hit = document_->hit(p, 3);
        beginText(p, hit >= 0 && document_->marks()[hit].tool == MarkTool::Text ? hit : -1);
        return;
    }
    moving_ = tool_ == MarkTool::Select;
    if (moving_) {
        selected_ = document_->hit(p, 5 * document_->source().width() / imageRect().width());
        if (selected_ < 0) {
            update();
            return;
        }
        draft_ = document_->marks()[selected_];
        // Keep a single path for the entire gesture, including long pen
        // strokes and text. Translate the original points once at commit.
        movingInk_ = annotationInk(draft_);
        movingBounds_ = movingInk_.boundingRect();
        moveOffset_ = {};
        color_ = draft_.color;
        width_ = draft_.width;
        fontSize_ = draft_.fontSize;
    } else {
        selected_ = -1;
        draft_ = {};
        draft_.tool = tool_;
        draft_.a = draft_.b = p;
        draft_.points = {p};
        draft_.color = color_;
        draft_.width = width_;
        draft_.fontSize = fontSize_;
    }
    dragging_ = true;
    update();
    emit toolChanged();
}
void AnnotationCanvas::mouseMoveEvent(QMouseEvent *e) {
    if (!dragging_ || !document_) {
        return;
    }
    auto point = toImage(e->position());
    const auto size = document_->source().size();
    point.setX(std::clamp(point.x(), 0.0, double(size.width())));
    point.setY(std::clamp(point.y(), 0.0, double(size.height())));
    const auto viewport = imageRect();
    const auto scale = viewport.width() / size.width();
    const auto dirty = [&](const QRectF &ink) {
        return QRectF(viewport.topLeft() + ink.topLeft() * scale, ink.size() * scale)
            .adjusted(-6, -6, 6, 6).toAlignedRect();
    };
    if (moving_) {
        auto delta = point - start_;
        delta += fitOffset(movingBounds_.translated(delta), size);
        if (delta == moveOffset_) return;
        const QRect before = dirty(movingBounds_.translated(moveOffset_));
        moveOffset_ = delta;
        update(QRegion(before) + dirty(movingBounds_.translated(moveOffset_)));
    } else if (tool_ == MarkTool::Pen) {
        const QPointF last = draft_.points.last();
        draft_.b = point;
        if (draft_.points.size() >= 8192 || QLineF(last, point).length() < 0.5) return;
        draft_.points.append(point);
        const double pad = draft_.width;
        update(dirty(QRectF(last, point).normalized().adjusted(-pad, -pad, pad, pad)));
    } else {
        if (draft_.b == point) return;
        const double pad = tool_ == MarkTool::Arrow ? std::max(12., draft_.width * 4) : draft_.width;
        const auto area = [&](QPointF tip) {
            return dirty(QRectF(draft_.a, tip).normalized().adjusted(-pad, -pad, pad, pad));
        };
        const QRect before = area(draft_.b);
        draft_.b = point;
        update(QRegion(before) + area(point));
    }
}
void AnnotationCanvas::mouseReleaseEvent(QMouseEvent *e) {
    if (!dragging_ || e->button() != Qt::LeftButton) {
        return;
    }
    mouseMoveEvent(e);
    dragging_ = false;
    if (moving_) {
        const int index = selected_;
        document_->replace(index, translated(draft_, moveOffset_));
        movingInk_ = {};
        selected_ = index;
    } else if (QLineF(draft_.a, draft_.b).length() > 1 || tool_ == MarkTool::Pen) {
        document_->add(draft_);
    }
    update();
}
void AnnotationCanvas::mouseDoubleClickEvent(QMouseEvent *e) {
    if (!document_ || e->button() != Qt::LeftButton) {
        return;
    }
    const int index = document_->hit(toImage(e->position()), 4);
    if (index >= 0 && document_->marks()[index].tool == MarkTool::Text) {
        dragging_ = false;
        beginText({}, index);
    }
}
void AnnotationCanvas::beginText(QPointF at, int index) {
    selected_ = -1;
    textIndex_ = index;
    draft_ = {};
    draft_.tool = MarkTool::Text;
    draft_.a = at;
    draft_.color = color_;
    draft_.fontSize = fontSize_;
    if (index >= 0) {
        draft_ = document_->marks()[index];
        color_ = draft_.color;
        fontSize_ = draft_.fontSize;
        emit toolChanged();
    }
    preedit_.clear();
    text_->setPlainText(draft_.text);
    layoutText();
    text_->show();
    text_->raise();
    text_->setFocus();
    text_->selectAll();
    update();
}
void AnnotationCanvas::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    if (!text_->isHidden()) {
        layoutText();
    }
}
void AnnotationCanvas::layoutText() {
    if (!document_ || imageRect().isEmpty()) {
        return;
    }
    const auto r = imageRect();
    const double scale = r.width() / document_->source().width();
    const int pixels = std::max(1, qRound(draft_.fontSize * scale));
    const QString style =
        QStringLiteral("QPlainTextEdit#annotationText{background:transparent;color:%1;"
                       "border:none;padding:0;margin:0;font-family:'Microsoft YaHei UI';"
                       "font-size:%2px;selection-background-color:%3;selection-color:%4;}")
            .arg(draft_.color.name())
            .arg(pixels)
            .arg(QLatin1StringView(Appearance::Design::selectionFill),
                 QLatin1StringView(Appearance::Design::annotationDark));
    if (text_->styleSheet() != style) {
        const QSignalBlocker styleChange(text_);
        QFont font("Microsoft YaHei UI");
        font.setPixelSize(pixels);
        text_->setFont(font);
        text_->setStyleSheet(style);
        text_->ensurePolished();
    }
    // Match the export's explicit line breaks and edge fitting. Only the
    // glyphs being edited should intercept clicks on the surrounding image.
    auto preview = draft_;
    preview.text = text_->toPlainText().left(2048);
    if (!preedit_.isEmpty()) {
        preview.text.insert(std::min<qsizetype>(text_->textCursor().position(), preview.text.size()),
                            preedit_);
    }
    const auto origin = fitted(preview).a;
    const QPoint pos = (r.topLeft() + origin * scale).toPoint();
    const QRect bounds = r.intersected(QRectF(rect())).toRect();
    const QFontMetricsF metrics(text_->font());
    const auto lines = preview.text.split('\n');
    qreal advance = 0;
    for (const auto &line : lines) {
        advance = std::max(advance, metrics.horizontalAdvance(line));
    }
    const int linesHeight = qCeil(metrics.height() + (lines.size() - 1) * metrics.lineSpacing());
    const int w = std::min(bounds.width(), qCeil(advance) + text_->cursorWidth() + 5);
    const int h = std::min(bounds.height(), linesHeight + 2);
    if (w > 0 && h > 0) {
        text_->setGeometry(std::clamp(pos.x(), bounds.left(), bounds.right() - w + 1),
                           std::clamp(pos.y(), bounds.top(), bounds.bottom() - h + 1), w, h);
    }
}
void AnnotationCanvas::commitText() {
    if (text_->isHidden() || !document_ || committing_) {
        return;
    }
    const QScopedValueRollback<bool> committing(committing_, true);
    if (text_->hasFocus()) {
        QGuiApplication::inputMethod()->commit();
    }
    const QString value = text_->toPlainText().left(2048);
    text_->hide();
    if (!value.trimmed().isEmpty()) {
        draft_.text = value;
        if (textIndex_ >= 0) {
            document_->replace(textIndex_, fitted(draft_));
        } else {
            document_->add(fitted(draft_));
        }
    } else if (textIndex_ >= 0) {
        document_->remove(textIndex_);
    }
    textIndex_ = -1;
    preedit_.clear();
    update();
}
void AnnotationCanvas::cancelText() {
    if (text_->hasFocus()) {
        QGuiApplication::inputMethod()->reset();
    }
    text_->hide();
    textIndex_ = -1;
    preedit_.clear();
    update();
}
bool AnnotationCanvas::eventFilter(QObject *object, QEvent *event) {
    if (object == text_) {
        if (event->type() == QEvent::InputMethod) {
            preedit_ = static_cast<QInputMethodEvent *>(event)->preeditString();
            layoutText();
        }
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (Shortcuts::instance().matches("textCommit", key)) {
                commitText();
                setFocus();
                return true;
            }
            if (Shortcuts::instance().matches("cancel", key)) {
                if (!preedit_.isEmpty()) {
                    QGuiApplication::inputMethod()->reset();
                    QInputMethodEvent clear;
                    QApplication::sendEvent(text_, &clear);
                    return true;
                }
                cancelText();
                setFocus();
                return true;
            }
        }
        if (event->type() == QEvent::FocusOut &&
            static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) {
            QTimer::singleShot(0, this, [this] {
                if (!text_->hasFocus()) {
                    commitText();
                }
            });
        }
    }
    return QWidget::eventFilter(object, event);
}
bool AnnotationCanvas::handleKey(QKeyEvent *e) {
    if (!document_) {
        return false;
    }
    if (Shortcuts::instance().matches("ocr", e)) {
        commitText();
        emit ocrRequested();
        return true;
    }
    if (Shortcuts::instance().matches("undo", e)) {
        dragging_ = false;
        update();
        commitText();
        document_->history()->undo();
        return true;
    }
    if ((Shortcuts::instance().matches("redo", e) ||
         Shortcuts::instance().matches("redoAlternate", e))) {
        dragging_ = false;
        update();
        commitText();
        document_->history()->redo();
        return true;
    }
    if ((Shortcuts::instance().matches("delete", e) ||
         Shortcuts::instance().matches("deleteAlternate", e)) &&
        selected_ >= 0) {
        document_->remove(selected_);
        return true;
    }
    if (Shortcuts::instance().matches("save", e)) {
        commitText();
        emit outputRequested(true);
        return true;
    }
    if (Shortcuts::instance().matches("copy", e)) {
        commitText();
        emit outputRequested(false);
        return true;
    }
    if (Shortcuts::instance().matches("pin", e)) {
        commitText();
        emit pinRequested();
        return true;
    }
    const QStringList ids = {"select", "rectangle", "ellipse", "arrow", "pen", "text"};
    const QList<MarkTool> tools = {MarkTool::Select, MarkTool::Rectangle, MarkTool::Ellipse,
                                   MarkTool::Arrow,  MarkTool::Pen,       MarkTool::Text};
    for (int i = 0; i < ids.size(); ++i) {
        if (Shortcuts::instance().matches(ids[i], e)) {
            setTool(tools[i]);
            return true;
        }
    }
    return false;
}
void AnnotationCanvas::keyPressEvent(QKeyEvent *e) {
    if (handleKey(e)) {
        e->accept();
    } else {
        e->ignore();
        QWidget::keyPressEvent(e);
    }
}
bool AnnotationCanvas::event(QEvent *e) {
    // Inspect only real move events here. mouseReleaseEvent also passes the
    // final point to mouseMoveEvent, with the left button already up.
    if (dragging_ && (e->type() == QEvent::UngrabMouse || e->type() == QEvent::WindowDeactivate ||
                      e->type() == QEvent::Hide ||
                      (e->type() == QEvent::MouseMove &&
                       !(static_cast<QMouseEvent *>(e)->buttons() & Qt::LeftButton)) ||
                      (e->type() == QEvent::MouseButtonPress &&
                       static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton))) {
        dragging_ = moving_ = false;
        movingInk_ = {};
        selected_ = -1;
        update();
    }
    if (e->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(e);
        if ((key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) && handleKey(key)) {
            return true;
        }
    }
    return QWidget::event(e);
}

EditorBar::EditorBar(AnnotationCanvas *canvas, QWidget *parent, bool pinMode)
    : GlassSurface(parent), canvas_(canvas) {
    Appearance::polish(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(Appearance::inset, Appearance::inset, Appearance::inset,
                               Appearance::inset);
    layout->setSpacing(6);
    auto *top = new QHBoxLayout;
    top->setSpacing(2);
    layout->addLayout(top);
    // Selection overlays are monitor-sized. On a narrow portrait monitor,
    // move the entire output lens to its own row instead of clipping actions.
    const int available = parent && !pinMode ? parent->width() - 24 : 600;
    const bool split = available < 572;
    const bool compact = available < 396;
    auto *outputs = top;
    if (split) {
        outputs = new QHBoxLayout;
        outputs->setSpacing(2);
        layout->addLayout(outputs);
    }
    auto button = [this, top, outputs, compact](QString icon, QString label, int group = 2) {
        auto *b = new ActionToolButton(this);
        const int edge = compact ? 32 : 36;
        b->setFixedSize(edge, edge);
        b->setIcon(Appearance::icon(icon));
        b->setIconSize({22, 22});
        b->setToolTip(label);
        b->setAccessibleName(label);
        b->setObjectName(icon);
        b->setProperty("sharedLens", true);
        b->setProperty("toolbarGroup", group);
        b->installEventFilter(this);
        (group == 2 ? outputs : top)->addWidget(b);
        return b;
    };
    const QList<MarkTool> types = {MarkTool::Select, MarkTool::Rectangle, MarkTool::Ellipse,
                                   MarkTool::Arrow,  MarkTool::Pen,       MarkTool::Text};
    const QStringList icons = {"select", "rectangle", "ellipse", "arrow", "pen", "text"};
    const QStringList names = {QStringLiteral("选择 / 移动标注"),
                               QStringLiteral("矩形"),
                               QStringLiteral("椭圆"),
                               QStringLiteral("箭头"),
                               QStringLiteral("画笔"),
                               QStringLiteral("文字，双击修改")};
    for (int i = 0; i < types.size(); ++i) {
        auto *b = button(icons[i], names[i], 0);
        b->setCheckable(true);
        const auto type = types[i];
        tools_.append({type, b});
        connect(b, &QToolButton::clicked, canvas, [canvas, type] { canvas->setTool(type); });
    }
    top->addSpacing(9);
    undo_ = button("undo", QStringLiteral("撤销"), 1);
    redo_ = button("redo", QStringLiteral("重做"), 1);
    connect(undo_, &QToolButton::clicked, canvas, [canvas] {
        canvas->commitText();
        canvas->document()->history()->undo();
    });
    connect(redo_, &QToolButton::clicked, canvas, [canvas] {
        canvas->commitText();
        canvas->document()->history()->redo();
    });
    if (!split) {
        top->addSpacing(9);
    }
    auto *save = button("save", QStringLiteral("保存原始分辨率 PNG"));
    firstOutput_ = save;
    connect(save, &QToolButton::clicked, canvas, [canvas] {
        canvas->commitText();
        emit canvas->outputRequested(true);
    });
    auto *ocr = button("ocr", QStringLiteral("识别文字 · 在本机运行"));
    connect(ocr, &QToolButton::clicked, canvas, [canvas] {
        canvas->commitText();
        emit canvas->ocrRequested();
    });
    auto *translate = button("translate", QStringLiteral("英文替换为中文 · 本机翻译，可撤销"));
    connect(translate, &QToolButton::clicked, canvas, [canvas] {
        canvas->commitText();
        emit canvas->translateRequested();
    });
    if (!pinMode) {
        auto *pin = button("pin", QStringLiteral("贴图并保留标注图层"));
        connect(pin, &QToolButton::clicked, canvas, [canvas] {
            canvas->commitText();
            emit canvas->pinRequested();
        });
    }
    auto *done = button("check", pinMode ? QStringLiteral("完成编辑") : QStringLiteral("复制截图"));
    done->setProperty("confirm", true);
    done->setIcon(Appearance::icon("check", QColor(Appearance::Design::ink)));
    connect(done, &QToolButton::clicked, canvas, [canvas, pinMode] {
        canvas->commitText();
        if (pinMode) {
            emit canvas->doneRequested();
        } else {
            emit canvas->outputRequested(false);
        }
    });
    if (!pinMode) {
        auto *cancel = button("close", QStringLiteral("取消截图"));
        cancel->setIcon(Appearance::icon("close", QColor(Appearance::Design::warning)));
        connect(cancel, &QToolButton::clicked, canvas, &AnnotationCanvas::doneRequested);
    }
    lastOutput_ = pinMode ? done : findChild<QToolButton *>("close");
    lensTimer_.setStep([this](double dt) {
        lens_.advance(dt, Appearance::Motion::toolbarLens);
        bool settled = lens_.settled();
        for (auto &group : groups_) {
            group.lift.advance(dt, Appearance::Motion::press);
            settled &= group.lift.settled();
        }
        if (settled || Appearance::options().reducedMotion || !isVisible()) {
            lens_.value = lens_.target;
            lens_.velocity = 0;
            for (auto &group : groups_) {
                group.lift = {group.lift.target, 0, group.lift.target};
            }
            lensTimer_.stop();
        }
        update();
    });
    auto *props = new QHBoxLayout;
    props->setSpacing(compact ? 2 : 6);
    layout->addLayout(props);
    dimensions_ = new QLabel;
    dimensions_->setObjectName("selectionDimensions");
    dimensions_->setMinimumWidth(78);
    if (split) {
        outputs->insertWidget(0, dimensions_);
        outputs->insertStretch(1);
    } else {
        props->addWidget(dimensions_);
        props->addStretch();
    }
    for (const QString &color : {QString::fromLatin1(Appearance::Design::annotationRed),
                                 QString::fromLatin1(Appearance::Design::annotationBlue),
                                 QString::fromLatin1(Appearance::Design::annotationGreen),
                                 QString::fromLatin1(Appearance::Design::annotationYellow),
                                 QString::fromLatin1(Appearance::Design::annotationWhite),
                                 QString::fromLatin1(Appearance::Design::annotationDark)}) {
        auto *b = new ActionToolButton;
        b->setFixedSize(compact ? 24 : 28, 28);
        b->setFocusPolicy(Qt::TabFocus);
        b->setCheckable(true);
        b->setProperty("colorSwatch", true);
        colors_.append({QColor(color), b});
        b->setProperty("swatchColor", QColor(color));
        b->setIconSize({24, 24});
        b->setToolTip(QStringLiteral("标注颜色 ") + color);
        b->setAccessibleName(b->toolTip());
        props->addWidget(b);
        connect(b, &QToolButton::clicked, canvas, [canvas, color, b] {
            canvas->setColor(QColor(color));
            b->setChecked(canvas->color() == QColor(color));
        });
    }
    widths_ = new GlassComboBox;
    widths_->setFixedSize(compact ? 72 : 80, 30);
    widths_->setFocusPolicy(Qt::TabFocus);
    widths_->setAccessibleName(QStringLiteral("线宽（原图像素）"));
    widths_->addItems({"2 px", "3 px", "6 px", "10 px"});
    widths_->setCurrentIndex(1);
    widths_->setToolTip(QStringLiteral("线宽"));
    props->addWidget(widths_);
    connect(widths_, &QComboBox::currentIndexChanged, canvas, [canvas](int i) {
        if (i >= 0) {
            canvas->setWidth(QList<double>{2, 3, 6, 10}.at(i));
        }
    });
    fonts_ = new GlassComboBox;
    fonts_->setFixedSize(compact ? 72 : 80, 30);
    fonts_->setFocusPolicy(Qt::TabFocus);
    fonts_->setAccessibleName(QStringLiteral("字号（原图像素）"));
    for (int size : {18, 28, 40, 64}) {
        fonts_->addItem(QString::number(size) + " px", size);
    }
    fonts_->setCurrentIndex(1);
    fonts_->setToolTip(QStringLiteral("字号"));
    props->addWidget(fonts_);
    connect(fonts_, &QComboBox::currentIndexChanged, canvas, [canvas, fonts = fonts_](int i) {
        if (i >= 0) {
            canvas->setFontSize(fonts->itemData(i).toDouble());
        }
    });
    const auto updateHints = [this, pinMode] {
        for (auto *b : findChildren<QToolButton *>()) {
            if (!b->property("baseHint").isValid()) {
                b->setProperty("baseHint", b->toolTip());
            }
            QString id = b->objectName();
            if (id == "check") {
                id = pinMode ? "confirm" : "copy";
            } else if (id == "close") {
                id = "cancel";
            }
            const auto hint = Shortcuts::instance().hint(id);
            b->setToolTip(b->property("baseHint").toString() +
                          (hint.isEmpty() ? QString() : "  ·  " + hint));
            b->setAccessibleName(b->toolTip());
        }
    };
    connect(&Shortcuts::instance(), &Shortcuts::changed, this, updateHints);
    updateHints();
    connect(canvas, &AnnotationCanvas::toolChanged, this, &EditorBar::sync);
    sync();
    backdropInkChanged(false);
}
void EditorBar::setDimensions(QSize size) {
    dimensions_->setText(QString("%1 × %2").arg(size.width()).arg(size.height()));
    sync();
}
void EditorBar::setRecordingMode(bool enabled) {
    if (!enabled) {
        return;
    }
    for (auto *widget : findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (widget->objectName() == "check") {
            widget->setProperty("startRecord", true);
            widget->setProperty("dangerGlass", true);
            static_cast<QToolButton *>(widget)->setIcon(
                Appearance::icon("record", QColor(Appearance::Design::ink)));
            widget->setToolTip(QStringLiteral("开始录制  ·  ") +
                               Shortcuts::instance().hint("confirm"));
            widget->setAccessibleName(QStringLiteral("开始录制"));
        } else if (widget->objectName() != "close" && widget != dimensions_) {
            widget->hide();
        }
    }
    // In recording mode collapse the two-row palette to one control strip.
    auto *outer = static_cast<QVBoxLayout *>(layout());
    auto *top = static_cast<QHBoxLayout *>(outer->itemAt(0)->layout());
    auto *bottom = static_cast<QHBoxLayout *>(outer->itemAt(1)->layout());
    bottom->removeWidget(dimensions_);
    top->insertWidget(0, dimensions_);
    if (outer->count() == 3) {
        for (auto *b : {findChild<QToolButton *>("check"), lastOutput_}) {
            bottom->removeWidget(b);
            top->addWidget(b);
        }
    }
    outer->setSpacing(0);
    dimensions_->setMinimumWidth(104);
    adjustSize();
}
bool EditorBar::eventFilter(QObject *object, QEvent *e) {
    // The three glass bodies respond as a unit. Child buttons still own
    // focus, hit testing, the ink and the original press/drag interaction.
    auto *item = qobject_cast<QToolButton *>(object);
    if (!item || !item->property("toolbarGroup").isValid()) {
        return GlassSurface::eventFilter(object, e);
    }
    auto &group = groups_[item->property("toolbarGroup").toInt()];
    switch (e->type()) {
    case QEvent::Enter:
        group.hovered = true;
        if (!group.pressed) {
            group.contact = item->geometry().center();
        }
        break;
    case QEvent::Leave:
        group.hovered = false;
        break;
    case QEvent::MouseButtonPress:
        if (auto *press = static_cast<QMouseEvent *>(e); press->button() == Qt::LeftButton) {
            group.pressed = true;
            group.contact = item->pos() + press->position();
        }
        break;
    case QEvent::MouseButtonRelease:
        if (static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton) {
            group.pressed = false;
        }
        break;
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Hide:
        group.hovered = group.pressed = false;
        if (e->type() == QEvent::Hide) {
            group = {};
        }
        break;
    default:
        return GlassSurface::eventFilter(object, e);
    }
    group.lift.target = group.pressed ? 1. : group.hovered ? .56 : 0.;
    if (isVisible() && !Appearance::options().reducedMotion && !group.lift.settled()) {
        lensTimer_.start();
    } else {
        group.lift = {group.lift.target, 0, group.lift.target};
    }
    update();
    return GlassSurface::eventFilter(object, e);
}
void EditorBar::paintEvent(QPaintEvent *event) {
    GlassSurface::paintEvent(event);
    if (tools_.first().second->isHidden()) {
        return;
    }
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const auto opt = Appearance::options();
    const auto &backdrop = glassFace();
    auto refract = [&](QRectF area, const QImage &patch) {
        if (patch.isNull()) {
            return;
        }
        QPainterPath clip;
        clip.addRoundedRect(area, area.height() / 2, area.height() / 2);
        p.save();
        p.setClipPath(clip, Qt::IntersectClip);
        p.drawImage(area, patch);
        p.restore();
    };
    const auto group = [&](Group &body, const QToolButton *first, const QToolButton *last) {
        const QRectF area(first->geometry().united(last->geometry()));
        const double lift = std::clamp(body.lift.value, 0., 1.08);
        const double grow = lift * opt.motion;
        const QPointF center = area.center();
        p.save();
        // Scale only the glass. Its source coordinates stay fixed so the
        // cached refraction field survives hover, press and release.
        p.translate(center);
        p.scale(1 + 4 * grow / area.width(), 1 + 3 * grow / area.height());
        p.translate(-center);
        if (!backdrop.isNull() && opt.transparency > 0) {
            if (body.sourceKey != backdrop.cacheKey() || body.region != area) {
                body.patch = Appearance::Detail::lensPatch(backdrop, area, area.height() / 2, 1.04);
                body.sourceKey = backdrop.cacheKey();
                body.region = area;
            }
            refract(area, body.patch);
        }
        const QPointF light((body.contact.x() - area.left()) / area.width(),
                            (body.contact.y() - area.top()) / area.height());
        Appearance::drawGlass(p, area, area.height() / 2, Appearance::Glass::Clear,
                              .78 * lift, light, Appearance::Rim::Window);
        p.restore();
    };
    const auto *first = tools_.first().second;
    const auto *last = tools_.last().second;
    group(groups_[0], first, last);
    group(groups_[1], undo_, redo_);
    group(groups_[2], firstOutput_, lastOutput_);
    const double step = (last->x() - first->x()) / double(tools_.size() - 1);
    const double current = std::lerp(lens_.target, lens_.value, opt.motion);
    const double offset = std::clamp(current * step, -0.55, (last->x() - first->x()) + 0.55);
    auto lens = QRectF(first->geometry()).adjusted(3, 3, -3, -3);
    const double stretch =
        opt.motion * std::min(7.0, std::abs(lens_.velocity) * 0.39);
    lens.adjust(-stretch, 0, stretch, 0);
    lens.translate(offset, 0);
    const QRectF bounds = QRectF(first->geometry().united(last->geometry())).adjusted(2, 2, -2, -2);
    lens = lens.intersected(bounds);
    // The traveling selection samples the local material. Draw the symbol
    // after this pass so glyphs stay sharp across monitor scales.
    if (!backdrop.isNull() && opt.transparency > 0) {
        refract(lens, Appearance::Detail::lensPatch(backdrop, lens, lens.height() / 2, 1.18));
    }
    const double drift = std::clamp(lens_.velocity * .018, -.30, .30);
    Appearance::drawGlass(p, lens, lens.height() / 2, Appearance::Glass::Accent, .30,
                          {.43 + drift, .11}, Appearance::Rim::Selection);
}
void EditorBar::backdropInkChanged(bool light) {
    const auto ink = QLatin1StringView(light ? Appearance::Design::toolbarLightInk
                                             : Appearance::Design::toolbarDarkInk);
    dimensions_->setStyleSheet(
        QStringLiteral("color:%1;font:600 11px 'Geist';padding-left:7px;").arg(ink));
    for (auto *field : {widths_, fonts_}) {
        if (light) {
            field->setStyleSheet(
                QStringLiteral("QComboBox{color:%1;background:%2;border-color:%3;}")
                    .arg(ink, QLatin1StringView(Appearance::Design::darkInputFace),
                         QLatin1StringView(Appearance::Design::darkInputEdge)));
        } else {
            field->setStyleSheet({});
        }
    }
    refreshIcons();
}
void EditorBar::refreshIcons() {
    const bool light = property("lightBackdropInk").toBool();
    const QColor ink(light ? Appearance::Design::toolbarLightInk
                           : Appearance::Design::toolbarDarkInk);
    for (auto *button : findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (button->property("colorSwatch").toBool()) {
            continue;
        }
        if (button->property("confirm").toBool()) {
            button->setIcon(
                Appearance::icon(button->property("startRecord").toBool() ? "record" : "check",
                                 QColor(Appearance::Design::ink)));
            continue;
        }
        button->setIcon(Appearance::icon(button->objectName(), ink));
    }
}
void EditorBar::sync() {
    int activeIndex = 0;
    for (int index = 0; index < tools_.size(); ++index) {
        auto &[tool, button] = tools_[index];
        const bool active = tool == canvas_->tool();
        if (active) {
            activeIndex = index;
        }
        if (button->isChecked() != active) {
            button->setChecked(active);
        }
    }
    if (lens_.target != activeIndex) {
        lens_.target = activeIndex;
        if (!isVisible() || Appearance::options().reducedMotion) {
            lens_.value = lens_.target;
            lens_.velocity = 0;
            lensTimer_.stop();
        } else if (!lensTimer_.isActive()) {
            lensTimer_.start();
        }
        update();
    }
    for (auto &[color, button] : colors_) {
        button->setChecked(color == canvas_->color());
    }
    const auto doc = canvas_->document();
    undo_->setEnabled(doc && doc->history()->canUndo());
    redo_->setEnabled(doc && doc->history()->canRedo());
    const QSignalBlocker widthBlock(widths_), fontBlock(fonts_);
    widths_->setCurrentIndex(widths_->findText(QString::number(canvas_->penWidth()) + " px"));
    // Translated labels are fitted to the original ink, often between presets.
    const auto size = canvas_->fontSize();
    const QString label = QString::number(size) + " px";
    if (fonts_->count() > 4 && fonts_->itemText(4) != label) fonts_->removeItem(4);
    if (fonts_->findText(label) < 0) fonts_->addItem(label, size);
    fonts_->setCurrentIndex(fonts_->findText(label));
}
EditorWindow::EditorWindow(DocumentPtr doc, QWidget *parent)
    : RoundedDialog(parent), canvas_(new AnnotationCanvas(this)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Cropo · 编辑贴图"));
    resize(860, 650);
    setMinimumSize(650, 400);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(19, 15, 19, 19);
    layout->setSpacing(11);
    auto *header = new QHBoxLayout;
    auto *heading = new QLabel(QStringLiteral("编辑贴图"));
    heading->setProperty("look", "title");
    header->addWidget(heading);
    header->addStretch();
    auto *closeButton = new ActionToolButton;
    closeButton->setFixedSize(32, 32);
    closeButton->setIcon(Appearance::icon("close"));
    closeButton->setAccessibleName(QStringLiteral("完成并关闭编辑器"));
    header->addWidget(closeButton);
    connect(closeButton, &QToolButton::clicked, this, &QWidget::close);
    layout->addLayout(header);
    canvas_->setDocument(std::move(doc));
    auto *bar = new EditorBar(canvas_, this, true);
    bar->setDimensions(canvas_->document()->source().size());
    const auto &original = canvas_->document()->source();
    QImage edge(600, 132, QImage::Format_RGB32);
    edge.fill(QColor("#234064"));
    {
        QPainter diffuser(&edge);
        diffuser.setRenderHint(QPainter::SmoothPixmapTransform);
        diffuser.drawImage(edge.rect(), original,
                           QRect(0, original.height() * 2 / 3, original.width(),
                                 std::max(1, original.height() / 3)));
        diffuser.fillRect(edge.rect(), QColor(225, 241, 255, 136));
    }
    bar->setBackdrop(edge);
    auto *exportButton = new ActionButton(QStringLiteral("导出 PNG"));
    exportButton->setAutoDefault(false);
    exportButton->setIcon(Appearance::icon("save"));
    exportButton->setFixedHeight(41);
    header->insertWidget(header->count() - 1, exportButton);
    connect(exportButton, &QPushButton::clicked, this, [this] {
        canvas_->commitText();
        this->save();
    });
    auto *workspace = new QFrame;
    workspace->setObjectName("pinWorkspace");
    workspace->setStyleSheet(
        QStringLiteral("QFrame#pinWorkspace{background:%1;border:1px solid %2;border-radius:17px;}")
            .arg(QLatin1StringView(Appearance::Design::pinWorkspace),
                 QLatin1StringView(Appearance::Design::pinWorkspaceEdge)));
    auto *mount = new QVBoxLayout(workspace);
    mount->setContentsMargins(12, 12, 12, 12);
    mount->addWidget(canvas_);
    layout->addWidget(workspace, 1);
    layout->addWidget(bar, 0, Qt::AlignHCenter);
    bar->show();
    connect(canvas_, &AnnotationCanvas::doneRequested, this, &QWidget::close);
    connect(canvas_, &AnnotationCanvas::outputRequested, this, [this](bool exportFile) {
        if (exportFile) {
            save();
        } else {
            QString error;
            if (!copyImage(canvas_->document()->render(), &error)) {
                QMessageBox::warning(this, QStringLiteral("复制失败"), error);
            }
        }
    });
    connect(canvas_, &AnnotationCanvas::pinRequested, this, [this] { close(); });
    connect(canvas_, &AnnotationCanvas::ocrRequested, this,
            [this] { showOcrWindow(canvas_->document()->render(), this); });
    connect(canvas_, &AnnotationCanvas::translateRequested, this,
            [this] { showTranslationWindow(canvas_); });
}
void EditorWindow::save() {
    if (saveDialog_) {
        saveDialog_->raise();
        return;
    }
    auto *dialog = new QFileDialog(this, QStringLiteral("导出标注贴图"));
    saveDialog_ = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setOption(QFileDialog::DontUseNativeDialog);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setNameFilter("PNG (*.png)");
    dialog->setDefaultSuffix("png");
    dialog->selectFile(QStringLiteral("贴图.png"));
    Appearance::polish(dialog);
    Appearance::roundWindow(dialog);
    connect(dialog, &QFileDialog::fileSelected, this, [this](QString path) {
        QString error;
        if (!savePngAtomic(canvas_->document()->render(), path, &error)) {
            QMessageBox::warning(this, QStringLiteral("保存失败"), error);
        }
    });
    dialog->open();
}
void EditorWindow::closeEvent(QCloseEvent *e) {
    canvas_->commitText();
    QDialog::closeEvent(e);
}
void EditorWindow::keyPressEvent(QKeyEvent *e) {
    if (canvas_->handleKey(e)) {
        return;
    }
    if (Shortcuts::instance().matches("cancel", e) || Shortcuts::instance().matches("confirm", e)) {
        close();
    } else {
        e->ignore();
    }
}
