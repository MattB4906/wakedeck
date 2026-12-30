#include "SetupAssistant.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <utility>

#include "SetupPages.h"
#include "engine/Explain.h"

namespace wakedeck::app {
namespace {

// "48 seconds", "1 minute 5 seconds"
QString inWords(qint64 ms) {
    const qint64 total = std::max<qint64>(1, (ms + 500) / 1000);
    const auto counted = [](qint64 n, const QString& unit) {
        return QStringLiteral("%1 %2%3").arg(n).arg(unit, n == 1 ? QString() : QStringLiteral("s"));
    };
    QStringList parts;
    if (total >= 60) parts << counted(total / 60, QStringLiteral("minute"));
    if (total % 60 != 0) parts << counted(total % 60, QStringLiteral("second"));
    return parts.join(QLatin1Char(' '));
}

QString noWakeNeeded(ProbeStatus status) {
    switch (status) {
    case ProbeStatus::Ready:
        return QStringLiteral("Sunshine answered before the wake request, so nothing was sent. Put the PC to sleep, "
                              "wait half a minute and start the test again.");
    case ProbeStatus::Refused:
        return QStringLiteral("The connection was refused. The PC seems to be on, but Sunshine is not answering. "
                              "No wake request was sent. Put the PC to sleep before testing.");
    case ProbeStatus::NotReady:
        return QStringLiteral("Something answered at this address, but the reply did not look like Sunshine's. "
                              "No wake request was sent. Check the address and port.");
    case ProbeStatus::ResolveFailed:
        return QStringLiteral("This Mac could not look up the PC's name. Check the spelling and your connection. "
                              "No wake request was sent.");
    default:
        return QStringLiteral("The check failed. Check this Mac's connection before trying again. No wake request was sent.");
    }
}

QString wakeTimeout(const Observations& seen, const WakeConfig& wake) {
    for (auto it = seen.checks.rbegin(); it != seen.checks.rend(); ++it) {
        if (it->result.status == ProbeStatus::Refused) {
            return QStringLiteral("The connection was refused after the wake request. The PC seems to be on, but Sunshine "
                                  "is not answering. Check that Sunshine is running on the PC.");
        }
        if (it->result.status == ProbeStatus::NotReady) {
            return QStringLiteral("Something answered after the wake request, but the reply did not look like Sunshine's. "
                                  "Check the PC's address and port.");
        }
    }
    if (awakeButSilent(seen)) return QStringLiteral("The PC answered Tailscale, but Sunshine did not answer. Check Sunshine on the PC.");
    if (seen.tailscale == TailscaleAtTimeout::NotRunning)
        return QStringLiteral("Tailscale is no longer connected on this Mac. Reconnect and check the PC again.");
    if (seen.tailscale == TailscaleAtTimeout::DeviceOnline)
        return QStringLiteral("Tailscale shows the PC online, but Sunshine did not answer. Check Sunshine on the PC.");
    if (!seen.checks.empty() && seen.checks.back().result.status == ProbeStatus::ResolveFailed)
        return QStringLiteral("This Mac could not look up the PC's name. Check the spelling and your connection.");
    const QString missing = QStringLiteral("No Sunshine reply within %1. ").arg(inWords(seen.elapsedMs));
    if (wake.method == WakeMethod::Command) {
        if (!seen.wakeSent) return missing + QStringLiteral("The wake command failed. Check the command and its time limit.");
        return missing + QStringLiteral("The command finished without an error. Check that it reached the right computer "
                                        "and that Sunshine is running there.");
    }
    const QString network = wake.homeDevice.isEmpty()
                                ? QStringLiteral("This method needs the Mac and PC on the same network. ")
                                : QStringLiteral("Check that %1 is on and connected to Tailscale. ").arg(wake.homeDevice);
    return missing + network + QStringLiteral("If the PC stayed asleep, check its Ethernet address and Wake-on-LAN settings. "
                                              "If it woke up, check Sunshine.");
}

}  // namespace

SetupAssistant::SetupAssistant(SetupReaders readers, QStringList takenNames, QWidget* parent)
    : QDialog(parent), readers_(std::move(readers)) {
    setWindowTitle(QStringLiteral("Set Up a Computer"));
    setModal(true);
    computerPage_ = new ComputerPage(std::move(takenNames), this);
    wakePage_ = new WakePage(this);
    openPage_ = new OpenPage(this);
    provePage_ = new ProvePage(this);
    buildUi();

    testTimer_ = new QTimer(this);
    testTimer_->setInterval(1000);
    connect(testTimer_, &QTimer::timeout, this, &SetupAssistant::drawWakeTest);
    connect(wakePage_, &WakePage::lookAgainRequested, this, &SetupAssistant::readTailscale);
    connect(provePage_, &ProvePage::checkRequested, this, &SetupAssistant::check);
    connect(provePage_, &ProvePage::wakeTestRequested, this, &SetupAssistant::startWakeTest);
    connect(provePage_, &ProvePage::stopRequested, this, &SetupAssistant::stopWakeTest);

    // Only Moonlight's own settings file is read; nothing is written or sent.
    const MoonlightReadResult read = readers_.moonlight ? readers_.moonlight() : MoonlightReadResult{};
    if (read.ok) hosts_ = read.hosts;
    else moonlightError_ = read.error;
    readTailscale();
    showPage(0);
}

void SetupAssistant::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(8);
    stepLabel_ = new QLabel(this);
    stepLabel_->setObjectName(QStringLiteral("stepLabel"));
    layout->addWidget(stepLabel_);
    titleLabel_ = new QLabel(this);
    titleLabel_->setObjectName(QStringLiteral("titleLabel"));
    titleLabel_->setWordWrap(true);
    QFont font = titleLabel_->font();
    font.setPointSize(font.pointSize() + 4);
    font.setBold(true);
    titleLabel_->setFont(font);
    layout->addWidget(titleLabel_);
    layout->addSpacing(8);

    pages_ = new QStackedWidget(this);
    for (SetupPage* page : {static_cast<SetupPage*>(computerPage_), static_cast<SetupPage*>(wakePage_),
                            static_cast<SetupPage*>(openPage_), static_cast<SetupPage*>(provePage_)}) {
        auto* scroll = new QScrollArea(pages_);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setFocusPolicy(Qt::NoFocus);
        scroll->setWidget(page);
        pages_->addWidget(scroll);
        connect(page, &SetupPage::edited, this, [this] { showProblem(QString()); });
    }
    layout->addWidget(pages_, 1);

    problemLabel_ = new QLabel(this);
    problemLabel_->setObjectName(QStringLiteral("problemLabel"));
    problemLabel_->setWordWrap(true);
    problemLabel_->setTextFormat(Qt::PlainText);
    QFont bold = problemLabel_->font();
    bold.setBold(true);
    problemLabel_->setFont(bold);
    layout->addWidget(problemLabel_);

    auto* row = new QHBoxLayout;
    auto* cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
    cancelButton->setObjectName(QStringLiteral("cancelButton"));
    cancelButton->setAutoDefault(false);
    backButton_ = new QPushButton(QStringLiteral("Back"), this);
    backButton_->setObjectName(QStringLiteral("backButton"));
    backButton_->setAutoDefault(false);
    nextButton_ = new QPushButton(this);
    nextButton_->setObjectName(QStringLiteral("nextButton"));
    nextButton_->setDefault(true);
    row->addWidget(cancelButton);
    row->addStretch();
    row->addWidget(backButton_);
    row->addWidget(nextButton_);
    layout->addLayout(row);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(backButton_, &QPushButton::clicked, this, &SetupAssistant::back);
    connect(nextButton_, &QPushButton::clicked, this, &SetupAssistant::next);

    const QScreen* on = parentWidget() ? parentWidget()->screen() : screen();
    resize(600, std::min(680, on->availableGeometry().height() - 100));
}

// ---- Moving between the pages --------------------------------------------------

int SetupAssistant::page() const {
    return pages_->currentIndex();
}

SetupPage* SetupAssistant::currentPage() const {
    const std::array<SetupPage*, 4> all{computerPage_, wakePage_, openPage_, provePage_};
    return all[static_cast<std::size_t>(page())];
}

void SetupAssistant::showPage(int index) {
    pages_->setCurrentIndex(index);
    if (index == 0) refreshChoices();
    stepLabel_->setText(QStringLiteral("Step %1 of %2").arg(index + 1).arg(pages_->count()));
    titleLabel_->setText(currentPage()->title());
    backButton_->setEnabled(index > 0);
    nextButton_->setText(index == pages_->count() - 1 ? QStringLiteral("Add Computer") : QStringLiteral("Next"));
    showProblem(QString());
    if (QWidget* field = currentPage()->firstField()) field->setFocus();
}

void SetupAssistant::showProblem(const QString& text) {
    problemLabel_->setText(text);
    problemLabel_->setVisible(!text.isEmpty());
}

void SetupAssistant::next() {
    const QString problem = currentPage()->problem();
    if (!problem.isEmpty()) {
        showProblem(problem);
        if (QWidget* field = currentPage()->problemField()) {
            field->setFocus();
            qobject_cast<QScrollArea*>(pages_->currentWidget())->ensureWidgetVisible(field);
        }
        return;
    }
    switch (page()) {
    case 0: enterWakePage(); break;
    case 1: break;
    case 2:
        if (!enterProvePage()) return;
        break;
    default: accept(); return;
    }
    showPage(page() + 1);
}

void SetupAssistant::back() {
    if (page() == 0) return;
    stopWakeTest();
    showPage(page() - 1);
}

void SetupAssistant::done(int code) {
    stopWakeTest();
    QDialog::done(code);
}

SetupAnswers SetupAssistant::answers() const {
    SetupAnswers answers;
    answers.name = computerPage_->name();
    answers.computer = computerPage_->computer().value_or(ComputerChoice{});
    answers.wake = wakePage_->wake();
    answers.mac = wakePage_->mac();
    answers.homeDevice = wakePage_->homeDevice();
    answers.program = wakePage_->program();
    answers.arguments = wakePage_->arguments();
    answers.app = openPage_->app();
    return answers;
}

// ---- 1: which PC -------------------------------------------------------------

void SetupAssistant::readTailscale() {
    if (readingTailscale_) return;
    TailscaleReader* reader = readers_.tailscale ? readers_.tailscale(this) : nullptr;
    if (!reader) {
        wakePage_->setHomeDevices({}, false);
        return;
    }
    readingTailscale_ = true;
    wakePage_->setLookingForDevices();
    connect(reader, &TailscaleReader::finished, this, [this, reader](const TailscaleStatus& status) {
        reader->deleteLater();
        readingTailscale_ = false;
        onTailscaleRead(status);
    });
    reader->start();
}

void SetupAssistant::onTailscaleRead(const TailscaleStatus& status) {
    tailscale_ = status;
    // The list belongs to the first page: once that is answered it stays as it was.
    if (page() == 0) refreshChoices();
    std::vector<HomeDeviceOption> devices;
    if (status.running() && readers_.homeDevices) devices = readers_.homeDevices(status);
    // A late answer may populate the list, but must never choose a new wake method.
    wakePage_->setHomeDevices(std::move(devices), status.running());
}

void SetupAssistant::refreshChoices() {
    computerPage_->setChoices(computerChoices(hosts_, tailscale_.running() ? tailscale_ : TailscaleStatus{}));
    QStringList notes;
    if (hosts_.empty()) {
        notes << (moonlightError_.isEmpty() ? QStringLiteral("WakeDeck found no computers saved in Moonlight.")
                                            : QStringLiteral("WakeDeck could not load Moonlight's computers. %1").arg(moonlightError_));
    }
    if (readingTailscale_) {
        notes << QStringLiteral("Looking for more computers in Tailscale…");
    } else if (!tailscale_.available) {
        notes << QStringLiteral("WakeDeck could not read Tailscale on this Mac.");
    } else if (!tailscale_.running()) {
        notes << QStringLiteral("Tailscale is not connected on this Mac, so the computers it knows are not listed.");
    }
    computerPage_->setNote(notes.join(QLatin1Char(' ')));
}

// ---- 2: how to wake it ---------------------------------------------------------

void SetupAssistant::enterWakePage() {
    const ComputerChoice computer = answers().computer;
    // Tailscale can replace the check address when the user revisits page one.
    // Keep the choices for the same Moonlight computer across that refresh.
    const QString key = computer.inMoonlight
                            ? QStringLiteral("saved:%1/%2/%3").arg(computer.uuid, computer.name, computer.localAddress)
                            : QStringLiteral("address:%1/%2").arg(computer.address).arg(computer.port);
    if (wakePageFor_ == key) return;
    wakePageFor_ = key;
    ++macLookup_;
    wakePage_->reset(computer.localAddress);
    openPage_->setComputer(computer);
    if (computer.mac) {
        wakePage_->setMac(computer.mac, WakePage::MacSource::Moonlight);
    } else if (!computer.localAddress.isEmpty()) {
        lookForMac(computer);
    }
}

// This Mac knows the network card of a PC it has just talked to on its own
// network. So ask the PC for a sign of life first, whatever it answers.
void SetupAssistant::lookForMac(const ComputerChoice& computer) {
    wakePage_->setMac(std::nullopt, WakePage::MacSource::Looking);
    const int lookup = macLookup_;
    Profile profile;
    profile.check.host = computer.localAddress;
    profile.check.port = computer.port;
    Probe* probe = readers_.factoriesFor(profile).probe(profile.check, this);
    connect(probe, &Probe::finished, this, [this, probe, computer, lookup](const ProbeResult& result) {
        probe->deleteLater();
        // Another network may use the very same private addresses. A table entry
        // alone tells us nothing about the identity of the device.
        bool verified = result.ready();
        if (computer.inMoonlight) {
            verified = verified && result.server &&
                       (!computer.uuid.isEmpty() ? computer.uuid.compare(result.server->uniqueId, Qt::CaseInsensitive) == 0
                                                 : computer.name.compare(result.server->hostname, Qt::CaseInsensitive) == 0);
        }
        readArp(computer.localAddress, lookup, verified);
    });
    probe->start();
}

void SetupAssistant::readArp(const QString& address, int lookup, bool verified) {
    if (lookup != macLookup_) return;
    ArpReader* reader = readers_.arp ? readers_.arp(this) : nullptr;
    if (!reader) {
        wakePage_->setMac(std::nullopt, WakePage::MacSource::Unknown);
        return;
    }
    connect(reader, &ArpReader::finished, this, [this, reader, address, lookup, verified](const std::vector<ArpEntry>& entries) {
        reader->deleteLater();
        if (lookup != macLookup_) return;
        const auto mac = macFromArp(entries, address);
        const auto source = verified ? WakePage::MacSource::Network : WakePage::MacSource::Unverified;
        wakePage_->setMac(mac, mac ? source : WakePage::MacSource::Unknown);
    });
    reader->start();
}

// ---- 4: try it out -------------------------------------------------------------

bool SetupAssistant::enterProvePage() {
    QString error;
    const auto profile = profileFromAnswers(answers(), &error);
    if (!profile) {
        showProblem(error);
        return false;
    }
    result_ = *profile;
    lastReady_.invalidate();
    provePage_->setProfile(result_);
    check();
    return true;
}

void SetupAssistant::check() {
    provePage_->setCheck(QStringLiteral("Checking…"), true);
    const int round = ++checkRound_;
    Probe* probe = readers_.factoriesFor(result_).probe(result_.check, this);
    connect(probe, &Probe::finished, this, [this, probe, round](const ProbeResult& result) {
        probe->deleteLater();
        if (round == checkRound_) onChecked(result);
    });
    probe->start();
}

void SetupAssistant::onChecked(const ProbeResult& result) {
    if (result.ready()) lastReady_.start();
    // No answer from a Tailscale address: Tailscale may know why.
    const bool ask = !result.ready() && looksLikeTailscale(result_.check.host) && readers_.tailscale;
    TailscaleReader* reader = ask ? readers_.tailscale(this) : nullptr;
    if (!reader) {
        provePage_->setCheck(explainFirstCheck(result_.check, result, TailscaleStatus{}), false);
        return;
    }
    connect(reader, &TailscaleReader::finished, this, [this, reader, result, round = checkRound_](const TailscaleStatus& status) {
        reader->deleteLater();
        if (round == checkRound_) provePage_->setCheck(explainFirstCheck(result_.check, result, status), false);
    });
    reader->start();
}

void SetupAssistant::startWakeTest() {
    if (session_ || !result_.wake) return;
    ++checkRound_;  // a check still under way says nothing any more
    if (readers_.approve) readers_.approve(result_);
    Profile profile = result_;
    profile.client = ClientConfig{};  // only waking is tested: nothing is opened
    SessionFactories factories = readers_.factoriesFor(profile);
    factories.launcher = [](QObject* parent) -> Launcher* { return new NoLauncher(parent); };
    SessionConfig config = profile.toSessionConfig();
    if (sessionConfigHook) sessionConfigHook(config);
    blockedBy_.reset();
    recentlyReady_ = lastReady_.isValid() && lastReady_.elapsed() < 30000;
    session_ = new Session(config, factories, this);
    connect(session_, &Session::stateChanged, this, [this](SessionState) { drawWakeTest(); });
    connect(session_, &Session::finished, this, &SetupAssistant::onWakeTestFinished);
    // Session normally sends on any failed first check. A wake *test* needs two
    // misses, and a refusal is evidence of a reply, not a miss.
    connect(session_, &Session::timelineEvent, this, [this](const TimelineEvent& event) {
        if (event.type == EventType::CheckNotReady && event.checkNumber == 1 && event.checkStatus)
            maySendAfter(*event.checkStatus);
    });
    provePage_->setCheck(QStringLiteral("The test below checks the PC too."), true);
    provePage_->setWakeTest(QStringLiteral("Checking for a reply before sending…"), true);
    testClock_.start();
    testTimer_->start();
    Probe* probe = factories.probe(config.check, session_);
    connect(probe, &Probe::finished, this, [this, probe, test = session_](const ProbeResult& result) {
        probe->deleteLater();
        if (session_ == test && maySendAfter(result.status)) test->start();
    });
    probe->start();
}

bool SetupAssistant::maySendAfter(ProbeStatus status) {
    if (status == ProbeStatus::TimedOut || status == ProbeStatus::Unreachable) return true;
    blockedBy_ = status;
    session_->cancel();
    return false;
}

void SetupAssistant::drawWakeTest() {
    if (!session_) return;
    const QString time = formatDuration(static_cast<int>(testClock_.elapsed()));
    switch (session_->state()) {
    case SessionState::Checking:
        provePage_->setWakeTest(QStringLiteral("Checking for a reply once more…"), true);
        break;
    case SessionState::Waking: provePage_->setWakeTest(QStringLiteral("Sending the wake request…"), true); break;
    case SessionState::Waiting:
        provePage_->setWakeTest(QStringLiteral("Waiting for Sunshine to answer… %1").arg(time), true);
        break;
    default: break;
    }
}

void SetupAssistant::onWakeTestFinished(Outcome outcome, const QString& summary) {
    const Observations seen = session_->observations();
    const qint64 wakeMs = session_->wakeToReadyMs().value_or(0);
    session_->deleteLater();
    session_ = nullptr;
    testTimer_->stop();
    QString text;
    switch (outcome) {
    case Outcome::ReadyWithoutWake: text = noWakeNeeded(ProbeStatus::Ready); break;
    case Outcome::ReadyAfterWake:
        text = QStringLiteral("Sunshine answered %1 after the wake request.").arg(inWords(wakeMs));
        if (recentlyReady_) {
            text += QStringLiteral(" It also answered shortly before the test, so the PC may have been awake already.");
        } else if (wakeMs < 5000) {
            text += QStringLiteral(" That was too soon to tell whether the PC was asleep.");
        }
        break;
    case Outcome::TimedOut: text = wakeTimeout(seen, *result_.wake); break;
    case Outcome::Cancelled: text = blockedBy_ ? noWakeNeeded(*blockedBy_) : QStringLiteral("The test was stopped."); break;
    default: text = summary; break;
    }
    provePage_->setWakeTest(text, false);
    const bool answered = outcome == Outcome::ReadyWithoutWake || outcome == Outcome::ReadyAfterWake ||
                          outcome == Outcome::ReadyAfterWaiting || blockedBy_ == ProbeStatus::Ready;
    if (answered) lastReady_.start();
    provePage_->setCheck(answered ? QStringLiteral("The PC answered, and Sunshine is ready.")
                                  : QStringLiteral("Press Check Again to see whether the PC answers."),
                         false);
}

void SetupAssistant::stopWakeTest() {
    if (session_) session_->cancel();
}

}  // namespace wakedeck::app
