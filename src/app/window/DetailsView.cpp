#include "DetailsView.h"

#include <QFormLayout>
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "Buttons.h"
#include "ExplanationPanel.h"

namespace wakedeck::app {
namespace {

constexpr int kTimeRole = Qt::UserRole + 1;
constexpr int kTextRole = Qt::UserRole + 2;

QString timeText(const TimelineEvent& event) {
    return event.at.toString(QStringLiteral("HH:mm:ss"));
}

// The times in a column of their own, with digits of one width, and the texts
// beside them: a text that wraps goes on under itself, not under the time.
class TimelineDelegate final : public QStyledItemDelegate {
public:
    explicit TimelineDelegate(QListWidget* list) : QStyledItemDelegate(list), list_(list) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        const int width = list_->viewport()->width();
        const QRect words = QFontMetrics(textFont(index)).boundingRect(QRect(0, 0, textWidth(width), 100000), kFlow, index.data(kTextRole).toString());
        return QSize(kGrid * 10, words.height() + kGrid / 2);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        const QRect row = option.rect.adjusted(kGrid / 2, kGrid / 4, 0, 0);
        const QPalette palette = list_->palette();
        painter->setFont(timeFont());
        painter->setPen(secondaryText(palette));
        painter->drawText(row, Qt::AlignLeft | Qt::AlignTop, index.data(kTimeRole).toString());
        painter->setFont(textFont(index));
        painter->setPen(palette.color(QPalette::WindowText));
        painter->drawText(QRect(row.left() + timeWidth(), row.top(), textWidth(list_->viewport()->width()), row.height()), kFlow,
                          index.data(kTextRole).toString());
        painter->restore();
    }

private:
    static constexpr int kFlow = Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap | Qt::TextWrapAnywhere;

    QFont timeFont() const {
        QFont font = list_->font();
        font.setFeature("tnum", 1);
        return font;
    }
    QFont textFont(const QModelIndex& index) const {
        const QVariant own = index.data(Qt::FontRole);
        return own.isValid() ? own.value<QFont>() : list_->font();
    }
    int timeWidth() const { return QFontMetrics(timeFont()).horizontalAdvance(QStringLiteral("00:00:00")) + kGrid + kGrid / 2; }
    int textWidth(int width) const { return std::max(8 * kGrid, width - timeWidth() - kGrid); }

    QListWidget* list_;
};

}  // namespace

DetailsView::DetailsView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGrid);
    toggle_ = new IconButton(LineIcon::ChevronRight, QString(), this);
    toggle_->setObjectName(QStringLiteral("detailsToggle"));
    layout->addWidget(toggle_, 0, Qt::AlignLeft);

    body_ = new QWidget(this);
    body_->setObjectName(QStringLiteral("detailsBody"));
    auto* bodyLayout = new QVBoxLayout(body_);
    bodyLayout->setContentsMargins(20, 0, 0, 0);  // under the text of the toggle
    bodyLayout->setSpacing(kGrid + kGrid / 2);
    form_ = new QFormLayout;
    form_->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    form_->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form_->setHorizontalSpacing(2 * kGrid);
    form_->setVerticalSpacing(kGrid / 2);
    // The two facts, always side by side so they are never confused.
    wakeFact_ = addFact(QStringLiteral("Wake request:"), QStringLiteral("wakeStatus"));
    serviceFact_ = addFact(QStringLiteral("Service:"), QStringLiteral("serviceStatus"));
    checkSetting_ = addFact(QStringLiteral("Checks:"), QStringLiteral("checkSetting"));
    wakeSetting_ = addFact(QStringLiteral("Wakes with:"), QStringLiteral("wakeSetting"));
    clientSetting_ = addFact(QStringLiteral("Opens:"), QStringLiteral("clientSetting"));
    onLaunch_ = addFact(QStringLiteral("On launch:"), QStringLiteral("onLaunchLabel"));
    onLaunch_->setText(QStringLiteral("WakeDeck connects to this computer"));
    form_->setRowVisible(onLaunch_, false);
    bodyLayout->addLayout(form_);

    explanation_ = new QLabel(body_);
    explanation_->setObjectName(QStringLiteral("exactExplanation"));
    explanation_->setAccessibleName(QStringLiteral("What was observed"));
    explanation_->setTextFormat(Qt::RichText);
    explanation_->setWordWrap(true);
    explanation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    explanation_->hide();
    bodyLayout->addWidget(explanation_);

    auto* card = new Card(body_);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(kGrid, kGrid, kGrid, kGrid);
    timeline_ = new QListWidget(card);
    timeline_->setFrameShape(QFrame::NoFrame);
    timeline_->viewport()->setAutoFillBackground(false);
    timeline_->setObjectName(QStringLiteral("timeline"));
    timeline_->setAccessibleName(QStringLiteral("Timeline"));
    timeline_->setSelectionMode(QAbstractItemView::NoSelection);
    timeline_->setItemDelegate(new TimelineDelegate(timeline_));
    timeline_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    timeline_->setMinimumHeight(18 * kGrid);
    timeline_->setResizeMode(QListView::Adjust);
    // Follows the newest line, also when wrapping or a new size moves it.
    connect(timeline_->verticalScrollBar(), &QScrollBar::rangeChanged, timeline_, &QListWidget::scrollToBottom);
    cardLayout->addWidget(timeline_);
    bodyLayout->addWidget(card, 1);
    layout->addWidget(body_, 1);

    connect(toggle_, &QPushButton::clicked, this, [this] { setOpen(!open_); });
    open_ = true;
    setOpen(false);
}

QLabel* DetailsView::addFact(const QString& title, const QString& objectName) {
    auto* value = new QLabel(body_);
    value->setObjectName(objectName);
    value->setTextFormat(Qt::PlainText);
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* label = new SecondaryLabel(body_);
    label->setText(title);
    label->setBuddy(value);
    form_->addRow(label, value);
    return value;
}

void DetailsView::setOpen(bool open) {
    if (open_ == open) return;
    open_ = open;
    body_->setVisible(open);
    toggle_->setLineIcon(open ? LineIcon::ChevronDown : LineIcon::ChevronRight);
    toggle_->setText(open ? QStringLiteral("Hide details") : QStringLiteral("Show details"));
    toggle_->setAccessibleName(toggle_->text());
    toggle_->updateGeometry();
    setSizePolicy(QSizePolicy::Preferred, open ? QSizePolicy::Expanding : QSizePolicy::Fixed);
    emit openChanged(open);
}

void DetailsView::setFacts(const QString& wake, const QString& service) {
    wakeFact_->setText(wake);
    serviceFact_->setText(service);
}

void DetailsView::setExplanation(const QString& text) {
    explanation_->setText(explanationHtml(text));
    explanation_->setVisible(!text.isEmpty());
}

void DetailsView::setSettings(const QString& check, const QString& wake, const QString& client, bool onLaunch) {
    checkSetting_->setText(check);
    wakeSetting_->setText(wake);
    clientSetting_->setText(client);
    form_->setRowVisible(onLaunch_, onLaunch);
}

QString DetailsView::onLaunchText() const {
    return form_->isRowVisible(onLaunch_) ? QStringLiteral("On launch: %1").arg(onLaunch_->text()) : QString();
}

void DetailsView::addLine(const TimelineEvent& event) {
    auto* item = new QListWidgetItem(QStringLiteral("%1  %2").arg(timeText(event), event.text));
    item->setData(kTimeRole, timeText(event));
    item->setData(kTextRole, event.text);
    if (event.kind != EventKind::Info) {
        QFont font = item->font();
        font.setBold(true);
        item->setFont(font);
    }
    // In words for whoever cannot see the weight of the text.
    if (event.kind == EventKind::Failure) item->setData(Qt::AccessibleTextRole, QStringLiteral("Problem: %1").arg(event.text));
    timeline_->addItem(item);
}

void DetailsView::clearTimeline() {
    timeline_->clear();
}

QStringList DetailsView::timelineTexts() const {
    QStringList out;
    for (int i = 0; i < timeline_->count(); ++i) out << timeline_->item(i)->text();
    return out;
}

}  // namespace wakedeck::app
