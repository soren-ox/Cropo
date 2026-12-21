#include "historywindow.h"
#include "dialog_origin.h"
#include "lensrail.h"
#include <QDateTime>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QScrollBar>
#include <QShowEvent>
#include <QStackedLayout>
#include <QToolButton>
#include <QVBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QFrame>
#include <algorithm>

namespace {
enum HistoryRole { DateLabel = Qt::UserRole + 1, Dimensions, GroupLabel };
class PhotoDelegate final : public QStyledItemDelegate {
  public:
    explicit PhotoDelegate(QListWidget *list) : QStyledItemDelegate(list), list_(list) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
        if (list_->viewMode() == QListView::ListMode) {
            return {0, 78};
        }
        const int width = list_->viewport()->width() - 16;
        const int columns = std::clamp(width / 190, 2, 6);
        return {std::max(100, width / columns), 157};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &i) const override {
        p->save();
        const bool grid = list_->viewMode() == QListView::IconMode;
        const bool active = opt.state & QStyle::State_Selected;
        const bool hover = opt.state & QStyle::State_MouseOver;
        const bool focus = opt.state & QStyle::State_HasFocus;
        const QRect tile = opt.rect.adjusted(4, 4, -4, -4);
        p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QColor accent(Appearance::Design::accent);
        if (active || hover) {
            p->setPen(active ? QPen(QColor(0, 104, 245, focus ? 255 : 188), focus ? 1.9 : 1.3)
                             : QPen(Qt::NoPen));
            p->setBrush(active ? QColor(190, 221, 255, 153) : QColor(255, 255, 255, 160));
            p->drawRoundedRect(tile, 15, 15);
        }
        QRect thumb =
            grid ? tile.adjusted(7, 7, -7, -47) : QRect(tile.left() + 9, tile.top() + 7, 99, 56);
        QPainterPath mask;
        mask.addRoundedRect(thumb, 9, 9);
        p->save();
        p->setClipPath(mask, Qt::IntersectClip);
        p->fillRect(thumb, QColor("#DCE7F2"));
        const QIcon icon = qvariant_cast<QIcon>(i.data(Qt::DecorationRole));
        if (!icon.isNull()) {
            auto pix = icon.pixmap(180, 116);
            QSize fit = pix.size().scaled(thumb.size(), Qt::KeepAspectRatioByExpanding);
            QRect box(QPoint(), fit);
            box.moveCenter(thumb.center());
            p->drawPixmap(box, pix);
        }
        p->restore();
        if (active) {
            const QRect check(thumb.right() - 23, thumb.top() + 5, 18, 18);
            p->setBrush(accent);
            p->setPen(Qt::NoPen);
            p->drawEllipse(check);
            Appearance::icon("check", QColor(Appearance::Design::ink)).paint(p, check.adjusted(2, 2, -2, -2));
        }
        int x = grid ? tile.left() + 10 : thumb.right() + 17;
        int y = grid ? thumb.bottom() + 3 : tile.top() + 11;
        int width = tile.right() - x - 7;
        auto label = [&](QString text, QColor color, int size, bool strong) {
            QFont face = opt.font;
            face.setPixelSize(size);
            face.setWeight(strong ? QFont::DemiBold : QFont::Normal);
            p->setFont(face);
            p->setPen(color);
            p->drawText(QRect(x, y, width, 20), Qt::AlignVCenter | Qt::AlignLeft,
                        p->fontMetrics().elidedText(text, Qt::ElideRight, width));
        };
        label(i.data(DateLabel).toString(), QColor(Appearance::Design::ink), 13, true);
        y += grid ? 18 : 23;
        label(i.data(Dimensions).toString() + "   ·   " + i.data(GroupLabel).toString(),
              QColor(Appearance::Design::secondaryInk), 12, false);
        p->restore();
    }

  private:
    QListWidget *list_;
};
QString groupInput(QWidget *parent, QObject *trigger, QString title, QString initial = {}) {
    RoundedDialog dialog(parent);
    dialog.setProperty("growthSource", Appearance::growthSource(trigger));
    dialog.setWindowTitle(title);
    dialog.setFixedWidth(352);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);
    auto *label = new QLabel(title);
    label->setStyleSheet("font-size:17px;font-weight:600;");
    layout->addWidget(label);
    auto *field = new QLineEdit(initial);
    field->setMaxLength(32);
    field->setFixedHeight(40);
    field->setAccessibleName(QStringLiteral("分组名称"));
    layout->addWidget(field);
    auto *buttons = new QHBoxLayout;
    auto *cancel = new ActionButton(QStringLiteral("取消"));
    auto *ok = new ActionButton(QStringLiteral("完成"));
    ok->setObjectName("capture");
    cancel->setFixedHeight(40);
    ok->setFixedHeight(40);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    field->setFocus();
    field->selectAll();
    return dialog.exec() == QDialog::Accepted ? field->text().trimmed() : QString();
}
} // namespace
HistoryWindow::HistoryWindow(HistoryStore *store, QWidget *parent)
    : RoundedDialog(parent), store_(store) {
    setWindowTitle(QStringLiteral("Cropo · 历史与分组"));
    setObjectName("historyWindow");
    resize(706, 550);
    setMinimumSize(510, 390);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 18);
    layout->setSpacing(13);
    auto *heading = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("截图历史"));
    title->setProperty("look", "title");
    heading->addWidget(title);
    heading->addStretch();
    auto *rail = new LensRail(Qt::Horizontal);
    auto *views = new QHBoxLayout(rail);
    views->setContentsMargins(0, 0, 0, 0);
    views->setSpacing(0);
    auto segment = [rail, views](int id, QString name, QString icon, QString label) {
        auto *choice = new ActionToolButton;
        choice->setFixedSize(43, 38);
        choice->setObjectName(name);
        choice->setIconSize({18, 18});
        choice->setIcon(Appearance::icon(icon));
        choice->setToolTip(label);
        choice->setAccessibleName(label);
        views->addWidget(choice);
        rail->attach(choice, id);
        return choice;
    };
    auto *gridButton = segment(0, "viewGrid", "grid", QStringLiteral("缩略图视图"));
    auto *listButton = segment(1, "viewToggle", "list", QStringLiteral("列表视图"));
    heading->addWidget(rail);
    auto *dismiss = new ActionToolButton;
    dismiss->setIcon(Appearance::icon("close"));
    dismiss->setFixedSize(34, 34);
    dismiss->setFocusPolicy(Qt::NoFocus);
    dismiss->setAccessibleName(QStringLiteral("关闭历史窗口"));
    heading->addWidget(dismiss);
    connect(dismiss, &QToolButton::clicked, this, &QWidget::hide);
    layout->addLayout(heading);
    auto *filters = new QHBoxLayout;
    filters->setSpacing(8);
    auto *filterLabel = new QLabel(QStringLiteral("分组"));
    filterLabel->setProperty("look", "secondaryText");
    filters->addWidget(filterLabel);
    groups_ = new GlassComboBox;
    groups_->setObjectName("historyGroups");
    groups_->setFixedSize(183, 35);
    groups_->setAccessibleName(QStringLiteral("筛选分组"));
    filters->addWidget(groups_);
    filterLabel->setBuddy(groups_);
    filters->addStretch();
    auto *add = new ActionButton(QStringLiteral("新建分组"));
    add->setFixedHeight(42);
    add->setIcon(Appearance::icon("plus"));
    filters->addWidget(add);
    auto *manage = new ActionToolButton;
    manage->setIcon(Appearance::icon("more"));
    manage->setFixedSize(34, 34);
    manage->setAccessibleName(QStringLiteral("管理当前分组"));
    filters->addWidget(manage);
    layout->addLayout(filters);
    list_ = new QListWidget;
    list_->setObjectName("historyEntries");
    list_->setIconSize({101, 61});
    list_->setSpacing(0);
    list_->setItemDelegate(new PhotoDelegate(list_));
    // PhotoDelegate uses one viewport-dependent size per view mode.
    list_->setUniformItemSizes(true);
    list_->setResizeMode(QListView::Adjust);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    auto changeView = [this, gridButton, listButton](bool grid) {
        list_->setViewMode(grid ? QListView::IconMode : QListView::ListMode);
        list_->setWrapping(grid);
        list_->setMovement(QListView::Static);
        list_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        list_->setFlow(grid ? QListView::LeftToRight : QListView::TopToBottom);
        list_->setDragEnabled(false);
        list_->setAcceptDrops(false);
        gridButton->setChecked(grid);
        listButton->setChecked(!grid);
        QTimer::singleShot(0, this, [this] {
            list_->doItemsLayout();
            if (list_->currentItem()) {
                list_->scrollToItem(list_->currentItem());
            }
            previewTimer_.start();
        });
    };
    connect(gridButton, &QToolButton::clicked, this, [changeView] { changeView(true); });
    connect(listButton, &QToolButton::clicked, this, [changeView] { changeView(false); });
    changeView(true);
    list_->setMouseTracking(true);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setStyleSheet(
        QStringLiteral("QListWidget{background:%1;border:1px solid "
                       "%2;border-radius:16px;padding:6px;outline:0;}"
                       "QListWidget::item{padding:7px 10px;border:0;border-radius:11px;color:%3;}"
                       "QListWidget::item:selected{background:%4;color:%5;}"
                       "QListWidget::item:hover:!selected{background:%6;}")
            .arg(QLatin1StringView(Appearance::Design::listFace),
                 QLatin1StringView(Appearance::Design::listEdge),
                 QLatin1StringView(Appearance::Design::ink),
                 QLatin1StringView(Appearance::Design::listSelection),
                 QLatin1StringView(Appearance::Design::ink),
                 QLatin1StringView(Appearance::Design::listHover)));
    auto *workspace = new QWidget;
    results_ = new QStackedLayout(workspace);
    results_->setContentsMargins(0, 0, 0, 0);
    results_->addWidget(list_);
    empty_ = new QLabel;
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setStyleSheet(QStringLiteral("background:%1;border:1px solid "
                                         "%2;border-radius:16px;color:%3;font-size:14px;")
                              .arg(QLatin1StringView(Appearance::Design::listFace),
                                   QLatin1StringView(Appearance::Design::listEdge),
                                   QLatin1StringView(Appearance::Design::secondaryInk)));
    results_->addWidget(empty_);
    layout->addWidget(workspace, 1);
    status_ = new QLabel;
    status_->setWordWrap(true);
    status_->setProperty("look", "secondaryText");

    auto *footer = new QHBoxLayout;
    auto *retry = new ActionButton(QStringLiteral("重试保存"));
    retry->setFixedHeight(40);
    footer->addWidget(status_, 1);
    footer->addWidget(retry);
    footer->addStretch();
    open_ = new ActionButton(QStringLiteral("恢复为贴图"));
    open_->setObjectName("capture");
    open_->setFixedHeight(44);
    open_->setIcon(Appearance::icon("pin", QColor(Appearance::Design::ink)));
    footer->addWidget(open_);
    layout->addLayout(footer);
    const auto updateRetry = [retry, store] {
        retry->setVisible(!store->readOnly() && !store->lastError().isEmpty());
    };
    updateRetry();
    connect(store_, &HistoryStore::changed, this, updateRetry);
    connect(store_, &HistoryStore::errorOccurred, this, updateRetry);
    connect(retry, &QPushButton::clicked, store_, &HistoryStore::retry);
    connect(add, &QPushButton::clicked, this, [this, add] {
        const auto name = groupInput(this, add, QStringLiteral("新建分组"));
        if (name.isEmpty()) {
            return;
        }
        const auto id = store_->createGroup(name);
        if (id.isEmpty()) {
            status_->setText(QStringLiteral("名称已存在，或已达到 32 个分组上限。"));
        } else {
            groups_->setCurrentIndex(groups_->findData(id));
        }
    });
    connect(manage, &QToolButton::clicked, this, [this, manage] {
        const auto id = groups_->currentData().toString();
        SurfaceMenu menu(this);
        menu.setProperty("growthSource", Appearance::growthSource(manage));
        auto *rename = menu.addAction(QStringLiteral("重命名分组…"));
        auto *remove = menu.addAction(QStringLiteral("删除分组，内容移至未分组"));
        rename->setEnabled(!id.isEmpty() && id != "default" && !store_->readOnly());
        remove->setEnabled(rename->isEnabled());
        const auto action = menu.exec(manage->mapToGlobal(QPoint(0, manage->height())));
        if (action == rename) {
            const auto name = groupInput(this, rename, QStringLiteral("重命名分组"), groupName(id));
            if (!name.isEmpty() && !store_->renameGroup(id, name)) {
                status_->setText(QStringLiteral("分组名称已存在。"));
            }
        } else if (action == remove) {
            store_->removeGroup(id);
        }
    });
    connect(groups_, &QComboBox::currentIndexChanged, this, [this] {
        if (!refreshing_) {
            refresh();
        }
    });
    connect(list_, &QListWidget::currentRowChanged, this,
            [this] { open_->setEnabled(list_->currentItem() != nullptr); });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        emit pinRequested(item->data(Qt::UserRole).toString());
    });
    connect(open_, &QPushButton::clicked, this, [this] {
        if (auto *item = list_->currentItem()) {
            emit pinRequested(item->data(Qt::UserRole).toString());
        }
    });
    connect(list_, &QListWidget::customContextMenuRequested, this, &HistoryWindow::contextMenu);
    previewTimer_.setSingleShot(true);
    connect(&previewTimer_, &QTimer::timeout, this, &HistoryWindow::previews);
    connect(list_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this] { previewTimer_.start(); });
    list_->viewport()->installEventFilter(this);
    connect(store_, &HistoryStore::changed, this, [this] {
        if (isVisible()) {
            refresh();
        }
    });
    connect(store_, &HistoryStore::errorOccurred, this,
            [this](const QString &error) { status_->setText(error); });
    connect(store_, &HistoryStore::loaded, this,
            [add, store] { add->setEnabled(!store->readOnly()); });
    add->setEnabled(store->ready() && !store->readOnly());
    refresh();
}
QString HistoryWindow::groupName(QString id) const {
    for (auto g : store_->index().groups) {
        if (g.id == id) {
            return g.name;
        }
    }
    return {};
}
void HistoryWindow::showEvent(QShowEvent *event) {
    RoundedDialog::showEvent(event);
    refresh();
}
bool HistoryWindow::eventFilter(QObject *object, QEvent *event) {
    if (event->type() == QEvent::Resize && object == list_->viewport()) {
        previewTimer_.start();
    }
    return RoundedDialog::eventFilter(object, event);
}
void HistoryWindow::updateStatus() {
    status_->setText(!store_->lastError().isEmpty()
                         ? store_->lastError()
                         : QStringLiteral("%1 条记录 · 保存在本机").arg(list_->count()));
}
void HistoryWindow::refresh() {
    if (refreshing_) {
        return;
    }
    const auto group = groups_->currentData().toString();
    const auto &data = store_->index();
    // Pin position, opacity and other window state also emit changed().
    // Preserve the live model, its focus, and decoded previews in that case.
    if (shownReady_ == store_->ready() && shownFilter_ == group &&
        shownGroups_ == data.groups && shownEntries_ == data.entries) {
        updateStatus();
        previewTimer_.start();
        return;
    }
    refreshing_ = true;
    const int scroll = list_->verticalScrollBar()->value();
    shownGroups_ = data.groups;
    shownEntries_ = data.entries;
    shownReady_ = store_->ready();
    const auto selected =
        list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString() : QString();
    groups_->clear();
    groups_->addItem(QStringLiteral("全部分组"), QString());
    for (auto g : store_->index().groups) {
        groups_->addItem(g.name, g.id);
    }
    const int index = groups_->findData(group);
    groups_->setCurrentIndex(std::max(0, index));
    const auto filter = groups_->currentData().toString();
    shownFilter_ = filter;
    list_->clear();
    requested_.clear();
    for (auto e : store_->index().entries) {
        if (!filter.isEmpty() && e.group != filter) {
            continue;
        }
        const auto date = QDateTime::fromString(e.created, Qt::ISODateWithMs)
                              .toLocalTime()
                              .toString("MM-dd  HH:mm:ss");
        auto *item = new QListWidgetItem(QStringLiteral("%1\n%2 × %3 px  ·  %4")
                                             .arg(date)
                                             .arg(e.size.width())
                                             .arg(e.size.height())
                                             .arg(groupName(e.group)),
                                         list_);
        item->setData(Qt::UserRole, e.id);
        item->setData(DateLabel, date);
        item->setData(Dimensions, QString("%1 × %2").arg(e.size.width()).arg(e.size.height()));
        item->setData(GroupLabel, groupName(e.group));
        item->setToolTip(item->text());
        if (e.id == selected) {
            list_->setCurrentItem(item);
        }
    }
    if (!list_->currentItem() && list_->count()) {
        list_->setCurrentRow(0);
    }
    open_->setEnabled(list_->currentItem() != nullptr && store_->ready());
    empty_->setText(!store_->ready()   ? QStringLiteral("正在加载历史…")
                    : filter.isEmpty() ? QStringLiteral("这里会显示已保存、复制和贴出的截图")
                                       : QStringLiteral("这个分组还没有截图"));
    results_->setCurrentWidget(list_->count() ? static_cast<QWidget *>(list_) : empty_);
    updateStatus();
    list_->doItemsLayout();
    list_->verticalScrollBar()->setValue(scroll);
    refreshing_ = false;
    previewTimer_.start();
}
void HistoryWindow::previews() {
    if (!isVisible()) {
        return;
    }
    const QRect view = list_->viewport()->rect().adjusted(0, -160, 0, 160);
    for (int i = 0; i < list_->count(); ++i) {
        auto *item = list_->item(i);
        const auto id = item->data(Qt::UserRole).toString();
        if (!view.intersects(list_->visualItemRect(item))) {
            if (requested_.remove(id) && !item->icon().isNull()) {
                item->setIcon({});
            }
            continue;
        }
        if (requested_.contains(id)) {
            continue;
        }
        requested_.insert(id);
        const QPointer<HistoryWindow> alive(this);
        // A filter change or a newer revision invalidates the old model
        // index even when a fresh row has exactly the same document ID.
        const QPersistentModelIndex index(list_->indexFromItem(item));
        store_->preview(id, [alive, index, id](QImage image) {
            if (!alive || !index.isValid() || !alive->requested_.contains(id)) {
                return;
            }
            if (!alive->isVisible() || image.isNull()) {
                alive->requested_.remove(id);
                return;
            }
            alive->list_->item(index.row())->setIcon(QPixmap::fromImage(image));
        });
    }
}
void HistoryWindow::contextMenu(QPoint position) {
    auto *item = list_->itemAt(position);
    if (!item) {
        return;
    }
    const auto id = item->data(Qt::UserRole).toString();
    SurfaceMenu menu(this);
    auto *open = menu.addAction(QStringLiteral("恢复为贴图"));
    auto *groups = new SurfaceMenu(&menu);
    groups->setTitle(QStringLiteral("移至分组"));
    menu.addMenu(groups);
    QHash<QAction *, QString> actions;
    for (auto g : store_->index().groups) {
        actions[groups->addAction(g.name)] = g.id;
    }
    groups->setEnabled(!store_->readOnly());
    menu.addSeparator();
    auto *remove = menu.addAction(QStringLiteral("删除这条历史"));
    remove->setEnabled(!store_->readOnly());
    auto *chosen = menu.exec(list_->viewport()->mapToGlobal(position));
    if (chosen == open) {
        emit pinRequested(id);
    } else if (chosen == remove) {
        store_->removeEntry(id);
    } else if (actions.contains(chosen)) {
        store_->moveEntry(id, actions.value(chosen));
    }
}
