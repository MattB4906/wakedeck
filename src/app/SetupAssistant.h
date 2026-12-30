// SetupAssistant: describes a new computer in four short pages, for somebody who
// has never heard of MAC addresses or ports: which PC, how to wake it, what to
// open, and a try. What Moonlight, Tailscale and this Mac already know is filled
// in. Nothing is saved here: the caller adds result() after accept().
#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QString>
#include <QStringList>
#include <functional>
#include <vector>

#include "engine/ArpTable.h"
#include "engine/ComputerSetup.h"
#include "engine/Moonlight.h"
#include "engine/Profile.h"
#include "engine/Session.h"
#include "engine/Tailscale.h"

class QLabel;
class QPushButton;
class QStackedWidget;
class QTimer;

namespace wakedeck::app {

class ComputerPage;
class OpenPage;
class ProvePage;
class SetupPage;
class WakePage;

// Everything the assistant learns from outside; tests hand in fakes.
struct SetupReaders {
    std::function<MoonlightReadResult()> moonlight = [] { return readMoonlightFile(); };
    TailscaleReaderFactory tailscale = makeTailscaleReader;
    HomeDeviceFinder homeDevices;  // empty: no device at home is ever found
    ArpReaderFactory arp = makeArpReader;
    // The probe and the waker for the tests; the launcher is never used.
    std::function<SessionFactories(const Profile&)> factoriesFor = [](const Profile&) { return SessionFactories(); };
    // Called right before the wake test runs a command the user typed here and
    // asked to test: that is the moment to remember it as approved.
    std::function<void(const Profile&)> approve;
};

class SetupAssistant final : public QDialog {
    Q_OBJECT
public:
    // `takenNames`: the computers already saved.
    SetupAssistant(SetupReaders readers, QStringList takenNames, QWidget* parent = nullptr);

    Profile result() const { return result_; }  // valid after accept()
    int page() const;                           // 0 to 3

    // Adjusts the wake test before it starts; tests use it for short waits.
    std::function<void(SessionConfig&)> sessionConfigHook;

public slots:
    void next();  // to the next page, or accept() on the last one; stays when something is missing
    void back();
    void done(int code) override;

private:
    void buildUi();
    void showPage(int index);
    SetupPage* currentPage() const;
    void showProblem(const QString& text);
    SetupAnswers answers() const;
    // Page 1.
    void readTailscale();
    void onTailscaleRead(const TailscaleStatus& status);
    void refreshChoices();
    // Page 2.
    void enterWakePage();
    void lookForMac(const ComputerChoice& computer);
    void readArp(const QString& address, int lookup, bool verified);
    // Page 4.
    bool enterProvePage();  // false when the answers do not make a computer
    void check();
    void onChecked(const ProbeResult& result);
    void startWakeTest();
    bool maySendAfter(ProbeStatus status);
    void drawWakeTest();
    void onWakeTestFinished(Outcome outcome, const QString& summary);
    void stopWakeTest();

    SetupReaders readers_;
    std::vector<MoonlightHost> hosts_;
    QString moonlightError_;
    TailscaleStatus tailscale_;
    bool readingTailscale_ = false;
    QString wakePageFor_;  // the PC the second page was filled in for
    int macLookup_ = 0;    // counts the lookups, so that a late answer about another PC is ignored
    int checkRound_ = 0;   // the same for the check on the last page
    Profile result_;
    Session* session_ = nullptr;  // the wake test while it runs
    std::optional<ProbeStatus> blockedBy_;  // an answer or a check failure before sending
    QElapsedTimer lastReady_;
    bool recentlyReady_ = false;
    QElapsedTimer testClock_;
    QTimer* testTimer_ = nullptr;

    QLabel* stepLabel_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QLabel* problemLabel_ = nullptr;
    QPushButton* backButton_ = nullptr;
    QPushButton* nextButton_ = nullptr;
    ComputerPage* computerPage_ = nullptr;
    WakePage* wakePage_ = nullptr;
    OpenPage* openPage_ = nullptr;
    ProvePage* provePage_ = nullptr;
};

}  // namespace wakedeck::app
