#include "ComputerListPanel.h"

#include <QHBoxLayout>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "Buttons.h"

namespace wakedeck::app {
namespace {

constexpr int kStatusTextRole = Qt::UserRole + 1;
constexpr int kGlyphRole = Qt::UserRole + 2;
constexpr int kOnLaunchRole = Qt::UserRole + 3;
constexpr int kGlyphSize = 14;

QFont statusFont(const QFont& base) {
    QFont font = base;
    font.setPointSize(std::max(9, base.pointSize() - 2));
    return font;
}

// Two lines: the name, and below it the state in words, beside its glyph.
class ComputerDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
        const int height = QFontMetrics(option.font).height() + QFontMetrics(statusFont(option.font)).height();
        return QSize(12 * kGrid, height + 2 * kGrid);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const QRectF row = QRectF(option.rect).adjusted(0, 1, 0, -1);
        if (selected) {
            QColor fill = option.palette.color(QPalette::Accent);
            fill.setAlpha(option.state.testFlag(QStyle::State_HasFocus) ? 70 : 44);
            painter->setPen(Qt::NoPen);
            painter->setBrush(fill);
            painter->drawRoundedRect(row, 7, 7);
        }
        // During a run the list is locked; the computer it is about stays readable.
        const bool dimmed = !option.state.testFlag(QStyle::State_Enabled) && !selected;
        if (dimmed) painter->setOpacity(0.5);

        QPalette palette = option.palette;
        palette.setCurrentColorGroup(QPalette::Active);
        const QFontMetrics nameMetrics(option.font);
        const QFont small = statusFont(option.font);
        const QFontMetrics smallMetrics(small);
        const int left = option.rect.left() + kGrid + kGlyphSize + kGrid;
        const int width = option.rect.right() - kGrid - left;
        const int top = option.rect.top() + kGrid;

        const QRectF glyph(option.rect.left() + kGrid, top + (nameMetrics.height() - kGlyphSize) / 2.0, kGlyphSize, kGlyphSize);
        paintGlyph(*painter, glyph, static_cast<Glyph>(index.data(kGlyphRole).toInt()), palette, 0.1, selected);

        painter->setFont(option.font);
        painter->setPen(palette.color(QPalette::WindowText));
        const QString name = index.data(Qt::UserRole).toString();
        const bool onLaunch = index.data(kOnLaunchRole).toBool();
        const int nameWidth = onLaunch ? width - 2 * kGrid : width;
        painter->drawText(QRect(left, top, nameWidth, nameMetrics.height()), Qt::AlignVCenter | Qt::AlignLeft,
                          nameMetrics.elidedText(name, Qt::ElideRight, nameWidth));
        if (onLaunch) paintLineIcon(*painter, QRectF(left + nameWidth, top, 2 * kGrid, nameMetrics.height()), LineIcon::Bolt, secondaryText(palette));
        painter->setFont(small);
        painter->setPen(secondaryText(palette));
        painter->drawText(QRect(left, top + nameMetrics.height(), width, smallMetrics.height()), Qt::AlignVCenter | Qt::AlignLeft,
                          smallMetrics.elidedText(index.data(kStatusTextRole).toString(), Qt::ElideRight, width));
        painter->restore();
    }
};

}  // namespace

ComputerListPanel::ComputerListPanel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kGrid, 2 * kGrid, kGrid, kGrid);
    layout->setSpacing(kGrid);

    auto* title = new SecondaryLabel(this);
    title->setText(QStringLiteral("Computers"));
    title->setIndent(kGrid);
    makeHeading(title, -2);
    layout->addWidget(title);

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("profileList"));
    list_->setAccessibleName(QStringLiteral("Computers"));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setDragDropMode(QAbstractItemView::InternalMove);
    list_->setDefaultDropAction(Qt::MoveAction);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->viewport()->setAutoFillBackground(false);
    list_->setItemDelegate(new ComputerDelegate(list_));
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(list_, 1);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(kGrid / 2);
    addButton_ = new IconButton(LineIcon::Plus, QStringLiteral("Set up a new computer"), this);
    addButton_->setObjectName(QStringLiteral("addButton"));
    addButton_->setToolTip(QStringLiteral("Set up a new computer"));
    menuButton_ = new IconButton(LineIcon::Dots, QStringLiteral("More for the selected computer"), this);
    menuButton_->setObjectName(QStringLiteral("computerMenuButton"));
    menuButton_->setToolTip(QStringLiteral("Edit, duplicate, delete and more"));
    buttons->addWidget(addButton_);
    buttons->addWidget(menuButton_);
    buttons->addStretch();
    layout->addLayout(buttons);

    menu_ = new QMenu(this);
    menu_->setObjectName(QStringLiteral("computerMenu"));
    connect(addButton_, &QPushButton::clicked, this, &ComputerListPanel::addRequested);
    connect(menuButton_, &QPushButton::clicked, this,
            [this] { menu_->popup(menuButton_->mapToGlobal(QPoint(0, menuButton_->height() + 2))); });
    connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (list_->itemAt(at)) menu_->popup(list_->viewport()->mapToGlobal(at));  // the click has selected it already
    });
}

// A shade apart from the content beside it, in light and dark alike.
void ComputerListPanel::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Window));
    painter.fillRect(rect(), faintFill(palette(), 12));
}

void ComputerListPanel::setMenuActions(const QList<QAction*>& actions) {
    menu_->clear();
    for (QAction* action : actions) {
        if (action) {
            menu_->addAction(action);
        } else {
            menu_->addSeparator();
        }
    }
}

void ComputerListPanel::setStatus(QListWidgetItem* item, const ComputerStatus& status) {
    item->setData(kGlyphRole, static_cast<int>(status.glyph));
    item->setData(kStatusTextRole, status.text);
    const QString name = item->data(Qt::UserRole).toString();
    item->setData(kOnLaunchRole, status.onLaunch);
    QString spoken = QStringLiteral("%1, %2").arg(name, status.text);
    QString toolTip = QStringLiteral("%1\n%2").arg(name, status.text);
    if (status.onLaunch) {
        spoken += QStringLiteral(", connects when WakeDeck opens");
        toolTip += QStringLiteral("\nConnects when WakeDeck opens");
    }
    item->setData(Qt::AccessibleTextRole, spoken);
    item->setToolTip(toolTip);
}

}  // namespace wakedeck::app
