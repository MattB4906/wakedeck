#include "RunHeader.h"

#include <QAction>
#include <QComboBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "Buttons.h"
#include "FlowRow.h"

namespace wakedeck::app {

RunHeader::RunHeader(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGrid / 2);

    name_ = new ElidedLabel(this);
    name_->setObjectName(QStringLiteral("computerName"));
    makeHeading(name_, 9);
    layout->addWidget(name_);
    layout->addSpacing(2);

    auto* stateRow = new QHBoxLayout;
    stateRow->setSpacing(kGrid);
    glyph_ = new GlyphWidget(16, this);
    state_ = new QLabel(this);
    state_->setObjectName(QStringLiteral("stateLine"));
    state_->setTextFormat(Qt::PlainText);
    state_->setWordWrap(true);
    QFont stateFont = state_->font();
    stateFont.setPointSize(stateFont.pointSize() + 1);
    state_->setFont(stateFont);
    stateRow->addWidget(glyph_);
    stateRow->addWidget(state_, 1);
    layout->addLayout(stateRow);
    notice_ = new SecondaryLabel(this);
    notice_->setObjectName(QStringLiteral("noticeText"));
    notice_->setTextFormat(Qt::PlainText);
    notice_->setWordWrap(true);
    notice_->setIndent(3 * kGrid);  // under the words of the state line
    notice_->hide();
    layout->addWidget(notice_);

    actions_ = new QWidget(this);
    auto* rows = new QVBoxLayout(actions_);
    rows->setContentsMargins(0, kGrid + kGrid / 2, 0, 0);
    rows->setSpacing(kGrid);
    row_ = new FlowRow(actions_);
    connectPair_ = new QWidget(row_);
    auto* primary = new QHBoxLayout(connectPair_);
    primary->setContentsMargins(0, 0, 0, 0);
    primary->setSpacing(1);
    connect_ = new ActionButton(QStringLiteral("Connect"), true, connectPair_);
    connect_->setObjectName(QStringLiteral("wakeConnectButton"));
    connect_->setToolTip(QStringLiteral("Wakes the computer if needed, waits until it is ready, then opens what you play with (Return)"));
    connectMenuButton_ = new ActionButton(QString(), true, connectPair_);
    connectMenuButton_->setObjectName(QStringLiteral("connectMenuButton"));
    connectMenuButton_->setAccessibleName(QStringLiteral("Connect with another choice"));
    connectMenuButton_->setToolTip(QStringLiteral("Open something else this time"));
    connectMenuButton_->setShape(ActionButton::Shape::Right);
    connectMenuButton_->hide();
    primary->addWidget(connect_);
    primary->addWidget(connectMenuButton_);
    cancel_ = new ActionButton(QStringLiteral("Cancel"), false, row_);
    cancel_->setObjectName(QStringLiteral("cancelButton"));
    cancel_->setToolTip(QStringLiteral("Stops here (Esc)"));
    keepWaiting_ = new ActionButton(QStringLiteral("Wait 1 more minute"), false, row_);
    keepWaiting_->setSmall();
    keepWaiting_->setObjectName(QStringLiteral("keepWaitingButton"));
    keepWaiting_->setToolTip(QStringLiteral("WakeDeck gives up one minute later"));
    more_ = new ActionButton(QStringLiteral("More"), false, row_);
    more_->setSmall();
    more_->setMenuArrow();
    more_->setObjectName(QStringLiteral("moreButton"));
    more_->setToolTip(QStringLiteral("Check, wake or open only"));
    moreMenu_ = new QMenu(this);
    moreMenu_->setObjectName(QStringLiteral("moreMenu"));
    row_->setWidgets({connectPair_, cancel_, keepWaiting_, more_});
    cancel_->hide();
    keepWaiting_->hide();
    rows->addWidget(row_);

    qualityRow_ = new QWidget(actions_);
    auto* qualityLayout = new QHBoxLayout(qualityRow_);
    qualityLayout->setContentsMargins(0, 0, 0, 0);
    qualityLayout->setSpacing(kGrid);
    auto* qualityLabel = new SecondaryLabel(qualityRow_);
    qualityLabel->setText(QStringLiteral("Quality:"));
    quality_ = new QComboBox(qualityRow_);
    qualityLabel->setBuddy(quality_);
    quality_->setObjectName(QStringLiteral("qualityPicker"));
    quality_->setAccessibleName(QStringLiteral("Stream quality"));
    quality_->setToolTip(QStringLiteral("The stream settings Connect uses"));
    // A long name shortens in the picker; it never sets the width of the window.
    quality_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    quality_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    quality_->setMinimumWidth(12 * kGrid);
    quality_->setMaximumWidth(40 * kGrid);
    qualityLayout->addWidget(qualityLabel);
    qualityLayout->addWidget(quality_);
    qualityLayout->addStretch();
    rows->addWidget(qualityRow_);
    layout->addWidget(actions_);
    refreshQuality();

    connectMenu_ = new QMenu(this);
    connectMenu_->setObjectName(QStringLiteral("connectMenu"));
    connect(connect_, &QPushButton::clicked, this, &RunHeader::connectRequested);
    connect(connectMenuButton_, &QPushButton::clicked, this,
            [this] { connectMenu_->popup(connect_->mapToGlobal(QPoint(0, connect_->height() + kGrid / 2))); });
    connect(more_, &QPushButton::clicked, this,
            [this] { moreMenu_->popup(more_->mapToGlobal(QPoint(0, more_->height() + kGrid / 2))); });
    connect(cancel_, &QPushButton::clicked, this, &RunHeader::cancelRequested);
    connect(keepWaiting_, &QPushButton::clicked, this, &RunHeader::keepWaitingRequested);
    connect(quality_, &QComboBox::activated, this, [this] { emit qualityChosen(selectedQuality()); });
}

void RunHeader::setComputer(const QString& name) {
    name_->setFullText(name);
}

void RunHeader::setStateLine(Glyph glyph, const QString& text) {
    glyph_->setGlyph(glyph);
    if (state_->text() != text) state_->setText(text);
}

void RunHeader::setNotice(const QString& text) {
    notice_->setText(text);
    notice_->setVisible(!text.isEmpty());
}

// Also while the window is not in front: the client may have taken its place.
bool RunHeader::holdsFocus(QWidget* widget) const {
    return window()->focusWidget() == widget;
}

void RunHeader::setActions(const RunActions& can) {
    // Cancel takes the place of Connect. During a countdown both make sense:
    // connect now, or stay here.
    const bool connectShown = can.connect || !can.cancel;
    QWidget* const primary = can.connect ? connect_ : can.cancel ? cancel_ : nullptr;
    const bool leaving = (holdsFocus(connect_) && !can.connect) || (holdsFocus(cancel_) && !can.cancel) ||
                         (holdsFocus(connectMenuButton_) && !can.connect);
    const bool focusFollows = leaving || (focusWaits_ && !window()->focusWidget());
    canConnect_ = can.connect;

    // The focus goes from the button that leaves to the one that takes its
    // place. Left alone, it would run on to whatever comes next, and Space
    // would do something else than what the user is looking at.
    if (primary == connect_) {
        connect_->setEnabled(true);
        connectPair_->show();
    } else if (primary) {
        primary->show();
    }
    if (focusFollows && primary) primary->setFocus();
    if (leaving && !primary) window()->focusWidget()->clearFocus();
    focusWaits_ = focusFollows && !primary;

    connect_->setEnabled(can.connect);
    connect_->setShape(haveChoices_ ? ActionButton::Shape::Left : ActionButton::Shape::Whole);
    connectMenuButton_->setEnabled(can.connect);
    connect_->setVisible(connectShown);
    connectMenuButton_->setVisible(connectShown && haveChoices_);
    connectPair_->setVisible(connectShown);
    cancel_->setSmall(connectShown);
    cancel_->setVisible(can.cancel);
    if (!can.keepWaiting) setMoreTimeOffered(false);
    more_->setEnabled(can.check || can.wake || can.open);
    refreshQuality();
    row_->refresh();
}

void RunHeader::setMoreTimeOffered(bool offered) {
    if (offered == !keepWaiting_->isHidden()) return;
    if (!offered && holdsFocus(keepWaiting_) && !cancel_->isHidden()) cancel_->setFocus();
    keepWaiting_->setVisible(offered);
    row_->refresh();
}

void RunHeader::setRetrying(bool retrying) {
    connect_->setText(retrying ? QStringLiteral("Try again") : QStringLiteral("Connect"));
}

void RunHeader::setConnectQuiet(bool quiet) {
    connect_->setProminent(!quiet);
    connectMenuButton_->setProminent(!quiet);
}

// During a run the choice is made: the picker would only be in the way.
void RunHeader::refreshQuality() {
    const bool shown = quality_->count() > 0 && canConnect_;
    quality_->setVisible(shown);
    qualityRow_->setVisible(shown);
}

void RunHeader::setActionsShown(bool shown) {
    actions_->setVisible(shown);
}

void RunHeader::setConnectChoices(const std::vector<PanelAction>& choices) {
    connectMenu_->clear();
    for (const PanelAction& choice : choices) {
        QAction* action = connectMenu_->addAction(escapedForButton(choice.text), this,
                                                  [this, id = choice.id] { emit connectChoiceRequested(id); });
        action->setObjectName(QStringLiteral("connectChoice_%1").arg(choice.id));
        action->setMenuRole(QAction::NoRole);  // a name such as "Settings" must stay in this menu
        action->setToolTip(choice.toolTip);
    }
    haveChoices_ = !choices.empty();
    connect_->setShape(haveChoices_ ? ActionButton::Shape::Left : ActionButton::Shape::Whole);
    connectMenuButton_->setVisible(haveChoices_ && !connect_->isHidden());
    row_->refresh();
}

void RunHeader::setQualities(const QStringList& names, const QString& current) {
    const QSignalBlocker quiet(quality_);
    quality_->clear();
    if (!names.isEmpty()) quality_->addItem(QStringLiteral("Moonlight settings"), QString());
    for (const auto& name : names) quality_->addItem(name, name);
    savedQuality_ = names.isEmpty() ? -1 : std::max(0, quality_->findData(current));
    resetQuality();
    refreshQuality();
}

void RunHeader::resetQuality() {
    quality_->setCurrentIndex(savedQuality_);
}

QString RunHeader::selectedQuality() const {
    return quality_->currentData().toString();
}

void RunHeader::setMoreActions(const QList<QAction*>& actions) {
    moreMenu_->clear();
    for (QAction* action : actions) {
        if (action) {
            moreMenu_->addAction(action);
        } else {
            moreMenu_->addSeparator();
        }
    }
}

}  // namespace wakedeck::app
