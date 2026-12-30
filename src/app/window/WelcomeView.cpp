#include "WelcomeView.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

#include "Buttons.h"

namespace wakedeck::app {

WelcomeView::WelcomeView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("welcomeView"));
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(3 * kGrid, 3 * kGrid, 3 * kGrid, 3 * kGrid);
    outer->addStretch(1);
    auto* column = new QWidget(this);
    column->setMaximumWidth(58 * kGrid);
    outer->addWidget(column, 100);
    outer->addStretch(1);
    auto* layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(kGrid);
    layout->addStretch(2);

    warning_ = new GlyphWidget(40, column);
    warning_->setGlyph(Glyph::Attention);
    layout->addWidget(warning_, 0, Qt::AlignHCenter);
    layout->addSpacing(kGrid);
    title_ = new QLabel(column);
    title_->setObjectName(QStringLiteral("welcomeTitle"));
    title_->setAlignment(Qt::AlignCenter);
    title_->setWordWrap(true);
    makeHeading(title_, 11);
    layout->addWidget(title_);
    text_ = new QLabel(column);
    text_->setObjectName(QStringLiteral("welcomeText"));
    text_->setTextFormat(Qt::PlainText);
    text_->setAlignment(Qt::AlignCenter);
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(text_);
    message_ = new SecondaryLabel(column);
    message_->setObjectName(QStringLiteral("welcomeMessage"));
    message_->setTextFormat(Qt::PlainText);
    message_->setAlignment(Qt::AlignCenter);
    message_->setWordWrap(true);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(message_);
    path_ = new ElidedLabel(column);
    path_->setObjectName(QStringLiteral("welcomePath"));
    path_->setElideMode(Qt::ElideMiddle);
    path_->setAlignment(Qt::AlignCenter);
    path_->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(path_);
    layout->addSpacing(2 * kGrid);

    buttons_ = new QWidget(column);
    auto* buttonLayout = new QVBoxLayout(buttons_);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(kGrid);
    auto* setUp = new ActionButton(QStringLiteral("Set Up a Computer"), true, buttons_);
    setUp->setObjectName(QStringLiteral("welcomeSetUpButton"));
    auto* import = new ActionButton(QStringLiteral("Import from Moonlight"), false, buttons_);
    import->setObjectName(QStringLiteral("welcomeImportButton"));
    setUp->setMinimumWidth(import->sizeHint().width());  // the same width for both
    auto* example = new ActionButton(QStringLiteral("Add an example computer"), false, buttons_);
    example->setSmall();
    example->setToolTip(QStringLiteral("A made-up computer to look at. Delete it when you like."));
    example->setObjectName(QStringLiteral("welcomeExampleButton"));
    buttonLayout->addWidget(setUp, 0, Qt::AlignHCenter);
    buttonLayout->addWidget(import, 0, Qt::AlignHCenter);
    buttonLayout->addWidget(example, 0, Qt::AlignHCenter);
    layout->addWidget(buttons_);

    refusalButtons_ = new QWidget(column);
    auto* refusalLayout = new QVBoxLayout(refusalButtons_);
    refusalLayout->setContentsMargins(0, 0, 0, 0);
    refusalLayout->setSpacing(kGrid);
    latest_ = new ActionButton(QStringLiteral("Get the latest version"), true, refusalButtons_);
    latest_->setObjectName(QStringLiteral("latestVersionButton"));
    latest_->setToolTip(QStringLiteral("Opens WakeDeck's download page in your browser"));
    retry_ = new ActionButton(QStringLiteral("Try again"), false, refusalButtons_);
    retry_->setObjectName(QStringLiteral("retryStoreButton"));
    retry_->setMinimumWidth(latest_->sizeHint().width());
    auto* reveal = new ActionButton(QStringLiteral("Show file in Finder"), false, refusalButtons_);
    reveal->setSmall();
    reveal->setObjectName(QStringLiteral("revealStoreButton"));
    refusalLayout->addWidget(latest_, 0, Qt::AlignHCenter);
    refusalLayout->addWidget(retry_, 0, Qt::AlignHCenter);
    refusalLayout->addWidget(reveal, 0, Qt::AlignHCenter);
    layout->addWidget(refusalButtons_);
    layout->addStretch(3);

    connect(setUp, &QPushButton::clicked, this, &WelcomeView::setUpRequested);
    connect(import, &QPushButton::clicked, this, &WelcomeView::importRequested);
    connect(example, &QPushButton::clicked, this, &WelcomeView::exampleRequested);
    connect(latest_, &QPushButton::clicked, this, &WelcomeView::latestVersionRequested);
    connect(retry_, &QPushButton::clicked, this, &WelcomeView::retryRequested);
    connect(reveal, &QPushButton::clicked, this, &WelcomeView::revealRequested);
    showWelcome({});
}

void WelcomeView::showWelcome(const QString& message) {
    warning_->hide();
    title_->setText(QStringLiteral("Welcome to WakeDeck"));
    text_->setText(QStringLiteral("Wake your gaming PC, wait until it is ready, and start playing. "
                                  "First, tell WakeDeck which PC is yours."));
    message_->setText(message);
    message_->setVisible(!message.isEmpty());
    path_->hide();
    refusalButtons_->hide();
    buttons_->show();
}

void WelcomeView::showRefusal(bool newer, const QString& path, const QString& why) {
    warning_->show();
    if (newer) {
        title_->setText(QStringLiteral("Your computers need a newer WakeDeck"));
        text_->setText(QStringLiteral("These computers were saved by a newer version of WakeDeck. Update WakeDeck to use them. "
                                      "Nothing was changed or deleted."));
        message_->hide();
    } else {
        title_->setText(QStringLiteral("Your saved computers could not be read"));
        text_->setText(QStringLiteral("WakeDeck cannot use the file they are saved in. Nothing was changed or deleted, and "
                                      "WakeDeck leaves the file alone until it can read it."));
        message_->setText(why);
        message_->show();
    }
    path_->setFullText(path);
    path_->setToolTip(newer ? why : path);
    path_->show();
    latest_->setVisible(newer);
    retry_->setProminent(!newer);
    buttons_->hide();
    refusalButtons_->show();
}

}  // namespace wakedeck::app
