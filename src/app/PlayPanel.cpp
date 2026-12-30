#include "PlayPanel.h"

#include <QDesktopServices>
#include "window/Buttons.h"
#include "window/FlowRow.h"
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

#include "RunController.h"

namespace wakedeck::app {
namespace {

QString question(const OpenApp& app) {
    const QString first = app.name.isEmpty()
        ? QStringLiteral("The PC is ready, but an app that Moonlight has not saved is open on it.")
        : QStringLiteral("The PC is ready, but \"%1\" is open on it.").arg(app.name);
    return first + QStringLiteral(" If you open \"%1\", Moonlight asks before it closes the other app. Work that is not "
                                  "saved there can be lost.")
                       .arg(app.requested);
}

// An app's name on a button: "&" would become a shortcut.
QString named(const QString& verb, QString app) {
    return QStringLiteral("%1 \"%2\"").arg(verb, app.replace(QLatin1Char('&'), QStringLiteral("&&")));
}

}  // namespace

PlayPanel::PlayPanel(RunController* runs, QWidget* parent)
    : QFrame(parent), runs_(runs), opener_([](const QString& path) { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); }) {
    setObjectName(QStringLiteral("playPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    text_ = new QLabel(this);
    text_->setObjectName(QStringLiteral("playText"));
    text_->setTextFormat(Qt::PlainText);  // app names come from the PC
    text_->setWordWrap(true);
    text_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(text_);
    auto* buttons = new FlowRow(this);
    layout->addWidget(buttons);
    resume_ = addButton(QStringLiteral("resumeAppButton"), {}, [this] { runs_->answerOpenApp(OpenAppAnswer::Resume); });
    openRequested_ = addButton(QStringLiteral("openRequestedAppButton"), {},
                               [this] { runs_->answerOpenApp(OpenAppAnswer::OpenRequested); });
    cancel_ = addButton(QStringLiteral("cancelChoiceButton"), QStringLiteral("Cancel"),
                        [this] { runs_->answerOpenApp(OpenAppAnswer::Cancel); });
    quitNow_ = addButton(QStringLiteral("quitNowButton"), QStringLiteral("Quit now"), [this] { runs_->quitNow(); });
    stayOpen_ = addButton(QStringLiteral("stayOpenButton"), QStringLiteral("Keep WakeDeck open"),
                          [this] { runs_->cancel(); });
    showLog_ = addButton(QStringLiteral("showClientLogButton"), QStringLiteral("Show Moonlight's log"), [this] {
        const QString path = runs_->clientLogPath();
        if (!path.isEmpty() && opener_) opener_(path);
    });
    buttons->setWidgets({resume_, openRequested_, cancel_, quitNow_, stayOpen_, showLog_});
    connect(runs_, &RunController::changed, this, &PlayPanel::draw);
    draw();
}

QPushButton* PlayPanel::addButton(const QString& name, const QString& text, std::function<void()> action) {
    auto* button = new ActionButton(text, false, this);
    button->setSmall();
    if (text.isEmpty()) button->setAccessibleName(name == QLatin1String("resumeAppButton")
                                                     ? QStringLiteral("Resume open app") : QStringLiteral("Open requested app"));
    button->setObjectName(name);
    connect(button, &QPushButton::clicked, this, std::move(action));
    return button;
}

void PlayPanel::draw() {
    const RunState& state = runs_->state();
    const RunActions can = runs_->actionsFor(nullptr);
    const bool asks = can.answerOpenApp && state.openApp;
    if (asks) {
        text_->setText(question(*state.openApp));
        resume_->setText(named(QStringLiteral("Resume"), state.openApp->name));
        openRequested_->setText(named(QStringLiteral("Open"), state.openApp->requested));
    } else {
        text_->setText(state.afterPlay ? QStringLiteral("%1: %2").arg(state.afterPlay->computer, state.afterPlay->text) : QString());
    }
    resume_->setVisible(asks && state.openApp->canResume);
    openRequested_->setVisible(asks);
    cancel_->setVisible(asks);
    quitNow_->setVisible(can.quitNow);
    stayOpen_->setVisible(can.quitNow);
    showLog_->setVisible(can.showClientLog);
    findChild<FlowRow*>()->refresh();
    setVisible(asks || state.afterPlay.has_value() || can.showClientLog);
}

}  // namespace wakedeck::app
